// SPDX-License-Identifier: MIT
#include <pmb887x.h>

int example_main(void);

/* The BSP drives SERIAL_EN low only after it has requested the pull-up. */
int main(void) {
	GPIO_PIN(GPIO_SERIAL_EN) = GPIO_PS_MANUAL | GPIO_DIR_OUT | GPIO_DATA_LOW;
	return example_main();
}
