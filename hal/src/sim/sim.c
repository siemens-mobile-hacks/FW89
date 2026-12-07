/* SPDX-License-Identifier: MIT */
/*
 * The SIM module's line in character mode (doc/hw/gsm-l1-calibration.md facts 10-13): every
 * sequence is the stock's, in the stock's order. One ETU is 4 x BRF card clocks; the stock's
 * BRF is 93 (372 clocks) at the reset and 8 (32 clocks, from the card's TA1 through a PPS) after.
 * A byte takes about 12 ETU on the line plus TXSPC extra ETU; the timeouts are the callers'.
 */
#include <errno.h>
#include <stdint.h>

#include <hal/os.h>
#include <hal/sim.h>
#include <pmb887x.h>

#define EVENTS (SIM_IRQEN_ENOKINT | SIM_IRQEN_ENPAR | SIM_IRQEN_ENOVR)
#define FLAGS (SIM_ICR_ERR | SIM_ICR_IN | SIM_ICR_OK)
/* The reset low time: 40 000 card clocks at HAL_SIM_CLOCK_HZ. */
#define RESET_LOW_US 15000u

void hal_sim_init(void) {
	SIM_CLC = 4u << MOD_CLC_RMC_SHIFT;
	SIM_IRQEN = EVENTS;
	SIM_ICR = FLAGS;
	SIM_IMSC = 0;
}

void hal_sim_reset(void) {
	SIM_BRF = HAL_SIM_ETU_DEFAULT / 4u;
	/* Error signalling and retransmission stay on (ERROFF and RPTOFF clear): the receiver marks a
	 * byte it read with a parity error, and the sender repeats it. */
	SIM_CON = SIM_CON_SIMEN | SIM_CON_SIMIOL;
	SIM_CON |= SIM_CON_SIMON;
	hal_udelay(RESET_LOW_US);
	SIM_CON |= SIM_CON_UARTON | SIM_CON_SIMRST;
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
			return (stat & SIM_STAT_OVRRUN) != 0 ? LINE_OVERRUN : LINE_PARITY;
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

void hal_sim_off(void) {
	SIM_CON &= ~SIM_CON_SIMRST;
	SIM_CON &= ~(SIM_CON_UARTON | SIM_CON_SIMON | SIM_CON_SIMIOL);
	SIM_CON = 0;
}
