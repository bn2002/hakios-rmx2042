/*
 * Realme 6i (RMX2042, MT6768 + MT6358): the speaker, first light. A test tone, nothing more: no PCM, no
 * device node. Everything here was read off this phone or its vendor's kernel source:
 *
 *   route (ALSA mixer dumped while Android played a ringtone on the speaker, logs/android-audio):
 *     DL2 -> ADDA_DL -> MT6358 DAC -> "LOL Mux = Playback" -> "Ext_Speaker_Amp Switch = 1" (SIA8101) -> speaker
 *   MT6358 sequence: sound/soc/codecs/mt6358.c of realme's kernel (DAPM supplies in their order, mt_sgen_event,
 *     mt_lo_event PRE_PMU / PRE_PMD, enable_lo_buffer); the tone comes from the codec's own sine generator
 *     ("DAC In Mux = Sgen", AFE_TOP_CON0 bit 0), so the SoC sends no samples -- it only has to keep the MTKAIF
 *     clock (aud_clk_mosi, GPIO136..139 function 1 from the DT's aud_dat_mosi_on) running
 *   SoC side: clk-mt6768.c (audio gates in AUDIO_TOP_CON0 are power-DOWN bits, cleared to run; infracfg_ao
 *     0x10001000 CLR registers 0x8c bit 25 / 0xa8 bit 4), mt6768-dai-adda.c (DL_SRC2 for 48 kHz)
 *   SIA8101: DT sia81xx@L, owi_mode 1 on GPIO160: low (OWI reset) >= 1 ms, one rising edge, > 1 ms to power up
 *     (sia81xx.c sia81xx_resume); low again to switch it off
 *
 *   rmxaudio=1  read only: the codec, AFE, clocks and pins as found
 *   rmxaudio=2  ... then the tone: three 1.5 s beeps at three sine amplitudes, twice (at rmxaudio_start s,
 *               default 35, and 30 s later); everything switched back off and restored after each
 *
 * Every line goes to redwood_host_keep_add (kept whole for the host). A line is said BEFORE each step that
 * could hang, so the last line of a log that stops names the step.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <vm/memory_types.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);
extern void redwood_host_keep_add(const char *format, ...) __printflike(1, 2);
extern void redwood_pwrap_lock(void);
extern void redwood_pwrap_unlock(void);
extern void delay(int usec);

#define say(...) redwood_host_keep_add("rmxaudio: " __VA_ARGS__)

#define TOPCKGEN        0x10000000ULL
#define INFRA_AO        0x10001000ULL
#define GPIO            0x10005000ULL
#define PWRAP           0x1000d000ULL
#define AFE             0x11220000ULL

static vm_offset_t top, infra, gpio, afe;
static volatile uint32_t *pwrap;
static uint32_t level, start_s = 35;

static inline uint32_t rd(vm_offset_t b, uint32_t o) { return *(volatile uint32_t *)(b + o); }
static inline void wr(vm_offset_t b, uint32_t o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; __asm__ volatile ("dsb sy" ::: "memory"); }

/* ---- MT6358 through the PMIC wrapper (WACS2), one transaction at a time ---- */
#define WACS2_CMD       0xc20
#define WACS2_RDATA     0xc24
#define WACS2_VLDCLR    0xc28
#define FSM(r)          (((r) >> 16) & 7u)

static bool
pwrap_wait(uint32_t state)
{
	for (uint32_t spin = 0; spin < 200000; spin++) {
		if (FSM(pwrap[WACS2_RDATA / 4]) == state) {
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
		pwrap[WACS2_CMD / 4] = (reg >> 1) << 16;
		if (pwrap_wait(6)) {
			*v = (uint16_t)pwrap[WACS2_RDATA / 4];
			pwrap[WACS2_VLDCLR / 4] = 1;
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
		pwrap[WACS2_CMD / 4] = (1u << 31) | ((reg >> 1) << 16) | v;
		ok = pwrap_wait(0);
	}
	redwood_pwrap_unlock();
	return ok;
}

static uint32_t pm_fail;

static uint16_t
pm_get(uint32_t reg)
{
	uint16_t v = 0;

	if (!pm_rd(reg, &v)) {
		pm_fail++;
		return 0xdead;
	}
	return v;
}

/* a write, then a read back; a mismatch is said (some bits are self-clearing: the caller passes what must hold) */
static void
pm_set(const char *what, uint32_t reg, uint16_t v, uint16_t check_mask)
{
	uint16_t back;

	if (!pm_wr(reg, v)) {
		pm_fail++;
		say("  %s: write %#x <- %#06x FAILED (wrapper)", what, reg, v);
		return;
	}
	back = pm_get(reg);
	if ((back & check_mask) != (v & check_mask)) {
		say("  %s: %#x <- %#06x reads back %#06x (mask %#06x): MISMATCH", what, reg, v, back, check_mask);
	}
}

static void
pm_bits(const char *what, uint32_t reg, uint16_t mask, uint16_t val)
{
	uint16_t v = pm_get(reg);

	pm_set(what, reg, (uint16_t)((v & ~mask) | (val & mask)), mask);
}

/* ---- MT6358 registers (realme kernel include/linux/mfd/mt6358/registers.h) ---- */
#define SMT_CON1                0x0030
#define GPIO_MODE2              0x00d8
#define GPIO_MODE2_SET          0x00da
#define GPIO_MODE2_CLR          0x00dc
#define DCXO_CW14               0x07ac
#define AUD_TOP_ID              0x2200
#define AUD_TOP_CKPDN_CON0      0x220c
#define AUDNCP_CLKDIV_CON0      0x223a
#define AUDNCP_CLKDIV_CON1      0x223c
#define AUDNCP_CLKDIV_CON2      0x223e
#define AUDNCP_CLKDIV_CON3      0x2240
#define AUDNCP_CLKDIV_CON4      0x2242
#define AFE_UL_DL_CON0          0x2288
#define AFE_DL_SRC2_CON0_L      0x228a
#define AFE_TOP_CON0            0x2290
#define AUDIO_TOP_CON0          0x2292
#define AFUNC_AUD_CON0          0x2296
#define AFUNC_AUD_CON2          0x229a
#define AFE_SGEN_CFG0           0x22c0
#define AFE_SGEN_CFG1           0x22c2
#define AUDENC_ANA_CON6         0x2394
#define AUDDEC_ANA_CON0         0x2408
#define AUDDEC_ANA_CON2         0x240c
#define AUDDEC_ANA_CON7         0x2416
#define AUDDEC_ANA_CON9         0x241a
#define AUDDEC_ANA_CON10        0x241c
#define AUDDEC_ANA_CON11        0x241e
#define AUDDEC_ANA_CON12        0x2420
#define AUDDEC_ANA_CON13        0x2422
#define AUDDEC_ANA_CON14        0x2424
#define AUDDEC_ANA_CON15        0x2426
#define ZCD_CON0                0x2488
#define ZCD_CON1                0x248a

static const struct { const char *name; uint32_t reg; } codec_regs[] = {
	{ "AUD_TOP_ID", AUD_TOP_ID }, { "DCXO_CW14", DCXO_CW14 }, { "GPIO_MODE2", GPIO_MODE2 }, { "SMT_CON1", SMT_CON1 },
	{ "AUD_TOP_CKPDN_CON0", AUD_TOP_CKPDN_CON0 }, { "AUDIO_TOP_CON0", AUDIO_TOP_CON0 }, { "AFE_UL_DL_CON0", AFE_UL_DL_CON0 },
	{ "AFE_DL_SRC2_CON0_L", AFE_DL_SRC2_CON0_L }, { "AFE_TOP_CON0", AFE_TOP_CON0 }, { "AFUNC_AUD_CON0", AFUNC_AUD_CON0 },
	{ "AFUNC_AUD_CON2", AFUNC_AUD_CON2 }, { "AFE_SGEN_CFG0", AFE_SGEN_CFG0 }, { "AFE_SGEN_CFG1", AFE_SGEN_CFG1 },
	{ "AUDENC_ANA_CON6", AUDENC_ANA_CON6 }, { "AUDDEC_ANA_CON0", AUDDEC_ANA_CON0 }, { "AUDDEC_ANA_CON7", AUDDEC_ANA_CON7 },
	{ "AUDDEC_ANA_CON9", AUDDEC_ANA_CON9 }, { "AUDDEC_ANA_CON12", AUDDEC_ANA_CON12 }, { "AUDDEC_ANA_CON13", AUDDEC_ANA_CON13 },
	{ "AUDDEC_ANA_CON14", AUDDEC_ANA_CON14 }, { "AUDDEC_ANA_CON15", AUDDEC_ANA_CON15 }, { "AUDNCP_CLKDIV_CON3", AUDNCP_CLKDIV_CON3 },
	{ "ZCD_CON0", ZCD_CON0 }, { "ZCD_CON1", ZCD_CON1 },
};

static void
codec_dump(const char *when)
{
	char line[180];
	size_t at = 0;

	say("MT6358 audio registers %s:", when);
	line[0] = 0;
	for (unsigned i = 0; i < sizeof(codec_regs) / sizeof(codec_regs[0]); i++) {
		at += (size_t)snprintf(line + at, sizeof(line) - at, " %s=%#06x", codec_regs[i].name, pm_get(codec_regs[i].reg));
		if (at > sizeof(line) - 40 || i + 1 == sizeof(codec_regs) / sizeof(codec_regs[0])) {
			say(" %s", line);
			at = 0;
			line[0] = 0;
		}
	}
}

/* ---- the SoC pins ---- */
#define PIN_AMP         160
#define GPIO_MODE(p)    (0x300 + 0x10 * ((p) / 8))
#define GPIO_DIR(p)     (0x000 + 0x10 * ((p) / 32))
#define GPIO_DOUT(p)    (0x100 + 0x10 * ((p) / 32))
#define GPIO_DIN(p)     (0x200 + 0x10 * ((p) / 32))

static uint32_t pin_mode(uint32_t p) { return (rd(gpio, GPIO_MODE(p)) >> (4 * (p % 8))) & 0xf; }
static uint32_t pin_dir(uint32_t p) { return (rd(gpio, GPIO_DIR(p)) >> (p % 32)) & 1; }
static uint32_t pin_dout(uint32_t p) { return (rd(gpio, GPIO_DOUT(p)) >> (p % 32)) & 1; }
static uint32_t pin_din(uint32_t p) { return (rd(gpio, GPIO_DIN(p)) >> (p % 32)) & 1; }

static void
pin_set_mode(uint32_t p, uint32_t m)
{
	uint32_t v = rd(gpio, GPIO_MODE(p));

	wr(gpio, GPIO_MODE(p), (v & ~(0xfu << (4 * (p % 8)))) | (m << (4 * (p % 8))));
}

static void
pin_out(uint32_t p, int high)
{
	wr(gpio, GPIO_DOUT(p) + (high ? 4 : 8), 1u << (p % 32));     /* DOUT_SET / DOUT_CLR */
	wr(gpio, GPIO_DIR(p) + 4, 1u << (p % 32));                   /* DIR_SET: output */
}

static void
pins_say(const char *when)
{
	say("pins %s: GPIO160 (amp) mode %u dir %u out %u in %u; GPIO136..139 (MTKAIF mosi) modes %u %u %u %u",
	    when, pin_mode(PIN_AMP), pin_dir(PIN_AMP), pin_dout(PIN_AMP), pin_din(PIN_AMP),
	    pin_mode(136), pin_mode(137), pin_mode(138), pin_mode(139));
}

static void
soc_say(const char *when)
{
	say("SoC %s: CLK_CFG_3 %#x CLK_CFG_4 %#x infra CG STA %#x/%#x; AFE TOP_CON0 %#x DAC_CON0 %#x DL_SRC2_CON0 %#x CON1 %#x UL_DL_CON0 %#x PAD_TOP %#x MTKAIF_CFG0 %#x",
	    when, rd(top, 0x70), rd(top, 0x80), rd(infra, 0x94), rd(infra, 0xac),
	    rd(afe, 0x000), rd(afe, 0x010), rd(afe, 0x108), rd(afe, 0x10c), rd(afe, 0x124), rd(afe, 0xe40), rd(afe, 0xe00));
}

/* what the SoC side was before, put back afterwards */
static struct {
	uint32_t cfg3, cfg4, sta3, sta4, top_con0, dac_con0, dl_src2_con0, dl_src2_con1, ul_dl_con0, pad_top, sdm;
	uint32_t mode[4];
	uint32_t amp_mode, amp_dir, amp_dout;
} saved;

static void
soc_on(void)
{
	saved.cfg3 = rd(top, 0x70);
	saved.cfg4 = rd(top, 0x80);
	saved.sta3 = rd(infra, 0x94);
	saved.sta4 = rd(infra, 0xac);
	saved.top_con0 = rd(afe, 0x000);
	saved.dac_con0 = rd(afe, 0x010);
	saved.dl_src2_con0 = rd(afe, 0x108);
	saved.dl_src2_con1 = rd(afe, 0x10c);
	saved.ul_dl_con0 = rd(afe, 0x124);
	saved.pad_top = rd(afe, 0xe40);
	saved.sdm = rd(afe, 0xc50);
	for (int i = 0; i < 4; i++) {
		saved.mode[i] = pin_mode(136 + i);
	}

	say("SoC 1: clocks: audio_sel/aud_intbus power-down bits cleared (CLK_CFG_3_CLR bit 31, CLK_CFG_4_CLR bit 7), selections left");
	wr(top, 0x78, 1u << 31);
	wr(top, 0x88, 1u << 7);
	say("SoC 2: infracfg_ao: ifr_audio (CLR 0x8c bit 25) and ifr_audio26m (CLR 0xa8 bit 4) let run");
	wr(infra, 0x8c, 1u << 25);
	wr(infra, 0xa8, 1u << 4);
	delay(10);
	say("SoC 3: AUDIO_TOP_CON0: aud_afe (2), aud_dac (25), aud_dac_predis (26) power-down bits cleared");
	wr(afe, 0x000, rd(afe, 0x000) & ~((1u << 2) | (1u << 25) | (1u << 26)));
	say("SoC 4: DL_SRC2 48 kHz x8, mute off, gain 0xf74f (Android's ADDA_DL_GAIN), SDM 0x1d, ADDA on, AFE on, PAD_TOP 0x31");
	wr(afe, 0x260, 0);                                  /* PREDIS_CON0 */
	wr(afe, 0x264, 0);                                  /* PREDIS_CON1 */
	wr(afe, 0x108, (8u << 28) | (3u << 24) | (3u << 11) | (1u << 1));
	wr(afe, 0x10c, 0xf74fu << 16);
	wr(afe, 0xc50, (rd(afe, 0xc50) & ~0x3fu) | 0x1d);
	wr(afe, 0xe40, 0x31);
	wr(afe, 0x124, rd(afe, 0x124) | 1u);                /* ADDA_UL_DL_CON0: ADDA on */
	wr(afe, 0x108, rd(afe, 0x108) | 1u);                /* DL_SRC2 on */
	wr(afe, 0x010, rd(afe, 0x010) | 1u);                /* AFE_DAC_CON0: AFE on */
	say("SoC 5: GPIO136..139 to function 1 (aud_clk_mosi, aud_sync_mosi, aud_dat_mosi0/1)");
	for (int i = 0; i < 4; i++) {
		pin_set_mode(136 + i, 1);
	}
	soc_say("after");
}

static void
soc_off(void)
{
	say("SoC off: DL_SRC2/ADDA/AFE as they were, pins back, clock gates back");
	wr(afe, 0x108, rd(afe, 0x108) & ~1u);
	delay(125);
	wr(afe, 0x124, saved.ul_dl_con0);
	wr(afe, 0x010, saved.dac_con0);
	wr(afe, 0x108, saved.dl_src2_con0);
	wr(afe, 0x10c, saved.dl_src2_con1);
	wr(afe, 0xc50, saved.sdm);
	wr(afe, 0xe40, saved.pad_top);
	wr(afe, 0x000, saved.top_con0);
	for (int i = 0; i < 4; i++) {
		pin_set_mode(136 + i, saved.mode[i]);
	}
	if (saved.sta3 & (1u << 25)) {
		wr(infra, 0x88, 1u << 25);
	}
	if (saved.sta4 & (1u << 4)) {
		wr(infra, 0xa4, 1u << 4);
	}
	if (saved.cfg3 & (1u << 31)) {
		wr(top, 0x74, 1u << 31);
	}
	if (saved.cfg4 & (1u << 7)) {
		wr(top, 0x84, 1u << 7);
	}
	soc_say("restored");
}

/* ---- MT6358: the DAPM path SGEN -> DAC -> LOL, in DAPM's supply order ---- */
static uint16_t saved_cw14, saved_mode2, saved_smt1, saved_ckpdn, saved_topcon0, saved_ana13, saved_enc6;

static void
codec_on(uint32_t lo_gain_idx, bool sgen)
{
	saved_cw14 = pm_get(DCXO_CW14);
	saved_mode2 = pm_get(GPIO_MODE2);
	saved_smt1 = pm_get(SMT_CON1);
	saved_ckpdn = pm_get(AUD_TOP_CKPDN_CON0);
	saved_topcon0 = pm_get(AUDIO_TOP_CON0);
	saved_ana13 = pm_get(AUDDEC_ANA_CON13);
	saved_enc6 = pm_get(AUDENC_ANA_CON6);

	say("codec 1: playback pads to MOSI (GPIO_MODE2 0x0249, SMT_CON1 |= 0x0ff0)");
	pm_set("GPIO_MODE2_CLR", GPIO_MODE2_CLR, 0x01f8, 0);
	pm_set("GPIO_MODE2_SET", GPIO_MODE2_SET, 0x0249, 0);
	pm_set("GPIO_MODE2", GPIO_MODE2, 0x0249, 0x01ff);
	pm_bits("SMT_CON1", SMT_CON1, 0x0ff0, 0x0ff0);
	say("codec 2: CLK_BUF (DCXO_CW14 bit 13 XO_AUDIO_EN_M), AUDGLB (ANA_CON13 bit 4 = 0), CLKSQ (ENC_ANA_CON6 bit 0, test-in bit 1 = 0)");
	pm_bits("DCXO_CW14", DCXO_CW14, 1u << 13, 1u << 13);
	pm_bits("AUDDEC_ANA_CON13", AUDDEC_ANA_CON13, 1u << 4, 0);
	pm_bits("AUDENC_ANA_CON6", AUDENC_ANA_CON6, 1u << 1, 0);
	pm_bits("AUDENC_ANA_CON6", AUDENC_ANA_CON6, 1u << 0, 1u << 0);
	say("codec 3: top clocks AUDNCP/ZCD13M/AUDIF/AUD_CK on (CKPDN_CON0 bits 6,5,2,1 = 0), 250 us");
	pm_bits("AUD_TOP_CKPDN_CON0", AUD_TOP_CKPDN_CON0, 0x0066, 0);
	delay(270);
	say("codec 4: digital: AUDIO_TOP_CON0 PDN_AFE(7) PDN_DAC(6) PWR_CLK_DIS(2) PDN_AFE_TESTMODEL(1) = 0, 250 us; AFE_ON");
	pm_bits("AUDIO_TOP_CON0", AUDIO_TOP_CON0, (1u << 7) | (1u << 6) | (1u << 2) | (1u << 1), 0);
	delay(270);
	pm_bits("AFE_UL_DL_CON0", AFE_UL_DL_CON0, 1u << 0, 1u << 0);
	say("codec 5: SDM fifo clock, scrambler, SDM on, fifo on (mt_aif_in_event); %s", sgen ? "SGEN_CFG1 0x0001; DAC In Mux = Sgen" :
	    "DAC In Mux = Normal Path: the samples come from the SoC over MTKAIF");
	pm_set("AFUNC_AUD_CON2", AFUNC_AUD_CON2, 0x0006, 0);
	pm_set("AFUNC_AUD_CON0", AFUNC_AUD_CON0, 0xcba1, 0xffff);
	pm_set("AFUNC_AUD_CON2", AFUNC_AUD_CON2, 0x0003, 0);
	pm_set("AFUNC_AUD_CON2", AFUNC_AUD_CON2, 0x000b, 0);
	if (!sgen) {
		pm_bits("AFE_DL_SRC2_CON0_L", AFE_DL_SRC2_CON0_L, 1u << 0, 1u << 0);
		pm_bits("AFE_TOP_CON0 (DL_SINE_ON off: normal path)", AFE_TOP_CON0, 1u << 0, 0);
		goto lo;
	}
	pm_bits("AFE_SGEN_CFG0", AFE_SGEN_CFG0, 0xff3f, 0x0000);
	pm_set("AFE_SGEN_CFG1", AFE_SGEN_CFG1, 0x0001, 0xffff);
	pm_bits("AFE_SGEN_CFG0 (DAC_EN)", AFE_SGEN_CFG0, 1u << 7, 1u << 7);
	pm_bits("AFE_SGEN_CFG0 (MUTE off)", AFE_SGEN_CFG0, 1u << 6, 0);
	pm_bits("AFE_DL_SRC2_CON0_L", AFE_DL_SRC2_CON0_L, 1u << 0, 1u << 0);
	pm_bits("AFE_TOP_CON0 (DL_SINE_ON)", AFE_TOP_CON0, 1u << 0, 1u << 0);

lo:
	say("codec 6: LOL (mt_lo_event PRE_PMU): AU_REFN, NCP 604 kHz, cap-less LDOs, NV -1.2 V");
	pm_set("AUDDEC_ANA_CON2", AUDDEC_ANA_CON2, 0x4000, 0xffff);
	pm_set("AUDNCP_CLKDIV_CON1", AUDNCP_CLKDIV_CON1, 0x0001, 0xffff);
	pm_set("AUDNCP_CLKDIV_CON2", AUDNCP_CLKDIV_CON2, 0x002c, 0xffff);
	pm_set("AUDNCP_CLKDIV_CON0", AUDNCP_CLKDIV_CON0, 0x0001, 0);
	pm_set("AUDNCP_CLKDIV_CON4", AUDNCP_CLKDIV_CON4, 0x0003, 0xffff);
	pm_set("AUDNCP_CLKDIV_CON3", AUDNCP_CLKDIV_CON3, 0x0000, 0xffff);
	delay(270);
	pm_bits("AUDDEC_ANA_CON14", AUDDEC_ANA_CON14, 0x1055, 0x1055);
	pm_set("AUDDEC_ANA_CON15", AUDDEC_ANA_CON15, 0x0001, 0xffff);
	delay(120);
	say("codec 7: ZCD off, LO short-circuit protection off, LO -10 dB, IBIST, bias, LO stability, CMFB");
	pm_set("ZCD_CON0", ZCD_CON0, 0x0000, 0xffff);
	pm_bits("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 1u << 4, 1u << 4);
	pm_set("ZCD_CON1", ZCD_CON1, (18u << 7) | 18u, 0x0f9f);
	pm_set("AUDDEC_ANA_CON12", AUDDEC_ANA_CON12, 0x0055, 0xffff);
	pm_set("AUDDEC_ANA_CON11", AUDDEC_ANA_CON11, 0x4900, 0xffff);
	pm_set("AUDDEC_ANA_CON12", AUDDEC_ANA_CON12, 0x0055, 0xffff);
	pm_bits("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 1u << 8, 1u << 8);
	pm_set("AUDDEC_ANA_CON9", AUDDEC_ANA_CON9, 0x0000, 0xffff);
	pm_set("AUDDEC_ANA_CON10", AUDDEC_ANA_CON10, 0x0000, 0xffff);
	say("codec 8: LO driver bias + core on, LO gain index %u, AUD_CLK, DAC on, low-noise, LOL mux = audio DAC", lo_gain_idx);
	pm_bits("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 1u << 1, 1u << 1);
	pm_bits("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 1u << 0, 1u << 0);
	pm_bits("ZCD_CON1", ZCD_CON1, 0x0f9f, (uint16_t)((lo_gain_idx << 7) | lo_gain_idx));
	pm_bits("AUDDEC_ANA_CON13", AUDDEC_ANA_CON13, 1u << 0, 1u << 0);
	pm_set("AUDDEC_ANA_CON0", AUDDEC_ANA_CON0, 0x0009, 0xffff);
	pm_set("AUDDEC_ANA_CON9", AUDDEC_ANA_CON9, 0x0001, 0xffff);
	pm_bits("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 0x3u << 2, 0x2u << 2);
	say("codec 9: LOL buffer (enable_lo_buffer: ANA_CON7 0x0110, 0x0112, 0x0113 with the mux kept)");
	pm_set("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 0x0110 | (0x2u << 2), 0xffff);
	pm_set("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 0x0112 | (0x2u << 2), 0xffff);
	pm_set("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 0x0113 | (0x2u << 2), 0xffff);
	codec_dump("with the tone path on");
}

static void
codec_off(void)
{
	say("codec off (mt_lo_event PRE_PMD, then SGEN, digital, clocks, as found)");
	pm_bits("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 0x3u << 2, 0);
	pm_bits("AUDDEC_ANA_CON0", AUDDEC_ANA_CON0, 0x000f, 0);
	pm_bits("AUDDEC_ANA_CON13", AUDDEC_ANA_CON13, 1u << 0, 0);
	pm_set("ZCD_CON1", ZCD_CON1, (0x1fu << 7) | 0x1fu, 0x0f9f);
	pm_bits("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 1u << 0, 0);
	pm_bits("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 1u << 1, 0);
	pm_bits("AUDDEC_ANA_CON9", AUDDEC_ANA_CON9, 0xff00, 0);
	pm_bits("AUDDEC_ANA_CON9", AUDDEC_ANA_CON9, 0xff00, 0x0200);
	pm_bits("AUDDEC_ANA_CON12", AUDDEC_ANA_CON12, 1u << 8, 1u << 8);
	pm_set("AUDDEC_ANA_CON15", AUDDEC_ANA_CON15, 0x0000, 0xffff);
	pm_bits("AUDDEC_ANA_CON14", AUDDEC_ANA_CON14, 0x1055, 0);
	pm_set("AUDNCP_CLKDIV_CON3", AUDNCP_CLKDIV_CON3, 0x0001, 0);
	pm_set("AUDNCP_CLKDIV_CON1", AUDNCP_CLKDIV_CON1, 0x0000, 0);
	pm_set("AUDDEC_ANA_CON7", AUDDEC_ANA_CON7, 0x0000, 0xffff);
	pm_bits("AFE_TOP_CON0", AFE_TOP_CON0, 1u << 0, 0);
	pm_bits("AFE_DL_SRC2_CON0_L", AFE_DL_SRC2_CON0_L, 1u << 0, 0);
	pm_bits("AFE_SGEN_CFG0", AFE_SGEN_CFG0, (1u << 7) | (1u << 6), 1u << 6);
	pm_set("AFUNC_AUD_CON2", AFUNC_AUD_CON2, 0x0000, 0);
	pm_set("AFUNC_AUD_CON0", AFUNC_AUD_CON0, 0xcba0, 0);
	pm_bits("AFE_UL_DL_CON0", AFE_UL_DL_CON0, 1u << 0, 0);
	delay(270);
	pm_set("AUDIO_TOP_CON0", AUDIO_TOP_CON0, saved_topcon0, 0);
	pm_set("AUD_TOP_CKPDN_CON0", AUD_TOP_CKPDN_CON0, saved_ckpdn, 0);
	pm_set("AUDENC_ANA_CON6", AUDENC_ANA_CON6, saved_enc6, 0);
	pm_set("AUDDEC_ANA_CON13", AUDDEC_ANA_CON13, saved_ana13, 0);
	pm_set("DCXO_CW14", DCXO_CW14, saved_cw14, 0);
	pm_set("GPIO_MODE2", GPIO_MODE2, saved_mode2, 0);
	pm_set("SMT_CON1", SMT_CON1, saved_smt1, 0);
	codec_dump("after switching off");
}

/* ---- SIA8101: one-wire mode 1 on GPIO160 ---- */
static void
amp_on(void)
{
	saved.amp_mode = pin_mode(PIN_AMP);
	saved.amp_dir = pin_dir(PIN_AMP);
	saved.amp_dout = pin_dout(PIN_AMP);
	say("amp: SIA8101 OWI mode 1: GPIO160 GPIO-mode output low (OWI reset), 2 ms, one rising edge, 2 ms");
	pin_set_mode(PIN_AMP, 0);
	pin_out(PIN_AMP, 0);
	delay(2000);
	pin_out(PIN_AMP, 1);
	delay(2000);
	say("amp: GPIO160 now mode %u dir %u out %u reads %u", pin_mode(PIN_AMP), pin_dir(PIN_AMP), pin_dout(PIN_AMP), pin_din(PIN_AMP));
}

static void
amp_off(void)
{
	pin_out(PIN_AMP, 0);
	delay(2000);
	say("amp: GPIO160 low (amp off), reads %u; as found it was mode %u dir %u out %u", pin_din(PIN_AMP),
	    saved.amp_mode, saved.amp_dir, saved.amp_dout);
	/* left driven low, whatever it was: an input could float the amp on */
}

static void
tone_session(unsigned n)
{
	static const uint16_t amp_div[3] = { 0, 4, 7 };

	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	say("=== tone session %u at %llu s since boot ===", n, ns / NSEC_PER_SEC);
	pm_fail = 0;
	codec_dump("before");
	soc_on();
	codec_on(8, true);                              /* LO 0 dB (index 8); Android uses index 7 (+1 dB) */
	amp_on();
	for (unsigned i = 0; i < 3; i++) {
		pm_bits("AFE_SGEN_CFG0 (amplitude)", AFE_SGEN_CFG0, 0xf000, (uint16_t)(amp_div[i] << 12));
		say("BEEP %u.%u: SGEN amplitude field %u (SGEN_CFG0 %#06x), 1.5 s -- the speaker should sound now",
		    n, i + 1, amp_div[i], pm_get(AFE_SGEN_CFG0));
		delay(1500 * 1000);
		pm_bits("AFE_SGEN_CFG0 (mute)", AFE_SGEN_CFG0, 1u << 6, 1u << 6);
		delay(400 * 1000);
		pm_bits("AFE_SGEN_CFG0 (unmute)", AFE_SGEN_CFG0, 1u << 6, 0);
	}
	amp_off();
	codec_off();
	soc_off();
	pins_say("after");
	say("=== tone session %u done; %u PMIC wrapper failures ===", n, pm_fail);
}


/*
 * ---- rmxaudio=3: real samples, the SoC's DL1 memory interface -> ADDA DL -> MTKAIF -> codec (normal path) -> LOL -> SIA8101 ----
 * mt6768-afe-pcm.c / mt6768-reg.h: DL1 base/cur/end 0x40/0x44/0x48 (MSB 0xb00/0xb08), rate AFE_DAC_CON1 bits 3:0 (48 kHz = 10),
 * mono AFE_DAC_CON1 bit 21 (0 stereo), on AFE_DAC_CON0 bit 1, 16 bits a sample AFE_MEMIF_HD_MODE bits 1:0 = 0; DL1's channels
 * I05/I06 to the DAC's O03/O04: AFE_CONN3 bit 5, AFE_CONN4 bit 6. The ring is DRAM no one owns: 0x63800000, just past the
 * camera's frames (0x60000000 + 0x3300000); the loader keeps 0x50000000 and 0x8000000x, XNU starts at 0xc0000000.
 */
extern vm_offset_t ml_io_map_unmappable(vm_offset_t phys_addr, vm_size_t size, unsigned int flags);
extern void ml_io_unmap(vm_offset_t addr, vm_size_t sz);
#define PCM_PA          0x63800000ULL
#define PCM_BYTES       0x60000u                /* 393216 bytes: 2.048 s of 48 kHz 16-bit stereo, played round and round */
#define PCM_RATE        48000u

static const int16_t sine256[256] = {
	0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
	12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530, 18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
	23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790, 27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
	30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971, 32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
	32767, 32757, 32728, 32678, 32609, 32521, 32412, 32285, 32137, 31971, 31785, 31580, 31356, 31113, 30852, 30571,
	30273, 29956, 29621, 29268, 28898, 28510, 28105, 27683, 27245, 26790, 26319, 25832, 25329, 24811, 24279, 23731,
	23170, 22594, 22005, 21403, 20787, 20159, 19519, 18868, 18204, 17530, 16846, 16151, 15446, 14732, 14010, 13279,
	12539, 11793, 11039, 10278, 9512, 8739, 7962, 7179, 6393, 5602, 4808, 4011, 3212, 2410, 1608, 804,
	0, -804, -1608, -2410, -3212, -4011, -4808, -5602, -6393, -7179, -7962, -8739, -9512, -10278, -11039, -11793,
	-12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530, -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
	-23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790, -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
	-30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971, -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
	-32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285, -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571,
	-30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683, -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
	-23170, -22594, -22005, -21403, -20787, -20159, -19519, -18868, -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
	-12539, -11793, -11039, -10278, -9512, -8739, -7962, -7179, -6393, -5602, -4808, -4011, -3212, -2410, -1608, -804
};

static void
pcm_fill(volatile int16_t *buf)
{
	/* C5 E5 G5 C6, 0.4 s each with 8 ms edges, then 0.448 s of silence: a little tune, not a beep */
	static const uint32_t hz[4] = { 523, 659, 784, 1047 };
	const uint32_t frames = PCM_BYTES / 4, note = PCM_RATE * 2 / 5, edge = PCM_RATE / 125;

	for (uint32_t i = 0; i < frames; i++) {
		int32_t v = 0;
		uint32_t n = i / note, t = i % note;

		if (n < 4) {
			uint32_t phase = (uint32_t)(((uint64_t)hz[n] * t * 256u * 256u / PCM_RATE) & 0xffffu);
			int32_t env = t < edge ? (int32_t)(t * 256 / edge) : t > note - edge ? (int32_t)((note - t) * 256 / edge) : 256;

			v = (int32_t)sine256[phase >> 8] / 4 * env / 256;   /* -12 dBFS */
		}
		buf[2 * i] = (int16_t)v;
		buf[2 * i + 1] = (int16_t)v;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
pcm_session(unsigned n)
{
	vm_offset_t ring;
	uint32_t dac_con1, conn3, conn4, hd;
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	say("=== PCM session %u at %llu s since boot: DL1 from DRAM %#llx, %u bytes ===", n, ns / NSEC_PER_SEC, PCM_PA, PCM_BYTES);
	ring = ml_io_map_unmappable((vm_offset_t)PCM_PA, PCM_BYTES, VM_WIMG_WCOMB);
	if (!ring) {
		say("cannot map the ring: stop");
		return;
	}
	pcm_fill((volatile int16_t *)ring);
	say("ring filled: first samples %d %d %d %d, at 0.1 s %d", ((volatile int16_t *)ring)[0], ((volatile int16_t *)ring)[2],
	    ((volatile int16_t *)ring)[20], ((volatile int16_t *)ring)[40], ((volatile int16_t *)ring)[2 * 4800]);
	pm_fail = 0;
	soc_on();
	codec_on(8, false);
	dac_con1 = rd(afe, 0x014);
	conn3 = rd(afe, 0x02c);
	conn4 = rd(afe, 0x030);
	hd = rd(afe, 0x3f8);
	say("PCM 1: DL1 base %#llx end %#llx, 48 kHz stereo 16-bit; I05->O03, I06->O04 (DAC_CON1 %#x CONN3 %#x CONN4 %#x HD %#x as found)",
	    PCM_PA, PCM_PA + PCM_BYTES - 1, dac_con1, conn3, conn4, hd);
	wr(afe, 0x040, (uint32_t)PCM_PA);
	wr(afe, 0x048, (uint32_t)(PCM_PA + PCM_BYTES - 1));
	wr(afe, 0xb00, 0);
	wr(afe, 0xb08, 0);
	wr(afe, 0x014, (dac_con1 & ~(0xfu | (1u << 21))) | 10u);
	wr(afe, 0x3f8, hd & ~0x3u);
	wr(afe, 0x02c, conn3 | (1u << 5));
	wr(afe, 0x030, conn4 | (1u << 6));
	amp_on();
	say("PCM 2: DL1 on (AFE_DAC_CON0 bit 1) -- the speaker should play C-E-G-C now, three times");
	wr(afe, 0x010, rd(afe, 0x010) | (1u << 1));
	for (unsigned k = 0; k < 13; k++) {
		uint32_t cur = rd(afe, 0x044);

		if (k < 6 || k == 12) {
			say("  t=%u ms: DL1 cur %#x (%s), DAC_CON0 %#x, DL_SRC2_CON0 %#x", k * 500, cur,
			    cur >= (uint32_t)PCM_PA && cur < (uint32_t)(PCM_PA + PCM_BYTES) ? "inside the ring" : "OUTSIDE the ring",
			    rd(afe, 0x010), rd(afe, 0x108));
		}
		delay(500 * 1000);
	}
	amp_off();
	wr(afe, 0x010, rd(afe, 0x010) & ~(1u << 1));
	delay(1000);
	wr(afe, 0x02c, conn3);
	wr(afe, 0x030, conn4);
	wr(afe, 0x014, dac_con1);
	wr(afe, 0x3f8, hd);
	codec_off();
	soc_off();
	ml_io_unmap(ring, PCM_BYTES);
	say("=== PCM session %u done; %u PMIC wrapper failures ===", n, pm_fail);
}

static void
audio_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint16_t id = 0;

	delay((int)start_s * 1000 * 1000);
	top = ml_io_map(TOPCKGEN, 0x1000);
	infra = ml_io_map(INFRA_AO, 0x1000);
	gpio = ml_io_map(GPIO, 0x1000);
	afe = ml_io_map(AFE, 0x1000);
	pwrap = (volatile uint32_t *)ml_io_map(PWRAP, 0x1000);
	say("level %u, started %u s after boot", level, start_s);
	if (!pm_rd(AUD_TOP_ID, &id)) {
		say("MT6358 not reachable through the PMIC wrapper: stop");
		goto out;
	}
	say("MT6358 AUD_TOP_ID %#06x (lancelot's codec read 0xc800)", id);
	codec_dump("as found");
	soc_say("as found");
	pins_say("as found");
	if (level >= 3) {
		pcm_session(1);
		delay(30 * 1000 * 1000);
		pcm_session(2);
	} else if (level >= 2) {
		tone_session(1);
		delay(30 * 1000 * 1000);
		tone_session(2);
	}
out:
	say("done");
	thread_terminate(current_thread());
}

void redwood_rmxaudio_init(void);
void
redwood_rmxaudio_init(void)
{
	thread_t thread;

	if (!PE_parse_boot_argn("rmxaudio", &level, sizeof(level)) || level == 0) {
		return;
	}
	(void)PE_parse_boot_argn("rmxaudio_start", &start_s, sizeof(start_s));
	if (kernel_thread_start(audio_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
