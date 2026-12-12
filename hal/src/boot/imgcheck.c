/* SPDX-License-Identifier: MIT */
/*
 * RAM boot: the image's page CRCs checked on the phone, twice (doc/ramboot.md "Image check"):
 * (a) first thing in hal_boot_early(), before anything in SDRAM is written and before the clock
 * switch, at the loader's clock; (b) after the clock switch and the DMA stop. Polled USART0 only.
 * A damaged image is reported and the phone switched off; nothing else is powered up.
 */
#include <stddef.h>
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

/* The card patch's page list (imgcheck.h), when it is there and matches this image; a cable boot
   leaves whatever SDRAM held. */
static const uint32_t *page_sources(uint32_t *pages) {
	const uint32_t *l = (const uint32_t *)(HAL_SDRAM_BASE + IMGCHECK_SRC_OFF);
	uint32_t size = *(const uint32_t *)(_fw89_header + 0x5C);
	uint32_t n = l[1], check = l[0] ^ n;

	*pages = 0;
	if (l[0] != IMGCHECK_SRC_MAGIC || n != (size + IMGCHECK_PAGE - 1) / IMGCHECK_PAGE ||
	    n > IMGCHECK_SRC_MAX || l[3] != HAL_SDRAM_BASE)
		return NULL;
	for (uint32_t k = 0; k < n; k++)
		check ^= l[4 + k];
	if (check != l[2])
		return NULL;
	*pages = n;
	return l + 4;
}

void hal_boot_image_check(char which, uint32_t baud) {
	if (which == 'a')
		imgcheck_crc_init(&crc_tables);
	if (baud)
		hal_usart0_init(baud);
	else
		hal_usart0_autobaud_off();

	uint32_t src_pages;
	const uint32_t *src = page_sources(&src_pages);
	const struct imgcheck_io io = {
	        .putc = console_putc,
	        .poll = serve,
	        .now_us = hal_stm_us,
	        .cpu_mhz = hal_clock_cpu_hz() / 1000000,
	        .src = src,
	        .src_pages = src_pages,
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
