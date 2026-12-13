/*
 * The Realme 6i's touch screen: a Novatek NT36525B, a TDDI part -- the same silicon as the panel's
 * NT36525B display driver -- on SPI2 (0x11012000), chip select 0. Android drives it as
 * "novatek,nf_nt36525b" (spi2.0, compatible "oppo,tp_noflash"); the pins and the bus are the
 * reference phone's, the chip's language is not.
 *
 * "noflash" is the point: the chip keeps no firmware of its own, so every reset leaves it in its
 * ROM bootloader and somebody has to hand it 116 KB before it can report a finger. LK does not
 * (its nt36525b_hlt driver only lights the panel); Android does it from an array in its kernel,
 * triggered by the display coming up ("lcd_trigger_load_tp_fw"). The loader does it here instead,
 * from the same image taken out of the phone's own kernel (tools/extract-touch-fw.py).
 *
 * The chip's language, over SPI mode 0, 8 bits, most significant first:
 *   page    three bytes: 0xFF, addr>>15, addr>>7 -- sets the index the next exchange works from
 *   write   (addr & 0x7F) | 0x80, then the bytes; the index walks on across pages by itself
 *   read    addr & 0x7F, one dummy byte, then the bytes come back -- data starts at the third
 *
 * Everything is driven by hand on the four pins, chip select held low for the whole exchange.
 * The controller's FIFO holds 32 bytes and a Novatek exchange is one unbroken stream of up to
 * 61 KB with no marker to resume at, so the FIFO would have to be paused and refilled mid-byte;
 * the pins have none of that to get wrong. At about a microsecond a bit the whole image takes
 * under a second, which is nothing beside the 184 ms Android's own DMA download reports.
 *
 * Register addresses and the download order: the phone vendor's
 * drivers/input/touchscreen/oppo_touchscreen/Novatek/NT36525B_noflash/nvt_drivers_nt36525b_noflash.c
 * (read for the addresses and the sequence, not copied). The chip identifies as 0B FF FF 25 65 03
 * and uses the NT36672A register map, not the NT36525 one its name suggests.
 */
#ifndef NVT_H
#define NVT_H

#include <stdint.h>
#include "mtkspi.h"
#include "nvtfw.h"

/* The event buffer, where the chip leaves its state and its touch reports. */
#define NVT_EVENT_BUF        0x21C00u
#define NVT_HOST_CMD         0x50u     /* within the event buffer */
#define NVT_RESET_COMPLETE   0x60u
#define NVT_FWINFO           0x78u
#define NVT_PROJECTID        0x9Au

#define NVT_SWRST_N8         0x03F0FEu /* write 0x69: back to the ROM bootloader */
#define NVT_ENG_RST          0x7FFF80u /* write 0x5A: engineering reset */
#define NVT_BOOT_RDY         0x3F10Du  /* write 1: the image is all there, run it */
#define NVT_BLD_CRC_EN       0x3F30Eu  /* bit 7: the bootloader checks the image itself */

#define NVT_ILM_DES          0x3F128u  /* where ILM lands, three bytes */
#define NVT_ILM_LEN          0x3F118u  /* how long it is, two */
#define NVT_G_ILM_CRC        0x3F100u  /* the CRC it should have, four */
#define NVT_DLM_DES          0x3F12Cu
#define NVT_DLM_LEN          0x3F130u
#define NVT_G_DLM_CRC        0x3F104u

#define NVT_RESET_INIT       0xA0u     /* the chip has reset and is waiting */
#define NVT_RESET_MAX        0xAFu

#define NVT_PIN_IRQ          1u        /* low while a report waits */
#define NVT_PIN_RESET        23u       /* low holds the chip in reset */

#define NVT_CHUNK            256u      /* bytes per write exchange, as the vendor's driver */

/* ---- the pins ---------------------------------------------------------------------------------- */

/*
 * SPI2's four pins to function 2, and the chip's own two to plain GPIO. A pin's function is four
 * bits in GPIO_MODE<n> at 0x300 + 0x10 per eight pins: pin 1 in MODE0, pin 23 in MODE2.
 */
static void nvt_pins(void)
{
	uint32_t mode0 = rd32(GPIO_BASE + 0x300);
	uint32_t mode2 = rd32(GPIO_BASE + 0x320);

	wr32(GPIO_BASE + 0x300, mode0 & ~(0xfu << ((NVT_PIN_IRQ % 8) * 4)));
	wr32(GPIO_BASE + 0x320, mode2 & ~(0xfu << ((NVT_PIN_RESET % 8) * 4)));
	wr32(GPIO_BASE + GPIO_DIR0_CLR, 1u << NVT_PIN_IRQ);          /* the chip drives the interrupt */
	wr32(GPIO_BASE + GPIO_DOUT0_SET, 1u << NVT_PIN_RESET);       /* level first: out of reset */
	wr32(GPIO_BASE + GPIO_DIR0_SET, 1u << NVT_PIN_RESET);
	__asm__ volatile("dsb sy");
	spi_pins_to_spi2();
}

/* The four bus pins as GPIO, mode 0: the clock idles low, chip select high. */
static void nvt_pins_gpio(void)
{
	uint32_t mode = rd32(GPIO_BASE + GPIO_MODE3);

	for (uint32_t pin = SPI2_PIN_CS; pin <= SPI2_PIN_MI; pin++) {
		mode &= ~(0xfu << ((pin % 8) * 4));
	}
	wr32(GPIO_BASE + GPIO_MODE3, mode);
	wr32(GPIO_BASE + GPIO_DIR0_SET, (1u << SPI2_PIN_MO) | (1u << SPI2_PIN_CLK) | (1u << SPI2_PIN_CS));
	wr32(GPIO_BASE + GPIO_DIR0_CLR, 1u << SPI2_PIN_MI);
	wr32(GPIO_BASE + GPIO_DOUT0_SET, 1u << SPI2_PIN_CS);
	wr32(GPIO_BASE + GPIO_DOUT0_CLR, 1u << SPI2_PIN_CLK);
	__asm__ volatile("dsb sy");
	pin_settle();
}

/*
 * One exchange, `len` bytes each way, mode 0: data moves on the falling edge and is read on the
 * rising one, so the line is set while the clock is low and sampled as it goes high. Chip select
 * stays down for the whole of it -- a Novatek read is one stream, not a message in pieces.
 */
static void nvt_xfer(const uint8_t *tx, uint8_t *rx, uint32_t len)
{
	pin_set(SPI2_PIN_CLK, 0);
	pin_set(SPI2_PIN_CS, 0);
	pin_settle();

	for (uint32_t i = 0; i < len; i++) {
		uint8_t out_byte = tx ? tx[i] : 0x00, in_byte = 0;

		for (int bit = 7; bit >= 0; bit--) {
			pin_set(SPI2_PIN_MO, (out_byte >> bit) & 1);
			pin_settle();
			pin_set(SPI2_PIN_CLK, 1);
			pin_settle();
			in_byte = (uint8_t)((in_byte << 1) | pin_get(SPI2_PIN_MI));
			pin_set(SPI2_PIN_CLK, 0);
		}
		if (rx) {
			rx[i] = in_byte;
		}
	}
	pin_set(SPI2_PIN_CS, 1);
	pin_settle();
}

/* ---- the chip's language ----------------------------------------------------------------------- */

static void nvt_set_page(uint32_t addr)
{
	uint8_t buf[3] = { 0xff, (uint8_t)((addr >> 15) & 0xff), (uint8_t)((addr >> 7) & 0xff) };

	nvt_xfer(buf, NULL, sizeof(buf));
}

static void nvt_write8(uint32_t addr, uint8_t value)
{
	uint8_t buf[2] = { (uint8_t)((addr & 0x7f) | 0x80), value };

	nvt_set_page(addr);
	nvt_xfer(buf, NULL, sizeof(buf));
}

/* `len` bytes into the chip's SRAM at `addr`, in exchanges of at most NVT_CHUNK. */
static void nvt_write_buf(uint32_t addr, const uint8_t *data, uint32_t len)
{
	static uint8_t buf[NVT_CHUNK + 1];

	while (len) {
		uint32_t want = len > NVT_CHUNK ? NVT_CHUNK : len;

		buf[0] = (uint8_t)((addr & 0x7f) | 0x80);
		for (uint32_t i = 0; i < want; i++) {
			buf[1 + i] = data[i];
		}
		nvt_set_page(addr);
		nvt_xfer(buf, NULL, want + 1);
		addr += want;
		data += want;
		len -= want;
	}
}

/* `len` bytes from the chip at `addr`. The exchange is the index, a dummy byte, then the data. */
static void nvt_read(uint32_t addr, uint8_t *data, uint32_t len)
{
	static uint8_t tx[NVT_CHUNK + 2], rx[NVT_CHUNK + 2];

	if (len > NVT_CHUNK) {
		len = NVT_CHUNK;
	}
	tx[0] = (uint8_t)(addr & 0x7f);
	for (uint32_t i = 1; i < len + 2; i++) {
		tx[i] = 0;
	}
	nvt_set_page(addr);
	nvt_xfer(tx, rx, len + 2);
	for (uint32_t i = 0; i < len; i++) {
		data[i] = rx[2 + i];
	}
}

/* ---- what the chip says about itself ----------------------------------------------------------- */

struct nvt_info {
	uint8_t ver, ver_bar, x_num, y_num, buttons, type;
	uint16_t max_x, max_y, pid;
	uint8_t reset_state;
};

static void nvt_read_info(struct nvt_info *info)
{
	uint8_t buf[16];

	nvt_read(NVT_EVENT_BUF | NVT_FWINFO, buf, sizeof(buf));
	info->ver = buf[0];
	info->ver_bar = buf[1];
	info->x_num = buf[2];
	info->y_num = buf[3];
	info->max_x = (uint16_t)((buf[4] << 8) | buf[5]);
	info->max_y = (uint16_t)((buf[6] << 8) | buf[7]);
	info->buttons = buf[10];
	info->type = buf[13];
	nvt_read(NVT_EVENT_BUF | NVT_RESET_COMPLETE, &info->reset_state, 1);
	nvt_read(NVT_EVENT_BUF | NVT_PROJECTID, buf, 2);
	info->pid = (uint16_t)((buf[1] << 8) | buf[0]);
}

/* Is the chip already running firmware? LK leaves it in its bootloader, so usually not. */
static int nvt_awake(const struct nvt_info *info)
{
	return (uint8_t)(info->ver + info->ver_bar) == 0xff && info->ver != 0 &&
	    info->reset_state >= NVT_RESET_INIT && info->reset_state <= NVT_RESET_MAX;
}

/* ---- handing it the firmware ------------------------------------------------------------------- */

/* Tell the bootloader where ILM and DLM land, how long they are, and the CRC each should have. */
static void nvt_crc_bank(uint32_t des, uint32_t sram, uint32_t len_reg, uint32_t size,
    uint32_t crc_reg, uint32_t crc)
{
	uint8_t buf[5];

	nvt_set_page(des);
	buf[0] = (uint8_t)((des & 0x7f) | 0x80);     /* a write: the vendor's CTP_SPI_WRITE sets bit 7 */
	buf[1] = (uint8_t)(sram & 0xff);
	buf[2] = (uint8_t)((sram >> 8) & 0xff);
	buf[3] = (uint8_t)((sram >> 16) & 0xff);
	nvt_xfer(buf, NULL, 4);

	buf[0] = (uint8_t)((len_reg & 0x7f) | 0x80);
	buf[1] = (uint8_t)(size & 0xff);
	buf[2] = (uint8_t)((size >> 8) & 0xff);
	nvt_xfer(buf, NULL, 3);

	buf[0] = (uint8_t)((crc_reg & 0x7f) | 0x80);
	buf[1] = (uint8_t)(crc & 0xff);
	buf[2] = (uint8_t)((crc >> 8) & 0xff);
	buf[3] = (uint8_t)((crc >> 16) & 0xff);
	buf[4] = (uint8_t)((crc >> 24) & 0xff);
	nvt_xfer(buf, NULL, 5);
}

/*
 * The whole download, in the order the vendor's Download_Firmware_HW_CRC uses: reset the MCU,
 * write every partition into SRAM, tell the bootloader what to expect, let it check, then let go.
 * Returns the reset state the chip reached, or 0 if it never said it was up.
 */
/* What the last download saw, for the loader to print (mtkloader.c, nvt_touch_bring_up). */
#define NVT_R_ILM_CRC        0x3F120u  /* the CRC the hardware computed, four */
#define NVT_R_DLM_CRC        0x3F124u
#define NVT_DMA_CRC_FLAG     0x3F134u
static struct {
	uint8_t sram_match, sram_total;     /* bytes read back from SRAM equal to the image */
	uint8_t sram0[4];                   /* the first ILM bytes read back */
	uint8_t bld_before, bld_after;      /* BLD_CRC_EN around our write */
	uint8_t crc_ack_tries, crc_ack_val; /* the 0xAE loop: tries, and the last reset-state byte */
	uint8_t dma_flag, state_last;
	uint32_t r_ilm, r_dlm;              /* what the hardware's CRC came to */
} nvt_diag;

static uint32_t
nvt_read32(uint32_t addr)
{
	uint8_t b[4];

	nvt_read(addr, b, 4);
	return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

/* Read `n` bytes of SRAM back and count how many equal the image there. */
static void
nvt_check_sram(uint32_t sram, uint32_t bin, uint32_t n)
{
	uint8_t b[16];

	if (n > sizeof(b)) {
		n = sizeof(b);
	}
	nvt_read(sram, b, n);
	for (uint32_t i = 0; i < n; i++) {
		nvt_diag.sram_match += b[i] == nvt_fw[bin + i];
		nvt_diag.sram_total++;
	}
}

static uint8_t nvt_download(void)
{
	uint8_t state = 0;

	nvt_write8(NVT_SWRST_N8, 0x69);
	dbg_delay_ms(5);

	for (uint32_t i = 0; i < NVT_PART_COUNT; i++) {
		if (nvt_part[i].size == 0) {
			continue;
		}
		/*
		 * The header keeps each length less one (2047, 5119, ...): the vendor's Write_Partition sends
		 * size + 1 bytes. Runs before 13 sent `size`, every partition one byte short, and the hardware
		 * CRC the bootloader checks before running the image could never match.
		 */
		uint32_t len = nvt_part[i].size + 1;

		if (nvt_part[i].bin + len > NVT_FW_SIZE) {
			len = NVT_FW_SIZE - nvt_part[i].bin;
		}
		nvt_write_buf(nvt_part[i].sram, nvt_fw + nvt_part[i].bin, len);
	}

	/* did the writes land? the start of ILM, and the start of the last partition with data */
	for (uint32_t i = 0; i < sizeof(nvt_diag); i++) {
		((uint8_t *)&nvt_diag)[i] = 0;
	}
	nvt_read(nvt_part[0].sram, nvt_diag.sram0, 4);
	nvt_check_sram(nvt_part[0].sram, nvt_part[0].bin, 16);
	for (int i = NVT_PART_COUNT - 1; i >= 0; i--) {
		if (nvt_part[i].size != 0) {
			nvt_check_sram(nvt_part[i].sram, nvt_part[i].bin, 16);
			break;
		}
	}

	nvt_crc_bank(NVT_ILM_DES, nvt_part[0].sram, NVT_ILM_LEN, nvt_part[0].size,
	    NVT_G_ILM_CRC, nvt_part[0].crc);
	nvt_crc_bank(NVT_DLM_DES, nvt_part[1].sram, NVT_DLM_LEN, nvt_part[1].size,
	    NVT_G_DLM_CRC, nvt_part[1].crc);

	/* the bootloader's own check of the image, bit 7 of BLD_CRC_EN */
	/*
	 * A read is index, dummy, data, and the exchange overwrites what it sends: the old code read the
	 * dummy byte as the value and wrote it back under a garbage index without the write bit, so bit 7
	 * was never set. nvt_read/nvt_write8 do the framing right.
	 */
	{
		uint8_t v = 0;

		nvt_read(NVT_BLD_CRC_EN, &v, 1);
		nvt_diag.bld_before = v;
		nvt_write8(NVT_BLD_CRC_EN, (uint8_t)(v | 0x80));
		nvt_read(NVT_BLD_CRC_EN, &nvt_diag.bld_after, 1);
	}

	/* clear the reset status and ask the firmware to check itself, until it agrees */
	for (int i = 0; i < 10; i++) {
		uint8_t buf[2];

		nvt_set_page(NVT_EVENT_BUF);
		buf[0] = (uint8_t)(NVT_RESET_COMPLETE | 0x80);
		buf[1] = 0x00;
		nvt_xfer(buf, NULL, 2);
		buf[0] = (uint8_t)(NVT_HOST_CMD | 0x80);
		buf[1] = 0xae;
		nvt_xfer(buf, NULL, 2);
		nvt_read(NVT_EVENT_BUF | NVT_RESET_COMPLETE, buf, 1);
		nvt_diag.crc_ack_tries = (uint8_t)(i + 1);
		nvt_diag.crc_ack_val = buf[0];
		if (buf[0] == 0x00) {
			break;
		}
	}

	nvt_write8(NVT_BOOT_RDY, 1);
	dbg_delay_ms(5);
	nvt_set_page(NVT_EVENT_BUF);

	for (int i = 0; i < 40; i++) {
		dbg_delay_ms(10);
		nvt_read(NVT_EVENT_BUF | NVT_RESET_COMPLETE, &state, 1);
		nvt_diag.state_last = state;
		if (state >= NVT_RESET_INIT && state <= NVT_RESET_MAX) {
			return state;
		}
	}
	nvt_diag.r_ilm = nvt_read32(NVT_R_ILM_CRC);
	nvt_diag.r_dlm = nvt_read32(NVT_R_DLM_CRC);
	nvt_read(NVT_DMA_CRC_FLAG, &nvt_diag.dma_flag, 1);
	return 0;
}

/*
 * Bring the touch screen up. Nothing here is fatal: a phone whose screen cannot be touched still
 * boots, and the kernel's driver says again what it found. Returns 1 when the chip runs firmware.
 */
static int nvt_was_awake, nvt_attempts;

static int nvt_bring_up(struct nvt_info *info)
{
	static const uint32_t gate_clr[4] = { 0x8c, 0xa8, 0xc4, 0x84 };

	for (int i = 0; i < 4; i++) {
		wr32(INFRACFG_BASE + gate_clr[i], 0xffffffffu);   /* the infra clocks the bus needs */
	}
	__asm__ volatile("dsb sy");
	spi_setup();
	nvt_pins();
	nvt_pins_gpio();

	/* out of reset, then a moment for the bootloader to come up */
	wr32(GPIO_BASE + GPIO_DOUT0_CLR, 1u << NVT_PIN_RESET);
	__asm__ volatile("dsb sy");
	dbg_delay_ms(2);
	wr32(GPIO_BASE + GPIO_DOUT0_SET, 1u << NVT_PIN_RESET);
	__asm__ volatile("dsb sy");
	dbg_delay_ms(10);

	/*
	 * Runs 7-11 always found the chip "awake" here (0x4/0xfb, reset state 0xa3) and never sent the
	 * image: that firmware is what Android left running, and Android puts the touch screen to sleep
	 * on its way down -- the kernel then read nothing but 0x77s and the interrupt line never moved.
	 * So the image goes every time: nvt_download's software reset (SWRST_N8 = 0x69) sends the chip
	 * back to its ROM bootloader whether or not the reset pin above did anything.
	 */
	nvt_read_info(info);
	nvt_was_awake = nvt_awake(info);
	for (int attempt = 1; attempt <= 3; attempt++) {
		uint8_t state = nvt_download();

		nvt_attempts = attempt;
		nvt_read_info(info);
		if (state && nvt_awake(info)) {
			return 1;
		}
		dbg_delay_ms(20 * (uint32_t)attempt);
	}
	return 0;
}

#endif /* NVT_H */
