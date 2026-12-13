/*
 * Realme 6i (RMX2042): the two cameras, first light -- power each sensor up the way Android does, read its chip ID
 * over I2C, power it down and put everything back. No frames. Everything below was read off this phone's live
 * device tree (logs/android-dt/live.dts) and realme's kernel source (imgsensor_cfg_table.c, the sensor drivers,
 * mt6358-regulator.c / upmu_hw.h for the LDO fields), and the I2C/PMIC/MCLK handling is the one the reference
 * (redwood_mtkcam.c, mtkloader/mtkcam.h) proved on another MT6768 phone:
 *
 *   main  S5KGM1SP  I2C2 pins SCL GPIO103 / SDA GPIO104 (scl/sda-gpio-id 0x67/0x68), write id 0x5A (7-bit 0x2d),
 *                   ID = reg 0x0000 << 8 | 0x0001
 *                   power (sensor_power_sequence): RST(GPIO109) 0, 1 ms; AVDD = GPIO107 (external LDO) 1;
 *                   DVDD = GPIO178 (external LDO) 1; DOVDD = vcamio (1.8 V); [AFVDD vldo28: not needed for the ID,
 *                   left off] 5 ms; RST 1, 2 ms; MCLK GPIO108 function 1
 *   front OV16A1Q   I2C4 pins SCL GPIO105 / SDA GPIO106 (0x69/0x6a), write id 0x20 (7-bit 0x10),
 *                   ID = reg 0x300B << 8 | 0x300C
 *                   power: PDN(GPIO98) 0, RST(GPIO102) 0, 3 ms; AVDD = vcama1 2.8 V; DOVDD = vcamio; DVDD = vcamd
 *                   1.2 V; PDN 1; RST 1, 5 ms; MCLK GPIO100 function 1, 3 ms
 *                   (imgsensor_custom_config says the SUB's AVDD/DVDD are regulators; the DT also has a
 *                   cam1_vcama pin state on GPIO107 -- tried second, only if the first try gets no answer)
 *   MCLK: the camtg muxes' power-down bits cleared (CLK_CFG_1_CLR bits 23/31, CLK_CFG_2_CLR bits 7/15), the
 *         selection left as found (it is logged); set back afterwards
 *   MT6358 LDOs: vcamio EN 0x1cb0 (status 0x1cbe bit 15), vcamd EN 0x1c9c (0x1caa b15) VOSEL 0x1eae[11:8]
 *         (6 = 1.2 V), vcama1 EN 0x1c6c (0x1c7a b15) VOSEL 0x1e08[11:8] (10 = 2.8 V); every write read back,
 *         a rail whose voltage did not take is not switched on
 *
 * rmxcam=2 also loads the main sensor's init + preview tables (redwood_rmxcam_gm1.h, generated from the vendor's driver,
 * not in git), streams 0.3 s and reads its frame counter -- frames out of the sensor, none received yet.
 * rmxcam=1 runs it once, rmxcam_start seconds after boot (default 20). Lines go to redwood_host_keep_add.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);
extern void redwood_host_keep_add(const char *format, ...) __printflike(1, 2);
extern void redwood_pwrap_lock(void);
extern void redwood_pwrap_unlock(void);
extern void delay(int usec);

#define say(...) redwood_host_keep_add("rmxcam: " __VA_ARGS__)

static vm_offset_t top, gpio;
static volatile uint32_t *pwrap;
static uint32_t level, start_s = 20;

static inline uint32_t rd(vm_offset_t b, uint32_t o) { return *(volatile uint32_t *)(b + o); }
static inline void wr(vm_offset_t b, uint32_t o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; __asm__ volatile ("dsb sy" ::: "memory"); }

/* ---- PMIC ---- */
static bool
pwrap_wait(uint32_t state)
{
	for (uint32_t spin = 0; spin < 200000; spin++) {
		if (((pwrap[0xc24 / 4] >> 16) & 7u) == state) {
			return true;
		}
	}
	return false;
}

static bool
pm_rd(uint32_t reg, uint16_t *v)
{
	bool ok = false;

	redwood_pwrap_lock();
	if (pwrap_wait(0)) {
		pwrap[0xc20 / 4] = (reg >> 1) << 16;
		if (pwrap_wait(6)) {
			*v = (uint16_t)pwrap[0xc24 / 4];
			pwrap[0xc28 / 4] = 1;
			ok = true;
		}
	}
	redwood_pwrap_unlock();
	return ok;
}

static bool
pm_wr(uint32_t reg, uint16_t v)
{
	bool ok = false;

	redwood_pwrap_lock();
	if (pwrap_wait(0)) {
		pwrap[0xc20 / 4] = (1u << 31) | ((reg >> 1) << 16) | v;
		ok = pwrap_wait(0);
	}
	redwood_pwrap_unlock();
	return ok;
}

static uint16_t
pm_get(uint32_t reg)
{
	uint16_t v = 0;

	return pm_rd(reg, &v) ? v : 0xdead;
}

struct rail {
	const char *name;
	uint32_t en, sta, vosel;        /* vosel 0: fixed voltage */
	uint16_t en_was, vosel_was;
	bool touched;
};

static struct rail vcamio = { "vcamio (1.8 V)", 0x1cb0, 0x1cbe, 0, 0, 0, false };
static struct rail vcamd = { "vcamd", 0x1c9c, 0x1caa, 0x1eae, 0, 0, false };
static struct rail vcama1 = { "vcama1", 0x1c6c, 0x1c7a, 0x1e08, 0, 0, false };

static void
rail_say(struct rail *r, const char *when)
{
	say("  %s %s: EN %#06x status(bit15) %#06x", r->name, when, pm_get(r->en), pm_get(r->sta));
	if (r->vosel) {
		say("    %s VOSEL register %#x = %#06x (field [11:8] = %u)", r->name, r->vosel, pm_get(r->vosel), (pm_get(r->vosel) >> 8) & 0xf);
	}
}

/* true if the rail ends up on */
static bool
rail_on(struct rail *r, int vsel)
{
	uint16_t v;

	r->en_was = pm_get(r->en);
	if (r->vosel) {
		r->vosel_was = pm_get(r->vosel);
	}
	r->touched = true;
	if (r->vosel && vsel >= 0) {
		v = (uint16_t)((r->vosel_was & ~0x0f00u) | ((uint16_t)vsel << 8));
		pm_wr(r->vosel, v);
		if (((pm_get(r->vosel) >> 8) & 0xf) != (uint16_t)vsel) {
			say("  %s: VOSEL %#06x did not take (reads %#06x): rail NOT switched on", r->name, v, pm_get(r->vosel));
			return false;
		}
	}
	pm_wr(r->en, (uint16_t)(r->en_was | 1u));
	delay(1000);
	v = pm_get(r->sta);
	say("  %s on: EN %#06x, status %#06x -> %s", r->name, pm_get(r->en), v, (v & 0x8000) ? "ON" : "NOT ON");
	return (v & 0x8000) != 0;
}

static void
rail_restore(struct rail *r)
{
	if (!r->touched) {
		return;
	}
	pm_wr(r->en, r->en_was);
	if (r->vosel) {
		pm_wr(r->vosel, r->vosel_was);
	}
	r->touched = false;
	delay(500);
	say("  %s back: EN %#06x status %#06x", r->name, pm_get(r->en), pm_get(r->sta));
}

/* ---- pins ---- */
#define P_MODE(p)       (0x300 + 0x10 * ((p) / 8))
#define P_DIR(p)        (0x000 + 0x10 * ((p) / 32))
#define P_DOUT(p)       (0x100 + 0x10 * ((p) / 32))
#define P_DIN(p)        (0x200 + 0x10 * ((p) / 32))
#define P_BIT(p)        (1u << ((p) % 32))

struct pin_state { uint32_t pin, mode, dir, dout; };

static uint32_t pin_mode(uint32_t p) { return (rd(gpio, P_MODE(p)) >> (4 * (p % 8))) & 0xf; }
static uint32_t pin_in(uint32_t p) { return (rd(gpio, P_DIN(p)) & P_BIT(p)) ? 1 : 0; }

static void
pin_save(struct pin_state *s, uint32_t p)
{
	s->pin = p;
	s->mode = pin_mode(p);
	s->dir = (rd(gpio, P_DIR(p)) & P_BIT(p)) ? 1 : 0;
	s->dout = (rd(gpio, P_DOUT(p)) & P_BIT(p)) ? 1 : 0;
}

static void
pin_set_mode(uint32_t p, uint32_t m)
{
	uint32_t v = rd(gpio, P_MODE(p));

	wr(gpio, P_MODE(p), (v & ~(0xfu << (4 * (p % 8)))) | (m << (4 * (p % 8))));
}

static void
pin_out(uint32_t p, int high)
{
	pin_set_mode(p, 0);
	wr(gpio, P_DOUT(p) + (high ? 4 : 8), P_BIT(p));
	wr(gpio, P_DIR(p) + 4, P_BIT(p));
}

static void
pin_restore(const struct pin_state *s)
{
	wr(gpio, P_DOUT(s->pin) + (s->dout ? 4 : 8), P_BIT(s->pin));
	wr(gpio, P_DIR(s->pin) + (s->dir ? 4 : 8), P_BIT(s->pin));
	pin_set_mode(s->pin, s->mode);
}

static void
pins_say(const char *when, const uint32_t *pins, unsigned n)
{
	char line[180];
	size_t at = 0;

	line[0] = 0;
	for (unsigned i = 0; i < n; i++) {
		at += (size_t)snprintf(line + at, sizeof(line) - at, " %u:m%u/d%u/o%u/i%u", pins[i], pin_mode(pins[i]),
		    (rd(gpio, P_DIR(pins[i])) & P_BIT(pins[i])) ? 1 : 0, (rd(gpio, P_DOUT(pins[i])) & P_BIT(pins[i])) ? 1 : 0, pin_in(pins[i]));
	}
	say("pins %s (pin:mode/dir/out/in):%s", when, line);
}

/* ---- I2C by hand ---- */
static uint32_t bb_scl, bb_sda;
static uint32_t bb_stretch;

static void
bb_line(uint32_t p, int high)
{
	if (high) {
		wr(gpio, P_DIR(p) + 8, P_BIT(p));               /* input: the pull-up raises it */
	} else {
		wr(gpio, P_DOUT(p) + 8, P_BIT(p));
		wr(gpio, P_DIR(p) + 4, P_BIT(p));
	}
}

static void
bb_scl_set(int high)
{
	bb_line(bb_scl, high);
	if (high) {
		for (int i = 0; i < 200 && !pin_in(bb_scl); i++) {
			delay(5);
			bb_stretch++;
		}
	}
	delay(5);
}

static void bb_sda_set(int high) { bb_line(bb_sda, high); delay(5); }
static void bb_start(void) { bb_sda_set(1); bb_scl_set(1); bb_sda_set(0); bb_scl_set(0); }
static void bb_stop(void) { bb_sda_set(0); bb_scl_set(1); bb_sda_set(1); }

static int
bb_write(uint8_t byte)
{
	int ack;

	for (int i = 7; i >= 0; i--) {
		bb_sda_set((byte >> i) & 1);
		bb_scl_set(1);
		bb_scl_set(0);
	}
	bb_sda_set(1);
	bb_scl_set(1);
	ack = !pin_in(bb_sda);
	bb_scl_set(0);
	return ack;
}

static uint8_t
bb_read(int ack)
{
	uint8_t byte = 0;

	bb_sda_set(1);
	for (int i = 0; i < 8; i++) {
		bb_scl_set(1);
		byte = (uint8_t)((byte << 1) | pin_in(bb_sda));
		bb_scl_set(0);
	}
	bb_sda_set(!ack);
	bb_scl_set(1);
	bb_scl_set(0);
	bb_sda_set(1);
	return byte;
}

/* 0: every byte acknowledged; else a bit per missed acknowledge (0 address, 1-2 register, 3 read address) */
static int
bb_read8(uint32_t addr7, uint16_t reg, uint8_t *byte)
{
	int missed = 0;

	*byte = 0xff;
	bb_start();
	missed |= !bb_write((uint8_t)(addr7 << 1)) << 0;
	if (missed) {
		bb_stop();
		return missed;
	}
	missed |= !bb_write((uint8_t)(reg >> 8)) << 1;
	missed |= !bb_write((uint8_t)reg) << 2;
	bb_start();
	missed |= !bb_write((uint8_t)((addr7 << 1) | 1)) << 3;
	*byte = bb_read(0);
	bb_stop();
	return missed;
}

/* the bus's pins to GPIO (input, released), checked idle-high; the ID read at each address in turn */
static bool
read_id(const char *who, uint32_t scl, uint32_t sda, const uint32_t *addrs, unsigned naddr, uint16_t reg_hi, uint16_t reg_lo,
    uint16_t *id_out, uint32_t *addr_out)
{
	struct pin_state s_scl, s_sda;
	bool found = false;

	pin_save(&s_scl, scl);
	pin_save(&s_sda, sda);
	bb_scl = scl;
	bb_sda = sda;
	bb_stretch = 0;
	say("%s: I2C pins GPIO%u/GPIO%u were function %u/%u; to GPIO, released", who, scl, sda, s_scl.mode, s_sda.mode);
	wr(gpio, P_DOUT(scl) + 8, P_BIT(scl));
	wr(gpio, P_DOUT(sda) + 8, P_BIT(sda));
	wr(gpio, P_DIR(scl) + 8, P_BIT(scl));
	wr(gpio, P_DIR(sda) + 8, P_BIT(sda));
	pin_set_mode(scl, 0);
	pin_set_mode(sda, 0);
	delay(50);
	say("%s: bus idle: SCL %u SDA %u (both 1 = the pull-ups are there)", who, pin_in(scl), pin_in(sda));
	if (!pin_in(scl) || !pin_in(sda)) {
		/* nine clocks free a slave stuck mid-byte */
		for (int i = 0; i < 9 && !pin_in(sda); i++) {
			bb_scl_set(0);
			bb_scl_set(1);
		}
		bb_stop();
		say("%s: after nine clocks and a stop: SCL %u SDA %u", who, pin_in(scl), pin_in(sda));
	}
	if (pin_in(scl) && pin_in(sda)) {
		for (unsigned a = 0; a < naddr && !found; a++) {
			for (int attempt = 0; attempt < 3 && !found; attempt++) {
				uint8_t hi = 0xff, lo = 0xff;
				int m1 = bb_read8(addrs[a], reg_hi, &hi);
				int m2 = m1 ? m1 : bb_read8(addrs[a], reg_lo, &lo);

				say("%s: address %#04x (write id %#04x) try %d: reg %#06x -> %#04x, reg %#06x -> %#04x, missed acks %#x/%#x",
				    who, addrs[a], addrs[a] << 1, attempt + 1, reg_hi, hi, reg_lo, lo, m1, m2);
				if (!m1 && !m2) {
					*id_out = (uint16_t)(hi << 8 | lo);
					*addr_out = addrs[a];
					found = true;
				}
				delay(2000);
			}
		}
		if (bb_stretch) {
			say("%s: (the clock was held low by a slave %u times)", who, bb_stretch);
		}
	}
	pin_restore(&s_scl);
	pin_restore(&s_sda);
	return found;
}


/* ---- stream test (rmxcam=2): the vendor's init + preview tables, stream on, the frame counter ---- */
#if __has_include("redwood_rmxcam_gm1.h")
#include "redwood_rmxcam_gm1.h"
#define RMXCAM_GM1 1
#else
#define RMXCAM_GM1 0
#endif

static bool
bb_write_reg(uint32_t addr7, uint16_t reg, uint16_t val, int width)
{
	int ok;

	bb_start();
	ok = bb_write((uint8_t)(addr7 << 1));
	ok &= bb_write((uint8_t)(reg >> 8));
	ok &= bb_write((uint8_t)reg);
	if (width == 2) {
		ok &= bb_write((uint8_t)(val >> 8));
	}
	ok &= bb_write((uint8_t)val);
	bb_stop();
	return ok != 0;
}

#if RMXCAM_GM1
static unsigned
gm1_table(uint32_t a, const uint16_t *t, unsigned pairs, const char *name)
{
	unsigned nak = 0, first = 0xffffffffu;

	for (unsigned i = 0; i < pairs; i++) {
		if (!bb_write_reg(a, t[2 * i], t[2 * i + 1], 2)) {
			if (first == 0xffffffffu) {
				first = i;
			}
			nak++;
		}
	}
	say("main stream: %s table: %u writes, %u not acknowledged%s", name, pairs, nak, nak ? "" : " (all taken)");
	if (nak) {
		say("main stream:   the first refused: #%u reg %#06x <- %#06x", first, t[2 * first], t[2 * first + 1]);
	}
	return nak;
}
#endif

static void
main_stream(uint32_t a)
{
#if RMXCAM_GM1
	struct pin_state s_scl, s_sda;
	uint8_t fc[8], mode = 0xff;
	unsigned nak = 0;

	pin_save(&s_scl, 103);
	pin_save(&s_sda, 104);
	bb_scl = 103;
	bb_sda = 104;
	wr(gpio, P_DOUT(103) + 8, P_BIT(103));
	wr(gpio, P_DOUT(104) + 8, P_BIT(104));
	wr(gpio, P_DIR(103) + 8, P_BIT(103));
	wr(gpio, P_DIR(104) + 8, P_BIT(104));
	pin_set_mode(103, 0);
	pin_set_mode(104, 0);
	delay(50);
	say("main stream: sensor_init: 6028<-4000, 0000<-0006, 0000<-08D1, 6010<-0001 (reset), 3 ms");
	nak += !bb_write_reg(a, 0x6028, 0x4000, 2);
	nak += !bb_write_reg(a, 0x0000, 0x0006, 2);
	nak += !bb_write_reg(a, 0x0000, 0x08d1, 2);
	nak += !bb_write_reg(a, 0x6010, 0x0001, 2);
	delay(6000);
	nak += gm1_table(a, gm1_init, sizeof(gm1_init) / 4, "init");
	nak += gm1_table(a, gm1_preview, sizeof(gm1_preview) / 4, "preview");
	(void)bb_read8(a, 0x0005, &fc[0]);
	say("main stream: before stream on: frame counter (0x0005) %#04x", fc[0]);
	nak += !bb_write_reg(a, 0x6028, 0x4000, 2);
	nak += !bb_write_reg(a, 0x0100, 0x01, 1);
	for (int i = 0; i < 8; i++) {
		delay(40000);
		(void)bb_read8(a, 0x0005, &fc[i]);
	}
	(void)bb_read8(a, 0x0100, &mode);
	say("main stream: STREAM ON: mode (0x0100) %#04x; frame counter every 40 ms: %#04x %#04x %#04x %#04x %#04x %#04x %#04x %#04x",
	    mode, fc[0], fc[1], fc[2], fc[3], fc[4], fc[5], fc[6], fc[7]);
	say("main stream: %s", (fc[7] != 0xff && fc[7] != fc[0]) ? "FRAMES ARE COMING OUT of the sensor (the counter moves)" :
	    "the counter did not move: no frames");
	nak += !bb_write_reg(a, 0x0100, 0x00, 1);
	delay(50000);
	(void)bb_read8(a, 0x0100, &mode);
	say("main stream: stream off, mode %#04x; %u writes refused in all", mode, nak);
	pin_restore(&s_scl);
	pin_restore(&s_sda);
#else
	(void)a;
	say("main stream: redwood_rmxcam_gm1.h is not there (vendor tables): skipped");
#endif
}

/* ---- MCLK muxes ---- */
static uint32_t cfg1_was, cfg2_was;

static void
mclk_muxes_open(void)
{
	cfg1_was = rd(top, 0x50);
	cfg2_was = rd(top, 0x60);
	say("MCLK muxes as found: CLK_CFG_1 %#x (camtg_sel %u%s, camtg1_sel %u%s), CLK_CFG_2 %#x (camtg2_sel %u%s, camtg3_sel %u%s); "
	    "parents: 0 clk26m, 1 usb20_192m_d8 (24 MHz), 2 univpll2_d8, 3 usb20_192m_d4",
	    cfg1_was, (cfg1_was >> 16) & 7, (cfg1_was & (1u << 23)) ? " off" : "", (cfg1_was >> 24) & 7, (cfg1_was & (1u << 31)) ? " off" : "",
	    cfg2_was, cfg2_was & 7, (cfg2_was & (1u << 7)) ? " off" : "", (cfg2_was >> 8) & 7, (cfg2_was & (1u << 15)) ? " off" : "");
	wr(top, 0x58, (1u << 23) | (1u << 31));
	wr(top, 0x68, (1u << 7) | (1u << 15));
	say("MCLK muxes opened: CLK_CFG_1 %#x CLK_CFG_2 %#x", rd(top, 0x50), rd(top, 0x60));
}

static void
mclk_muxes_restore(void)
{
	uint32_t s1 = cfg1_was & ((1u << 23) | (1u << 31)), s2 = cfg2_was & ((1u << 7) | (1u << 15));

	if (s1) {
		wr(top, 0x54, s1);
	}
	if (s2) {
		wr(top, 0x64, s2);
	}
	say("MCLK muxes back: CLK_CFG_1 %#x CLK_CFG_2 %#x", rd(top, 0x50), rd(top, 0x60));
}

/* ---- the two sensors ---- */
static const uint32_t all_pins[] = { 98, 100, 102, 103, 104, 105, 106, 107, 108, 109, 178 };

static void
main_camera(void)
{
	static const uint32_t addrs[] = { 0x2d, 0x10 };
	struct pin_state rst, avdd, dvdd, mclk;
	uint16_t id = 0;
	uint32_t addr = 0;
	bool ok;

	say("--- main camera S5KGM1SP ---");
	pin_save(&rst, 109);
	pin_save(&avdd, 107);
	pin_save(&dvdd, 178);
	pin_save(&mclk, 108);
	say("main 1: RST GPIO109 low, MCLK GPIO108 a plain low pin, 1 ms");
	pin_out(109, 0);
	pin_out(108, 0);
	delay(1000);
	say("main 2: AVDD: GPIO107 high (external 2.8 V LDO)");
	pin_out(107, 1);
	say("main 3: DVDD: GPIO178 high (external LDO)");
	pin_out(178, 1);
	say("main 4: DOVDD: vcamio");
	(void)rail_on(&vcamio, -1);
	delay(5000);
	say("main 5: RST high, 2 ms; MCLK: GPIO108 function 1; 15 ms");
	pin_out(109, 1);
	delay(2000);
	pin_set_mode(108, 1);
	delay(15000);
	pins_say("main powered", all_pins, sizeof(all_pins) / sizeof(all_pins[0]));
	ok = read_id("main", 103, 104, addrs, 2, 0x0000, 0x0001, &id, &addr);
	if (ok) {
		say("MAIN CAMERA ANSWERS: chip id %#06x at 7-bit address %#04x%s", id, addr,
		    id == 0x08d1 ? " (S5KGM1SP)" : " (not the 0x08d1 expected of an S5KGM1SP: see the bytes above)");
		if (level >= 2 && id == 0x08d1) {
			main_stream(addr);
		}
	} else {
		say("main camera: NO ANSWER on GPIO103/104");
	}
	say("main 6: power down: MCLK off, RST low, DOVDD, DVDD, AVDD off; pins as found");
	pin_out(108, 0);
	pin_out(109, 0);
	delay(1000);
	rail_restore(&vcamio);
	pin_out(178, 0);
	pin_out(107, 0);
	delay(1000);
	pin_restore(&mclk);
	pin_restore(&dvdd);
	pin_restore(&avdd);
	pin_restore(&rst);
}

static bool
front_try(bool with_gpio107)
{
	static const uint32_t addrs[] = { 0x10, 0x36 };
	struct pin_state pdn, rst, mclk, avdd_pin;
	uint16_t id = 0;
	uint32_t addr = 0;
	bool ok;

	say("--- front camera OV16A1Q%s ---", with_gpio107 ? ", second try: GPIO107 (cam1_vcama) high as well" : "");
	pin_save(&pdn, 98);
	pin_save(&rst, 102);
	pin_save(&mclk, 100);
	pin_save(&avdd_pin, 107);
	say("front 1: PDN GPIO98 low, RST GPIO102 low, MCLK GPIO100 a plain low pin, 3 ms");
	pin_out(98, 0);
	pin_out(102, 0);
	pin_out(100, 0);
	delay(3000);
	say("front 2: AVDD: vcama1 2.8 V (VOSEL 10)%s", with_gpio107 ? " and GPIO107 high" : "");
	(void)rail_on(&vcama1, 10);
	if (with_gpio107) {
		pin_out(107, 1);
	}
	say("front 3: DOVDD: vcamio");
	(void)rail_on(&vcamio, -1);
	say("front 4: DVDD: vcamd 1.2 V (VOSEL 6)");
	(void)rail_on(&vcamd, 6);
	say("front 5: PDN high; RST high, 5 ms; MCLK GPIO100 function 1, 15 ms");
	pin_out(98, 1);
	pin_out(102, 1);
	delay(5000);
	pin_set_mode(100, 1);
	delay(15000);
	pins_say("front powered", all_pins, sizeof(all_pins) / sizeof(all_pins[0]));
	ok = read_id("front", 105, 106, addrs, 2, 0x300b, 0x300c, &id, &addr);
	if (ok) {
		say("FRONT CAMERA ANSWERS: chip id %#06x at 7-bit address %#04x%s", id, addr,
		    id == 0x1641 ? " (OV16A1Q)" : " (compare with the OV16A1Q's 0x1641)");
	} else {
		say("front camera: NO ANSWER on GPIO105/106");
	}
	say("front 6: power down: MCLK off, RST low, PDN low, DVDD, DOVDD, AVDD off; pins and voltages as found");
	pin_out(100, 0);
	pin_out(102, 0);
	pin_out(98, 0);
	delay(1000);
	rail_restore(&vcamd);
	rail_restore(&vcamio);
	rail_restore(&vcama1);
	if (with_gpio107) {
		pin_out(107, 0);
	}
	delay(1000);
	pin_restore(&mclk);
	pin_restore(&avdd_pin);
	pin_restore(&rst);
	pin_restore(&pdn);
	return ok;
}

static void
cam_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint16_t hwcid = 0;

	delay((int)start_s * 1000 * 1000);
	top = ml_io_map(0x10000000ULL, 0x1000);
	gpio = ml_io_map(0x10005000ULL, 0x1000);
	pwrap = (volatile uint32_t *)ml_io_map(0x1000d000ULL, 0x1000);
	say("level %u, started %u s after boot", level, start_s);
	if (!pm_rd(0x0008, &hwcid)) {
		say("PMIC not reachable: stop");
		goto out;
	}
	say("MT6358 HWCID %#06x", hwcid);
	rail_say(&vcamio, "as found");
	rail_say(&vcamd, "as found");
	rail_say(&vcama1, "as found");
	say("  vldo28 (AF) as found: EN %#06x", pm_get(0x1d32));
	pins_say("as found", all_pins, sizeof(all_pins) / sizeof(all_pins[0]));
	mclk_muxes_open();
	main_camera();
	delay(20000);
	if (!front_try(false)) {
		delay(20000);
		(void)front_try(true);
	}
	mclk_muxes_restore();
	pins_say("at the end", all_pins, sizeof(all_pins) / sizeof(all_pins[0]));
	rail_say(&vcamio, "at the end");
	rail_say(&vcamd, "at the end");
	rail_say(&vcama1, "at the end");
out:
	say("done");
	thread_terminate(current_thread());
}

void redwood_rmxcam_init(void);
void
redwood_rmxcam_init(void)
{
	thread_t thread;

	if (!PE_parse_boot_argn("rmxcam", &level, sizeof(level)) || level == 0) {
		return;
	}
	(void)PE_parse_boot_argn("rmxcam_start", &start_s, sizeof(start_s));
	if (kernel_thread_start(cam_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
