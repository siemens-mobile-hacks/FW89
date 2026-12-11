/* SPDX-License-Identifier: MIT */
/*
 * The SIM module's line in character mode (doc/hw/gsm-l1-calibration.md facts 10-15) and the
 * card's supply (doc/hw/sim.md): every sequence is the stock's, in the stock's order. One ETU is
 * 4 x BRF card clocks; the stock's BRF is 93 (372 clocks) at the reset and 8 (32 clocks, from the
 * card's TA1 through a PPS) after. A byte takes about 12 ETU on the line plus TXSPC extra ETU;
 * the timeouts are the callers'.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/sim.h>
#include <peripheral/pmic/D1094XX.h>
#include <pmb887x.h>

#define EVENTS (SIM_IRQEN_ENOKINT | SIM_IRQEN_ENPAR | SIM_IRQEN_ENOVR)
#define FLAGS (SIM_ICR_ERR | SIM_ICR_IN | SIM_ICR_OK)

/* doc/hw/sim.md fact 1: the card's regulator (the bsp calls it audio regulator A) and its mode
 * bit for the stock's voltage code 10. */
#define SUPPLY_ON D1094XX_SUPPLY_ENABLE_1_VAUDREGA_EN
#define SUPPLY_MODE_ON D1094XX_SUPPLY_MODE_VAUDREGA_MODE
/* RAM boot writes only the stock's whole values (pmic-stock-writes.md): card on, card off. */
#define SUPPLIES_CARD_ON 0x1Du
#define SUPPLIES_CARD_OFF 0x0Du

/* doc/hw/sim.md facts 5-6, 8. */
#define SUPPLY_TO_IO_US 255u
#define CLOCK_TO_UART_US 100u
/* The stock's 13.8 ms (three 4.615 ms ticks), rounded up: a longer reset does no harm. */
#define RESET_LOW_MS 14u
#define OFF_STEP_US 10u

static unsigned int parity_errors;

void hal_sim_init(void) {
	SIM_CLC = 4u << MOD_CLC_RMC_SHIFT;
	SIM_IRQEN = EVENTS;
	SIM_ICR = FLAGS;
	SIM_IMSC = 0;
}

static int supply(bool on) {
	int ret = hal_pmic_init();

	if (ret == 0 && on)
		ret = hal_pmic_update(D1094XX_SUPPLY_MODE, SUPPLY_MODE_ON, SUPPLY_MODE_ON);
	if (ret != 0)
		return ret;
#ifdef FW89_RAMBOOT
	return hal_pmic_write(D1094XX_SUPPLY_ENABLE_1, on ? SUPPLIES_CARD_ON : SUPPLIES_CARD_OFF);
#else
	return hal_pmic_update(D1094XX_SUPPLY_ENABLE_1, SUPPLY_ON, on ? SUPPLY_ON : 0);
#endif
}

int hal_sim_activate(void) {
	int ret;

	parity_errors = 0;
	SIM_CLC = 4u << MOD_CLC_RMC_SHIFT;
	SIM_CON = SIM_CON_SIMEN;
	SIM_BRF = HAL_SIM_ETU_DEFAULT / 4u;
	ret = supply(true);
	hal_udelay(SUPPLY_TO_IO_US);
	SIM_CON |= SIM_CON_SIMIOL | SIM_CON_ERROFF;
	SIM_IRQEN = EVENTS;
	SIM_ICR = FLAGS;
	SIM_CON |= SIM_CON_SIMON;
	hal_udelay(CLOCK_TO_UART_US);
	SIM_CON |= SIM_CON_UARTON;
	hal_msleep(RESET_LOW_MS);
	/* Whatever the receiver took in while the card was held in reset is dropped. */
	SIM_CON &= ~SIM_CON_UARTON;
	SIM_ICR = FLAGS;
	SIM_CON |= SIM_CON_UARTON;
	SIM_CON |= SIM_CON_SIMRST;
	return ret;
}

void hal_sim_inverse(bool inverse) {
	if (inverse)
		SIM_CON |= SIM_CON_INCON;
	else
		SIM_CON &= ~SIM_CON_INCON;
}

void hal_sim_error_signal(bool on) {
	if (on)
		SIM_CON &= ~SIM_CON_ERROFF;
	else
		SIM_CON |= SIM_CON_ERROFF;
}

void hal_sim_etu(unsigned int clocks) {
	SIM_BRF = clocks / 4u;
}

unsigned int hal_sim_etu_us(void) {
	return (4u * (SIM_BRF & SIM_BRF_BRF) * 1000000u + HAL_SIM_CLOCK_HZ / 2u) / HAL_SIM_CLOCK_HZ;
}

enum line {
	LINE_OK,      /* a byte completed */
	LINE_PARITY,  /* a parity error: the sender repeats the byte */
	LINE_OVERRUN, /* a byte arrived before the last one was read */
	LINE_SILENT   /* the timeout passed */
};

static enum line wait_line(uint32_t timeout_us) {
	uint64_t start = hal_time_us();

	while (hal_time_us() - start < timeout_us) {
		if ((SIM_RIS & SIM_RIS_ERR) != 0) {
			uint32_t stat = SIM_STAT;

			SIM_ICR = FLAGS;
			if ((stat & SIM_STAT_OVRRUN) != 0)
				return LINE_OVERRUN;
			parity_errors++;
			return LINE_PARITY;
		}
		if ((SIM_RIS & SIM_RIS_OK) != 0) {
			SIM_ICR = SIM_ICR_OK;
			return LINE_OK;
		}
	}
	return LINE_SILENT;
}

int hal_sim_send(uint8_t byte, uint32_t timeout_us) {
	uint64_t start = hal_time_us();

	SIM_ICR = FLAGS;
	SIM_TXB = byte;
	for (;;) {
		enum line line = wait_line(timeout_us);

		if (line == LINE_OK)
			return 0;
		if (line != LINE_PARITY || hal_time_us() - start >= timeout_us)
			return line == LINE_OVERRUN ? -EIO : -ETIMEDOUT;
		/* The card signalled a parity error: the line repeats the byte. */
	}
}

int hal_sim_receive(uint8_t *byte, uint32_t timeout_us) {
	uint64_t start = hal_time_us();

	for (;;) {
		enum line line = wait_line(timeout_us);

		if (line == LINE_OK)
			break;
		if (line != LINE_PARITY || hal_time_us() - start >= timeout_us)
			return line == LINE_OVERRUN ? -EIO : -ETIMEDOUT;
	}
	*byte = (uint8_t)SIM_RXB;
	return 0;
}

unsigned int hal_sim_parity_errors(void) {
	return parity_errors;
}

uint32_t hal_sim_stat(void) {
	return SIM_STAT;
}

uint32_t hal_sim_ris(void) {
	return SIM_RIS;
}

void hal_sim_off(void) {
	SIM_CON &= ~SIM_CON_UARTON;
	SIM_CON &= ~SIM_CON_SIMRST;
	hal_udelay(OFF_STEP_US);
	SIM_CON &= ~SIM_CON_SIMON;
	hal_udelay(OFF_STEP_US);
	SIM_CON &= ~SIM_CON_SIMIOL;
	supply(false);
	SIM_CON = 0;
	SIM_CLC = (4u << MOD_CLC_RMC_SHIFT) | MOD_CLC_DISR;
}
