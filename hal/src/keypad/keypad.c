/* SPDX-License-Identifier: MIT */
/* The keypad controller (doc/hw/keypad.md, facts 1-10). */
#include <stddef.h>

#include <board.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#endif
#include <pmb887x.h>
#include <hal/gpio.h>
#include <hal/keypad.h>
#include <hal/os.h>

/* Facts 3 and 4: the stock pin configuration and controller setup. */
#define ROW_CONFIG       (HAL_GPIO_IN_ALT(0) | HAL_GPIO_PULLUP | HAL_GPIO_ENAQ)
#define OUT_CONFIG(alt)  (HAL_GPIO_OUT_ALT(alt) | HAL_GPIO_OPENDRAIN)
#define IDLE_CONFIG      (HAL_GPIO_MANUAL | HAL_GPIO_PULLUP | HAL_GPIO_ENAQ)
#define KEYPAD_CON_STOCK 0x0101u
#define IRQ_PRIO         2

#define SCAN_COLUMNS 9
#define GND_COLUMN   8 /* fact 6: scanned, but no output drives it */
#define NO_COLUMN    0xFF

static hal_keypad_handler_t keypad_handler;
static void *keypad_arg;

/* The scan column a matrix line drives, and the output function that makes it drive it (fact 2). */
static unsigned int pin_column(unsigned int pin, unsigned int *alt) {
	if (pin >= GPIO_KP_OUT0 && pin <= GPIO_KP_OUT3) {
		*alt = 0;
		return pin - GPIO_KP_OUT0;
	}
	if (pin >= GPIO_KP_IN4 && pin <= GPIO_KP_IN6) {
		*alt = 1;
		return 7 - (pin - GPIO_KP_IN4);
	}
	return NO_COLUMN;
}

static unsigned int row_bit(unsigned int pin) {
	return pin - GPIO_KP_IN0;
}

static bool row_valid(unsigned int pin) {
	return pin <= GPIO_KP_IN6;
}

static uint8_t column_bits(const struct hal_keypad_scan *scan, unsigned int column) {
	return (uint8_t)(scan->port[column / 4] >> ((column % 4) * 8));
}

hal_keypad_keys_t hal_keypad_decode(const struct hal_keypad_scan *scan) {
	/* Fact 6: a key to ground pulls its input low in every column; column 8 has nothing else. */
	uint8_t gnd = (uint8_t)~column_bits(scan, GND_COLUMN), hidden = gnd | scan->ground;
	hal_keypad_keys_t keys = 0;

	for (size_t i = 0; i < fw89_board()->key_count; i++) {
		const struct fw89_board_key *k = &fw89_board()->keys[i];
		unsigned int row = row_bit(fw89_board()->kp_out[k->out]);
		uint8_t col_pin = fw89_board()->kp_in[k->in];
		bool pressed;

		if (col_pin == FW89_KP_PIN_GND) {
			pressed = gnd & (1u << row);
		} else {
			unsigned int alt;
			uint8_t bits = (uint8_t)~column_bits(scan, pin_column(col_pin, &alt));
			pressed = (bits & ~hidden) & (1u << row);
		}
		if (pressed)
			keys |= HAL_KEYPAD_KEY(k->key);
	}
	if (gnd & (1u << row_bit(fw89_board()->end_gpio)))
		keys |= HAL_KEYPAD_KEY(fw89_board()->end_key);
	return keys;
}

uint8_t hal_keypad_ground_rows(const struct hal_keypad_scan *scan, uint8_t before) {
	uint8_t low = 0;

	for (size_t i = 0; i < fw89_board()->kp_ins; i++) {
		uint8_t pin = fw89_board()->kp_in[i];
		unsigned int alt;
		if (pin != FW89_KP_PIN_NONE && pin != FW89_KP_PIN_GND)
			low |= (uint8_t)~column_bits(scan, pin_column(pin, &alt));
	}
	return (uint8_t)((before & low) | (uint8_t)~column_bits(scan, GND_COLUMN));
}

void hal_keypad_read(struct hal_keypad_scan *scan) {
	static uint8_t ground;

	hal_irqstate_t state = hal_irq_save();
	for (unsigned int i = 0; i < HAL_KEYPAD_PORTS; i++)
		scan->port[i] = KEYPAD_PORT(i);
	ground = scan->ground = hal_keypad_ground_rows(scan, ground);
	hal_irq_restore(state);
}

#ifdef FW89_S66_RAM_104
static volatile unsigned int key_irqs;
#endif

static void keypad_irq(int irq, void *arg) {
	struct hal_keypad_scan scan;

	(void)arg;
#ifdef FW89_S66_RAM_104
	key_irqs++;
#endif
	if (irq == VIC_KEYPAD_INT0_IRQ)
		KEYPAD_INT0_SRC = MOD_SRC_SRE | MOD_SRC_CLRR;
	else
		KEYPAD_INT3_SRC = MOD_SRC_SRE | MOD_SRC_CLRR;
	hal_keypad_read(&scan);
	if (keypad_handler)
		keypad_handler(&scan, keypad_arg);
}

static bool tables_valid(void) {
	for (size_t i = 0; i < fw89_board()->kp_outs; i++) {
		uint8_t pin = fw89_board()->kp_out[i];
		if (pin != FW89_KP_PIN_NONE && !row_valid(pin))
			return false;
	}
	for (size_t i = 0; i < fw89_board()->kp_ins; i++) {
		uint8_t pin = fw89_board()->kp_in[i];
		unsigned int alt;
		if (pin != FW89_KP_PIN_NONE && pin != FW89_KP_PIN_GND && pin_column(pin, &alt) != i)
			return false;
	}
	return row_valid(fw89_board()->end_gpio);
}

static void keypad_setup(void) {
	for (size_t i = 0; i < fw89_board()->kp_outs; i++) {
		if (fw89_board()->kp_out[i] != FW89_KP_PIN_NONE)
			hal_gpio_config(fw89_board()->kp_out[i], ROW_CONFIG);
	}
	hal_gpio_config(fw89_board()->end_gpio, ROW_CONFIG);
	for (size_t i = 0; i < fw89_board()->kp_ins; i++) {
		uint8_t pin = fw89_board()->kp_in[i];
		unsigned int alt;
		if (pin != FW89_KP_PIN_NONE && pin != FW89_KP_PIN_GND) {
			pin_column(pin, &alt);
			hal_gpio_config(pin, OUT_CONFIG(alt));
		}
	}

	KEYPAD_CON = 0;
	KEYPAD_CON = KEYPAD_CON_STOCK;
	KEYPAD_INT1_SRC = MOD_SRC_CLRR;
	KEYPAD_INT2_SRC = MOD_SRC_CLRR;
	KEYPAD_INT0_SRC = MOD_SRC_CLRR;
	KEYPAD_INT3_SRC = MOD_SRC_CLRR;
}

#ifdef FW89_S66_RAM_104
void hal_s66_keypad_trace(const char *stage) {
	unsigned int mismatch = 0, levels = 0;
	for (unsigned int i = 0; i <= 10; i++) {
		if (i == 5 || i == 6)
			continue;
		uint32_t expected = i < 5 ? ROW_CONFIG : OUT_CONFIG(0);
		uint32_t value = hal_gpio_get_config(i);
		if (value & HAL_GPIO_HIGH)
			levels |= 1u << i;
		if ((value & 0xffffu & ~HAL_GPIO_HIGH) != expected)
			mismatch |= 1u << i;
	}
	hal_log(HAL_LOG_INFO, "S66 keys %s con=%04lx src=%04lx/%04lx isr=%02lx irq=%u "
	        "pins=%03x diff=%03x", stage,
	        (unsigned long)KEYPAD_CON, (unsigned long)KEYPAD_INT0_SRC,
	        (unsigned long)KEYPAD_INT3_SRC, (unsigned long)KEYPAD_ISR, key_irqs, levels, mismatch);
}

void hal_s66_keypad_after_clock(void) {
	if (!keypad_handler || !fw89_board_is(FW89_PHONE_S66))
		return;
	hal_s66_keypad_trace("after PLL");
	/* Stock enables the matrix after clock setup. The fallback cable
	 * boot enters the DSP PLL later, after /dev/keys already exists.
	 * Reapply the same scan setup without changing the IRQ registrations. */
	hal_irqstate_t state = hal_irq_save();
	keypad_setup();
	KEYPAD_INT0_SRC = MOD_SRC_SRE;
	KEYPAD_INT3_SRC = MOD_SRC_SRE;
	hal_irq_restore(state);
	hal_s66_keypad_trace("rearmed");
}
#endif

int hal_keypad_init(hal_keypad_handler_t handler, void *arg) {
	if (!tables_valid())
		return -1;

	keypad_handler = handler;
	keypad_arg = arg;
	keypad_setup();
	if (hal_irq_attach(VIC_KEYPAD_INT0_IRQ, keypad_irq, NULL) < 0 ||
	        hal_irq_attach(VIC_KEYPAD_INT3_IRQ, keypad_irq, NULL) < 0)
		return -1;
	hal_irq_set_prio(VIC_KEYPAD_INT0_IRQ, IRQ_PRIO);
	hal_irq_set_prio(VIC_KEYPAD_INT3_IRQ, IRQ_PRIO);
	hal_irq_enable(VIC_KEYPAD_INT0_IRQ);
	hal_irq_enable(VIC_KEYPAD_INT3_IRQ);
	KEYPAD_INT0_SRC = MOD_SRC_SRE;
	KEYPAD_INT3_SRC = MOD_SRC_SRE;
#ifdef FW89_S66_RAM_104
	if (fw89_board_is(FW89_PHONE_S66))
		hal_s66_keypad_trace("init");
#endif
	return 0;
}

void hal_keypad_shutdown(void) {
	KEYPAD_INT0_SRC = MOD_SRC_CLRR;
	KEYPAD_INT3_SRC = MOD_SRC_CLRR;
	hal_irq_disable(VIC_KEYPAD_INT0_IRQ);
	hal_irq_disable(VIC_KEYPAD_INT3_IRQ);
	keypad_handler = NULL;
	for (size_t i = 0; i < fw89_board()->kp_ins; i++) {
		uint8_t pin = fw89_board()->kp_in[i];
		if (pin != FW89_KP_PIN_NONE && pin != FW89_KP_PIN_GND)
			hal_gpio_config(pin, IDLE_CONFIG);
	}
	for (size_t i = 0; i < fw89_board()->kp_outs; i++) {
		if (fw89_board()->kp_out[i] != FW89_KP_PIN_NONE)
			hal_gpio_config(fw89_board()->kp_out[i], IDLE_CONFIG);
	}
}

bool hal_keypad_end_held(void) {
	/* Fact 9: briefly a pulled-up GPIO input, then back to the keypad. */
	hal_irqstate_t state = hal_irq_save();
	uint32_t saved = hal_gpio_get_config(fw89_board()->end_gpio);
	hal_gpio_config(fw89_board()->end_gpio, IDLE_CONFIG);
	bool high = hal_gpio_read(fw89_board()->end_gpio);
	hal_gpio_config(fw89_board()->end_gpio, saved);
	hal_irq_restore(state);
	return !high;
}
