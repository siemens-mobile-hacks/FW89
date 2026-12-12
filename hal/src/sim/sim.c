/* SPDX-License-Identifier: MIT */
/*
 * The SIM module's line in character mode (doc/hw/gsm-l1-calibration.md facts 10-15) and the
 * card's supply (doc/hw/sim.md): every sequence is the stock's, in the stock's order. One ETU is
 * 4 x BRF card clocks; the stock's BRF is 93 (372 clocks) at the reset and 8 (32 clocks, from the
 * card's TA1 through a PPS) after. A byte takes about 12 ETU on the line plus TXSPC extra ETU;
 * the timeouts are the callers'. Each byte sent or received raises the module's OK interrupt, as
 * the stock has it for the ATR and the PPS (fact 15): the handler takes a received byte from RXB
 * into a ring at once, so the reader may be held off for many bytes without an overrun.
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
/* The stock's interrupt mask (fact 12). */
#define INTERRUPTS (SIM_IMSC_ERR | SIM_IMSC_OK)
/* A power of two; more than the longest answer (256 data bytes, the status, procedure bytes). */
#define RX_SIZE 512u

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

static volatile unsigned int parity_errors;
static volatile uint8_t rx[RX_SIZE];
static volatile uint32_t rx_in, rx_out;
static volatile bool tx_busy, overrun, irq_on;
static volatile uint16_t events;
static hal_sem_t event;
static struct hal_sim_diag diag;

/* One event from the module; in its interrupt handler, or with IRQ masked. */
static void service(void) {
	uint32_t ris = SIM_RIS;

	if ((ris & (SIM_RIS_ERR | SIM_RIS_OK)) != 0)
		events++;
	if ((ris & SIM_RIS_ERR) != 0) {
		/* As the line had it before: an error drops the byte's OK with it. */
		uint32_t stat = SIM_STAT;

		SIM_ICR = FLAGS;
		if ((stat & SIM_STAT_OVRRUN) != 0)
			overrun = true;
		else
			parity_errors++;
	} else if ((ris & SIM_RIS_OK) != 0) {
		SIM_ICR = SIM_ICR_OK;
		if (tx_busy) {
			tx_busy = false;
		} else if (rx_in - rx_out < RX_SIZE) {
			rx[rx_in % RX_SIZE] = (uint8_t)SIM_RXB;
			rx_in++;
		} else {
			(void)SIM_RXB;
			overrun = true;
		}
	} else {
		return;
	}
	if (irq_on)
		hal_sem_post(&event);
}

static void sim_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	service();
}

/* Waits up to us for the next event: on the interrupt's semaphore, or polling without one. */
static void wait_event(uint32_t us) {
	if (irq_on) {
		hal_sem_timedwait(&event, (us + 999u) / 1000u);
		return;
	}
	hal_irqstate_t state = hal_irq_save();
	service();
	hal_irq_restore(state);
}

static void flush(void) {
	hal_irqstate_t state = hal_irq_save();

	SIM_ICR = FLAGS;
	rx_out = rx_in;
	tx_busy = overrun = false;
	hal_irq_restore(state);
}

void hal_sim_init(void) {
	static bool ready;

	SIM_CLC = 4u << MOD_CLC_RMC_SHIFT;
	SIM_IRQEN = EVENTS;
	SIM_IMSC = 0;
	flush();
	if (!ready) {
		hal_sem_init(&event, 0);
		irq_on = hal_irq_attach(VIC_SIM_OK_IRQ, sim_irq, 0) == 0 &&
		         hal_irq_attach(VIC_SIM_ERR_IRQ, sim_irq, 0) == 0;
		if (irq_on) {
			hal_irq_enable(VIC_SIM_OK_IRQ);
			hal_irq_enable(VIC_SIM_ERR_IRQ);
		}
		ready = true;
	}
	SIM_IMSC = INTERRUPTS;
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

static int16_t read_back(uint8_t reg) {
	uint8_t v;
	int ret = hal_pmic_read(reg, &v);

	return (int16_t)(ret < 0 ? ret : v);
}

int hal_sim_activate(void) {
	int ret;

	parity_errors = 0;
	events = 0;
	SIM_CLC = 4u << MOD_CLC_RMC_SHIFT;
	SIM_CON = SIM_CON_SIMEN;
	SIM_BRF = HAL_SIM_ETU_DEFAULT / 4u;
	ret = supply(true);
	hal_udelay(SUPPLY_TO_IO_US);
	SIM_CON |= SIM_CON_SIMIOL | SIM_CON_ERROFF;
	SIM_IRQEN = EVENTS;
	flush();
	SIM_CON |= SIM_CON_SIMON;
	hal_udelay(CLOCK_TO_UART_US);
	SIM_CON |= SIM_CON_UARTON;
	diag.supply = read_back(D1094XX_SUPPLY_ENABLE_1);
	diag.mode = read_back(D1094XX_SUPPLY_MODE);
	hal_msleep(RESET_LOW_MS);
	/* Whatever the receiver took in while the card was held in reset is counted and dropped. */
	hal_irqstate_t state = hal_irq_save();
	service();
	diag.reset_bytes = (uint16_t)(rx_in - rx_out);
	diag.reset_errors = (uint16_t)(parity_errors + (overrun ? 1u : 0u));
	parity_errors = 0;
	hal_irq_restore(state);
	SIM_CON &= ~SIM_CON_UARTON;
	flush();
	SIM_CON |= SIM_CON_UARTON;
	SIM_CON |= SIM_CON_SIMRST;
	diag.con = SIM_CON;
	return ret;
}

void hal_sim_diag(struct hal_sim_diag *out) {
	*out = diag;
	out->events = events;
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

/* -EIO for an overrun since the last call (a byte was lost), else 0. */
static int take_overrun(void) {
	hal_irqstate_t state = hal_irq_save();
	bool lost = overrun;

	overrun = false;
	hal_irq_restore(state);
	return lost ? -EIO : 0;
}

int hal_sim_send(uint8_t byte, uint32_t timeout_us) {
	uint64_t start = hal_time_us();
	hal_irqstate_t state = hal_irq_save();

	/* A received byte's event still pending is taken before the OK becomes the send's. */
	service();
	tx_busy = true;
	SIM_TXB = byte;
	hal_irq_restore(state);
	/* A parity error the card signals makes the line repeat the byte: the OK comes later. */
	for (;;) {
		int ret = take_overrun();
		uint64_t waited = hal_time_us() - start;

		if (ret == 0 && !tx_busy)
			return 0;
		if (ret != 0 || waited >= timeout_us) {
			tx_busy = false;
			return ret != 0 ? ret : -ETIMEDOUT;
		}
		wait_event((uint32_t)(timeout_us - waited));
	}
}

int hal_sim_receive(uint8_t *byte, uint32_t timeout_us) {
	uint64_t start = hal_time_us();

	/* A byte with a parity error isn't kept: the sender repeats it. */
	for (;;) {
		int ret = take_overrun();
		uint64_t waited = hal_time_us() - start;

		if (ret != 0)
			return ret;
		if (rx_out != rx_in) {
			*byte = rx[rx_out % RX_SIZE];
			rx_out++;
			return 0;
		}
		if (waited >= timeout_us)
			return -ETIMEDOUT;
		wait_event((uint32_t)(timeout_us - waited));
	}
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
	flush();
	SIM_CLC = (4u << MOD_CLC_RMC_SHIFT) | MOD_CLC_DISR;
}
