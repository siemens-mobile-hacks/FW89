/* SPDX-License-Identifier: MIT */
/* GPIO pins and their edge interrupts: the SCU's (doc/hw/keypad.md, facts 11-15) and CAPCOM1's
 * channel 4 (doc/hw/sl65-slider.md fact 3). */
#include <stddef.h>

#include <board.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#endif
#include <pmb887x.h>
#include <hal/gpio.h>
#include <hal/os.h>

_Static_assert(HAL_GPIO_IN_ALT(0) == GPIO_IS_ALT0 && HAL_GPIO_IN_ALT(6) == GPIO_IS_ALT6, "IS");
_Static_assert(HAL_GPIO_OUT_ALT(0) == GPIO_OS_ALT0 && HAL_GPIO_OUT_ALT(6) == GPIO_OS_ALT6, "OS");
_Static_assert(HAL_GPIO_MANUAL == GPIO_PS_MANUAL && HAL_GPIO_HIGH == GPIO_DATA_HIGH, "PS, DATA");
_Static_assert(HAL_GPIO_OUTPUT == GPIO_DIR_OUT && HAL_GPIO_OPENDRAIN == GPIO_PPEN_OPENDRAIN, "DIR");
_Static_assert(
        HAL_GPIO_PULLUP == GPIO_PDPU_PULLUP && HAL_GPIO_PULLDOWN == GPIO_PDPU_PULLDOWN, "PDPU");
_Static_assert(HAL_GPIO_ENAQ == GPIO_ENAQ_ON, "ENAQ");
/* The PMB8875's SCU has EXTI0..4 only (the bsp's SCUv1); the PMB8876's has EXTI0..7. */
#ifdef FW89_BOARD_CPU_PMB8875
#define SCU_LINES 5
_Static_assert(VIC_SCU_EXTI4_IRQ == VIC_SCU_EXTI0_IRQ + 4, "EXTI lines are consecutive at the VIC");
#else
#define SCU_LINES 8
_Static_assert(VIC_SCU_EXTI7_IRQ == VIC_SCU_EXTI0_IRQ + 7, "EXTI lines are consecutive at the VIC");
#endif

struct exti_pin {
	uint8_t pin;
	uint8_t alt;
	uint8_t line;
};

/* The bsp's pmb8876.cfg (DIF_HD's EXTI7 since bsp 7500e76f; fact 13). */
static const struct exti_pin exti_pins[] = {
        {GPIO_KP_IN0, 2, 0},
        {GPIO_KP_OUT0, 2, 1},
#ifdef FW89_BOARD_CPU_PMB8875
        {GPIO_USART1_RTS, 3, 0},
        {GPIO_I2S3_CLK, 2, 1}, /* the camera's frames: the stocks' register value 3 is ALT2
                               * (doc/hw/sgold-camera-s1d13716.md) */
        {GPIO_KP_IN6, 2, HAL_EXTI_CAPCOM1_CC4},
#else
        {GPIO_MMCI_DAT1, 2, 1},
        {GPIO_DIF_HD, 2, 7},
#endif
};

struct exti_slot {
	hal_exti_handler_t handler;
	void *arg;
};

static struct exti_slot exti_slots[HAL_EXTI_LINES];

static bool line_valid(unsigned int line) {
#ifdef FW89_BOARD_CPU_PMB8875
	if (line == HAL_EXTI_CAPCOM1_CC4)
		return true;
#endif
	return line < SCU_LINES;
}

static int line_irq(unsigned int line) {
#ifdef FW89_BOARD_CPU_PMB8875
	if (line == HAL_EXTI_CAPCOM1_CC4)
		return VIC_CAPCOM1_CC4_IRQ;
#endif
	return VIC_SCU_EXTI0_IRQ + (int)line;
}

static volatile uint32_t *exti_src(unsigned int line) {
	switch (line) {
		case 0:
			return &SCU_EXTI0_SRC;
		case 1:
			return &SCU_EXTI1_SRC;
		case 2:
			return &SCU_EXTI2_SRC;
		case 3:
			return &SCU_EXTI3_SRC;
#ifdef FW89_BOARD_CPU_PMB8875
		case HAL_EXTI_CAPCOM1_CC4:
			return &CAPCOM_CC4_SRC(CAPCOM1_BASE);
		default:
			return &SCU_EXTI4_SRC;
#else
		case 4:
			return &SCU_EXTI4_SRC;
		case 5:
			return &SCU_EXTI5_SRC;
		case 6:
			return &SCU_EXTI6_SRC;
		default:
			return &SCU_EXTI7_SRC;
#endif
	}
}

void hal_gpio_config(unsigned int pin, uint32_t config) {
	if (pin < HAL_GPIO_PINS)
		GPIO_PIN(pin) = config;
}

uint32_t hal_gpio_get_config(unsigned int pin) {
	return pin < HAL_GPIO_PINS ? GPIO_PIN(pin) : 0;
}

bool hal_gpio_read(unsigned int pin) {
	return pin < HAL_GPIO_PINS && (GPIO_PIN(pin) & GPIO_DATA) != 0;
}

void hal_gpio_write(unsigned int pin, bool high) {
	if (pin >= HAL_GPIO_PINS)
		return;

	hal_irqstate_t state = hal_irq_save();
	uint32_t v = GPIO_PIN(pin) & ~GPIO_DATA;
	GPIO_PIN(pin) = v | (high ? GPIO_DATA_HIGH : GPIO_DATA_LOW);
	hal_irq_restore(state);
}

int hal_gpio_exti_line(unsigned int pin, unsigned int *alt) {
	for (size_t i = 0; i < sizeof(exti_pins) / sizeof(exti_pins[0]); i++) {
		if (exti_pins[i].pin == pin) {
			if (alt)
				*alt = exti_pins[i].alt;
			return exti_pins[i].line;
		}
	}
	return -1;
}

static void exti_set_edge(unsigned int line, enum hal_exti_edge edge) {
	uint32_t shift = line * 2;

	hal_irqstate_t state = hal_irq_save();
#ifdef FW89_BOARD_CPU_PMB8875
	if (line == HAL_EXTI_CAPCOM1_CC4) {
		/* The ringer's channel 5 (hal/ringin.h) is in the same register. */
		CAPCOM_CCM1(CAPCOM1_BASE) = (CAPCOM_CCM1(CAPCOM1_BASE) & ~CAPCOM_CCM1_MOD4) |
		                            ((uint32_t)edge << CAPCOM_CCM1_MOD4_SHIFT);
		hal_irq_restore(state);
		return;
	}
#endif
	SCU_EXTI_EDGE = (SCU_EXTI_EDGE & ~(3u << shift)) | ((uint32_t)edge << shift);
	hal_irq_restore(state);
}

static void exti_irq(int irq, void *arg) {
	(void)irq;
	struct exti_slot *slot = arg;
	unsigned int line = (unsigned int)(slot - exti_slots);

	*exti_src(line) = MOD_SRC_SRE | MOD_SRC_CLRR;
	if (slot->handler)
		slot->handler(line, slot->arg);
}

int hal_exti_attach(unsigned int line, enum hal_exti_edge edge, int prio,
        hal_exti_handler_t handler, void *arg) {
	if (!line_valid(line) || handler == NULL)
		return -1;

#ifdef FW89_BOARD_CPU_PMB8875
	/* A module that is off answers every other register with a bus error. */
	if (line == HAL_EXTI_CAPCOM1_CC4 && CAPCOM_CLC(CAPCOM1_BASE) & MOD_CLC_DISS)
		CAPCOM_CLC(CAPCOM1_BASE) = 1u << MOD_CLC_RMC_SHIFT;
#endif
	int irq = line_irq(line);
	*exti_src(line) = MOD_SRC_CLRR;
	exti_slots[line].handler = handler;
	exti_slots[line].arg = arg;
	exti_set_edge(line, edge);
	if (hal_irq_attach(irq, exti_irq, &exti_slots[line]) < 0)
		return -1;
	hal_irq_set_prio(irq, prio);
	hal_irq_enable(irq);
	return 0;
}

void hal_exti_detach(unsigned int line) {
	if (!line_valid(line))
		return;

	*exti_src(line) = MOD_SRC_CLRR;
	exti_set_edge(line, HAL_EXTI_OFF);
	hal_irq_disable(line_irq(line));
	exti_slots[line].handler = NULL;
}

void hal_exti_enable(unsigned int line) {
	if (line_valid(line))
		*exti_src(line) = MOD_SRC_SRE | MOD_SRC_CLRR;
}

void hal_exti_disable(unsigned int line) {
	if (line_valid(line))
		*exti_src(line) = MOD_SRC_CLRR;
}

bool hal_exti_pending(unsigned int line) {
	return line_valid(line) && (*exti_src(line) & MOD_SRC_SRR);
}
