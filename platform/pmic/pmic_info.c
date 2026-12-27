/* SPDX-License-Identifier: MIT */
/* PMIC identity, start-up record and switch-off (doc/hw/pmic.md). */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <board.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <platform/pmic.h>

static struct pmic_boot boot;
static bool done;

/* The registers as the last firmware or the reset left them, then the stock's values. */
static void set_start_values(void) {
	const struct fw89_board_pmic_stock *stock = hal_pmic_stock();
	uint8_t before[HAL_PMIC_START_MAX] = {0};
	char line[10 * HAL_PMIC_START_MAX + 1] = "";

	if (stock->start_count == 0)
		return;
	int ret = hal_pmic_start_values(before);
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "pmic: start values not set: %d", ret);
		return;
	}
	for (unsigned int i = 0, n = 0; i < stock->start_count; i++)
		n += (unsigned int)snprintf(line + n, sizeof(line) - n, " %02x:%02x>%02x",
		        stock->start[i][0], before[i], stock->start[i][1]);
	hal_log(HAL_LOG_INFO, "pmic: start values%s", line);
}

int pmic_init(void) {
	if (done)
		return 0;

	int ret = hal_pmic_init();
	if (ret < 0) {
		hal_log(HAL_LOG_ERR, "pmic: no answer: %d", ret);
		return ret;
	}
	boot.id = hal_pmic_id();
	boot.type = hal_pmic_type_of(boot.id);
	boot.known = boot.type != HAL_PMIC_TYPE_UNKNOWN;
	boot.turnoff_read = hal_pmic_turnoff_reason(&boot.turnoff) == 0;
	if (!boot.turnoff_read)
		boot.turnoff = 0xFF;
	if (hal_pmic_irq_status(boot.irq) < 0)
		boot.irq[0] = boot.irq[1] = 0xFF;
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

int pmic_stock_boot_rest(uint8_t before[3]) {
	return hal_pmic_stock_boot_rest(before);
}

int pmic_power_off(void) {
	return hal_pmic_power_off();
}

int pmic_crash_beep(void) {
	return hal_pmic_crash_beep(false);
}
