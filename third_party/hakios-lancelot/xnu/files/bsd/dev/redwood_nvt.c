/*
 * The touch screen of the Realme 6i (RMX2042): a Novatek NT36525B on SPI2 of the MT6768, as a
 * source of touches for /dev/redwood-touch (sys/redwood_input.h). Only with boot-arg touchscreen=4:
 * every address below belongs to this phone.
 *
 * The chip is a TDDI part -- the same silicon as the panel's display driver -- and it keeps no
 * firmware of its own. The loader hands it the 116 KB the phone's Android kernel carries
 * (mtkloader/nvt.h) before XNU starts, so by the time this runs the chip is already reporting and
 * all that is left is to read what it says. This driver never resets it: a reset would throw that
 * firmware away and there is nothing here to send it again.
 *
 * There is no clock, pin or SPI framework in this kernel, so the driver reaches the registers
 * itself:
 *   pins     GPIO25 is the chip select, 26 the data out, 27 the clock and 28 the data in, all at
 *            function 2 -- the MT6768 table; GPIO1 is the interrupt line, low while a report waits
 *   SPI      mode 0, the four pins driven by hand, chip select held low for the whole exchange.
 *            The controller's FIFO holds 32 bytes and a Novatek read is one unbroken stream with
 *            no marker to resume at, so the pins are the way that cannot be set up wrong.
 *   chip     a page is set with 0xFF, addr>>15, addr>>7; a read is addr&0x7F, a dummy byte, then
 *            the data; a write is (addr&0x7F)|0x80 then the data. The report lives at the event
 *            buffer: a byte per finger of id and state, then x and y in twelve bits each.
 * No interrupt is used: a thread looks at the interrupt line 125 times a second (boot-arg
 * touch_poll_us=N: every N microseconds instead of 8000), the same way the drivers beside this one
 * do. With touch_lat=1 a line for every report read, for measuring how long a touch takes to show.
 *
 * Register layouts and the report's shape: the phone vendor's
 * drivers/input/touchscreen/oppo_touchscreen/Novatek/NT36525B_noflash/nvt_drivers_nt36525b_noflash.c
 * and drivers/spi/spi-mt65xx.c, read for the addresses and the order, not copied. The chip
 * identifies as 0B FF FF 25 65 03 and uses the NT36672A register map, not the NT36525 one.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/redwood_input.h>
#include <sys/systm.h>

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t thread_terminate(thread_t thread);

#define SPI2_PHYS       0x11012000
#define SPI2_SIZE       0x1000
#define GPIO_PHYS       0x10005000
#define GPIO_SIZE       0x1000
#define IOCFG_PHYS      0x10002000
#define IOCFG_SIZE      0x1000

static vm_offset_t gpio, iocfg;

static inline uint32_t
rd(vm_offset_t base, uint32_t at)
{
	return *(volatile uint32_t *)(base + at);
}

static inline void
wr(vm_offset_t base, uint32_t at, uint32_t value)
{
	*(volatile uint32_t *)(base + at) = value;
}

/* ---- the pins ---- */

#define GPIO_DIR0_SET   0x004
#define GPIO_DIR0_CLR   0x008
#define GPIO_DOUT0_SET  0x104
#define GPIO_DOUT0_CLR  0x108
#define GPIO_DIN0       0x200
#define GPIO_MODE0      0x300           /* the function of pins 0 to 7, four bits each */
#define GPIO_MODE2      0x320           /* ... and of pins 16 to 23 */
#define GPIO_MODE3      0x330           /* ... and of pins 24 to 31 */

#define PIN_IRQ         1               /* low while a report waits */
#define PIN_CS          25
#define PIN_MO          26
#define PIN_CLK         27
#define PIN_MI          28
#define PIN_FUNC_SPI    2

/*
 * A pad's input buffer is switched on somewhere else than the GPIO block: in the IO configuration
 * regions, one bit per pin, and not in pin order (the vendor's pinctrl-mtk-mt6768.h,
 * mt6768_pin_ies_range). GPIO1's is in iocfg_rm at 0x10002800+0x60 bit 8; the four bus pins' are
 * in iocfg_lm at 0x10002200+0x20, MI bit 8. With the buffer off a pin reads 0 however the chip
 * drives it, which is what run 8 saw: the interrupt line "asserted" the whole run, and every
 * report the same string of 0x77 -- 13125 of them, not one finger.
 */
#define IES_IRQ         (0x800 + 0x60)  /* iocfg_rm, the fifth of the eight 0x200-sized blocks */
#define IES_IRQ_BIT     8
#define IES_BUS         (0x200 + 0x20)  /* iocfg_lm, the second */
#define IES_MI_BIT      8

/*
 * Run 10: the input enables were on already (irq 0xffffffff, MI bit 1) and the line still read 0.
 * Android's /sys/devices/platform/pinctrl/mt_gpio shows GPIO1 as 0001001111: input, reading 1,
 * pull enabled and pulled up. The chip's interrupt output only pulls the line down, so with no
 * pull-up it never reads high. mt6768_pin_pu_range / _pd_range: iocfg_rm +0xa0 / +0x80, bit 8.
 */
#define PU_IRQ          (0x800 + 0xa0)
#define PD_IRQ          (0x800 + 0x80)
#define PUPD_IRQ_BIT    8

static inline void
pin_set(unsigned pin, bool high)
{
	wr(gpio, high ? GPIO_DOUT0_SET : GPIO_DOUT0_CLR, 1u << pin);
}

static inline bool
pin_get(unsigned pin)
{
	return (rd(gpio, GPIO_DIN0) >> pin) & 1u;
}

/* Long enough for a pad to settle; one register read is already most of a microsecond. */
static inline void
pin_settle(void)
{
	(void)rd(gpio, GPIO_DIN0);
	(void)rd(gpio, GPIO_DIN0);
}

static void
pins_to_gpio(void)
{
	uint32_t mode0 = rd(gpio, GPIO_MODE0), mode3 = rd(gpio, GPIO_MODE3);
	uint32_t ies_irq = rd(iocfg, IES_IRQ), ies_bus = rd(iocfg, IES_BUS);

	/* the input buffers, before anything is read: MI's should already be on, the bus having worked */
	printf("nvt: input enables: irq %#x (bit %d %u), bus %#x (MI bit %u)\n",
	    ies_irq, IES_IRQ_BIT, (ies_irq >> IES_IRQ_BIT) & 1u, ies_bus, (ies_bus >> IES_MI_BIT) & 1u);
	wr(iocfg, IES_IRQ, ies_irq | (1u << IES_IRQ_BIT));
	wr(iocfg, IES_BUS, ies_bus | (1u << IES_MI_BIT));

	uint32_t pu = rd(iocfg, PU_IRQ), pd = rd(iocfg, PD_IRQ);
	printf("nvt: interrupt line pulls: up %#x (bit %u), down %#x (bit %u)\n",
	    pu, (pu >> PUPD_IRQ_BIT) & 1u, pd, (pd >> PUPD_IRQ_BIT) & 1u);
	wr(iocfg, PD_IRQ, pd & ~(1u << PUPD_IRQ_BIT));
	wr(iocfg, PU_IRQ, pu | (1u << PUPD_IRQ_BIT));

	/* the interrupt line as plain GPIO, not the interrupt controller's */
	wr(gpio, GPIO_MODE0, mode0 & ~(0xfu << ((PIN_IRQ % 8) * 4)));
	wr(gpio, GPIO_DIR0_CLR, 1u << PIN_IRQ);
	for (unsigned pin = PIN_CS; pin <= PIN_MI; pin++) {
		mode3 &= ~(0xfu << ((pin % 8) * 4));
	}
	wr(gpio, GPIO_MODE3, mode3);
	wr(gpio, GPIO_DIR0_SET, (1u << PIN_MO) | (1u << PIN_CLK) | (1u << PIN_CS));
	wr(gpio, GPIO_DIR0_CLR, 1u << PIN_MI);
	wr(gpio, GPIO_DOUT0_SET, 1u << PIN_CS);         /* chip select idles high */
	wr(gpio, GPIO_DOUT0_CLR, 1u << PIN_CLK);        /* and in mode 0 the clock idles low */
	__asm__ volatile ("dsb sy");
	pin_settle();
}

/*
 * One exchange, `length` bytes each way, mode 0: the data moves on the falling edge and is read on
 * the rising one, so the line is set while the clock is low and sampled as it goes high. Chip
 * select stays down for the whole of it -- a Novatek read is one stream, not a message in pieces.
 */
static void
spi_xfer(const uint8_t *tx, uint8_t *rx, uint32_t length)
{
	pin_set(PIN_CLK, false);
	pin_set(PIN_CS, false);
	pin_settle();

	for (uint32_t at = 0; at < length; at++) {
		uint8_t out = tx ? tx[at] : 0, in = 0;

		for (int bit = 7; bit >= 0; bit--) {
			pin_set(PIN_MO, (out >> bit) & 1);
			pin_settle();
			pin_set(PIN_CLK, true);
			pin_settle();
			in = (uint8_t)((in << 1) | (pin_get(PIN_MI) ? 1 : 0));
			pin_set(PIN_CLK, false);
		}
		if (rx) {
			rx[at] = in;
		}
	}
	pin_set(PIN_CS, true);
	pin_settle();
}

/* ---- the chip's language ---- */

#define EVENT_BUF       0x21C00         /* the NT36672A map this chip uses */
#define EVENT_FWINFO    0x78
#define EVENT_RESET     0x60
#define EVENT_PROJECTID 0x9A

#define RESET_INIT      0xA0
#define RESET_MAX       0xAF

#define REPORT_LEN      78              /* what the vendor's driver reads */
#define CHECKSUM_LEN    65              /* ... and the part of it that is summed */
#define MAX_FINGERS     10

static void
nvt_set_page(uint32_t addr)
{
	uint8_t buf[3] = { 0xff, (uint8_t)((addr >> 15) & 0xff), (uint8_t)((addr >> 7) & 0xff) };

	spi_xfer(buf, NULL, sizeof(buf));
}

/* `length` bytes from the chip at `addr`: the index, a dummy byte, then the data comes back. */
static void
nvt_read(uint32_t addr, uint8_t *data, uint32_t length)
{
	uint8_t tx[REPORT_LEN + 2], rx[REPORT_LEN + 2];

	if (length > REPORT_LEN) {
		length = REPORT_LEN;
	}
	tx[0] = (uint8_t)(addr & 0x7f);
	for (uint32_t i = 1; i < length + 2; i++) {
		tx[i] = 0;
	}
	nvt_set_page(addr);
	spi_xfer(tx, rx, length + 2);
	for (uint32_t i = 0; i < length; i++) {
		data[i] = rx[2 + i];
	}
}

/* ---- where the picture sits on the panel ---- */

#define PANEL_W         720
#define PANEL_H         1600

static uint32_t fit;                    /* boot-arg fbfit: how the picture sits on the panel */

/*
 * fbfit=2: the picture fills the panel's height and its sides are cut off. The window server draws
 * 1125x2436 (or 750x1624 with fbscale=2) and it is scaled to the height, so its width on the panel
 * is PANEL_H * 1125 / 2436 and the crop is what hangs over each side.
 */
#define PICTURE_W       (PANEL_H * 1125 / 2436)
#define PICTURE_CROP    ((PICTURE_W - PANEL_W) / 2)

/*
 * fbfit=3 (with fbscale=2): the window server's 750 x 1624 one to one on the panel, 15 columns cut at
 * each side and 12 rows at the top and the bottom (MiniIOMobileFramebuffer, fCropX/fCropY).
 */
#define PIC3_W          750
#define PIC3_H          1624

static uint32_t
picture_x(uint32_t x)
{
	if (fit == 3) {
		return (x + (PIC3_W - PANEL_W) / 2) * 65535 / (PIC3_W - 1);
	}
	if (fit == 2) {
		return (x + PICTURE_CROP) * 65535 / (PICTURE_W - 1);
	}
	return x * 65535 / (PANEL_W - 1);
}

static uint32_t
picture_y(uint32_t y)
{
	if (fit == 3) {
		return (y + (PIC3_H - PANEL_H) / 2) * 65535 / (PIC3_H - 1);
	}
	return y * 65535 / (PANEL_H - 1);
}

/* ---- what a report holds ---- */

/*
 * A byte per finger: the id in its top five bits and what the finger is doing in the bottom three
 * (0 lifted, 1 landed, 2 moving), then x and y in twelve bits each -- the high eight in their own
 * byte and the low four sharing the next -- then a width and a pressure. Ten fingers, and the
 * report ends in the complement of the sum of its first 64 bytes.
 */
static bool down[MAX_FINGERS];
static unsigned reports, touches, bad_checksums, esd_reports;
static uint32_t last_x, last_y;

/* The first report that did not add up, said once: a read out of step shows in its first bytes. */
static void
bad_report(const uint8_t *buffer)
{
	static bool said;

	if (said) {
		return;
	}
	said = true;
	printf("nvt: a report failed its checksum: %02x %02x %02x %02x %02x %02x %02x %02x, sum byte %02x\n",
	    buffer[0], buffer[1], buffer[2], buffer[3], buffer[4], buffer[5], buffer[6], buffer[7],
	    buffer[CHECKSUM_LEN - 1]);
}

static void
report(const uint8_t *buffer)
{
	bool seen[MAX_FINGERS] = { false };
	uint8_t sum = 0;

	/* six 0x77s: the chip's own "something is wrong" (the vendor's nvt_fw_recovery), not a report */
	if (buffer[0] == 0x77 && buffer[1] == 0x77 && buffer[2] == 0x77 &&
	    buffer[3] == 0x77 && buffer[4] == 0x77 && buffer[5] == 0x77) {
		esd_reports++;
		return;
	}
	/*
	 * The vendor's CTP_SPI_READ puts the first data byte at point_data[1] (point_data[0] is the
	 * address it sent); nvt_read puts it at buffer[0]. So the vendor's point_data[k] is buffer[k - 1]:
	 * the sum is of buffer[0..63] against buffer[64], and finger i starts at buffer[6 * i]. Runs up to
	 * 14 used the vendor's numbers on this buffer, one byte off: every good report failed its checksum.
	 */
	for (unsigned i = 0; i < CHECKSUM_LEN - 1; i++) {
		sum += buffer[i];
	}
	if ((uint8_t)(~sum + 1) != buffer[CHECKSUM_LEN - 1]) {
		bad_checksums++;
		bad_report(buffer);
		return;
	}
	for (unsigned i = 0; i < MAX_FINGERS; i++) {
		uint32_t at = 6 * i;
		uint32_t which = buffer[at] >> 3;
		uint32_t kind = buffer[at] & 0x07;
		uint32_t x, y;

		if (which == 0 || which > MAX_FINGERS || (kind != 1 && kind != 2)) {
			continue;
		}
		which--;                        /* the chip counts from 1, the device from 0 */
		x = (uint32_t)(buffer[at + 1] << 4) | (buffer[at + 3] >> 4);
		y = (uint32_t)(buffer[at + 2] << 4) | (buffer[at + 3] & 0x0f);
		if (x >= PANEL_W) {
			x = PANEL_W - 1;
		}
		if (y >= PANEL_H) {
			y = PANEL_H - 1;
		}
		last_x = x;
		last_y = y;
		seen[which] = true;
		touches++;
		redwood_touch_post(down[which] ? REDWOOD_TOUCH_MOVE : REDWOOD_TOUCH_DOWN, which,
		    picture_x(x), picture_y(y));
		down[which] = true;
	}
	for (unsigned which = 0; which < MAX_FINGERS; which++) {
		if (down[which] && !seen[which]) {
			redwood_touch_post(REDWOOD_TOUCH_UP, which,
			    picture_x(last_x), picture_y(last_y));
			down[which] = false;
		}
	}
	reports++;
}

/* ---- the thread that watches the line ---- */

static void
nvt_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint8_t buffer[REPORT_LEN], info[16];
	uint32_t poll_us = 8000, lat = 0, force = 1;

	PE_parse_boot_argn("touch_poll_us", &poll_us, sizeof(poll_us));
	PE_parse_boot_argn("fbfit", &fit, sizeof(fit));
	PE_parse_boot_argn("touch_lat", &lat, sizeof(lat));
	PE_parse_boot_argn("touch_force", &force, sizeof(force));
	if (poll_us < 250 || poll_us > 100000) {
		poll_us = 8000;
	}
	gpio = ml_io_map(GPIO_PHYS, GPIO_SIZE);
	iocfg = ml_io_map(IOCFG_PHYS, IOCFG_SIZE);
	pins_to_gpio();
	delay(1000);                    /* the pull-up a moment to lift the line */
	printf("nvt: the interrupt line reads %u after the pins are set\n", pin_get(PIN_IRQ) ? 1u : 0u);

	nvt_read(EVENT_BUF | EVENT_FWINFO, info, sizeof(info));
	printf("nvt: firmware %#x/%#x, panel %ux%u, sensors %ux%u, type %#x\n",
	    info[0], info[1], (uint32_t)(info[4] << 8) | info[5], (uint32_t)(info[6] << 8) | info[7],
	    info[2], info[3], info[13]);
	if ((uint8_t)(info[0] + info[1]) != 0xff || info[0] == 0) {
		printf("nvt: the chip is not running firmware; the loader should have sent it\n");
	}
	nvt_read(EVENT_BUF | EVENT_RESET, info, 1);
	printf("nvt: reset state %#x, the interrupt line is looked at every %u us%s\n", info[0], poll_us,
	    force ? ", and a report read every look whether it asks or not" : "");

	uint64_t every, next;
	unsigned highs = 0, looks = 0;

	nanoseconds_to_absolutetime(15ull * NSEC_PER_SEC, &every);
	next = mach_absolute_time() + every;
	for (;;) {
		unsigned esd_before = esd_reports;

		looks++;
		highs += pin_get(PIN_IRQ) ? 1 : 0;
		/*
		 * Nothing is read unless the chip asks: a Novatek read is a stream the chip drives,
		 * and asking for one it has not prepared leaves the two sides out of step. At most
		 * sixteen reads a look, so a line that stays low cannot keep the thread from saying
		 * where it got to. touch_force=1 reads one a look regardless, for when the line
		 * itself is what is wrong -- its polarity, or the pad not being ours to read.
		 */
		/*
		 * The chip pulses the line (Android: mt-eint 1, Edge) and a look at its level every 8 ms
		 * caught 7 pulses in a run of touching (run 14). The event buffer is the chip's memory and
		 * a read of it is harmless now that the firmware is the one the loader sent, so one report is
		 * read every look, and more while the line is held low. touch_force=0 is the old way.
		 */
		for (unsigned n = 0; n < 16 && ((n == 0 && force != 0) || !pin_get(PIN_IRQ)); n++) {
			uint64_t before = 0, after;

			if (lat) {
				before = mach_absolute_time();
			}
			nvt_read(EVENT_BUF, buffer, REPORT_LEN);
			report(buffer);
			if (esd_reports != esd_before) {
				break;          /* nothing more to read this look */
			}
			if (lat) {
				after = mach_absolute_time();
				printf("tl: read %llu us, %u reports\n",
				    (after - before) / 1000, reports);
			}
		}
		if (mach_absolute_time() >= next) {
			next += every;
			printf("nvt: so far %u reports and %u finger positions, the last at %u, %u; "
			    "the interrupt line is %s, high at %u of %u looks; %u failed their checksum, "
			    "%u were 0x77\n",
			    reports, touches, last_x, last_y,
			    pin_get(PIN_IRQ) ? "idle" : "asserted", highs, looks, bad_checksums, esd_reports);
		}
		delay(poll_us);
	}
}

void
redwood_nvt_init(void)
{
	uint32_t which = 0;
	thread_t thread;

	/* 4 is this phone; 1 the POCO's Goodix, 2 the Infinix's TCM, 3 the Redmi 9's FocalTech. */
	if (!PE_parse_boot_argn("touchscreen", &which, sizeof(which)) || which != 4) {
		return;
	}
	if (kernel_thread_start(nvt_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		printf("nvt: cannot start the thread that reads the touch screen\n");
	}
}
