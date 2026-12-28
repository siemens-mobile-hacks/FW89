/* SPDX-License-Identifier: MIT */
/* The SGOLD phones' BlueMoon transport (hal/src/usart/bt_uart.c) on a register file that records the
 * writes: the stocks' own, in their order (doc/hw/bluetooth-stock.md, "BlueMoon start" and "BlueMoon
 * sleep"; the stocks are compared by tools/re/stock_bluetooth.py). */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <board.h>
#define FW89_REGS_PMB8875
#include <hal/bluetooth.h>
#include <hal/boot.h>
#include <hal/capcom_edge.h>
#include <hal/clk32.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <hal/stm.h>
#include <pmb887x.h>

enum { CLC, CON, BG, FDV, WHBCON, FCCON, RXFCON, TXFCON, RXD, TXD, RTS, CTS, CALL, WAKEUP, IRDA, CLK32, RESET, REGS };

static const struct {
	uint32_t addr;
	const char *name;
} regs[] = {
	{USART1 + 0x00, "CLC"}, {USART1 + 0x10, "CON"}, {USART1 + 0x14, "BG"}, {USART1 + 0x18, "FDV"},
	{USART1 + 0x50, "WHBCON"}, {USART1 + 0x5c, "FCCON"}, {USART1 + 0x40, "RXFCON"},
	{USART1 + 0x44, "TXFCON"}, {0xf4300060, "RXD"}, {0xf4300064, "TXD"}, {0xf4300068, "RTS"},
	{0xf430006c, "CTS"}, {0xf4300038, "KP_IN6"}, {0xf43000c4, "WAKEUP"}, {0xf4300104, "IRDA_SD"},
};
_Static_assert(sizeof(regs) / sizeof(regs[0]) == CLK32, "a name for each register");

static uint32_t uart[64], gpio[128], cgu_con2, last[REGS], now;
static char trace[2048];
static uint32_t held_us, released_us;
static bool fail_release;
static hal_irq_handler_t rx_handler;
static unsigned rx_left, rx_at;
static uint32_t rx_byte, txb;
static uint8_t rx_queue[64], sent_bytes[64];
static unsigned sent_size;
static bool tx_pending;
static hal_irq_handler_t call_handler;
static enum hal_exti_edge call_edge;
static void (*chip)(void); /* the controller, whenever the driver waits */

static volatile uint32_t *cell(uint32_t addr) {
	if (addr == CGU_BASE + 0xAC)
		return &cgu_con2;
	if (addr >= GPIO_BASE + 0x20 && addr < GPIO_BASE + 0x20 + sizeof(gpio))
		return &gpio[(addr - GPIO_BASE - 0x20) / 4];
	assert(addr >= USART1 && addr < USART1 + sizeof(uart));
	return &uart[(addr - USART1) / 4];
}

static void note(const char *name, uint32_t value) {
	size_t n = strlen(trace);
	snprintf(trace + n, sizeof(trace) - n, "%s%s=%X", n ? " " : "", name, (unsigned)value);
}

/* The writes since the last access went through the pointers the driver got. */
static void settle(void) {
	if (tx_pending && sent_size < sizeof(sent_bytes))
		sent_bytes[sent_size++] = (uint8_t)txb;
	tx_pending = false;
	uint32_t clk32 = !!(cgu_con2 & CGU_CON2_CLK32K_EN);
	if (clk32 != last[CLK32])
		note("CLK32", last[CLK32] = clk32);
	for (unsigned i = 0; i < CLK32; i++) {
		volatile uint32_t *r = cell(regs[i].addr);
		if (*r == last[i])
			continue;
		note(regs[i].name, *r);
		if (i == RXFCON || i == TXFCON)
			*r &= ~2u; /* the flush bits clear themselves */
		if (i == WHBCON)
			*r = 0;
		last[i] = *r;
	}
}

volatile uint32_t *fake_mmio32(uint32_t addr) {
	settle();
	if (addr == USART1 + 0x24) {
		assert(rx_left);
		uart[0x48 / 4] = --rx_left;
		rx_byte = rx_queue[rx_at++];
		return &rx_byte;
	}
	if (addr == USART1 + 0x20) {
		tx_pending = true;
		return &txb;
	}
	return cell(addr);
}

static struct fw89_board phone = {.bluetooth = FW89_BT_BLUEMOON, .bluetooth_wake_us = 2500000};

const struct fw89_board *fw89_board(void) {
	return &phone;
}

int hal_sgold_pmic_bluetooth(bool run) {
	settle();
	if (run && fail_release)
		return -EIO;
	note("RESET", run ? 6 : 2);
	*(run ? &released_us : &held_us) = now;
	return 0;
}

void hal_gpio_config(unsigned int pin, uint32_t config) {
	assert(pin == GPIO_DSPIN0 && config == HAL_GPIO_OUT_ALT(1));
}

void hal_log(enum hal_log_level level, const char *fmt, ...) { (void)level; (void)fmt; }
uint32_t hal_stm_us(void) { return now; }
void hal_udelay(uint32_t us) { now += us; }
void hal_msleep(uint32_t ms) { settle(); now += ms * 1000u; }
uint32_t hal_clock_fpi1_hz(void) { return 52000000; }
void hal_sem_init(hal_sem_t *s, unsigned value) { s->opaque[0] = value; }
void hal_sem_destroy(hal_sem_t *s) { (void)s; }
void hal_sem_post(hal_sem_t *s) { s->opaque[0]++; }
bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	if (!s->opaque[0] && ms && chip)
		chip();
	if (!s->opaque[0]) {
		now += ms * 1000u;
		return false;
	}
	s->opaque[0]--;
	return true;
}
int hal_irq_attach(int irq, hal_irq_handler_t handler, void *arg) {
	(void)arg;
	if (irq == VIC_USART1_RX_IRQ)
		rx_handler = handler;
	return 0;
}
int hal_capcom_edge_attach(struct hal_capcom_line line, hal_irq_handler_t handler, void *arg) {
	assert(line.unit == 1 && line.channel == 4 && !arg);
	call_handler = handler;
	return 0;
}
void hal_capcom_edge(struct hal_capcom_line line, enum hal_exti_edge edge) {
	assert(line.unit == 1 && line.channel == 4);
	call_edge = edge;
}
int hal_irq_set_prio(int irq, int prio) { (void)irq; (void)prio; return 0; }
void hal_irq_enable(int irq) { (void)irq; }
void hal_irq_disable(int irq) { (void)irq; }
hal_irqstate_t hal_irq_save(void) { return 0; }
void hal_irq_restore(hal_irqstate_t flags) { (void)flags; }
int hal_pmic_read(uint8_t reg, uint8_t *value) { (void)reg; (void)value; return -EIO; }
int hal_exti_attach(unsigned int line, enum hal_exti_edge edge, int prio, hal_exti_handler_t handler, void *arg) {
	(void)line; (void)edge; (void)prio; (void)handler; (void)arg;
	assert(!"no wake-up line of a sleeping controller here");
	return -ENODEV;
}
void hal_exti_detach(unsigned int line) { (void)line; assert(0); }
void hal_exti_enable(unsigned int line) { (void)line; assert(0); }
void hal_exti_disable(unsigned int line) { (void)line; assert(0); }
bool hal_exti_pending(unsigned int line) { (void)line; return false; }

static void expect(const char *want) {
	settle();
	if (strcmp(trace, want)) {
		fprintf(stderr, "got  %s\nwant %s\n", trace, want);
		assert(!"another sequence");
	}
	trace[0] = 0;
}

/* CON's 80 is FW89's own overrun check, the last RXFCON and WHBCON its flush after the release. */
#define OPEN  "CLK32=1 CLC=200 RXD=201 TXD=210 CTS=201 RTS=210 IRDA_SD=4710 WHBCON=20 CON=8881 RXFCON=103 " \
              "TXFCON=103 BG=9 FDV=16B FCCON=613 KP_IN6=3 WAKEUP=500 RESET=2"
#define CLOSE "CLK32=0 CON=0 WHBCON=710 FCCON=0 RXFCON=103 TXFCON=103 IRDA_SD=700 CLC=0 RESET=2 KP_IN6=500"
#define STOP  "BG=0 FDV=0 RXFCON=103 TXFCON=103"
#define START "BG=2 FDV=1B3 RXFCON=103 TXFCON=103 WHBCON=400"

static void hear(const uint8_t *p, size_t n) {
	assert(n <= 8);
	memcpy(rx_queue, p, n);
	rx_at = 0;
	uart[0x48 / 4] = rx_left = (unsigned)n;
	rx_handler(VIC_USART1_RX_IRQ, NULL);
}
#define HEAR(...) hear((const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))
#define DONE(op)  HEAR(4, 0x0e, 4, 1, op, 0xfc, 0)
#define AWAKE()   HEAR(4, 0xff, 2, 0x0d, 0)

static void said(const char *want) {
	char got[200] = "";
	settle();
	for (unsigned i = 0; i < sent_size; i++)
		snprintf(got + strlen(got), sizeof(got) - strlen(got), "%02x", sent_bytes[i]);
	if (strcmp(got, want)) {
		fprintf(stderr, "sent %s\nwant %s\n", got, want);
		assert(!"other bytes");
	}
	sent_size = 0;
}

static void nothing_for_the_reader(void) {
	uint8_t b[8];
	assert(hal_bt_read(b, sizeof(b)) == 0);
}

static void ms(unsigned n) { now += n * 1000u; }

/* A packet's rest: three bytes an interrupt while a reader waits for it, one for its end. */
static void rest_arrives(void) {
	expect("RXFCON=301");
	HEAR(1, 2, 3);
	expect("");
	HEAR(4, 5, 6);
	expect("RXFCON=101");
	HEAR(7);
	HEAR(8);
}

static void half_arrives(void) {
	expect("RXFCON=301");
	HEAR(1, 2, 3);
}

static void batches(void) {
	uint8_t b[8];
	chip = rest_arrives;
	hal_bt_wait_sound(7, 20);
	expect("");
	assert(hal_bt_read(b, sizeof(b)) == 8 && b[0] == 1 && b[7] == 8);

	/* The rest doesn't come: a lone byte raises the interrupt again. */
	chip = half_arrives;
	hal_bt_wait_sound(7, 20);
	expect("RXFCON=101");
	assert(hal_bt_read(b, sizeof(b)) == 3);

	chip = NULL;
	hal_bt_wait_sound(1, 20);
	expect("");
	hal_bt_wait(7, 20); /* no sound: as the stock */
	expect("");
}

/* The controller's line, which is no write of the driver's. */
static void line(bool high) {
	settle();
	gpio[6] = high ? gpio[6] | GPIO_DATA_HIGH : gpio[6] & ~GPIO_DATA_HIGH;
	last[CALL] = gpio[6];
}

/* From an awake controller, fresh: with traffic just now, which the stock's timer of 62.5 ms follows. */
static void to_sleep(bool fresh) {
	assert(!hal_bt_sleep_enter());
	if (fresh) {
		hal_bt_wait_idle(1, 1);
		said("");
		ms(63);
	}
	hal_bt_wait_idle(1, 1);
	said("0107fc0101");
	hal_bt_wait_idle(1, 1);
	said("");
	DONE(0x07);
	hal_bt_wait_idle(1, 1);
	said("010bfc00");
	assert(!hal_bt_sleep_enter());
	expect("");
	const uint32_t imsc = uart[0x64 / 4];
	DONE(0x0b);
	expect(STOP);
	assert(imsc && !uart[0x64 / 4] && hal_bt_sleep_enter());
	hal_bt_sleep_exit();
	nothing_for_the_reader();
	assert(!uart[0x64 / 4]); /* reading doesn't switch the interrupt of a stopped USART on */
	hal_bt_wait(1, 1);
	hal_bt_wait_idle(1, 1);
	said("");
	expect("");
}

static unsigned answers;
static void wakes_at_once(void) {
	settle();
	if (gpio[41] & GPIO_DATA_HIGH) {
		assert(!sent_size); /* nothing before the controller is awake */
		answers++;
		AWAKE();
	}
}
/* The line alone doesn't wake it the first time. */
static void wakes_after_leave(void) {
	settle();
	if (sent_size == 4 && sent_bytes[1] == 0x0c && !answers) {
		answers++;
		DONE(0x0c);
	} else if (answers == 1 && (gpio[41] & GPIO_DATA_HIGH)) {
		answers++;
		AWAKE();
	}
}

/* A CX75's or M75's: with 0 it isn't awake yet. */
static void wakes_with_flag(void) {
	settle();
	if (!(gpio[41] & GPIO_DATA_HIGH))
		return;
	assert(!sent_size);
	AWAKE();
	settle();
	assert(gpio[41] & GPIO_DATA_HIGH);
	answers++;
	HEAR(4, 0xff, 2, 0x0d, 1);
}

static void sleeping(void) {
	const uint8_t hci[] = {1, 1, 0x10, 0};
	assert(hal_bt_open() == 0);
	/* The pins are as the last close left them. */
	expect("CLK32=1 CLC=200 IRDA_SD=4710 WHBCON=20 CON=8881 RXFCON=103 TXFCON=103 BG=9 FDV=16B FCCON=613 "
	       "KP_IN6=3 RESET=2 RESET=6 RXFCON=103 WHBCON=400");
	assert(call_edge == HAL_EXTI_RISING);
	assert(hal_bt_set_baud(460800) == 0);
	expect("BG=2 FDV=1B3");
	assert(uart[0x64 / 4]);

	/* A wait for an answer never leads to the sleep. */
	ms(5000);
	hal_bt_wait(1, 1);
	said("");
	to_sleep(false);

	/* The phone wakes it: the line, FF 0D, then the packet. */
	chip = wakes_at_once;
	assert(hal_bt_write(hci, sizeof(hci), false) == 0 && answers == 1);
	said("01011000");
	expect(START " WAKEUP=700 WAKEUP=500");
	assert(uart[0x64 / 4]);
	nothing_for_the_reader();
	/* The reader gets the others' events, once they are whole. */
	uint8_t b[8];
	HEAR(4, 0x0e, 4, 1, 1);
	assert(hal_bt_read(b, sizeof(b)) == 0);
	HEAR(0x10, 0);
	assert(hal_bt_read(b, sizeof(b)) == 7 && b[0] == 4 && b[5] == 0x10);
	/* And all other packets as they come. */
	HEAR(2, 1, 0, 2, 0, 9);
	assert(hal_bt_read(b, sizeof(b)) == 6);
	HEAR(7);
	assert(hal_bt_read(b, sizeof(b)) == 1 && b[0] == 7);
	to_sleep(true);

	/* The controller wakes the phone. */
	chip = NULL;
	line(true);
	assert(!hal_bt_sleep_enter());
	call_handler(VIC_CAPCOM1_CC4_IRQ, NULL);
	line(false);
	said("010cfc00");
	expect(START);
	DONE(0x0c);
	expect("WAKEUP=700");
	assert(!hal_bt_sleep_enter());
	AWAKE();
	expect("WAKEUP=500");
	HEAR(4, 0xff, 1, 0x33);
	assert(hal_bt_read(b, sizeof(b)) == 4);
	to_sleep(true);

	/* No FF 0D in the stock's time: FC0C, and the line again. */
	chip = wakes_after_leave;
	answers = 0;
	uint32_t since = now;
	assert(hal_bt_write(hci, sizeof(hci), false) == 0 && answers == 2);
	assert(now - since >= 2500000 && now - since < 2700000);
	said("010cfc0001011000");
	expect(START " WAKEUP=700 WAKEUP=500 WAKEUP=700 WAKEUP=500");
	to_sleep(true);

	/* One that never wakes: an error for the service, which starts it again. */
	chip = NULL;
	assert(hal_bt_write(hci, sizeof(hci), false) == -EIO);
	assert(hal_bt_read(b, sizeof(b)) == -EIO);
	hal_bt_close();
	assert(call_edge == HAL_EXTI_OFF && hal_bt_sleep_enter());
	trace[0] = 0;
	sent_size = 0;

	/* A refusal leaves both awake, and isn't asked again at once. */
	assert(hal_bt_open() == 0);
	ms(63);
	hal_bt_wait_idle(1, 1);
	DONE(0x07);
	hal_bt_wait_idle(1, 1);
	said("0107fc0101010bfc00");
	HEAR(4, 0x0e, 4, 1, 0x0b, 0xfc, 0x0c);
	assert(!hal_bt_sleep_enter());
	ms(4000);
	hal_bt_wait_idle(1, 1);
	said("");
	ms(1100);
	hal_bt_wait_idle(1, 1);
	said("0107fc0101");
	/* No answer: packets still go out, and it isn't tried again. */
	ms(1100);
	assert(hal_bt_write(hci, sizeof(hci), false) == 0);
	said("01011000");
	ms(60000);
	hal_bt_wait_idle(1, 1);
	said("");
	assert(!hal_bt_sleep_enter());
	hal_bt_close();
	trace[0] = 0;

	/* It falls asleep by itself: USART1 stops at the next idle wait, not in a wait for an answer. */
	assert(hal_bt_open() == 0 && hal_bt_set_baud(460800) == 0);
	settle();
	trace[0] = 0;
	HEAR(4, 0xff, 1, 0x0c);
	ms(63);
	hal_bt_wait(1, 1);
	expect("");
	hal_bt_wait_idle(1, 1);
	expect(STOP);
	assert(hal_bt_sleep_enter());
	/* A call whose edge got lost: the line is still high. */
	line(true);
	hal_bt_wait_idle(1, 200);
	said("");
	hal_bt_wait_idle(1, 1);
	said("010cfc00");
	line(false);
	hal_bt_close();

	phone.bluetooth_wake_us = 62500;
	phone.bluetooth_wake_flag = true;
	assert(hal_bt_open() == 0 && hal_bt_set_baud(460800) == 0);
	settle();
	trace[0] = 0;
	to_sleep(true);
	chip = wakes_with_flag;
	answers = 0;
	assert(hal_bt_write(hci, sizeof(hci), false) == 0 && answers == 1);
	chip = NULL;
	said("01011000");
	expect(START " WAKEUP=700 WAKEUP=500");
	hal_bt_close();
	trace[0] = 0;
}

int main(void) {
	assert(hal_bt_open() == 0);
	expect(OPEN " RESET=6 RXFCON=103 WHBCON=400");
	assert(released_us - held_us >= 11000 && released_us - held_us <= 15000); /* the stocks: 11–13.8 ms */

	HEAR(3);
	uint8_t b[4];
	assert(hal_bt_read(b, sizeof(b)) == 1 && b[0] == 3);
	expect("");
	batches();

	assert(hal_bt_set_baud(460800) == 0);
	expect("BG=2 FDV=1B3");
	assert(hal_bt_set_baud(921600) == -ERANGE);
	expect("");
	hal_bt_close();
	expect(CLOSE);

	sleeping();
	expect("");

	/* A PMIC that doesn't answer leaves nothing on. The UART's pins and the wake-up line are as before. */
	fail_release = true;
	assert(hal_bt_open() == -EIO);
	expect("CLK32=1 CLC=200 IRDA_SD=4710 WHBCON=20 CON=8881 RXFCON=103 TXFCON=103 BG=9 FDV=16B FCCON=613 "
	       "KP_IN6=3 RESET=2 " CLOSE);
	puts("PASS SGOLD Bluetooth transport");
	return 0;
}
