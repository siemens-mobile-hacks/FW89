/* SPDX-License-Identifier: MIT */
/*
 * RAM boot: the image's page CRCs checked on the phone, twice (doc/ramboot.md "Image check"):
 * (a) first thing in hal_boot_early(), before anything in SDRAM is written and before the clock
 * switch, at the loader's clock; (b) after the clock switch and the DMA stop. Polled USART0 only.
 * A damaged image is reported and the phone switched off; nothing else is powered up.
 */
#include <stdint.h>

#include <hal/boot.h>
#include <hal/usart.h>
#include <hal/wdt.h>
#include <hal/stm.h>

#include "boot-internal.h"
#include "imgcheck.h"

/* The image's first byte (the linker scripts). */
extern const uint8_t _fw89_header[];

static struct imgcheck_crc crc_tables HAL_SRAM_NOINIT;

static void console_putc(char c) {
	if (c == '\n')
		hal_usart0_putc('\r');
	hal_usart0_putc(c);
}

static void serve(void) {
	(void)hal_pmic_wdt_poll();
}

void hal_boot_image_check(char which, uint32_t baud) {
	if (which == 'a')
		imgcheck_crc_init(&crc_tables);
	if (baud)
		hal_usart0_init(baud);
	else
		hal_usart0_autobaud_off();

	const struct imgcheck_io io = {
	        .putc = console_putc,
	        .poll = serve,
	        .now_us = hal_stm_us,
	        .cpu_mhz = hal_clock_cpu_hz() / 1000000,
	};

	if (imgcheck_run(_fw89_header, HAL_SDRAM_SIZE, which, &crc_tables, &io) != IMGCHECK_BAD) {
		hal_usart0_flush();
		return;
	}
	hal_usart0_puts("imgcheck: ");
	hal_usart0_putc(which);
	hal_usart0_puts(" stopped: FW89's image in RAM is damaged; switching the phone off\r\n");
	hal_usart0_flush();
	hal_pmic_wdt_force_off(true);
}
