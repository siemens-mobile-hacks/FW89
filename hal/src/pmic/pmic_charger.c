/* SPDX-License-Identifier: MIT */
/* PM_CHARGE_UC and the PMIC interrupt (doc/hw/charging.md facts 5, 18). */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>

#include <board.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#endif
#include <pmb887x.h>
#include <hal/os.h>
#include <hal/pmic.h>

#define CHARGE_UC_OUT_LOW  (GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW)
#define CHARGE_UC_OUT_HIGH (GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_HIGH)
/* The PMB8875 has PM_INT on VIC line 53 with its edge in SCU_EXTI_EDGE bits 10-11, as the S66 and
 * S65 stocks set it up (S66v34 A1006870-A10068AC, doc/hw/sgold-s66-charging.md); the PMB8876 on 56
 * with bits 16-17. */
#define PMIC_IRQ        VIC_SCU_PM_INT_IRQ
#define PM_INT_EDGE     SCU_EXTI_EDGE_PM_INT
#define PM_INT_RISING   SCU_EXTI_EDGE_PM_INT_RISING

/* Driven at least once: other boards may use the pin for something else. */
static bool driven;
/* A crash put the gate low: it stays low until the reset. */
static volatile bool crashed;

void hal_pmic_charge_uc_low(void) {
	driven = true;
	GPIO_PIN(FW89_GPIO_PM_CHARGE_UC) = CHARGE_UC_OUT_LOW;
}

void hal_pmic_charge_uc_high(void) {
	if (!crashed) {
		driven = true;
		GPIO_PIN(FW89_GPIO_PM_CHARGE_UC) = CHARGE_UC_OUT_HIGH;
	}
	/* Also when the crash came between the test and the write. */
	if (crashed)
		hal_pmic_charge_uc_crash_low();
}

bool hal_pmic_charge_uc_is_high(void) {
	return driven && (GPIO_PIN(FW89_GPIO_PM_CHARGE_UC) & GPIO_DATA_HIGH) != 0;
}

void hal_pmic_charge_uc_crash_low(void) {
	crashed = true;
	if (driven)
		GPIO_PIN(FW89_GPIO_PM_CHARGE_UC) = CHARGE_UC_OUT_LOW;
}

static hal_pmic_irq_handler_t irq_handler;
static void *irq_arg;

static void pmic_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	SCU_PM_INT_SRC = MOD_SRC_SRE | MOD_SRC_CLRR;
	if (irq_handler)
		irq_handler(irq_arg);
}

int hal_pmic_irq_attach(hal_pmic_irq_handler_t handler, void *arg) {
	if (handler == NULL)
		return -EINVAL;
	irq_handler = handler;
	irq_arg = arg;

	hal_irqstate_t state = hal_irq_save();
	SCU_EXTI_EDGE = (SCU_EXTI_EDGE & ~PM_INT_EDGE) | PM_INT_RISING;
	SCU_PM_INT_SRC |= MOD_SRC_CLRR;
	hal_irq_restore(state);
	if (hal_irq_attach(PMIC_IRQ, pmic_irq, NULL) < 0)
		return -EIO;
	hal_irq_set_prio(PMIC_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_irq_enable(PMIC_IRQ);
	state = hal_irq_save();
	SCU_PM_INT_SRC |= MOD_SRC_SRE;
	hal_irq_restore(state);
	return 0;
}
