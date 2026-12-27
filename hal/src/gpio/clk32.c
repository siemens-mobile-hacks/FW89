/* SPDX-License-Identifier: MIT */
#include <hal/clk32.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <pmb887x.h>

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
