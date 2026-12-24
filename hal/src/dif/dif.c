/* SPDX-License-Identifier: MIT */
/*
 * DIF v2 with PL080 DMA (doc/hw/display.md). Command and data bytes go out one at a time in
 * 1x8 mode with the identity bit map. Pixels go out by DMA in 4x8 mode with a bit map that swaps
 * the bytes of each 16-bit half, so the panel gets each RGB565 pixel high byte first; the DIF
 * counts each packet (TPS_CTRL) and the DMA channel's terminal-count interrupt starts the next
 * one, as the stock firmware does. An odd last pixel goes out by CPU in 2x8 mode.
 */
#include <errno.h>
#include <stdint.h>

#include <board.h>
#include <hal/dif.h>
#include <hal/os.h>
#include <pmb887x.h>

#include "dif-internal.h"

#define DMA_CH          1
#define DMA_IRQ         VIC_DMAC_CH1_IRQ
#define IDLE_TIMEOUT_US 100000u
#define DONE_TIMEOUT_MS 1000u

#define READ_TIM1 0x00030F00u
#define READ_TIM2 0x05020601u

#define PIN_CTRL        (GPIO_IS_ALT0 | GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_DATA_HIGH)
#define PIN_D0          (GPIO_IS_ALT0 | GPIO_OS_ALT0 | GPIO_PS_ALT)
#define PIN_DATA        (GPIO_IS_ALT0 | GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_PDPU_PULLDOWN)
#define PIN_IN          (GPIO_PS_MANUAL | GPIO_DIR_IN)
#define PIN_OUT_LOW     (GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW)
#define PIN_OUT_HIGH    (GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_HIGH)
#define STRAP_SETTLE_MS 20u

#define TX_REQUESTS_DMAE (DIF_DMAE_TXLSREQ | DIF_DMAE_TXSREQ | DIF_DMAE_TXLBREQ | DIF_DMAE_TXBREQ)
#define TX_REQUESTS_IMSC (DIF_IMSC_TXLSREQ | DIF_IMSC_TXSREQ | DIF_IMSC_TXLBREQ | DIF_IMSC_TXBREQ)

struct dif_board {
	uint32_t tim1, tim2;
	uint32_t txfifo_cfg;
	uint32_t dma_burst;
	uint32_t packet_words;
};

/* doc/hw/display.md, "DIF set-up": the stock firmware's frame values for each panel; the S68's
 * L2F50333T: doc/hw/board-s68.md facts 5, 6 and 11. */
static const struct dif_board panel_cfgs[] = {
        [FW89_PANEL_JBT6K71] =
                {
                        .tim1 = 0x00000400u,
                        .tim2 = 0x02000400u,
                        .txfifo_cfg = DIF_TXFIFO_CFG_TXBS_8_WORD | DIF_TXFIFO_CFG_TXFA_4 |
                                      DIF_TXFIFO_CFG_TXFC,
                        .dma_burst = DMAC_CH_CONTROL_SB_SIZE_SZ_4 | DMAC_CH_CONTROL_DB_SIZE_SZ_8,
                        .packet_words = 0xFF0,
                },
        [FW89_PANEL_L2F50333T] =
                {
                        .tim1 = 0x00010600u,
                        .tim2 = 0x05010602u,
                        .txfifo_cfg = DIF_TXFIFO_CFG_TXBS_8_WORD | DIF_TXFIFO_CFG_TXFA_4 |
                                      DIF_TXFIFO_CFG_TXFC,
                        .dma_burst = DMAC_CH_CONTROL_SB_SIZE_SZ_4 | DMAC_CH_CONTROL_DB_SIZE_SZ_8,
                        .packet_words = 0xFFF,
                },
        [FW89_PANEL_SSD1286] =
                {
                        .tim1 = 0x00001000u,
                        .tim2 = 0x08010900u,
                        .txfifo_cfg = DIF_TXFIFO_CFG_TXBS_1_WORD | DIF_TXFIFO_CFG_TXFA_4 |
                                      DIF_TXFIFO_CFG_TXFC,
                        .dma_burst = DMAC_CH_CONTROL_SB_SIZE_SZ_4 | DMAC_CH_CONTROL_DB_SIZE_SZ_1,
                        .packet_words = 0xFFF,
                },
};
#define board_cfg (panel_cfgs[fw89_board()->panel])

static const uint32_t bm_identity[6] = {
        0x14830820,
        0x2D4920E6,
        0x460F39AC,
        0x5ED55272,
        0x779B6B38,
        0x000003FE,
};
static const uint32_t bm_swap16[6] = {
        0x358B2928,
        0x0C4101EE,
        0x670718A4,
        0x7FDD737A,
        0x56934A30,
        0x000002F6,
};

/* Output bits 0-7 (the first byte) from R7-R3 G7-G5 and 8-15 from G4-G2 B7-B3 of an ARGB8888
   word, 16-31 as identity (not sent in 2x8 mode): RGB565 high byte first, from a 32-bit lane
   per pixel (doc/hw/display.md facts 50-52). */
static const uint32_t bm_argb565[6] = {
        0x56933DCD,
        0x18A40EF6,
        0x460C2D47,
        0x5ED55272,
        0x779B6B38,
        0x000003FE,
};

/* The stock EL71's colour matrix, BT.601 video levels (doc/hw/display.md facts 53, 60): V, U, Y
   in input bytes 0-2 come out as B, G, R in bytes 0-2, which bm_argb565 then packs. */
#define YUV_COEFF1 0x09540800u
#define YUV_COEFF2 0x095F3B98u
#define YUV_COEFF3 0x095000CCu
#define YUV_OFFSET 0x01020080u

static struct {
	const uint32_t *src;
	uint32_t words_left;
	uint16_t tail;
	bool has_tail;
	volatile bool busy;
	int status;
	hal_dif_done_fn done;
	void *arg;
} xfer;

static hal_sem_t done_sem;
static int done_status;
static bool initialized;
/* The write timing a panel driver chose (hal_dif_set_write_timing); 0: the board's. */
static uint32_t write_tim1, write_tim2;

static void controller_setup(void);

static bool wait_idle(void) {
	uint64_t start = hal_time_us();

	/* The time comes before each look: a thread held off past the deadline looks once more. */
	for (;;) {
		bool past = hal_time_us() - start > IDLE_TIMEOUT_US;

		if ((DIF_STAT & DIF_STAT_BSY) == 0 && DIF_TXFFS_STAT == 0)
			return true;
		if (past)
			return false;
	}
}

static void set_bitmap(const uint32_t *bm) {
	DIF_BMREG0 = bm[0];
	DIF_BMREG1 = bm[1];
	DIF_BMREG2 = bm[2];
	DIF_BMREG3 = bm[3];
	DIF_BMREG4 = bm[4];
	DIF_BMREG5 = bm[5];
}

static bool pixel_cd_high;

void hal_dif_pixel_cd_high(bool high) {
	pixel_cd_high = high;
}

/* Call with the bus idle. */
static void set_mode(uint32_t csreg, const uint32_t *bm) {
	DIF_RUNCTRL = 0;
	if (pixel_cd_high) {
		/* Include an odd last pixel, then restore register polarity before the callback. */
		bool pixels = xfer.busy && bm != bm_identity;
		DIF_PERREG = DIF_PERREG_DIFPERMODE_PARALLEL | (pixels ? DIF_PERREG_CDPOL : 0);
	}
	DIF_CSREG = csreg;
	if (bm)
		set_bitmap(bm);
	DIF_RUNCTRL = DIF_RUNCTRL_RUN;
}

static void pins_init(void) {
	GPIO_PIN(GPIO_DIF_CD) = PIN_CTRL;
	GPIO_PIN(GPIO_DIF_CS1) = PIN_CTRL;
	GPIO_PIN(GPIO_DIF_WR) = PIN_CTRL;
	GPIO_PIN(GPIO_DIF_RD) = PIN_CTRL;
	GPIO_PIN(GPIO_DIF_D0) = PIN_D0;
	GPIO_PIN(GPIO_DIF_D1) = PIN_DATA;
	GPIO_PIN(GPIO_DIF_D2) = PIN_DATA;
	GPIO_PIN(GPIO_DIF_D3) = PIN_DATA;
	GPIO_PIN(GPIO_DIF_D4) = PIN_DATA;
	GPIO_PIN(GPIO_DIF_D5) = PIN_DATA;
	GPIO_PIN(GPIO_DIF_D6) = PIN_DATA;
	GPIO_PIN(GPIO_DIF_D7) = PIN_DATA;
	GPIO_PIN(GPIO_DIF_VD) = PIN_IN;
}

static unsigned int strap_read(void) {
	hal_msleep(STRAP_SETTLE_MS);
	return (GPIO_PIN(GPIO_DIF_CS1) & GPIO_DATA) != 0 ? 1u : 0u;
}

/* CS1 with the pin driven low, then high: bit 0 and bit 1 (doc/hw/display.md fact 68). */
static unsigned int strap_pair(unsigned int pin) {
	unsigned int bits;

	GPIO_PIN(pin) = PIN_OUT_LOW;
	bits = strap_read();
	GPIO_PIN(pin) = PIN_OUT_HIGH;
	return bits | strap_read() << 1;
}

static int el71_strap(void) {
	unsigned int bits;

	if (xfer.busy || !wait_idle())
		return -EBUSY;
	GPIO_PIN(GPIO_DIF_CS1) = PIN_IN;
	bits = strap_pair(GPIO_DIF_CD);
	GPIO_PIN(GPIO_DIF_CD) = PIN_IN;
	bits |= strap_pair(GPIO_DIF_D0) << 2;
	GPIO_PIN(GPIO_DIF_D0) = PIN_D0;
	bits |= strap_pair(GPIO_DIF_D1) << 4;
	GPIO_PIN(GPIO_DIF_CS1) = PIN_CTRL;
	GPIO_PIN(GPIO_DIF_CD) = PIN_CTRL;
	GPIO_PIN(GPIO_DIF_D1) = PIN_DATA;
	return (int)bits;
}

int hal_dif_vd_loopback(void) {
	if (!fw89_board_is(FW89_PHONE_EL71) && !fw89_board_is(FW89_PHONE_E71))
		return -ENOTSUP;
	if (!initialized)
		return -EINVAL;
	const uint32_t vd = GPIO_PIN(GPIO_DIF_VD), rx = GPIO_PIN(GPIO_USIF_RXD_MRST);
	unsigned int bits;

	GPIO_PIN(GPIO_USIF_RXD_MRST) = PIN_IN;
	GPIO_PIN(GPIO_DIF_VD) = PIN_OUT_HIGH;
	hal_msleep(STRAP_SETTLE_MS);
	bits = (GPIO_PIN(GPIO_USIF_RXD_MRST) & GPIO_DATA) != 0 ? 1u : 0u;
	GPIO_PIN(GPIO_DIF_VD) = PIN_OUT_LOW;
	hal_msleep(STRAP_SETTLE_MS);
	bits |= (GPIO_PIN(GPIO_USIF_RXD_MRST) & GPIO_DATA) != 0 ? 2u : 0u;
	GPIO_PIN(GPIO_DIF_VD) = vd;
	GPIO_PIN(GPIO_USIF_RXD_MRST) = rx;
	return (int)bits;
}

int hal_dif_panel_strap(void) {
	unsigned int bits;

	bool el71 = fw89_board_is(FW89_PHONE_EL71) || fw89_board_is(FW89_PHONE_E71);

	if (!el71 && !fw89_board_is(FW89_PHONE_S75))
		return -ENOTSUP;
	if (!initialized)
		return -EINVAL;
	if (el71)
		return el71_strap();
	/* Behind the W2182 these pins reach the chip, not the panel. */
	const int chip = hal_dif_w2182_panel_strap();
	if (chip != -ENODEV)
		return chip;
	if (xfer.busy || !wait_idle())
		return -EBUSY;
	GPIO_PIN(GPIO_DIF_CS1) = PIN_IN;
	GPIO_PIN(GPIO_DIF_CD) = PIN_OUT_LOW;
	GPIO_PIN(GPIO_DIF_D0) = PIN_OUT_LOW;
	bits = strap_read();
	GPIO_PIN(GPIO_DIF_CD) = PIN_OUT_HIGH;
	bits |= strap_read() << 1;
	GPIO_PIN(GPIO_DIF_CD) = PIN_OUT_LOW;
	GPIO_PIN(GPIO_DIF_D0) = PIN_OUT_HIGH;
	bits |= strap_read() << 2;
	GPIO_PIN(GPIO_DIF_CS1) = PIN_CTRL;
	GPIO_PIN(GPIO_DIF_CD) = PIN_CTRL;
	GPIO_PIN(GPIO_DIF_D0) = PIN_D0;
	return (int)bits;
}

void hal_dif_panel_reset(bool active) {
	GPIO_PIN(GPIO_DIF_RESET1) =
	        GPIO_PS_MANUAL | GPIO_DIR_OUT | (active ? GPIO_DATA_LOW : GPIO_DATA_HIGH);
}

static void finish(void) {
	int status = xfer.status;

	if (!wait_idle())
		status = -EIO;
	if (xfer.has_tail && status == 0) {
		set_mode(DIF_CSREG_CS1 | DIF_CSREG_BSCONF_2x8BIT, NULL);
		DIF_TXD = xfer.tail;
		if (!wait_idle())
			status = -EIO;
	}
	set_mode(DIF_CSREG_CS1 | DIF_CSREG_BSCONF_1x8BIT, bm_identity);
	xfer.busy = false;
	xfer.done(status, xfer.arg);
}

static void start_packet(void) {
	uint32_t n =
	        xfer.words_left < board_cfg.packet_words ? xfer.words_left : board_cfg.packet_words;
	uint32_t config = (DIF_DMA_TX_REQUEST << DMAC_CH_CONFIG_DST_PERIPH_SHIFT) |
	                  DMAC_CH_CONFIG_FLOW_CTRL_MEM2PER_PER | DMAC_CH_CONFIG_INT_MASK_ERR |
	                  DMAC_CH_CONFIG_INT_MASK_TC;

	DMAC_CH_CONFIG(DMA_CH) = 0;
	DMAC_TC_CLEAR = BIT(DMA_CH);
	DMAC_ERR_CLEAR = BIT(DMA_CH);
	DMAC_CH_SRC_ADDR(DMA_CH) = (uint32_t)(uintptr_t)xfer.src;
	DMAC_CH_DST_ADDR(DMA_CH) = (uint32_t)(uintptr_t)&DIF_TXD;
	DMAC_CH_LLI(DMA_CH) = 0;
	DMAC_CH_CONTROL(DMA_CH) = board_cfg.dma_burst | DMAC_CH_CONTROL_S_WIDTH_DWORD |
	                          DMAC_CH_CONTROL_D_WIDTH_DWORD | DMAC_CH_CONTROL_S_AHB2 |
	                          DIF_DMA_TX_AHB | DMAC_CH_CONTROL_SI | DMAC_CH_CONTROL_DI |
	                          (1u << DMAC_CH_CONTROL_PROTECTION_SHIFT) | DMAC_CH_CONTROL_I;
	DMAC_CH_CONFIG(DMA_CH) = config;
	DIF_TPS_CTRL = n;
	DMAC_CH_CONFIG(DMA_CH) = config | DMAC_CH_CONFIG_ENABLE;
	xfer.src += n;
	xfer.words_left -= n;
}

static void dma_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	bool error = (DMAC_ERR_STATUS & BIT(DMA_CH)) != 0;

	DMAC_TC_CLEAR = BIT(DMA_CH);
	DMAC_ERR_CLEAR = BIT(DMA_CH);
	if (!xfer.busy)
		return;
	if (error) {
		DMAC_CH_CONFIG(DMA_CH) = 0;
		xfer.status = -EIO;
		xfer.words_left = 0;
	}
	if (xfer.words_left != 0)
		start_packet();
	else
		finish();
}

static int dma_start(void) {
	hal_sem_init(&done_sem, 0);
	int ret = hal_irq_attach(DMA_IRQ, dma_irq, NULL);
	if (ret < 0)
		return ret;
	hal_irq_set_prio(DMA_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_irq_enable(DMA_IRQ);
	initialized = true;
	return 0;
}

int hal_dif_init(void) {
	if (initialized)
		return 0;
	int ret = hal_dif_w2182_start();
	if (ret < 0)
		return ret;

	pins_init();
	hal_dif_panel_reset(true);
	controller_setup();
	return dma_start();
}

#ifdef FW89_UPDATER
int hal_dif_adopt(void) {
	write_tim1 = DIF_LCDTIM1;
	write_tim2 = DIF_LCDTIM2;
	controller_setup();
	return dma_start();
}
#endif

/* The DIF and its DMA channel from scratch, as after reset; the pins and the panel stay. */
static void controller_setup(void) {
	DMAC_CH_CONFIG(DMA_CH) = 0;
	/* No DIF register may be touched before CLC: on hardware that is a data abort. */
	DIF_CLC = 1u << MOD_CLC_RMC_SHIFT;
	DIF_RUNCTRL = 0;
	DIF_CON = 0;
	DIF_PERREG = DIF_PERREG_DIFPERMODE_PARALLEL;
	DIF_PBCCON = 0;
	DIF_TXFIFO_CFG = board_cfg.txfifo_cfg;
	DIF_RXFIFO_CFG = DIF_RXFIFO_CFG_RXBS_4_WORD | DIF_RXFIFO_CFG_RXFA_4 | DIF_RXFIFO_CFG_RXFC;
	DIF_LCDTIM1 = write_tim1 ? write_tim1 : board_cfg.tim1;
	DIF_LCDTIM2 = write_tim2 ? write_tim2 : board_cfg.tim2;
	DIF_CSREG = DIF_CSREG_CS1 | DIF_CSREG_BSCONF_1x8BIT;
	set_bitmap(bm_identity);
	DIF_ICR = DIF_ICR_TXLSREQ | DIF_ICR_TXSREQ | DIF_ICR_TXLBREQ | DIF_ICR_TXBREQ | DIF_ICR_ERR;
	DIF_ERRIRQSC = DIF_ERRIRQSS;
	/* IMSC as the bsp's packet blit sets it; the DIF's own VIC line stays disabled. */
	DIF_IMSC = TX_REQUESTS_IMSC;
	DIF_DMAE = TX_REQUESTS_DMAE;
	DIF_RUNCTRL = DIF_RUNCTRL_RUN;

	SCU_DMARS = (SCU_DMARS & ~BIT(DIF_DMA_TX_REQUEST)) |
	            ((uint32_t)DIF_DMA_TX_SELECT << DIF_DMA_TX_REQUEST);
	DMAC_CONFIG |= DMAC_CONFIG_ENABLE;
	DMAC_CH_CONFIG(DMA_CH) = 0;
	DMAC_TC_CLEAR = BIT(DMA_CH);
	DMAC_ERR_CLEAR = BIT(DMA_CH);
}

static int write_bytes(uint32_t csreg, const uint8_t *bytes, size_t n) {
	if (xfer.busy)
		return -EBUSY;
	if (!wait_idle())
		return -EIO;
	set_mode(csreg, NULL);
	for (size_t i = 0; i < n; i++) {
		DIF_TXD = bytes[i];
		if (!wait_idle())
			return -EIO;
	}
	return 0;
}

int hal_dif_write_cmd(const uint8_t *bytes, size_t n) {
	return write_bytes(DIF_CSREG_CS1 | DIF_CSREG_CD | DIF_CSREG_BSCONF_1x8BIT, bytes, n);
}

int hal_dif_write_data(const uint8_t *bytes, size_t n) {
	return write_bytes(DIF_CSREG_CS1 | DIF_CSREG_BSCONF_1x8BIT, bytes, n);
}

int hal_dif_read_data(uint8_t *bytes, size_t n) {
	int ret = 0;

	if (n == 0)
		return 0;
	if (xfer.busy)
		return -EBUSY;
	if (!wait_idle())
		return -EIO;
	DIF_RUNCTRL = 0;
	DIF_LCDTIM1 = READ_TIM1;
	DIF_LCDTIM2 = READ_TIM2;
	DIF_CSREG = DIF_CSREG_CS1 | DIF_CSREG_BSCONF_1x8BIT;
	DIF_STARTLCDRD = 0;
	DIF_RUNCTRL = DIF_RUNCTRL_RUN;
	DIF_STARTLCDRD =
	        DIF_STARTLCDRD_STARTREAD | ((uint32_t)(n - 1) << DIF_STARTLCDRD_READBYTES_SHIFT);
	for (size_t i = 0; i < n; i++) {
		uint64_t start = hal_time_us();

		while (DIF_RXFFS_STAT == 0 && hal_time_us() - start < IDLE_TIMEOUT_US)
			;
		if (DIF_RXFFS_STAT == 0) {
			ret = -EIO;
			break;
		}
		bytes[i] = (uint8_t)DIF_RXD;
	}
	if (ret == 0 && (DIF_STAT & DIF_STAT_BSY) != 0) {
		uint64_t start = hal_time_us();

		while ((DIF_STAT & DIF_STAT_BSY) != 0 && hal_time_us() - start < IDLE_TIMEOUT_US)
			;
	}
	DIF_RUNCTRL = 0;
	DIF_STARTLCDRD = 0;
	DIF_LCDTIM1 = write_tim1 ? write_tim1 : board_cfg.tim1;
	DIF_LCDTIM2 = write_tim2 ? write_tim2 : board_cfg.tim2;
	DIF_RUNCTRL = DIF_RUNCTRL_RUN;
	return ret;
}

int hal_dif_sync(void) {
	static const uint8_t zeros[4];

	GPIO_PIN(GPIO_DIF_CD) = GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW;
	GPIO_PIN(GPIO_DIF_RD) = GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_HIGH;
	int ret = hal_dif_write_data(zeros, sizeof(zeros));
	GPIO_PIN(GPIO_DIF_CD) = GPIO_IS_ALT0 | GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_DATA_HIGH;
	GPIO_PIN(GPIO_DIF_RD) = GPIO_IS_ALT0 | GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_DATA_HIGH;
	return ret;
}

int hal_dif_write_pixels_async(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	if (!initialized || done == NULL || ((uintptr_t)px & 3) != 0 || (n && !px) ||
	        n > SIZE_MAX / sizeof(*px))
		return -EINVAL;
	if (!hal_dma_reachable(px, n * sizeof(*px)))
		return -EFAULT;
	if (xfer.busy)
		return -EBUSY;
	if (n == 0) {
		done(0, arg);
		return 0;
	}
	if (!wait_idle())
		return -EIO;

	xfer.src = (const uint32_t *)px;
	xfer.words_left = (uint32_t)(n / 2);
	xfer.has_tail = (n & 1) != 0;
	xfer.tail = px[n - 1];
	xfer.status = 0;
	xfer.done = done;
	xfer.arg = arg;
	xfer.busy = true;
	set_mode(DIF_CSREG_CS1 | DIF_CSREG_BSCONF_4x8BIT, bm_swap16);
	if (xfer.words_left == 0) {
		finish();
		return 0;
	}
	hal_dcache_clean(px, n * sizeof(*px));
	hal_irqstate_t flags = hal_irq_save();
	start_packet();
	hal_irq_restore(flags);
	return 0;
}

/* One 32-bit word a pixel, sent as RGB565 by bm_argb565, through the colour matrix if yuv. */
static int write_words_async(
        const uint32_t *px, size_t n, bool yuv, hal_dif_done_fn done, void *arg) {
	if (!initialized || done == NULL || ((uintptr_t)px & 3) != 0 || (n && !px) ||
	        n > SIZE_MAX / sizeof(*px))
		return -EINVAL;
	if (!hal_dma_reachable(px, n * sizeof(*px)))
		return -EFAULT;
	if (xfer.busy)
		return -EBUSY;
	if (n == 0) {
		done(0, arg);
		return 0;
	}
	if (!wait_idle())
		return -EIO;

	xfer.src = px;
	xfer.words_left = (uint32_t)n;
	xfer.has_tail = false;
	xfer.status = 0;
	xfer.done = done;
	xfer.arg = arg;
	xfer.busy = true;
	if (yuv) {
		DIF_RUNCTRL = 0;
		DIF_COEFF_REG1 = YUV_COEFF1;
		DIF_COEFF_REG2 = YUV_COEFF2;
		DIF_COEFF_REG3 = YUV_COEFF3;
		DIF_OFFSET = YUV_OFFSET;
	}
	set_mode(DIF_CSREG_CS1 | DIF_CSREG_BSCONF_2x8BIT | (yuv ? DIF_CSREG_GRACMD : 0), bm_argb565);
	hal_dcache_clean(px, n * sizeof(*px));
	hal_irqstate_t flags = hal_irq_save();
	start_packet();
	hal_irq_restore(flags);
	return 0;
}

int hal_dif_write_argb_async(const uint32_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	return write_words_async(px, n, false, done, arg);
}

int hal_dif_write_vuy_async(const uint32_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	return write_words_async(px, n, true, done, arg);
}

static void blocking_done(int status, void *arg) {
	(void)arg;
	done_status = status;
	hal_sem_post(&done_sem);
}

/* What a stuck transfer left behind, for doc/hw/display.md's open DMA question. */
static void log_stuck(void) {
	hal_log(HAL_LOG_ERR,
	        "dif: DMA timeout: ch1 config 0x%08lx control 0x%08lx src 0x%08lx; dmac raw tc 0x%02lx "
	        "err 0x%02lx enabled 0x%02lx config 0x%lx; scu dmars 0x%08lx",
	        (unsigned long)DMAC_CH_CONFIG(DMA_CH), (unsigned long)DMAC_CH_CONTROL(DMA_CH),
	        (unsigned long)DMAC_CH_SRC_ADDR(DMA_CH), (unsigned long)DMAC_RAW_TC_STATUS,
	        (unsigned long)DMAC_RAW_ERR_STATUS, (unsigned long)DMAC_EN_CHAN,
	        (unsigned long)DMAC_CONFIG, (unsigned long)SCU_DMARS);
	hal_log(HAL_LOG_ERR,
	        "dif: DMA timeout: stat 0x%08lx runctrl 0x%lx con 0x%08lx csreg 0x%08lx tps 0x%08lx "
	        "txffs 0x%08lx ris 0x%08lx imsc 0x%08lx dmae 0x%08lx errirqss 0x%08lx; %lu words left",
	        (unsigned long)DIF_STAT, (unsigned long)DIF_RUNCTRL, (unsigned long)DIF_CON,
	        (unsigned long)DIF_CSREG, (unsigned long)DIF_TPS_CTRL, (unsigned long)DIF_TXFFS_STAT,
	        (unsigned long)DIF_RIS, (unsigned long)DIF_IMSC, (unsigned long)DIF_DMAE,
	        (unsigned long)DIF_ERRIRQSS, (unsigned long)xfer.words_left);
}

bool hal_dif_cancel(void) {
	if (xfer.busy)
		log_stuck();
	hal_irqstate_t flags = hal_irq_save();
	bool pending = xfer.busy;
	if (pending) {
		DMAC_CH_CONFIG(DMA_CH) = 0;
		DMAC_TC_CLEAR = BIT(DMA_CH);
		DMAC_ERR_CLEAR = BIT(DMA_CH);
		xfer.busy = false;
		controller_setup();
	}
	hal_irq_restore(flags);
	return pending;
}

int hal_dif_write_pixels(const uint16_t *px, size_t n) {
	int ret = hal_dif_write_pixels_async(px, n, blocking_done, NULL);

	if (ret < 0)
		return ret;
	if (hal_sem_timedwait(&done_sem, DONE_TIMEOUT_MS))
		return done_status;

	if (hal_dif_cancel())
		return -ETIMEDOUT;
	/* The callback ran between the timeout and cancellation. */
	hal_sem_wait(&done_sem);
	return done_status;
}

bool hal_dif_busy(void) {
	return xfer.busy;
}

int hal_dif_set_write_timing(uint32_t tim1, uint32_t tim2) {
	if (xfer.busy || (initialized && !wait_idle()))
		return -EBUSY;
	write_tim1 = tim1;
	write_tim2 = tim2;
	if (initialized) {
		DIF_RUNCTRL = 0;
		DIF_LCDTIM1 = tim1;
		DIF_LCDTIM2 = tim2;
		DIF_RUNCTRL = DIF_RUNCTRL_RUN;
	}
	return 0;
}

size_t hal_dif_packet_words(void) {
	return board_cfg.packet_words;
}
