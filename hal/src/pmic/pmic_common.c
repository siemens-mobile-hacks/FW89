/* SPDX-License-Identifier: MIT */
/*
 * What every phone does with the D1094 in the same way (doc/hw/pmic.md), on the register access of
 * the chip's own driver: pmic.c on SGOLD2, sgold_pmic.c on SGOLD.
 */
#include <stdbool.h>
#include <stdint.h>

#include <hal/pmic.h>
#include <peripheral/pmic/D1094XX.h>

/* doc/hw/charging.md fact 5 */
#define IRQ_MASK_1_START 0x0Au
#define IRQ_MASK_2_START 0x40u

int hal_pmic_turnoff_reason(uint8_t *reason) {
	return hal_pmic_read(D1094XX_TURNOFF_REASON, reason);
}

int hal_pmic_irq_status(uint8_t status[2]) {
	int ret = hal_pmic_read(D1094XX_IRQ_STATUS_1, &status[0]);

	return ret < 0 ? ret : hal_pmic_read(D1094XX_IRQ_STATUS_2, &status[1]);
}

/* Once in a run, as the stock's: the start and the charger both ask. */
int hal_pmic_irq_masks_init(void) {
	static const uint8_t masks[][2] = {
	        {D1094XX_IRQ_MASK_1, IRQ_MASK_1_START},
	        {D1094XX_IRQ_MASK_2, IRQ_MASK_2_START},
	};
	static bool written;

	if (written)
		return 0;
	int ret = hal_pmic_write_seq(masks, sizeof(masks) / sizeof(masks[0]));
	written = ret == 0;
	return ret;
}
