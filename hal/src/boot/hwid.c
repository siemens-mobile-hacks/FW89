/* SPDX-License-Identifier: MIT */
/* Hardware ID (doc/hw/boot-handover.md, "Hardware ID", facts 22-25). */
#include <stdint.h>

#include <board.h>
#include <pmb887x.h>
#include <hal/boot.h>

/* Bit n of the code is pins[n]. */
static const uint8_t pins[] = {
        FW89_GPIO_HW_DET_MOB_TYPE1,
        FW89_GPIO_HW_DET_MOB_TYPE2,
        FW89_GPIO_HW_DET_MOB_TYPE3,
        FW89_GPIO_HW_DET_MOB_TYPE4,
};

uint32_t hal_boot_straps(void) {
	uint32_t bits = 0;

	/* Software-controlled input without pull; afterwards ENAQ as the stock leaves it (fact 23). */
	for (unsigned i = 0; i < sizeof(pins); i++)
		GPIO_PIN(pins[i]) = GPIO_PS_MANUAL;
	for (unsigned i = 0; i < sizeof(pins); i++) {
		if (GPIO_PIN(pins[i]) & GPIO_DATA)
			bits |= 1u << i;
		GPIO_PIN(pins[i]) = GPIO_PS_MANUAL | GPIO_ENAQ;
	}
	return bits;
}

uint32_t hal_boot_hwid(void) {
	return 400 + hal_boot_straps();
}
