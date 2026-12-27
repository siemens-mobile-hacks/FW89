/* SPDX-License-Identifier: MIT */
/*
 * hal/mmci (doc/hw/mmci.md): pin and DMA set-up, MCLK measured with the data timer, the card
 * detect interrupt, and with a card (haltest.py --sdcard) identification and single and
 * multiple block DMA transfers. Without a card the card tests are skipped. The written blocks
 * lie in the middle of the card; the card is a copy made for the run.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/dma.h>
#include <hal/gpio.h>
#include <hal/mmci.h>
#include <hal/os.h>
#include <hal/stm.h>
#include <pmb887x.h>

#include "../tap.h"

#define BLOCKS       HAL_MMCI_MAX_BLOCKS
#define OCR_WINDOW   0x00030000u
#define OCR_HCS      (1u << 30)
#define OCR_BUSY     (1u << 31)
#define R1_APP_CMD   (1u << 5)
#define R1_READY     (1u << 8)
#define R1_STATE(r1) (((r1) >> 9) & 0xFu)
#define STATE_TRAN   4u
#define TIMER_CYCLES 20000u /* 100 ms at 200 kHz */
#define CD_WAIT_US   20000u

static uint8_t buf_a[BLOCKS * HAL_MMCI_BLOCK] __attribute__((aligned(HAL_DCACHE_LINE)));
static uint8_t buf_b[BLOCKS * HAL_MMCI_BLOCK] __attribute__((aligned(HAL_DCACHE_LINE)));
static volatile uint32_t cd_calls;

static void cd_handler(void *arg) {
	(void)arg;
	cd_calls++;
}

static bool wait_cd_calls(uint32_t n) {
	uint32_t start = hal_stm_us();

	while (cd_calls < n && hal_stm_us() - start < CD_WAIT_US)
		;
	return cd_calls >= n;
}

static uint32_t bits(const uint32_t r[4], unsigned int lsb, unsigned int width) {
	uint32_t v = 0;

	for (unsigned int b = lsb + width; b-- > lsb;)
		v = (v << 1) | ((r[3 - b / 32] >> (b % 32)) & 1u);
	return v;
}

static uint32_t csd_blocks(const uint32_t csd[4]) {
	if (bits(csd, 126, 2) == 1)
		return (bits(csd, 48, 22) + 1u) * 1024u;
	uint32_t bytes_log2 = bits(csd, 80, 4) + bits(csd, 47, 3) + 2u;
	return (bits(csd, 62, 12) + 1u) << (bytes_log2 - 9u);
}

/* The bare image has no libc. */
static void zero(uint8_t *p, size_t n) {
	while (n--)
		*p++ = 0;
}

static bool same(const uint8_t *a, const uint8_t *b, size_t n) {
	while (n--)
		if (*a++ != *b++)
			return false;
	return true;
}

static void fill(uint8_t *p, size_t n, uint32_t seed) {
	for (size_t i = 0; i < n; i++) {
		seed = seed * 1103515245u + 12345u;
		p[i] = (uint8_t)(seed >> 16);
	}
}

static int app_cmd(
        unsigned int index, uint32_t arg, enum hal_mmci_resp type, uint32_t r[4], uint32_t rca) {
	int ret = hal_mmci_cmd(55, rca << 16, HAL_MMCI_RESP_SHORT, r);

	if (ret < 0)
		return ret;
	return hal_mmci_cmd(index, arg, type, r);
}

static bool wait_tran(uint32_t rca) {
	uint32_t r[4];
	uint32_t start = hal_stm_us();

	do {
		if (hal_mmci_cmd(13, rca << 16, HAL_MMCI_RESP_SHORT, r) == 0 && (r[0] & R1_READY) &&
		        R1_STATE(r[0]) == STATE_TRAN)
			return true;
	} while (hal_stm_us() - start < 1000000u);
	return false;
}

static void test_mclk(void) {
	hal_mmci_set_clock(200000);
	MCI_DATACTRL = 0;
	MCI_CLEAR = MCI_CLEAR_DATATIMEOUTCLR;
	MCI_DATATIMER = TIMER_CYCLES;
	MCI_DATALENGTH = 4;
	hal_udelay(10);
	uint32_t start = hal_stm_us();
	MCI_DATACTRL = MCI_DATACTRL_ENABLE | MCI_DATACTRL_DIRECTION_READ;
	while ((MCI_STATUS & MCI_STATUS_DATATIMEOUT) == 0 && hal_stm_us() - start < 1000000u)
		;
	uint32_t us = hal_stm_us() - start;
	MCI_DATACTRL = 0;
	MCI_CLEAR = MCI_CLEAR_DATATIMEOUTCLR;
	/* 20000 card clocks at 200 kHz, both with and without USB. */
	tap_diag("data timer: %lu cycles at 200 kHz took %lu us", (unsigned long)TIMER_CYCLES,
	        (unsigned long)us);
	tap_in_range("data timer runs at 200 kHz (us)", us, 98000, 110000);
}

static void test_card(void) {
	uint32_t r[4], cid[4], csd[4];
	int ret;

	ret = hal_mmci_cmd(0, 0, HAL_MMCI_RESP_NONE, NULL);
	tap_ok(ret == 0, "CMD0 is sent (ret %d)", ret);
	ret = hal_mmci_cmd(8, 0x1AA, HAL_MMCI_RESP_SHORT, r);
	if (ret == -ETIMEDOUT) {
		tap_skip("SD card", "no card answers CMD8 (run with --sdcard for the card tests)");
		return;
	}
	tap_ok(ret == 0 && (r[0] & 0xFFF) == 0x1AA, "CMD8 echoes 0x1AA (ret %d, R7 %08lX)", ret,
	        (unsigned long)r[0]);

	uint32_t start = hal_stm_us();
	do {
		ret = app_cmd(41, OCR_WINDOW | OCR_HCS, HAL_MMCI_RESP_SHORT_NOCRC, r, 0);
		if (ret == 0 && (r[0] & OCR_BUSY))
			break;
		hal_msleep(10);
	} while (hal_stm_us() - start < 1000000u);
	tap_ok(ret == 0 && (r[0] & OCR_BUSY),
	        "ACMD41 with the 2.8-3.0 V window: card ready (OCR %08lX)", (unsigned long)r[0]);
	tap_diag("OCR %08lX: %s capacity", (unsigned long)r[0], (r[0] & OCR_HCS) ? "high" : "standard");
	bool hc = (r[0] & OCR_HCS) != 0;

	ret = hal_mmci_cmd(2, 0, HAL_MMCI_RESP_LONG, cid);
	tap_ok(ret == 0, "CMD2 returns the CID (ret %d)", ret);
	tap_diag("CID %08lX %08lX %08lX %08lX", (unsigned long)cid[0], (unsigned long)cid[1],
	        (unsigned long)cid[2], (unsigned long)cid[3]);
	ret = hal_mmci_cmd(3, 0, HAL_MMCI_RESP_SHORT, r);
	uint32_t rca = r[0] >> 16;
	tap_ok(ret == 0 && rca != 0, "CMD3 publishes an RCA (%04lX)", (unsigned long)rca);
	ret = hal_mmci_cmd(9, rca << 16, HAL_MMCI_RESP_LONG, csd);
	uint32_t blocks = csd_blocks(csd);
	tap_ok(ret == 0 && blocks >= 2u * BLOCKS, "CMD9 returns the CSD (%lu blocks)",
	        (unsigned long)blocks);
	ret = hal_mmci_cmd(7, rca << 16, HAL_MMCI_RESP_SHORT, r);
	tap_ok(ret == 0, "CMD7 selects the card (ret %d)", ret);
	if (!hc) {
		ret = hal_mmci_cmd(16, HAL_MMCI_BLOCK, HAL_MMCI_RESP_SHORT, r);
		tap_ok(ret == 0, "CMD16 sets 512-byte blocks (ret %d)", ret);
	}
	tap_eq_u32("transfer clock (Hz)", 24000000u, hal_mmci_set_clock(25000000u));
	tap_ok((MCI_CLOCK & MCI_CLOCK_BYPASS) != 0, "MCLK drives the card directly");
	tap_eq_u32("just below MCLK (Hz)", 12000000u, hal_mmci_set_clock(23999999u));
	tap_ok((MCI_CLOCK & MCI_CLOCK_BYPASS) == 0, "divider restored");

	uint32_t r1 = 0;
	zero(buf_a, sizeof(buf_a));
	ret = hal_mmci_read(17, 0, buf_a, 1, &r1);
	tap_ok(ret == 0 && R1_STATE(r1) == STATE_TRAN, "CMD17 reads block 0 (ret %d, R1 %08lX)", ret,
	        (unsigned long)r1);
	tap_eq_u32("block 0 ends with 0x55AA", 0x55AA, (uint32_t)(buf_a[510] << 8 | buf_a[511]));

	hal_mmci_set_clock(24000000u);
	ret = hal_mmci_read(17, 0, buf_b, 1, &r1);
	tap_ok(ret == 0 && same(buf_a, buf_b, HAL_MMCI_BLOCK), "block 0 matches at 24 MHz");

	uint32_t lba = blocks / 2u;
	uint32_t addr = hc ? lba : lba * HAL_MMCI_BLOCK;
	fill(buf_a, HAL_MMCI_BLOCK, 1);
	ret = hal_mmci_write(24, addr, buf_a, 1, &r1);
	tap_ok(ret == 0, "CMD24 writes one block (ret %d)", ret);
	tap_ok(wait_tran(rca), "card is back in TRAN after the write");
	zero(buf_b, sizeof(buf_b));
	ret = hal_mmci_read(17, addr, buf_b, 1, &r1);
	tap_ok(ret == 0 && same(buf_a, buf_b, HAL_MMCI_BLOCK),
	        "CMD17 reads the written block back (ret %d)", ret);

	fill(buf_a, sizeof(buf_a), 2);
	ret = hal_mmci_write(25, addr, buf_a, BLOCKS, &r1);
	int stop = hal_mmci_cmd(12, 0, HAL_MMCI_RESP_SHORT, r);
	tap_ok(ret == 0 && stop == 0, "CMD25 writes %u blocks, CMD12 stops (ret %d, %d)", BLOCKS, ret,
	        stop);
	tap_ok(wait_tran(rca), "card is back in TRAN after the multiple write");
	zero(buf_b, sizeof(buf_b));
	uint64_t t0 = hal_time_us();
	ret = hal_mmci_read(18, addr, buf_b, BLOCKS, &r1);
	uint64_t t1 = hal_time_us();
	stop = hal_mmci_cmd(12, 0, HAL_MMCI_RESP_SHORT, r);
	tap_ok(ret == 0 && stop == 0 && same(buf_a, buf_b, sizeof(buf_a)),
	        "CMD18 reads the %u blocks back, CMD12 stops (ret %d, %d)", BLOCKS, ret, stop);
	tap_diag("CMD18 of %u bytes took %lu us", (unsigned)sizeof(buf_b), (unsigned long)(t1 - t0));
	tap_ok(wait_tran(rca), "card is in TRAN after the multiple read");

	ret = hal_mmci_read(17, addr, buf_b + 4, 1, &r1);
	tap_eq_u32("an unaligned buffer is refused", (uint32_t)-EINVAL, (uint32_t)ret);
	ret = hal_mmci_cmd(13, 0x7FFFu << 16, HAL_MMCI_RESP_SHORT, r);
	tap_eq_u32("CMD13 to another RCA times out", (uint32_t)-ETIMEDOUT, (uint32_t)ret);
}

static void test_cd(void) {
	cd_calls = 0;
	tap_ok(hal_mmci_cd_attach(cd_handler, NULL) == 0, "detect handler attaches");
	tap_diag("MMC_CD is %s", hal_mmci_cd_level() ? "high" : "low");
	hal_mmci_cd_enable(true);
	tap_ok(!wait_cd_calls(1), "no detect interrupt without an edge");
	CAPCOM_CC1_SRC(CAPCOM0_BASE) = MOD_SRC_SRE | MOD_SRC_SETR;
	tap_ok(wait_cd_calls(1), "a CC1 request reaches the detect handler");
	hal_mmci_cd_enable(false);
	CAPCOM_CC1_SRC(CAPCOM0_BASE) = MOD_SRC_SETR;
	tap_ok(!wait_cd_calls(2), "a disabled detect interrupt stays quiet");
	hal_mmci_cd_enable(true);
	tap_ok(!wait_cd_calls(2), "enabling clears the request that came while disabled");
	hal_mmci_cd_enable(false);
	hal_mmci_cd_attach(NULL, NULL);
}

HALTEST_SUITE(mmci) {
	tap_ok(hal_mmci_init() == 0, "hal_mmci_init succeeds");
	tap_eq_u32("MMCI_CMD parked as GPIO output low", 0x0500, GPIO_PIN(GPIO_MMCI_CMD));
	tap_eq_u32("MMCI_CLK parked as GPIO output low", 0x0500, GPIO_PIN(GPIO_MMCI_CLK));
	tap_eq_u32("MMC_VCC_EN low", 0x0500, GPIO_PIN(FW89_GPIO_MMC_VCC_EN));
	/* Bit 9 of an input pin is its level. */
	tap_eq_u32("MMC_CD on input ALT3 (CAPCOM0 CC1)", 0x0004,
	        GPIO_PIN(FW89_GPIO_MMC_CD) & ~(uint32_t)HAL_GPIO_HIGH);
	tap_eq_u32("CAPCOM0 CC1 captures both edges", CAPCOM_CCM0_MOD1_BOTH_EDGES,
	        CAPCOM_CCM0(CAPCOM0_BASE) & CAPCOM_CCM0_MOD1);
	tap_eq_u32("DMA request 13 routed to the MCI", BIT(13), SCU_DMARS & BIT(13));
	/* Request 6 is shared with USART1: a read takes it. */
	tap_ok(hal_dma_card_rx_take(), "a card read gets DMA request 6");
	tap_eq_u32("DMA request 6 routed to the MCI", BIT(6), SCU_DMARS & BIT(6));
	hal_dma_card_rx_give();

	test_cd();

	hal_mmci_power_on();
	tap_eq_u32("CGU_CON3 MMCI clock from phase 4, /1", CGU_CON3_MMCI_CLKSEL_PHASE4,
	        CGU_CON3 & (CGU_CON3_MMCI_CLKSEL | CGU_CON3_MMCI_CLKDIV));
	tap_eq_u32("MMCI_CLC RMC 4", 0x400, MMCI_CLC);
	tap_eq_u32("MCI_POWER on", MCI_POWER_CTRL_POWER_ON, MCI_POWER & MCI_POWER_CTRL);
	tap_eq_u32("MCI_CLOCK at 100 kHz with PWRSAVE", 0x377, MCI_CLOCK);
	tap_eq_u32("MMC_VCC_EN high", 0x0700, GPIO_PIN(FW89_GPIO_MMC_VCC_EN));
	tap_eq_u32("MMCI_CMD to the controller", 0x0011, GPIO_PIN(GPIO_MMCI_CMD));

	test_mclk();
	bool div2 = fw89_board()->usb_clk48m_div2;
	tap_eq_u32("card clock during USB", div2 ? 24000000 : 12000000, hal_mmci_usb_clock(true, 24000000));
	tap_eq_u32("USB phase 4", div2 ? 0x11000000 : 0x22000000, CGU_CON0 & CGU_CON0_PHASE4_CONFIG);
	tap_eq_u32("USB uses phase 4", CGU_CON2_CLK48M_CLKSEL_PHASE4, CGU_CON2 & CGU_CON2_CLK48M_CLKSEL);
	tap_eq_u32("USB divider", div2 ? CGU_CON3_CLK48M_CLKDIV_DIV2 : CGU_CON3_CLK48M_CLKDIV_DIV1,
	        CGU_CON3 & CGU_CON3_CLK48M_CLKDIV);
	test_mclk();
	tap_eq_u32("card back to 24 MHz", 24000000, hal_mmci_usb_clock(false, 24000000));
	test_mclk();
	hal_mmci_set_clock(200000);
	test_card();

	hal_mmci_power_off(false);
	tap_eq_u32("MCI_POWER off", MCI_POWER_CTRL_POWER_OFF, MCI_POWER & MCI_POWER_CTRL);
	tap_eq_u32("MMC_VCC_EN low after power-off", 0x0500, GPIO_PIN(FW89_GPIO_MMC_VCC_EN));
	tap_eq_u32("MMCI_DAT0 parked after power-off", 0x0500, GPIO_PIN(GPIO_MMCI_DAT0));
	tap_eq_u32("CGU_CON3 MMCI clock off", CGU_CON3_MMCI_CLKSEL_DISABLE,
	        CGU_CON3 & CGU_CON3_MMCI_CLKSEL);
	tap_eq_u32("CGU_OSC phase 4 off", 0,
	        CGU_OSC & (CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N));

	struct hal_mmci_stats st;
	hal_mmci_get_stats(&st);
	tap_diag("stats: cmd timeouts %lu crc %lu, data errors %lu timeouts %lu, cd edges %lu",
	        (unsigned long)st.cmd_timeouts, (unsigned long)st.cmd_crc_errors,
	        (unsigned long)st.data_errors, (unsigned long)st.data_timeouts,
	        (unsigned long)st.cd_edges);
	tap_eq_u32("no data errors", 0, st.data_errors + st.data_timeouts);
	hal_irq_disable(VIC_MCI_INTR0_IRQ);
	hal_irq_disable(VIC_CAPCOM0_CC1_IRQ);
}
