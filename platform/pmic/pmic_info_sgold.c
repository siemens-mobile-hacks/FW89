/* SPDX-License-Identifier: MIT */
/* The PMIC's identity and start-up record on SGOLD, whose driver has the PMIC's start values
 * (hal/src/i2c/sgold_light.c). */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/os.h>
#include <hal/sgold.h>
#include <platform/pmic.h>

static struct pmic_boot boot = {.turnoff = 0xFF, .irq = {0xFF, 0xFF}};

int pmic_init(void) {
	unsigned int model, revision;
	bool dialog;

	boot.known = hal_sgold_pmic_start(&boot.id, &boot.turnoff, &boot.turnoff_read);
	if (!boot.turnoff_read)
		boot.turnoff = 0xFF;
	boot.type = boot.known ? 0 : 15; /* doc/hw/pmic.md fact 16 */
	pmic_id_decode(boot.id, &model, &revision, &dialog);
	const char *why =
	        boot.turnoff_read ? pmic_turnoff_name(pmic_turnoff_decode(boot.turnoff)) : NULL;
	hal_log(boot.known && boot.turnoff_read ? HAL_LOG_INFO : HAL_LOG_WARN,
	        "pmic: id 0x%02x (%s model %u revision %u%s), last turn-off 0x%02x %s", boot.id,
	        dialog ? "Dialog" : "ST", model, revision, boot.known ? "" : ", unknown", boot.turnoff,
	        why ? why : "unknown");
	return boot.turnoff_read ? 0 : -EIO;
}

const struct pmic_boot *pmic_boot_info(void) {
	return &boot;
}

int pmic_turnoff_read(uint8_t *raw) {
	return hal_sgold_pmic_read(HAL_SGOLD_PMIC_TURNOFF, raw) ? 0 : -EIO;
}
