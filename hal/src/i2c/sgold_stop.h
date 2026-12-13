/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <hal/stm.h>
#include <pmb887x.h>

/* S66 A09708AC, doc/hw/pmic-stock-writes.md. The final byte was already
 * counted. The controller can release the bus without leaving IRQE set. */
static inline bool s66_stop(void) {
	uint32_t start = hal_stm_us();
	bool requested = false;
	do {
		uint32_t status = I2C_SYSCON;
		if ((status & (I2C_SYSCON_AL | I2C_SYSCON_IRQP)) ||
		        (status & I2C_SYSCON_MOD) != I2C_SYSCON_MOD_MASTER)
			return false;
		if (!(status & (I2C_SYSCON_BB | I2C_SYSCON_BUM)))
			return true;
		if (!requested && (status & I2C_SYSCON_BB)) {
			I2C_WHBSYSCON = I2C_WHBSYSCON_CLRBUM;
			requested = true;
		}
		if (status & I2C_SYSCON_IRQE)
			return true;
	} while (hal_stm_us() - start < 3000);
	return false;
}
