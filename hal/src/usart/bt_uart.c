/* SPDX-License-Identifier: MIT */
/*
 * The Bluetooth controller on USART1, doc/hw/bluetooth.md: TI's BRF6150 on the EL71, E71, S75 and S68,
 * Infineon's BlueMoon on the SGOLD phones that have one. USART0 remains the console.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#endif
#include <hal/bluetooth.h>
#include <hal/boot.h>
#include <hal/capcom_edge.h>
#include <hal/clk32.h>
#include <hal/dma.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/sgold.h>
#include <hal/stm.h>
#include <pmb887x.h>
#include <peripheral/pmic/D1094XX.h>

#include "bluemoon_sleep.h"

#ifdef FW89_BOARD_CPU_PMB8875
#define BT_SGOLD 1
#define BT_HCILL 0
#else
#define BT_HCILL 1
#endif
#if FW89_IMAGE_HAS_EL71 || FW89_IMAGE_HAS_S75 || BT_SGOLD
#if BT_SGOLD
#define PIN_RX     GPIO_USART1_RXD
#define PIN_TX     GPIO_USART1_TXD
#define TX_ALT     GPIO_OS_ALT0
#define PIN_RTS    GPIO_USART1_RTS
#define PIN_CTS    GPIO_USART1_CTS
/* No SGOLD image has the DMA controller's driver: the interrupt sends everything. */
#define hal_dma_usart1_tx_take()      false
#define hal_dma_usart1_tx_give()      ((void)0)
#define hal_dma_reachable(data, size) false
#define PIN_WAKEUP GPIO_PIN41 /* I2S3_WA, to the BlueMoon; high wakes it */
#define PIN_CALL   GPIO_KP_IN6 /* the BlueMoon's, CAPCOM1's channel 4; its rising edge wakes the phone */
#define PIN_IRDA   GPIO_RF_STR1 /* the infrared module on the same wires; high switches it off */
#define TX_TRIGGER 1u
#define RX_BATCH   3u /* below the six bytes at which RTS stops the controller */
#else
/* The ordinary TXD pin is LIGHT_PWM3. BT_TX is IRDA_TX ALT2. */
#define PIN_RX     FW89_GPIO_BT_RX
#define PIN_TX     FW89_GPIO_BT_TX
#define TX_ALT     GPIO_OS_ALT2
#define PIN_RTS    FW89_GPIO_BT_RTS
#define PIN_CTS    FW89_GPIO_BT_CTS
#define TX_TRIGGER 2u /* a TX interrupt or DMA request comes at this level or below */
#endif
#define BT_BAUD       115200u
#define FIFO_SIZE     8u
#define RX_SIZE       1024u
#define RESET_LOW     0x02u
#define RESET_HIGH    (RESET_LOW | D1094XX_OUTPORT_CONTROL_LEVEL)
#define STALL_US      250000u
#define SLICE_MS      60u /* the largest frame takes 31 ms at 115200 */
#define DMA_CH        3
#define DMA_IRQ       VIC_DMAC_CH3_IRQ
#define DMA_MIN       64u /* shorter frames aren't worth the set-up */
#define DMA_PREFETCH  16u /* the channel's own FIFO */

static bool active, clk32_held;
static uint8_t rx[RX_SIZE];
static unsigned head, tail;
static hal_sem_t wake, tx_done;
/* The single H4 writer owns the buffer until the final FIFO refill.
 * Access the cursor only from the ISR or with interrupts masked. */
static const uint8_t *tx_data;
static volatile size_t tx_left;
static bool tx_irq_ok;
/* A failure clears dma_ok until the next open. dma_banned lasts until the phone restarts. */
static bool dma_ok, dma_banned, dma_seen;
static volatile bool dma_busy;
static uint32_t dma_frames;
static volatile unsigned wanted;
#if BT_SGOLD
static bool sound; /* the wait is for a packet of sound */
#endif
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

#if BT_SGOLD
/* The BlueMoon's own sleep (bluemoon_sleep.h). Its events never reach the reader, who sees an event
 * once it is whole: rx up to `visible`. All of it with interrupts masked. */
static struct moon moon;
static unsigned visible, event_start, event_size;
static uint8_t event_head[6], commands_due;
static uint32_t missed_calls;
static bool sleep_logged, give_up_logged, refusal_logged;
#define RX_END visible
#else
#define RX_END head
#endif

static int controller_run(bool run) {
#if BT_SGOLD
	return hal_sgold_pmic_bluetooth(run);
#else
	return hal_pmic_write(D1094XX_OUTPORT_CONTROL, run ? RESET_HIGH : RESET_LOW);
#endif
}

static void outport(char out[16]) {
	uint8_t v = 0;
#if BT_SGOLD
	int rc = -ENOTSUP;
#else
	int rc = hal_pmic_read(D1094XX_OUTPORT_CONTROL, &v);
#endif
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
#if BT_SGOLD
	hal_log(HAL_LOG_ERR, "bt: bluemoon state=%d sleeps=%lu calls=%lu wakes=%lu retries=%lu refusals=%lu due=%02x "
	        "stopped=%d wake=%08lx call=%08lx", moon.state, (unsigned long)moon.sleeps, (unsigned long)moon.calls,
	        (unsigned long)moon.wakes, (unsigned long)moon.retries, (unsigned long)moon.refusals, commands_due,
	        moon.stopped, (unsigned long)GPIO_PIN(PIN_WAKEUP), (unsigned long)GPIO_PIN(PIN_CALL));
#endif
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
	        PIN_RX, (unsigned long)GPIO_PIN(PIN_RX),
	        PIN_TX, (unsigned long)GPIO_PIN(PIN_TX),
	        PIN_RTS, (unsigned long)GPIO_PIN(PIN_RTS),
	        PIN_CTS, (unsigned long)GPIO_PIN(PIN_CTS));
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
	if (BT_HCILL && (b == SLEEP_IND || b == WAKE_IND)) {
		if (b == WAKE_IND)
			peer_wakes++;
		reply_due = b + 1;
		send_reply();
		return true;
	}
	if (BT_HCILL && (b == SLEEP_ACK || b == WAKE_ACK)) {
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

#if BT_SGOLD
static void act(unsigned actions);

/* After handshake() and the ring have taken it. */
static void follow_event(uint8_t b) {
	if (h4.type != 4 || h4.lost) {
		visible = head;
		return;
	}
	if (h4.header == 2) {
		event_start = head - 1;
		event_size = 0;
		return;
	}
	if (event_size < sizeof(event_head))
		event_head[event_size] = b;
	event_size++;
	if (h4.header || h4.left)
		return;
	unsigned actions;
	if (moon_event(&moon, event_head, event_size < sizeof(event_head) ? event_size : sizeof(event_head),
	            hal_stm_us(), &actions))
		head = event_start;
	else
		moon_traffic(&moon, hal_stm_us());
	visible = head;
	act(actions);
}
#endif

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
		if (!handshake(b)) {
			rx[head++ % RX_SIZE] = b;
#if BT_SGOLD
			follow_event(b);
#endif
		}
	}
}

#if BT_SGOLD
/* The stock takes a byte an interrupt, which is more than the ARM can do beside the decoder of a
 * sender's sound. While a reader waits for the rest of such a packet they come three at a time, and
 * the last ones singly again. In the IRQ or with IRQs masked. */
static void batch(void) {
	size_t have = RX_END - tail;
	uint32_t level = sound && wanted > have && wanted - have >= RX_BATCH ? RX_BATCH : 1;
	uint32_t con = USART_RXFCON(USART1);
	if ((con & USART_RXFCON_RXFITL) >> USART_RXFCON_RXFITL_SHIFT == level)
		return;
	USART_RXFCON(USART1) = USART_RXFCON_RXFEN | (level << USART_RXFCON_RXFITL_SHIFT);
	/* What came under the higher level raises no interrupt under the lower one. */
	if (level == 1)
		drain();
}
#endif

static void refill(void) {
	unsigned used = tx_level();
	while (used++ < FIFO_SIZE && tx_left) {
		USART_TXB(USART1) = *tx_data++;
		tx_left--;
		sent++;
	}
}

#if BT_SGOLD
static void flush_fifos(void) {
	USART_RXFCON(USART1) = USART_RXFCON_RXFEN | USART_RXFCON_RXFFLU | (1u << USART_RXFCON_RXFITL_SHIFT);
	USART_TXFCON(USART1) = USART_TXFCON_TXFEN | USART_TXFCON_TXFFLU |
	                       (TX_TRIGGER << USART_TXFCON_TXFITL_SHIFT);
}

/* The stocks' usart1_suspend() (doc/hw/bluetooth-stock.md, "BlueMoon sleep", 6), register for
 * register. CLC stays, and with FCCON the RTS. */
static struct {
	uint32_t imsc, con, abcon, fccon, bg, fdv;
} stopped_uart;

static void uart_stop(void) {
	stopped_uart.imsc = USART_IMSC(USART1);
	USART_IMSC(USART1) = 0;
	stopped_uart.con = USART_CON(USART1) & ~(USART_CON_PEN | USART_CON_FEN | USART_CON_OEN);
	stopped_uart.abcon = USART_ABCON(USART1);
	stopped_uart.fccon = USART_FCCON(USART1);
	stopped_uart.bg = USART_BG(USART1);
	stopped_uart.fdv = USART_FDV(USART1);
	USART_BG(USART1) = 0;
	USART_FDV(USART1) = 0;
	flush_fifos();
	USART_ICR(USART1) = UINT32_MAX;
}

static void uart_start(void) {
	USART_CON(USART1) |= stopped_uart.con;
	USART_ABCON(USART1) = stopped_uart.abcon;
	USART_FCCON(USART1) = stopped_uart.fccon;
	USART_BG(USART1) = stopped_uart.bg;
	USART_FDV(USART1) = stopped_uart.fdv;
	flush_fifos();
	USART_ICR(USART1) = UINT32_MAX;
	USART_WHBCON(USART1) = USART_WHBCON_CLROE; /* FW89's own check, not the stocks' */
	USART_IMSC(USART1) = stopped_uart.imsc | USART_IMSC_RX;
}

/* Never inside a packet of ours, as send_reply(). */
static void send_commands(void) {
	static const struct {
		uint8_t action, size, bytes[5];
	} commands[] = {{MOON_PREPARE, 5, {1, 0x07, 0xfc, 1, 1}}, {MOON_ENTER, 4, {1, 0x0b, 0xfc, 0}},
	        {MOON_LEAVE, 4, {1, 0x0c, 0xfc, 0}}};
	if (!commands_due || writing)
		return;
	for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
		if (!(commands_due & commands[i].action))
			continue;
		if (tx_level() + commands[i].size > FIFO_SIZE) {
			USART_IMSC(USART1) |= USART_IMSC_TX;
			return;
		}
		for (unsigned k = 0; k < commands[i].size; k++)
			USART_TXB(USART1) = commands[i].bytes[k];
		commands_due &= ~commands[i].action;
	}
}

static void act(unsigned actions) {
	if (actions & MOON_START)
		uart_start();
	if (actions & (MOON_LINE_HIGH | MOON_LINE_LOW))
		GPIO_PIN(PIN_WAKEUP) = GPIO_PS_MANUAL | GPIO_DIR_OUT | (actions & MOON_LINE_HIGH ? GPIO_DATA_HIGH : 0);
	if (actions & MOON_LEAVE)
		commands_due = 0;
	commands_due |= actions & (MOON_PREPARE | MOON_ENTER | MOON_LEAVE);
	send_commands();
	if (actions & MOON_STOP)
		uart_stop();
	if (actions & MOON_READY) {
		hal_sem_post(&peer_awake);
		if (wanted) {
			wanted = 0;
			hal_sem_post(&wake);
		}
	}
}

static const struct hal_capcom_line call_line = {.unit = 1, .channel = 4};

static void call_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	hal_capcom_edge(call_line, HAL_EXTI_RISING);
	hal_irqstate_t flags = hal_irq_save();
	if (active)
		act(moon_call(&moon, hal_stm_us()));
	hal_irq_restore(flags);
}

static bool called(void) {
	return GPIO_PIN(PIN_CALL) & GPIO_DATA_HIGH;
}

/* IRQs masked. What is due, and with rest a step towards the sleep; the time until the next. */
static unsigned moon_step(bool rest, unsigned timeout_ms) {
	static uint32_t high_since;
	uint32_t t = hal_stm_us();
	unsigned actions = moon_poll(&moon, t);
	if (actions & MOON_FAILED)
		fault = -EIO;
	else if (rest && !actions && visible == tail && head == tail && !h4.header && !h4.left)
		actions |= moon_rest(&moon, t);
	/* A line that stays high was a call whose edge got lost. */
	if (moon.state != MOON_ASLEEP || !called()) {
		high_since = t;
	} else if (t - high_since >= FALSE_WAKE_US) {
		missed_calls++;
		actions |= moon_call(&moon, t);
	}
	act(actions);
	uint32_t left = moon_left(&moon, t, rest);
	return left == UINT32_MAX || left / 1000u >= timeout_ms ? timeout_ms : left / 1000u + 1u;
}

/* What a tester's log has to show, each once an open. */
static void moon_log(void) {
	if (moon.sleeps && !sleep_logged) {
		sleep_logged = true;
		hal_log(HAL_LOG_INFO, "bt: controller asleep, usart1 stopped");
	}
	if (moon.refusals && !refusal_logged) {
		refusal_logged = true;
		hal_log(HAL_LOG_WARN, "bt: controller refused its sleep, status=%02x", moon.refused);
	}
	if (moon.given_up && !give_up_logged) {
		give_up_logged = true;
		hal_log(HAL_LOG_WARN, "bt: no answer to a sleep command: awake until Bluetooth starts again");
		hal_bt_dump("sleep");
	}
}
#endif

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
#if BT_SGOLD
	} else if (commands_due && !writing) {
		USART_IMSC(USART1) &= ~USART_IMSC_TX;
		send_commands();
#endif
	}
}

static uint32_t dma_left(void) {
	return DMAC_CH_CONTROL(DMA_CH) & DMAC_CH_CONTROL_TRANSFER_SIZE;
}

/* IRQs masked. */
static void dma_release(void) {
	DMAC_TC_CLEAR = BIT(DMA_CH);
	DMAC_ERR_CLEAR = BIT(DMA_CH);
	dma_busy = false;
	hal_dma_usart1_tx_give();
}

static void dma_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	if (!dma_busy || !(DMAC_RAW_TC_STATUS & BIT(DMA_CH))) {
		DMAC_TC_CLEAR = BIT(DMA_CH);
		return;
	}
	USART_DMAE(USART1) = 0;
	dma_release();
	hal_sem_post(&tx_done);
}

static void receive_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	USART_ICR(USART1) = USART_ICR_RX;
	drain();
#if BT_SGOLD
	batch();
#endif
	if (wanted && (fault || RX_END - tail >= wanted)) {
		wanted = 0;
		hal_sem_post(&wake);
	}
}

static void wait_for(size_t count, unsigned timeout_ms, bool rest) {
	if (!active || !count)
		return;
	hal_irqstate_t flags = hal_irq_save();
#if BT_SGOLD
	timeout_ms = moon_step(rest, timeout_ms);
#else
	(void)rest;
#endif
	if (count > RX_SIZE)
		count = RX_SIZE;
	bool wait = !fault && !kicked && RX_END - tail < count;
	if (wait) {
		wanted = count;
#if BT_SGOLD
		batch();
#endif
	}
	kicked = false;
	hal_irq_restore(flags);
	if (wait) {
		hal_sem_timedwait(&wake, timeout_ms);
		flags = hal_irq_save();
		wanted = 0;
		kicked = false;
#if BT_SGOLD
		batch();
#endif
		hal_irq_restore(flags);
	}
#if BT_SGOLD
	moon_log();
#endif
}

void hal_bt_wait(size_t count, unsigned timeout_ms) {
	wait_for(count, timeout_ms, false);
}

void hal_bt_wait_idle(size_t count, unsigned timeout_ms) {
	wait_for(count, timeout_ms, true);
}

void hal_bt_wait_sound(size_t count, unsigned timeout_ms) {
#if BT_SGOLD
	sound = true;
#endif
	wait_for(count, timeout_ms, false);
#if BT_SGOLD
	sound = false;
#endif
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

#if BT_SGOLD
/* The controller's edge on PIN_CALL wakes the phone, and call_irq() does the rest. */
bool hal_bt_sleep_enter(void) {
	return !active || (moon.state == MOON_ASLEEP && !commands_due && !called());
}

void hal_bt_sleep_exit(void) {
}
#else
static void rx_pin(uint32_t input) {
	GPIO_PIN(PIN_RX) = input | GPIO_PS_ALT | GPIO_DIR_IN;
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
#endif

#if BT_SGOLD
/* The stocks' own settings at 26 MHz (S66 v34 A847C36C, doc/hw/bluetooth-stock.md). */
#define USART1_HZ 26000000u
static const struct {
	uint32_t baud;
	uint16_t bg, fdv;
} rates[] = {{115200, 9, 0x16b}, {230400, 4, 0x16b}, {460800, 2, 0x1b3}};

static bool set_rate(uint32_t baud) {
	for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
		if (rates[i].baud == baud) {
			USART_BG(USART1) = rates[i].bg;
			USART_FDV(USART1) = rates[i].fdv;
			return true;
		}
	return false;
}

static bool clock_fits(void) {
	return hal_clock_fpi1_hz() == 2 * USART1_HZ;
}
#else
static bool clock_fits(void) {
	return hal_clock_fpi1_hz() / 16 >= BT_BAUD;
}

static bool set_rate(uint32_t baud) {
	uint32_t rate = hal_clock_fpi1_hz() / 16;
	if (baud < BT_BAUD || baud > rate)
		return false;
	uint32_t con = USART_CON(USART1);
	uint32_t div = rate / baud;
	USART_CON(USART1) = con & ~USART_CON_CON_R;
	USART_BG(USART1) = div - 1;
	USART_FDV(USART1) = (uint32_t)(((uint64_t)baud * div * 512 + rate / 2) / rate) & 511u;
	USART_CON(USART1) = con;
	return true;
}
#endif

int hal_bt_set_baud(uint32_t baud) {
	if (!active)
		return -ENODEV;
	hal_irqstate_t flags = hal_irq_save();
	int rc = fault;
	if (!rc && (head != tail || (USART_FSTAT(USART1) & (USART_FSTAT_RXFFL | USART_FSTAT_TXFFL))))
		rc = -EBUSY;
	if (!rc && !set_rate(baud))
		rc = -ERANGE;
	if (!rc)
		baud_now = baud;
	hal_irq_restore(flags);
	return rc;
}

#if BT_SGOLD
/* Every write and its place as the stocks of all six phones, doc/hw/bluetooth-stock.md, "BlueMoon
 * start"; tools/re/stock_bluetooth.py compares them. CON alone has the overrun check in addition. */
static void setup(void) {
	USART_CLC(USART1) = 2u << MOD_CLC_RMC_SHIFT;
	GPIO_PIN(PIN_RX) = GPIO_IS_ALT0 | GPIO_PS_ALT | GPIO_DATA_HIGH;
	GPIO_PIN(PIN_TX) = GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_DATA_HIGH;
	GPIO_PIN(PIN_CTS) = GPIO_IS_ALT0 | GPIO_PS_ALT | GPIO_DATA_HIGH;
	GPIO_PIN(PIN_RTS) = GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_DATA_HIGH;
	GPIO_PIN(PIN_IRDA) = GPIO_OS_ALT0 | GPIO_PS_MANUAL | GPIO_DATA_HIGH | GPIO_DIR_OUT | GPIO_PDPU_PULLDOWN;
	USART_IMSC(USART1) = 0;
	USART_WHBCON(USART1) = USART_WHBCON_SETREN;
	USART_CON(USART1) = USART_CON_M_ASYNC_8BIT | USART_CON_STP_ONE | USART_CON_FDE | USART_CON_OEN |
	                    USART_CON_CON_R;
	USART_ICR(USART1) = UINT32_MAX;
	flush_fifos();
	set_rate(BT_BAUD);
	USART_FCCON(USART1) = (6u << USART_FCCON_RTS_TRIGGER_SHIFT) | USART_FCCON_RTS | USART_FCCON_CTSEN |
	                      USART_FCCON_RTSEN;
	GPIO_PIN(PIN_CALL) = GPIO_IS_ALT2;
	hal_capcom_edge(call_line, HAL_EXTI_RISING);
	GPIO_PIN(PIN_WAKEUP) = GPIO_PS_MANUAL | GPIO_DIR_OUT;
}

static void teardown(void) {
	hal_clk32_release();
	clk32_held = false;
	USART_IMSC(USART1) = 0;
	USART_CON(USART1) = 0;
	USART_WHBCON(USART1) = USART_WHBCON_CLRREN | USART_WHBCON_CLRPE | USART_WHBCON_CLRFE | USART_WHBCON_CLROE;
	USART_FCCON(USART1) = 0;
	flush_fifos();
	USART_ICR(USART1) = UINT32_MAX;
	GPIO_PIN(PIN_IRDA) = GPIO_PS_MANUAL | GPIO_DATA_HIGH | GPIO_DIR_OUT;
	USART_CLC(USART1) = 0;
	if (controller_run(false) < 0)
		hal_log(HAL_LOG_ERR, "bt: controller reset failed");
	hal_capcom_edge(call_line, HAL_EXTI_OFF);
	GPIO_PIN(PIN_CALL) = GPIO_PS_MANUAL | GPIO_DIR_OUT;
	GPIO_PIN(PIN_WAKEUP) = GPIO_PS_MANUAL | GPIO_DIR_OUT;
}
#else
static const uint8_t pins[] = {PIN_RX, PIN_TX, PIN_RTS, PIN_CTS};
static uint32_t saved[sizeof(pins)];

static void setup(void) {
	USART_CLC(USART1) = 1u << MOD_CLC_RMC_SHIFT;
	USART_IMSC(USART1) = 0;
	USART_CON(USART1) = 0;
	USART_WHBABCON(USART1) = USART_WHBABCON_CLRABEN;
	USART_ABCON(USART1) = 0;
	set_rate(BT_BAUD);
	USART_RXFCON(USART1) = USART_RXFCON_RXFEN | USART_RXFCON_RXFFLU |
	                       (1u << USART_RXFCON_RXFITL_SHIFT);
	USART_TXFCON(USART1) = USART_TXFCON_TXFEN | USART_TXFCON_TXFFLU |
	                       (TX_TRIGGER << USART_TXFCON_TXFITL_SHIFT);
	USART_FCCON(USART1) = USART_FCCON_CTSEN | USART_FCCON_RTSEN |
	                      (3u << USART_FCCON_RTS_TRIGGER_SHIFT);
	rx_pin(GPIO_IS_ALT0);
	GPIO_PIN(PIN_CTS) = GPIO_IS_ALT0 | GPIO_PS_ALT | GPIO_DIR_IN;
	GPIO_PIN(PIN_RTS) = GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_DIR_IN;
	GPIO_PIN(PIN_TX) = TX_ALT | GPIO_PS_ALT | GPIO_DIR_IN;
	USART_CON(USART1) = USART_CON_M_ASYNC_8BIT | USART_CON_STP_ONE | USART_CON_REN |
	                    USART_CON_FDE | USART_CON_FEN | USART_CON_OEN | USART_CON_CON_R;
	USART_WHBCON(USART1) = USART_WHBCON_SETREN | USART_WHBCON_CLROE | USART_WHBCON_CLRFE;
	USART_ICR(USART1) = 0xff;
}

static void teardown(void) {
	USART_IMSC(USART1) = 0;
	if (controller_run(false) < 0)
		hal_log(HAL_LOG_ERR, "bt: controller reset failed");
	USART_FCCON(USART1) = 0;
	USART_CON(USART1) = 0;
	USART_CLC(USART1) = 0;
	for (unsigned i = 0; i < sizeof(pins); i++)
		GPIO_PIN(pins[i]) = saved[i];
}
#endif

void hal_bt_close(void) {
	if (!active)
		return;
	hal_log(HAL_LOG_INFO,
	        "bt: close rx=%lu tx=%lu tx_refills=%lu tx_dma=%lu sleeps=%lu wakes=%lu host_wakes=%lu "
	        "retries=%lu",
	        (unsigned long)received, (unsigned long)sent, (unsigned long)refills,
	        (unsigned long)dma_frames, (unsigned long)peer_sleeps, (unsigned long)peer_wakes,
	        (unsigned long)host_wakes, (unsigned long)host_retries);
#if BT_SGOLD
	hal_log(HAL_LOG_INFO, "bt: controller slept=%lu called=%lu missed=%lu woken=%lu retries=%lu refusals=%lu",
	        (unsigned long)moon.sleeps, (unsigned long)moon.calls, (unsigned long)missed_calls,
	        (unsigned long)moon.wakes, (unsigned long)moon.retries, (unsigned long)moon.refusals);
#endif
	hal_irqstate_t flags = hal_irq_save();
	active = false;
	pin_armed = false;
	hal_irq_restore(flags);
	if (BT_HCILL)
		hal_exti_detach(WAKE_LINE);
	hal_irq_disable(VIC_USART1_RX_IRQ);
	hal_irq_disable(VIC_USART1_TX_IRQ);
	hal_irq_disable(DMA_IRQ);
	teardown();
	hal_sem_destroy(&wake);
	hal_sem_destroy(&tx_done);
	hal_sem_destroy(&peer_awake);
}

#if BT_SGOLD
static void dma_open(void) {
	(void)dma_irq;
	dma_ok = false;
}
#else
/* The set-up of the bsp's unit/usart/usart.c, run on real phones: byte-wide single transfers on
 * AHB1. TransferSize then counts the bytes USART1 has taken (doc/hw/dma.md). */
static void dma_open(void) {
	dma_ok = tx_irq_ok && !dma_banned && !(DMAC_EN_CHAN & BIT(DMA_CH)) &&
	         hal_irq_attach(DMA_IRQ, dma_irq, NULL) == 0;
	if (!dma_ok) {
		hal_log(HAL_LOG_WARN, "bt: tx without dma");
		return;
	}
	USART_DMAE(USART1) = 0;
	DMAC_CONFIG |= DMAC_CONFIG_ENABLE;
	DMAC_CH_CONFIG(DMA_CH) = 0;
	DMAC_TC_CLEAR = BIT(DMA_CH);
	DMAC_ERR_CLEAR = BIT(DMA_CH);
	hal_irq_set_prio(DMA_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_irq_enable(DMA_IRQ);
}
#endif

#if BT_SGOLD
/* The stock holds the reset for three of its ticks of 4.615 ms: 11 ms were measured. */
#define RESET_MS 14u

static int hold_controller(void) {
	setup();
	int ret = controller_run(false);
	if (ret < 0) {
		teardown();
		return ret;
	}
	hal_msleep(RESET_MS);
	return 0;
}

/* The BlueMoon greets by itself, and the service waits for that as the stock does: no wait for CTS. */
static int release_controller(void) {
	int ret = controller_run(true);
	if (ret < 0)
		return ret;
	/* What the open line of a controller in reset gave; the stock skips it byte by byte. */
	uint32_t noise = (USART_FSTAT(USART1) & USART_FSTAT_RXFFL) >> USART_FSTAT_RXFFL_SHIFT;
	USART_RXFCON(USART1) = USART_RXFCON_RXFEN | USART_RXFCON_RXFFLU | (1u << USART_RXFCON_RXFITL_SHIFT);
	USART_WHBCON(USART1) = USART_WHBCON_CLROE;
	hal_log(HAL_LOG_INFO, "bt: reset released, noise=%lu fcstat=%08lx clk32=%08lx wake=%08lx",
	        (unsigned long)noise, (unsigned long)USART_FCSTAT(USART1),
	        (unsigned long)GPIO_PIN(GPIO_DSPIN0), (unsigned long)GPIO_PIN(PIN_WAKEUP));
	return 0;
}
#else
static int hold_controller(void) {
	int ret = controller_run(false);
	if (ret < 0)
		return ret;
	hal_msleep(10);
	for (unsigned i = 0; i < sizeof(pins); i++)
		saved[i] = GPIO_PIN(pins[i]);
	hal_log(HAL_LOG_INFO, "bt: pins before rx=%08lx tx=%08lx rts=%08lx cts=%08lx",
	        (unsigned long)saved[0], (unsigned long)saved[1], (unsigned long)saved[2],
	        (unsigned long)saved[3]);
	setup();
	return 0;
}

static int release_controller(void) {
	uint32_t cts_low = USART_FCSTAT(USART1);
	int ret = controller_run(true);
	if (ret < 0)
		return ret;
	uint32_t start = hal_stm_us();
	hal_msleep(80);
	while (!(USART_FCSTAT(USART1) & USART_FCSTAT_CTS)) {
		if (hal_stm_us() - start >= STALL_US) {
			hal_log(HAL_LOG_ERR, "bt: no CTS %lu us after reset release (fcstat in reset %08lx)",
			        (unsigned long)(hal_stm_us() - start), (unsigned long)cts_low);
			return -ETIMEDOUT;
		}
		hal_msleep(1);
	}
	char pmic[16];
	outport(pmic);
	hal_log(HAL_LOG_INFO, "bt: CTS after %lu us (fcstat in reset %08lx) fstat=%08lx outport=%s",
	        (unsigned long)(hal_stm_us() - start), (unsigned long)cts_low,
	        (unsigned long)USART_FSTAT(USART1), pmic);
	return 0;
}
#endif

int hal_bt_open(void) {
	if (fw89_board()->bluetooth == FW89_BT_NONE) {
		hal_log(HAL_LOG_ERR, "bt: open refused, the board has no controller");
		return -ENODEV;
	}
	if (active)
		return -EBUSY;
	char pmic[16];
	outport(pmic);
	uint32_t fpi1 = hal_clock_fpi1_hz(), rate = fpi1 / 16;
	hal_log(HAL_LOG_INFO, "bt: open fpi1=%lu rate=%lu div=%lu outport=%s",
	        (unsigned long)fpi1, (unsigned long)rate, (unsigned long)(rate / BT_BAUD), pmic);
	if (!clock_fits())
		return -ERANGE;
	int ret = hal_irq_attach(VIC_USART1_RX_IRQ, receive_irq, NULL);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "bt: irq attach %d", ret);
		return ret;
	}
	hal_irq_disable(VIC_USART1_RX_IRQ);
	hal_irq_disable(VIC_USART1_TX_IRQ);
	tx_irq_ok = hal_irq_attach(VIC_USART1_TX_IRQ, transmit_irq, NULL) == 0;
#if BT_SGOLD
	ret = hal_capcom_edge_attach(call_line, call_irq, NULL);
#else
	ret = hal_exti_attach(WAKE_LINE, HAL_EXTI_FALLING, HAL_IRQ_PRIO_DEFAULT, wake_irq, NULL);
#endif
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "bt: wake line attach %d", ret);
		return ret;
	}
	/* The controller's slow clock. The SGOLD2 stocks enable it just before the reset pulse
	 * and never turn it off (doc/hw/bluetooth.md); teardown() does on SGOLD, as its stocks do. */
	if (!clk32_held) {
		hal_clk32_request();
		clk32_held = true;
	}
	ret = hold_controller();
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "bt: pmic outport 0x%02x write %d", RESET_LOW, ret);
		return ret;
	}
	head = tail = 0;
	fault = 0;
	fault_con = received = sent = refills = dma_frames = 0;
	dma_seen = false;
	peer = AWAKE;
	memset(&h4, 0, sizeof(h4));
	reply_due = 0;
	writing = pin_armed = pin_woke = kicked = false;
	peer_sleeps = peer_wakes = host_wakes = host_retries = pin_received = 0;
	baud_now = BT_BAUD;
#if BT_SGOLD
	moon_reset(&moon, fw89_board()->bluetooth_wake_us, fw89_board()->bluetooth_wake_flag, hal_stm_us());
	visible = event_size = missed_calls = commands_due = 0;
	sleep_logged = give_up_logged = refusal_logged = false;
#endif
	hal_sem_init(&peer_awake, 0);
	hal_sem_init(&wake, 0);
	hal_sem_init(&tx_done, 0);
	tx_left = 0;
	wanted = 0;
	active = true;
	ret = release_controller();
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "bt: controller start %d", ret);
		hal_bt_dump("start");
		hal_bt_close();
		return ret;
	}
	USART_IMSC(USART1) = USART_IMSC_RX;
	hal_irq_enable(VIC_USART1_RX_IRQ);
	if (tx_irq_ok)
		hal_irq_enable(VIC_USART1_TX_IRQ);
	else
		hal_log(HAL_LOG_WARN, "bt: tx irq unavailable, polling");
	dma_open();
	return 0;
}

#if BT_SGOLD
/* Claims the line for a packet, the controller awake. */
static int begin_write(void) {
	for (;;) {
		hal_sem_timedwait(&peer_awake, 0); /* an answer that came after its timeout */
		hal_irqstate_t flags = hal_irq_save();
		uint32_t t = hal_stm_us();
		unsigned actions = moon_poll(&moon, t);
		bool failed = actions & MOON_FAILED;
		bool ready = !failed && moon_write(&moon, t, &actions);
		act(actions);
		if (ready)
			writing = true;
		uint32_t left = moon_left(&moon, t, false);
		hal_irq_restore(flags);
		if (ready)
			return 0;
		if (failed) {
			hal_bt_dump("wake");
			return fault = -EIO;
		}
		hal_sem_timedwait(&peer_awake, left / 1000u + 1u);
	}
}
#else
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
#endif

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
#if BT_SGOLD
	moon_traffic(&moon, hal_stm_us());
	send_commands();
#endif
	hal_irq_restore(flags);
	return rc;
}

static int stalled(size_t at, size_t size) {
	hal_log(HAL_LOG_ERR, "bt: tx stalled at byte %u of %u", (unsigned)at, (unsigned)size);
	hal_bt_dump("tx");
	return fault = -EIO;
}

static size_t unsent(bool dma) {
	return dma ? dma_left() : tx_left;
}

/* Until the interrupt has finished the frame. The controller may hold CTS off for up to STALL_US.
 * False: that has passed, or nothing moves although CTS is on. */
static bool wait_sent(bool dma) {
	uint32_t since = hal_stm_us();
	size_t left = unsent(dma);
	while (!hal_sem_timedwait(&tx_done, SLICE_MS)) {
		bool cts = USART_FCSTAT(USART1) & USART_FCSTAT_CTS;
		if (cts) /* it may have come just now */
			hal_msleep(1);
		size_t n = unsent(dma);
		uint32_t t = hal_stm_us();
		if (n == left && (cts || t - since >= STALL_US))
			return false;
		if (n != left)
			since = t;
		left = n;
	}
	return true;
}

/* False: the card has the request line, or the FIFO has no room for a request left over. */
static bool dma_start(const uint8_t *data, size_t size) {
	hal_dcache_clean(data, size);
	hal_irqstate_t flags = hal_irq_save();
	bool ok = tx_level() <= FIFO_SIZE / 2 && hal_dma_usart1_tx_take();
	if (ok) {
		dma_busy = true;
		DMAC_TC_CLEAR = BIT(DMA_CH);
		DMAC_ERR_CLEAR = BIT(DMA_CH);
		DMAC_CH_SRC_ADDR(DMA_CH) = (uint32_t)(uintptr_t)data;
		DMAC_CH_DST_ADDR(DMA_CH) = (uint32_t)(uintptr_t)&USART_TXB(USART1);
		DMAC_CH_LLI(DMA_CH) = 0;
		DMAC_CH_CONTROL(DMA_CH) = size | DMAC_CH_CONTROL_SB_SIZE_SZ_1 |
		                          DMAC_CH_CONTROL_DB_SIZE_SZ_1 | DMAC_CH_CONTROL_S_WIDTH_BYTE |
		                          DMAC_CH_CONTROL_D_WIDTH_BYTE | DMAC_CH_CONTROL_S_AHB1 |
		                          USART1_DMA_TX_AHB | DMAC_CH_CONTROL_SI | DMAC_CH_CONTROL_I;
		DMAC_CH_CONFIG(DMA_CH) = (USART1_DMA_TX_REQUEST << DMAC_CH_CONFIG_DST_PERIPH_SHIFT) |
		                         DMAC_CH_CONFIG_FLOW_CTRL_MEM2PER | DMAC_CH_CONFIG_INT_MASK_ERR |
		                         DMAC_CH_CONFIG_INT_MASK_TC | DMAC_CH_CONFIG_ENABLE;
		USART_DMAE(USART1) = USART_DMAE_TX;
	}
	hal_irq_restore(flags);
	return ok;
}

/* The bytes USART1 has taken, or -EIO if the channel's registers don't agree about them. */
static int dma_stop(const uint8_t *data, size_t size) {
	hal_irqstate_t flags = hal_irq_save();
	if (!dma_busy) { /* completion raced the timeout */
		hal_irq_restore(flags);
		hal_sem_timedwait(&tx_done, 0);
		return (int)size;
	}
	USART_DMAE(USART1) = 0;
	hal_udelay(2); /* a request already taken ends */
	uint32_t before = dma_left(), config = DMAC_CH_CONFIG(DMA_CH), error = DMAC_RAW_ERR_STATUS;
	DMAC_CH_CONFIG(DMA_CH) = 0;
	uint32_t left = dma_left();
	uint32_t fetched = DMAC_CH_SRC_ADDR(DMA_CH) - (uint32_t)(uintptr_t)data;
	dma_release();
	dma_ok = false;
	hal_irq_restore(flags);

	uint32_t gone = size - left;
	bool known = left == before && left <= size &&
	             (!left || (fetched + 1 >= gone && fetched <= gone + DMA_PREFETCH));
	hal_log(HAL_LOG_WARN,
	        "bt: tx dma stopped at %lu/%u%s, fetched=%lu config=%08lx err=%02lx fcstat=%08lx",
	        (unsigned long)gone, (unsigned)size, known ? "" : " unsure", (unsigned long)fetched,
	        (unsigned long)config, (unsigned long)error, (unsigned long)USART_FCSTAT(USART1));
	return known ? (int)gone : -EIO;
}

/* Sends all of it or, after a failure, the first *at bytes. */
static int write_dma(const uint8_t *data, size_t size, size_t *at) {
	if (!dma_start(data, size))
		return 0;
	if (wait_sent(true)) {
		*at = size;
		sent += size;
		dma_frames++;
		if (!dma_seen)
			hal_log(HAL_LOG_INFO, "bt: tx dma works, %u bytes", (unsigned)size);
		dma_seen = true;
		return 0;
	}
	bool held = !(USART_FCSTAT(USART1) & USART_FCSTAT_CTS);
	int n = dma_stop(data, size);
	if (n >= 0) {
		*at = (size_t)n;
		sent += (uint32_t)n;
		if (*at == size)
			return 0;
	}
	if (n >= 0 && !held)
		return 0; /* the caller finishes it */
	if (!held)
		dma_banned = true;
	return stalled(*at, size);
}

static int write_packet(const uint8_t *data, size_t size, bool use_irq) {
	size_t i = 0;
	if (use_irq && dma_ok && size >= DMA_MIN && size <= DMAC_CH_CONTROL_TRANSFER_SIZE &&
	        hal_dma_reachable(data, size)) {
		int rc = write_dma(data, size, &i);
		if (rc)
			return rc;
	}
	if (use_irq && size - i > FIFO_SIZE && tx_irq_ok) {
		hal_irqstate_t flags = hal_irq_save();
		tx_data = data + i;
		tx_left = size - i;
		USART_ICR(USART1) = USART_ICR_TX;
		refill();
		USART_IMSC(USART1) |= USART_IMSC_TX;
		hal_irq_restore(flags);
		/* If TX interrupts stop, continue polling from the first unsent
		 * byte. Never replay a partial command or retain the caller's data. */
		bool woke = wait_sent(false);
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
		if (!(USART_FCSTAT(USART1) & USART_FCSTAT_CTS))
			return stalled(i, size);
		tx_irq_ok = false;
		hal_log(HAL_LOG_WARN, "bt: tx irq stalled at %u/%u, polling", (unsigned)i, (unsigned)size);
	}
	for (; i < size; i++) {
		uint32_t start = hal_stm_us();
		while (tx_level() >= FIFO_SIZE) {
			if (hal_stm_us() - start >= STALL_US)
				return stalled(i, size);
			hal_udelay(20);
		}
		USART_TXB(USART1) = data[i];
		sent++;
	}
	return 0;
}

static bool usart_runs(void) {
#if BT_SGOLD
	return !moon.stopped;
#else
	return true;
#endif
}

int hal_bt_read(uint8_t *data, size_t size) {
	if (!active)
		return -ENODEV;
	if (!data && size)
		return -EINVAL;
	hal_irqstate_t flags = hal_irq_save();
	const bool runs = usart_runs();
	if (runs)
		drain();
	int count = 0;
	if (fault) {
		count = fault;
	} else {
		while ((size_t)count < size && tail != RX_END)
			data[count++] = rx[tail++ % RX_SIZE];
		if (runs && usart_runs() && head - tail < RX_SIZE)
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

void hal_bt_wait_idle(size_t count, unsigned timeout_ms) {
	(void)count;
	(void)timeout_ms;
}

void hal_bt_wait_sound(size_t count, unsigned timeout_ms) {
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
