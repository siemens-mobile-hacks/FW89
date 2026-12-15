/* SPDX-License-Identifier: MIT */
/* The PD161971A driver's bus traffic against the stock sequences (doc/hw/display.md 77-84). */
#include <stdio.h>
#include <string.h>

#include <hal/dif.h>
#include <hal/os.h>

#include "../lib/check.h"
#include "panel.h"

/* One event a line: "C xx", "D xx", "reset 0/1", "sleep n", "timing tim1 tim2". */
static char log_buf[16384];
static size_t log_len;

static void event(const char *fmt, unsigned long a, unsigned long b) {
	int n = snprintf(log_buf + log_len, sizeof(log_buf) - log_len, fmt, a, b);

	CHECK(n > 0 && (size_t)n < sizeof(log_buf) - log_len);
	if (n > 0 && (size_t)n < sizeof(log_buf) - log_len)
		log_len += (size_t)n;
}

static void clear_log(void) {
	log_len = 0;
	log_buf[0] = '\0';
}

int hal_dif_write_cmd(const uint8_t *bytes, size_t n) {
	for (size_t i = 0; i < n; i++)
		event("C %02lx\n", bytes[i], 0);
	return 0;
}

int hal_dif_write_data(const uint8_t *bytes, size_t n) {
	for (size_t i = 0; i < n; i++)
		event("D %02lx\n", bytes[i], 0);
	return 0;
}

int hal_dif_set_write_timing(uint32_t tim1, uint32_t tim2) {
	event("timing %08lx %08lx\n", tim1, tim2);
	return 0;
}

void hal_dif_panel_reset(bool active) {
	event("reset %lu\n", active ? 0 : 1, 0);
}

void hal_msleep(uint32_t ms) {
	event("sleep %lu\n", ms, 0);
}

int panel_write_pixels(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	(void)px;
	(void)n;
	(void)done;
	(void)arg;
	return 0;
}

/* The expected log for the 128 RGBSET bytes after "C 2d". */
static void expect_rgbset(char *out, size_t size) {
	size_t len = 0;

	len += (size_t)snprintf(out + len, size - len, "C 2d\n");
	for (unsigned int i = 0; i < 128; i++) {
		unsigned int v = i < 32 ? (i == 31 ? 0x3F : i * 2)
		                 : i < 96 ? i - 32
		                          : (i - 96 == 31 ? 0x3F : (i - 96) * 2);
		len += (size_t)snprintf(out + len, size - len, "D %02x\n", v);
	}
}

int main(void) {
	static char want[16384];
	char rgb[4096];
	static const struct panel_mode upright = {0}, flipped = {.mirror_x = true, .mirror_y = true};

	CHECK_STR(panel_pd161971a.name, "pd161971a");
	CHECK_INT(panel_pd161971a.width, 240);
	CHECK_INT(panel_pd161971a.height, 320);

	clear_log();
	CHECK_INT(panel_pd161971a.init(), 0);
	expect_rgbset(rgb, sizeof(rgb));
	snprintf(want, sizeof(want),
	        "timing 00010400 03010400\n"
	        "reset 0\nsleep 47\nreset 1\nsleep 47\nreset 0\nsleep 47\nreset 1\nsleep 47\n"
	        "C 11\nsleep 10\n%sC 3a\nD 05\nsleep 10\nC 36\nD 00\nC 29\n",
	        rgb);
	CHECK_STR(log_buf, want);

	clear_log();
	CHECK_INT(panel_pd161971a.set_mode(&upright), 0);
	CHECK_STR(log_buf, "C 36\nD 00\n");
	clear_log();
	CHECK_INT(panel_pd161971a.set_mode(&flipped), 0);
	CHECK_STR(log_buf, "C 36\nD c0\n");

	clear_log();
	CHECK_INT(panel_pd161971a.set_window(16, 300, 239, 319), 0);
	CHECK_STR(log_buf, "C 2a\nD 00\nD 10\nD 00\nD ef\n"
	                   "C 2b\nD 01\nD 2c\nD 01\nD 3f\nC 2c\n");

	clear_log();
	CHECK_INT(panel_pd161971a.sleep(true), 0);
	CHECK_STR(log_buf, "C 10\n");
	clear_log();
	CHECK_INT(panel_pd161971a.sleep(false), 0);
	CHECK_STR(log_buf, "C 11\nsleep 10\nC 38\nC 13\nC 20\nC 29\n");

	clear_log();
	CHECK_INT(panel_pd161971a.off(), 0);
	CHECK_STR(log_buf, "C 28\nsleep 693\nC 10\nreset 0\n");
	return check_result("pd161971a");
}
