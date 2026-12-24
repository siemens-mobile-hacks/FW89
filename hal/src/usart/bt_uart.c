/* SPDX-License-Identifier: MIT */
/* EL71, E71, S75 and S68 TI BRF6150, doc/hw/bluetooth.md. USART0 remains the console. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#include <hal/bluetooth.h>
#include <hal/boot.h>
#include <hal/clk32.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/stm.h>
#include <pmb887x.h>
#include <peripheral/pmic/D1094XX.h>

static unsigned clk32_users;

/* CGU_CON2 is shared with the running clock's switches (hal_clock_run()). */
void hal_clk32_request(void) {
	hal_gpio_config(GPIO_DSPIN0, HAL_GPIO_OUT_ALT(1));
	hal_irqstate_t state = hal_irq_save();
	clk32_users++;
	CGU_CON2 |= CGU_CON2_CLK32K_EN;
	hal_irq_restore(state);
}

void hal_clk32_release(void) {
	hal_irqstate_t state = hal_irq_save();
	if (clk32_users > 0 && --clk32_users == 0)
		CGU_CON2 &= ~CGU_CON2_CLK32K_EN;
	hal_irq_restore(state);
}

#if FW89_IMAGE_HAS_EL71 || FW89_IMAGE_HAS_S75
#define BT_BAUD       115200u
#define FIFO_SIZE     8u
#define RX_SIZE       1024u
#define RESET_LOW     0x02u
#define RESET_HIGH    (RESET_LOW | D1094XX_OUTPORT_CONTROL_LEVEL)
#define STALL_US      250000u

static const uint8_t pins[] = {FW89_GPIO_BT_RX, FW89_GPIO_BT_TX, FW89_GPIO_BT_RTS, FW89_GPIO_BT_CTS};
static uint32_t saved[sizeof(pins)];
static bool active, clk32_held;
static uint8_t rx[RX_SIZE];
static unsigned head, tail;
static hal_sem_t wake, tx_done;
/* The single H4 writer owns the buffer until the final FIFO refill.
 * Access the cursor only from the ISR or with interrupts masked. */
static const uint8_t *tx_data;
static volatile size_t tx_left;
static bool tx_irq_ok;
static volatile unsigned wanted;
static int fault;
static uint32_t received, sent, fault_con, refills;
static bool kicked;

/* TI's HCILL (doc/hw/bluetooth.md, "Controller sleep"): single bytes between H4 packets. The
 * controller only sends them once the service has turned its sleep on. */
enum { SLEEP_IND = 0x30, SLEEP_ACK, WAKE_IND, WAKE_ACK };
enum { WAKE_LINE = 3, WAKE_TRIES = 3, WAKE_MS = 100, SETTLE_US = 300, FALSE_WAKE_US = 100000 };
static enum { AWAKE, ASLEEP, WAKING } peer;
static hal_sem_t peer_awake;
static struct {
	uint8_t type, header, length;
	uint16_t left;
	bool lost;
} h4;
static uint8_t reply_due;
static volatile bool writing;
static bool pin_armed, pin_woke;
static uint32_t peer_since, pin_received, baud_now;
static uint32_t peer_sleeps, peer_wakes, host_wakes, host_retries;

static void outport(char out[16]) {
	uint8_t v;
	int rc = hal_pmic_read(D1094XX_OUTPORT_CONTROL, &v);
	if (rc < 0)
		snprintf(out, 16, "err%d", rc);
	else
		snprintf(out, 16, "0x%02x", v);
}

void hal_bt_dump(const char *why) {
	char pmic[16];
	outport(pmic);
	hal_log(HAL_LOG_ERR, "bt: dump %s active=%d fault=%d fault_con=%08lx rx=%lu tx=%lu ring=%u outport=%s",
	        why, active, fault, (unsigned long)fault_con, (unsigned long)received,
	        (unsigned long)sent, head - tail, pmic);
	hal_log(HAL_LOG_ERR, "bt: controller state=%d sleeps=%lu wakes=%lu host_wakes=%lu retries=%lu due=%02x", peer,
	        (unsigned long)peer_sleeps, (unsigned long)peer_wakes, (unsigned long)host_wakes,
	        (unsigned long)host_retries, reply_due);
	hal_log(HAL_LOG_ERR, "bt: usart1 clc=%08lx id=%08lx con=%08lx bg=%08lx fdv=%08lx fstat=%08lx",
	        (unsigned long)USART_CLC(USART1), (unsigned long)USART_ID(USART1),
	        (unsigned long)USART_CON(USART1), (unsigned long)USART_BG(USART1),
	        (unsigned long)USART_FDV(USART1), (unsigned long)USART_FSTAT(USART1));
	hal_log(HAL_LOG_ERR, "bt: usart1 fccon=%08lx fcstat=%08lx imsc=%08lx ris=%08lx rxfcon=%08lx txfcon=%08lx",
	        (unsigned long)USART_FCCON(USART1), (unsigned long)USART_FCSTAT(USART1),
	        (unsigned long)USART_IMSC(USART1), (unsigned long)USART_RIS(USART1),
	        (unsigned long)USART_RXFCON(USART1), (unsigned long)USART_TXFCON(USART1));
	hal_log(HAL_LOG_ERR, "bt: cgu_con2=%08lx clk32 gpio%u=%08lx", (unsigned long)CGU_CON2,
	        GPIO_DSPIN0, (unsigned long)GPIO_PIN(GPIO_DSPIN0));
	hal_log(HAL_LOG_ERR, "bt: gpio rx%u=%08lx tx%u=%08lx rts%u=%08lx cts%u=%08lx",
	        FW89_GPIO_BT_RX, (unsigned long)GPIO_PIN(FW89_GPIO_BT_RX),
	        FW89_GPIO_BT_TX, (unsigned long)GPIO_PIN(FW89_GPIO_BT_TX),
	        FW89_GPIO_BT_RTS, (unsigned long)GPIO_PIN(FW89_GPIO_BT_RTS),
	        FW89_GPIO_BT_CTS, (unsigned long)GPIO_PIN(FW89_GPIO_BT_CTS));
}

static unsigned tx_level(void) {
	return (USART_FSTAT(USART1) & USART_FSTAT_TXFFL) >> USART_FSTAT_TXFFL_SHIFT;
}

/* IRQs masked, as all of the handshake below. Never inside a packet of ours: the end of the write
 * calls this again. */
static void send_reply(void) {
	if (!reply_due || writing)
		return;
	if (tx_level() >= FIFO_SIZE) {
		USART_IMSC(USART1) |= USART_IMSC_TX;
		return;
	}
	USART_TXB(USART1) = reply_due;
	peer_since = hal_stm_us();
	if (reply_due == SLEEP_ACK) {
		peer = ASLEEP;
		peer_sleeps++;
	} else {
		bool waited = peer == WAKING;
		peer = AWAKE;
		if (waited)
			hal_sem_post(&peer_awake);
	}
	reply_due = 0;
}

/* Follows the H4 packets in the stream. True for a handshake byte, which the reader never sees. After a
 * byte that starts no packet everything passes, and the service opens the port again. */
static bool handshake(uint8_t b) {
	if (h4.lost)
		return false;
	if (h4.header) {
		h4.header--;
		if (h4.type == 2 && h4.header == 1)
			h4.length = b;
		else if (!h4.header)
			h4.left = h4.type == 2 ? h4.length | b << 8 : b;
		return false;
	}
	if (h4.left) {
		h4.left--;
		return false;
	}
	if (b == SLEEP_IND || b == WAKE_IND) {
		if (b == WAKE_IND)
			peer_wakes++;
		reply_due = b + 1;
		send_reply();
		return true;
	}
	if (b == SLEEP_ACK || b == WAKE_ACK) {
		if (b == WAKE_ACK && peer == WAKING) {
			peer = AWAKE;
			hal_sem_post(&peer_awake);
		}
		return true;
	}
	h4.type = b;
	h4.header = b == 2 ? 4 : b == 3 ? 3 : b == 4 ? 2 : 0;
	h4.lost = !h4.header;
	if (!h4.lost) {
		if (peer == WAKING) /* it may skip the WAKE_ACK */
			hal_sem_post(&peer_awake);
		peer = AWAKE;
	}
	return false;
}

/* In the IRQ or with IRQs masked. Leave the FIFO occupied when the ring
 * fills. Deassert RTS at three bytes, leaving five slots in flight. */
static void drain(void) {
	if (USART_CON(USART1) & (USART_CON_OE | USART_CON_FE)) {
		fault_con = USART_CON(USART1);
		fault = -EIO;
		USART_IMSC(USART1) &= ~USART_IMSC_RX;
		return;
	}
	while (USART_FSTAT(USART1) & USART_FSTAT_RXFFL) {
		if (head - tail == RX_SIZE) {
			USART_IMSC(USART1) &= ~USART_IMSC_RX;
			return;
		}
		uint8_t b = (uint8_t)USART_RXB(USART1);
		received++;
		if (!handshake(b))
			rx[head++ % RX_SIZE] = b;
	}
}

static void refill(void) {
	unsigned used = tx_level();
	while (used++ < FIFO_SIZE && tx_left) {
		USART_TXB(USART1) = *tx_data++;
		tx_left--;
		sent++;
	}
}

static void transmit_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	USART_ICR(USART1) = USART_ICR_TX;
	if (tx_left) {
		refills++;
		refill();
		if (!tx_left) {
			USART_IMSC(USART1) &= ~USART_IMSC_TX;
			hal_sem_post(&tx_done);
		}
	} else if (reply_due && !writing) {
		USART_IMSC(USART1) &= ~USART_IMSC_TX;
		send_reply();
	}
}

static void receive_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	USART_ICR(USART1) = USART_ICR_RX;
	drain();
	if (wanted && (fault || head - tail >= wanted)) {
		wanted = 0;
		hal_sem_post(&wake);
	}
}

void hal_bt_wait(size_t count, unsigned timeout_ms) {
	if (!active || !count)
		return;
	hal_irqstate_t flags = hal_irq_save();
	if (count > RX_SIZE)
		count = RX_SIZE;
	bool wait = !fault && !kicked && head - tail < count;
	if (wait)
		wanted = count;
	kicked = false;
	hal_irq_restore(flags);
	if (wait) {
		hal_sem_timedwait(&wake, timeout_ms);
		flags = hal_irq_save();
		wanted = 0;
		kicked = false;
		hal_irq_restore(flags);
	}
}

void hal_bt_kick(void) {
	hal_irqstate_t flags = hal_irq_save();
	if (active) {
		kicked = true;
		if (wanted) {
			wanted = 0;
			hal_sem_post(&wake);
		}
	}
	hal_irq_restore(flags);
}

static void rx_pin(uint32_t input) {
	GPIO_PIN(FW89_GPIO_BT_RX) = input | GPIO_PS_ALT | GPIO_DIR_IN;
}

/* The only byte a sleeping controller starts with is WAKE_IND. Its first edge raised this and the
 * stopped USART missed the byte. */
static void wake_irq(unsigned int line, void *arg) {
	(void)arg;
	hal_exti_disable(line);
	if (!pin_armed)
		return;
	pin_armed = false;
	hal_udelay(12u * 1000000u / baud_now + 1u);
	rx_pin(GPIO_IS_ALT0);
	pin_woke = true;
	pin_received = received;
	peer_wakes++;
	reply_due = WAKE_ACK;
	send_reply();
}

bool hal_bt_sleep_enter(void) {
	if (!active)
		return true;
	uint32_t now = hal_stm_us();
	/* An edge without a packet after it was no wake-up: the controller still sleeps. */
	if (peer == AWAKE && pin_woke && received == pin_received && now - peer_since >= FALSE_WAKE_US)
		peer = ASLEEP;
	if (received != pin_received)
		pin_woke = false;
	if (peer != ASLEEP || reply_due || writing || tx_level() || now - peer_since < SETTLE_US ||
	        (USART_FSTAT(USART1) & USART_FSTAT_RXFFL))
		return false;
	rx_pin(GPIO_IS_ALT3);
	hal_exti_enable(WAKE_LINE);
	pin_armed = true;
	return true;
}

void hal_bt_sleep_exit(void) {
	/* Pending: the interrupt gives the pin back once the byte has passed. */
	if (!pin_armed || hal_exti_pending(WAKE_LINE))
		return;
	rx_pin(GPIO_IS_ALT0);
	if (hal_exti_pending(WAKE_LINE))
		return;
	hal_exti_disable(WAKE_LINE);
	pin_armed = false;
}

static void divider(uint32_t rate, uint32_t baud) {
	uint32_t div = rate / baud;
	uint32_t fdv = (uint32_t)(((uint64_t)baud * div * 512 + rate / 2) / rate);
	USART_BG(USART1) = div - 1;
	USART_FDV(USART1) = fdv & 511u;
}

int hal_bt_set_baud(uint32_t baud) {
	if (!active)
		return -ENODEV;
	uint32_t rate = hal_clock_fpi1_hz() / 16;
	if (baud < BT_BAUD || baud > rate)
		return -ERANGE;
	hal_irqstate_t flags = hal_irq_save();
	uint32_t con = USART_CON(USART1);
	int rc = fault;
	if (!rc && (head != tail || (USART_FSTAT(USART1) & (USART_FSTAT_RXFFL | USART_FSTAT_TXFFL))))
		rc = -EBUSY;
	if (!rc) {
		USART_CON(USART1) = con & ~USART_CON_CON_R;
		divider(rate, baud);
		baud_now = baud;
		USART_CON(USART1) = con;
	}
	hal_irq_restore(flags);
	return rc;
}

static void setup(uint32_t rate) {

	USART_CLC(USART1) = 1u << MOD_CLC_RMC_SHIFT;
	USART_IMSC(USART1) = 0;
	USART_CON(USART1) = 0;
	USART_WHBABCON(USART1) = USART_WHBABCON_CLRABEN;
	USART_ABCON(USART1) = 0;
	divider(rate, BT_BAUD);
	USART_RXFCON(USART1) = USART_RXFCON_RXFEN | USART_RXFCON_RXFFLU |
	                       (1u << USART_RXFCON_RXFITL_SHIFT);
	USART_TXFCON(USART1) = USART_TXFCON_TXFEN | USART_TXFCON_TXFFLU |
	                       (2u << USART_TXFCON_TXFITL_SHIFT);
	USART_FCCON(USART1) = USART_FCCON_CTSEN | USART_FCCON_RTSEN |
	                      (3u << USART_FCCON_RTS_TRIGGER_SHIFT);
	rx_pin(GPIO_IS_ALT0);
	GPIO_PIN(FW89_GPIO_BT_CTS) = GPIO_IS_ALT0 | GPIO_PS_ALT | GPIO_DIR_IN;
	GPIO_PIN(FW89_GPIO_BT_RTS) = GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_DIR_IN;
	/* The ordinary TXD pin is LIGHT_PWM3. BT_TX is IRDA_TX ALT2. */
	GPIO_PIN(FW89_GPIO_BT_TX) = GPIO_OS_ALT2 | GPIO_PS_ALT | GPIO_DIR_IN;
	USART_CON(USART1) = USART_CON_M_ASYNC_8BIT | USART_CON_STP_ONE | USART_CON_REN |
	                    USART_CON_FDE | USART_CON_FEN | USART_CON_OEN | USART_CON_CON_R;
	USART_WHBCON(USART1) = USART_WHBCON_SETREN | USART_WHBCON_CLROE | USART_WHBCON_CLRFE;
	USART_ICR(USART1) = 0xff;
}

void hal_bt_close(void) {
	if (!active)
		return;
	hal_log(HAL_LOG_INFO, "bt: close rx=%lu tx=%lu tx_refills=%lu sleeps=%lu wakes=%lu host_wakes=%lu retries=%lu",
	        (unsigned long)received, (unsigned long)sent, (unsigned long)refills,
	        (unsigned long)peer_sleeps, (unsigned long)peer_wakes, (unsigned long)host_wakes,
	        (unsigned long)host_retries);
	hal_irqstate_t flags = hal_irq_save();
	active = false;
	pin_armed = false;
	hal_irq_restore(flags);
	hal_exti_detach(WAKE_LINE);
	hal_irq_disable(VIC_USART1_RX_IRQ);
	hal_irq_disable(VIC_USART1_TX_IRQ);
	USART_IMSC(USART1) = 0;
	if (hal_pmic_write(D1094XX_OUTPORT_CONTROL, RESET_LOW) < 0)
		hal_log(HAL_LOG_ERR, "bt: controller reset failed");
	USART_FCCON(USART1) = 0;
	USART_CON(USART1) = 0;
	USART_CLC(USART1) = 0;
	for (unsigned i = 0; i < sizeof(pins); i++)
		GPIO_PIN(pins[i]) = saved[i];
	hal_sem_destroy(&wake);
	hal_sem_destroy(&tx_done);
	hal_sem_destroy(&peer_awake);
}

int hal_bt_open(void) {
	/* The BRF6150 is wired the same way on all four (doc/hw/bluetooth.md, "Connections"). */
	bool has = fw89_board_is(FW89_PHONE_EL71) || fw89_board_is(FW89_PHONE_E71) ||
	           fw89_board_is(FW89_PHONE_S75) || fw89_board_is(FW89_PHONE_S68);
	if (!has) {
		hal_log(HAL_LOG_ERR, "bt: open refused, board has no BRF6150");
		return -ENODEV;
	}
	if (active)
		return -EBUSY;
	char pmic[16];
	outport(pmic);
	uint32_t fpi1 = hal_clock_fpi1_hz(), rate = fpi1 / 16;
	hal_log(HAL_LOG_INFO, "bt: open fpi1=%lu rate=%lu div=%lu outport=%s",
	        (unsigned long)fpi1, (unsigned long)rate, (unsigned long)(rate / BT_BAUD), pmic);
	if (rate < BT_BAUD)
		return -ERANGE;
	int ret = hal_irq_attach(VIC_USART1_RX_IRQ, receive_irq, NULL);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "bt: irq attach %d", ret);
		return ret;
	}
	hal_irq_disable(VIC_USART1_RX_IRQ);
	hal_irq_disable(VIC_USART1_TX_IRQ);
	tx_irq_ok = hal_irq_attach(VIC_USART1_TX_IRQ, transmit_irq, NULL) == 0;
	ret = hal_exti_attach(WAKE_LINE, HAL_EXTI_FALLING, HAL_IRQ_PRIO_DEFAULT, wake_irq, NULL);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "bt: wake line attach %d", ret);
		return ret;
	}
	/* The BRF6150's slow clock. Stock enables it just before the reset pulse
	 * and never turns it off (doc/hw/bluetooth.md). */
	if (!clk32_held) {
		hal_clk32_request();
		clk32_held = true;
	}
	ret = hal_pmic_write(D1094XX_OUTPORT_CONTROL, RESET_LOW);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "bt: pmic outport 0x%02x write %d", RESET_LOW, ret);
		return ret;
	}
	hal_msleep(10);
	for (unsigned i = 0; i < sizeof(pins); i++)
		saved[i] = GPIO_PIN(pins[i]);
	hal_log(HAL_LOG_INFO, "bt: pins before rx=%08lx tx=%08lx rts=%08lx cts=%08lx",
	        (unsigned long)saved[0], (unsigned long)saved[1], (unsigned long)saved[2],
	        (unsigned long)saved[3]);
	setup(rate);
	head = tail = 0;
	fault = 0;
	fault_con = received = sent = refills = 0;
	peer = AWAKE;
	memset(&h4, 0, sizeof(h4));
	reply_due = 0;
	writing = pin_armed = pin_woke = kicked = false;
	peer_sleeps = peer_wakes = host_wakes = host_retries = pin_received = 0;
	baud_now = BT_BAUD;
	hal_sem_init(&peer_awake, 0);
	hal_sem_init(&wake, 0);
	hal_sem_init(&tx_done, 0);
	tx_left = 0;
	wanted = 0;
	active = true;
	uint32_t cts_low = USART_FCSTAT(USART1);
	ret = hal_pmic_write(D1094XX_OUTPORT_CONTROL, RESET_HIGH);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "bt: pmic outport 0x%02x write %d", RESET_HIGH, ret);
		hal_bt_dump("reset-release");
		hal_bt_close();
		return ret;
	}
	uint32_t start = hal_stm_us();
	hal_msleep(80);
	while (!(USART_FCSTAT(USART1) & USART_FCSTAT_CTS)) {
		if (hal_stm_us() - start >= STALL_US) {
			hal_log(HAL_LOG_ERR, "bt: no CTS %lu us after reset release (fcstat in reset %08lx)",
			        (unsigned long)(hal_stm_us() - start), (unsigned long)cts_low);
			hal_bt_dump("cts");
			hal_bt_close();
			return -ETIMEDOUT;
		}
		hal_msleep(1);
	}
	outport(pmic);
	hal_log(HAL_LOG_INFO, "bt: CTS after %lu us (fcstat in reset %08lx) fstat=%08lx outport=%s",
	        (unsigned long)(hal_stm_us() - start), (unsigned long)cts_low,
	        (unsigned long)USART_FSTAT(USART1), pmic);
	USART_IMSC(USART1) = USART_IMSC_RX;
	hal_irq_enable(VIC_USART1_RX_IRQ);
	if (tx_irq_ok)
		hal_irq_enable(VIC_USART1_TX_IRQ);
	else
		hal_log(HAL_LOG_WARN, "bt: tx irq unavailable, polling");
	return 0;
}

/* Claims the line for a packet, the controller awake. */
static int begin_write(void) {
	for (unsigned i = 0; ; i++) {
		hal_sem_timedwait(&peer_awake, 0); /* an answer that came after its timeout */
		hal_irqstate_t flags = hal_irq_save();
		bool ready = peer == AWAKE;
		if (ready) {
			writing = true;
		} else if (i < WAKE_TRIES) {
			peer = WAKING;
			host_wakes++;
			host_retries += i > 0;
			USART_TXB(USART1) = WAKE_IND;
		}
		hal_irq_restore(flags);
		if (ready)
			return 0;
		if (i == WAKE_TRIES) {
			hal_bt_dump("wake");
			return fault = -EIO;
		}
		hal_sem_timedwait(&peer_awake, WAKE_MS);
	}
}

static int write_packet(const uint8_t *data, size_t size, bool use_irq);

int hal_bt_write(const uint8_t *data, size_t size, bool use_irq) {
	if (!active)
		return -ENODEV;
	if (!data && size)
		return -EINVAL;
	int rc = begin_write();
	if (rc)
		return rc;
	rc = write_packet(data, size, use_irq);
	hal_irqstate_t flags = hal_irq_save();
	writing = false;
	send_reply();
	hal_irq_restore(flags);
	return rc;
}

static int write_packet(const uint8_t *data, size_t size, bool use_irq) {
	size_t i = 0;
	if (use_irq && size > FIFO_SIZE && tx_irq_ok) {
		hal_irqstate_t flags = hal_irq_save();
		tx_data = data;
		tx_left = size;
		USART_ICR(USART1) = USART_ICR_TX;
		refill();
		USART_IMSC(USART1) |= USART_IMSC_TX;
		hal_irq_restore(flags);
		/* Even the largest H4 fragment at reset speed takes only 31 ms.
		 * If TX interrupts stop, continue polling from the first unsent
		 * byte. Never replay a partial command or retain the caller's data. */
		bool woke = hal_sem_timedwait(&tx_done, 60);
		flags = hal_irq_save();
		USART_IMSC(USART1) &= ~USART_IMSC_TX;
		i = size - tx_left;
		tx_left = 0;
		tx_data = NULL;
		hal_irq_restore(flags);
		if (i == size) {
			if (!woke)
				hal_sem_timedwait(&tx_done, 0); /* completion raced the timeout */
			return 0;
		}
		tx_irq_ok = false;
		hal_log(HAL_LOG_WARN, "bt: tx irq stalled at %u/%u, polling", (unsigned)i, (unsigned)size);
	}
	for (; i < size; i++) {
		uint32_t start = hal_stm_us();
		while (tx_level() >= FIFO_SIZE) {
			if (hal_stm_us() - start >= STALL_US) {
				hal_log(HAL_LOG_ERR, "bt: tx stalled at byte %u of %u", (unsigned)i, (unsigned)size);
				hal_bt_dump("tx");
				return fault = -EIO;
			}
			hal_udelay(20);
		}
		USART_TXB(USART1) = data[i];
		sent++;
	}
	return 0;
}

int hal_bt_read(uint8_t *data, size_t size) {
	if (!active)
		return -ENODEV;
	if (!data && size)
		return -EINVAL;
	hal_irqstate_t flags = hal_irq_save();
	drain();
	int count = 0;
	if (fault) {
		count = fault;
	} else {
		while ((size_t)count < size && tail != head)
			data[count++] = rx[tail++ % RX_SIZE];
		if (head - tail < RX_SIZE)
			USART_IMSC(USART1) |= USART_IMSC_RX;
	}
	hal_irq_restore(flags);
	return count;
}

#else
void hal_bt_wait(size_t count, unsigned timeout_ms) {
	(void)count;
	(void)timeout_ms;
}

void hal_bt_kick(void) {
}

bool hal_bt_sleep_enter(void) {
	return true;
}

void hal_bt_sleep_exit(void) {
}

int hal_bt_set_baud(uint32_t baud) {
	(void)baud;
	return -ENODEV;
}

void hal_bt_dump(const char *why) {
	(void)why;
}

int hal_bt_open(void) {
	return -ENODEV;
}

void hal_bt_close(void) {
}

int hal_bt_write(const uint8_t *data, size_t size, bool use_irq) {
	(void)use_irq;
	(void)data;
	(void)size;
	return -ENODEV;
}

int hal_bt_read(uint8_t *data, size_t size) {
	(void)data;
	(void)size;
	return -ENODEV;
}
#endif
