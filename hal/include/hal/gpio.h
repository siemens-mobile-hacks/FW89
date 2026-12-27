/* SPDX-License-Identifier: MIT */
/*
 * GPIO pins and the SCU's external interrupt lines (doc/hw/keypad.md, "GPIO and external
 * interrupts"; doc/hw/sl65-slider.md). Pins are the CPU's GPIO numbers, as boardgen's
 * FW89_GPIO_<name> gives them.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define HAL_GPIO_PINS 114

/*
 * A pin's configuration, one word with the layout of its GPIO_PIN register: input and output
 * function select, manual (GPIO) mode, level, direction, open drain, pull and the enable for
 * the input path. hal_gpio_config() writes it as it is.
 */
#define HAL_GPIO_IN_ALT(n)  ((uint32_t)(n) + 1u)        /* input function ALTn, n = 0..6 */
#define HAL_GPIO_OUT_ALT(n) (((uint32_t)(n) + 1u) << 4) /* output function ALTn, n = 0..6 */
#define HAL_GPIO_MANUAL     (1u << 8)                   /* GPIO mode; else the ALT functions */
#define HAL_GPIO_HIGH       (1u << 9)                   /* output level; reads the pin level */
#define HAL_GPIO_OUTPUT     (1u << 10)
#define HAL_GPIO_OPENDRAIN  (1u << 12)
#define HAL_GPIO_PULLUP     (1u << 13)
#define HAL_GPIO_PULLDOWN   (2u << 13)
#define HAL_GPIO_ENAQ       (1u << 15)

void hal_gpio_config(unsigned int pin, uint32_t config);
uint32_t hal_gpio_get_config(unsigned int pin);
/* The pin's level, in any mode. */
bool hal_gpio_read(unsigned int pin);
/* Sets the output level of a pin in manual mode. */
void hal_gpio_write(unsigned int pin, bool high);

/* External interrupt lines: EXTI0..7 of the SCU, and on the PMB8875 one CAPCOM channel used as an
 * edge input. */
#define HAL_EXTI_CAPCOM1_CC4 8
#define HAL_EXTI_LINES       9

enum hal_exti_edge {
	HAL_EXTI_OFF,
	HAL_EXTI_RISING,
	HAL_EXTI_FALLING,
	HAL_EXTI_BOTH,
};

typedef void (*hal_exti_handler_t)(unsigned int line, void *arg);

/*
 * The external interrupt line a pin feeds when its input function is *alt; -1 if it feeds
 * none. Covers the pins FW89 uses (doc/hw/keypad.md).
 */
int hal_gpio_exti_line(unsigned int pin, unsigned int *alt);

/*
 * Sets the line's edge, attaches the handler at the VIC with the given priority and leaves
 * the line disabled with no request pending. The handler runs in interrupt context with the
 * request already cleared. Returns 0, or a negative value for a bad line or a failed attach.
 */
int hal_exti_attach(unsigned int line, enum hal_exti_edge edge, int prio,
        hal_exti_handler_t handler, void *arg);
/* Whether an enabled line's request waits for its interrupt. */
bool hal_exti_pending(unsigned int line);
/* Masks the line, sets its edge to off and detaches the handler. */
void hal_exti_detach(unsigned int line);
/* Enable clears a request that arrived while the line was disabled. */
void hal_exti_enable(unsigned int line);
void hal_exti_disable(unsigned int line);
