/* SPDX-License-Identifier: MIT */
/* The PMIC's identity and start-up record on SGOLD, whose driver has the PMIC's start values
 * (hal/src/i2c/sgold_light.c). */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/sgold.h>
#include <platform/pmic.h>

static struct pmic_boot boot = {.turnoff = 0xFF, .irq = {0xFF, 0xFF}};

/* The stock's pasic_init writes the masks and reads the status once without checking it for faults:
 * events latched before the start don't count (doc/hw/sgold-s66-charging.md fact 2). */
static void drop_old_events(void) {
	uint8_t irq[2];

	if (hal_pmic_irq_masks_init() < 0 || hal_pmic_irq_status(irq) < 0) {
		hal_log(HAL_LOG_WARN, "pmic: start status not read");
		return;
	}
	boot.irq[0] = irq[0];
	boot.irq[1] = irq[1];
	if (irq[0] || irq[1])
		hal_log(HAL_LOG_INFO, "pmic: status at start 0x%02x 0x%02x", irq[0], irq[1]);
}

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
	if (boot.known)
		drop_old_events();
	return boot.turnoff_read ? 0 : -EIO;
}

const struct pmic_boot *pmic_boot_info(void) {
	return &boot;
}

int pmic_turnoff_read(uint8_t *raw) {
	return hal_sgold_pmic_read(HAL_SGOLD_PMIC_TURNOFF, raw) ? 0 : -EIO;
}
