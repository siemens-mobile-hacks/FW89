/* SPDX-License-Identifier: MIT */
/* PMIC identity, start-up record and switch-off (doc/hw/pmic.md). */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <hal/os.h>
#include <hal/pmic.h>
#include <platform/pmic.h>

static struct pmic_boot boot = {.turnoff = 0xFF, .irq = {0xFF, 0xFF}};
static bool done;

/* The registers as the last firmware or the reset left them, then the stock's values. */
static void set_start_values(void) {
	const uint8_t(*regs)[2] = NULL;
	uint8_t before[HAL_PMIC_START_MAX] = {0};
	char line[10 * HAL_PMIC_START_MAX + 1] = "";

	int count = hal_pmic_start_values(&regs, before);
	if (count < 0)
		hal_log(HAL_LOG_ERR, "pmic: start values not set: %d", count);
	if (count <= 0)
		return;
	for (unsigned int i = 0, n = 0; i < (unsigned int)count; i++)
		n += (unsigned int)snprintf(
		        line + n, sizeof(line) - n, " %02x:%02x>%02x", regs[i][0], before[i], regs[i][1]);
	hal_log(HAL_LOG_INFO, "pmic: start values%s", line);
}

int pmic_init(void) {
	struct hal_pmic_first first = {0};
	uint8_t irq[2];

	if (done)
		return 0;

	int ret = hal_pmic_first_contact(&first);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "pmic: no answer: %d", ret);
		return ret;
	}
	boot.id = first.id;
	boot.type = first.type;
	boot.known = boot.type != HAL_PMIC_TYPE_UNKNOWN;
	boot.turnoff_read = first.turnoff_read;
	if (boot.turnoff_read)
		boot.turnoff = first.turnoff;
	ret = hal_pmic_start_status(irq);
	if (ret == 0) {
		boot.irq[0] = irq[0];
		boot.irq[1] = irq[1];
	}
	done = true;

	unsigned int model, revision;
	bool dialog;
	pmic_id_decode(boot.id, &model, &revision, &dialog);
	const char *why =
	        boot.turnoff_read ? pmic_turnoff_name(pmic_turnoff_decode(boot.turnoff)) : NULL;
	/* doc/hw/pmic.md fact 35: the stock runs on with an unknown part, with that type's values. */
	hal_log(boot.known ? HAL_LOG_INFO : HAL_LOG_WARN,
	        "pmic: id 0x%02x (%s model %u revision %u, type %u%s), last turn-off 0x%02x %s",
	        boot.id, dialog ? "Dialog" : "ST", model, revision, boot.type,
	        boot.known ? "" : " unknown, as the stock", boot.turnoff, why ? why : "unknown");
	if (ret < 0 && ret != -ENODEV)
		hal_log(HAL_LOG_WARN, "pmic: start status not read: %d", ret);
	else if (ret == 0 && (irq[0] || irq[1]))
		hal_log(HAL_LOG_INFO, "pmic: status at start 0x%02x 0x%02x", irq[0], irq[1]);

	ret = hal_pmic_usb_boot();
	if (ret != 0 && ret != -ENOTSUP)
		hal_log(HAL_LOG_ERR, "pmic: USB supply init failed (%d)", ret);
	set_start_values();
	return 0;
}

const struct pmic_boot *pmic_boot_info(void) {
	return &boot;
}

int pmic_turnoff_read(uint8_t *raw) {
	return hal_pmic_turnoff_reason(raw);
}
