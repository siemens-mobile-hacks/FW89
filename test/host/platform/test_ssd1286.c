/* SPDX-License-Identifier: MIT */
#include <errno.h>

#include <hal/os.h>

#include "../lib/check.h"
#include "panel.h"

static struct reg_write {
	uint8_t index;
	uint16_t value;
} writes[32];
static size_t count, fail_at = SIZE_MAX;
static bool got_index;
static unsigned waited;

int hal_dif_write_cmd(const uint8_t *bytes, size_t n) {
	CHECK_INT(n, 1);
	CHECK(!got_index);
	if (count == fail_at)
		return -EIO;
	if (n != 1 || count >= sizeof(writes) / sizeof(writes[0]))
		return -EINVAL;
	writes[count].index = bytes[0];
	got_index = true;
	return 0;
}

int hal_dif_write_data(const uint8_t *bytes, size_t n) {
	CHECK_INT(n, 2);
	CHECK(got_index);
	if (n != 2 || !got_index)
		return -EINVAL;
	writes[count++].value = (uint16_t)((uint16_t)bytes[0] << 8 | bytes[1]);
	got_index = false;
	return 0;
}

void panel_reset(unsigned int settle_ms) {
	(void)settle_ms;
	CHECK(false);
}

void hal_msleep(uint32_t ms) {
	waited += ms;
}

static void check_wake(uint16_t entry_mode) {
	/* Normal mode through the DIF, doc/hw/s75-s68-panels.md. */
	const struct reg_write expected[] = {
	        {0x00, 0x0001},
	        {0x10, 0x1f92},
	        {0x11, 0x0014},
	        {0x28, 0x0006},
	        {0x00, 0x0001},
	        {0x10, 0x1f92},
	        {0x11, 0x0014},
	        {0x02, 0x0000},
	        {0x12, 0x040b},
	        {0x03, entry_mode},
	        {0x01, 0x31af},
	        {0x07, 0x0033},
	        {0x42, 0xaf00},
	        {0x21, 0x0000},
	        {0x44, 0x8300},
	        {0x45, 0xaf00},
	        {0x2c, 0x3000},
	        {0x29, 0x0000},
	        {0x13, 0x3000},
	        {0x2d, 0x310f},
	};
	size_t n = sizeof(expected) / sizeof(expected[0]);
	count = 0;
	CHECK_INT(panel_ssd1286.sleep(false), 0);
	CHECK_INT(count, n);
	CHECK_INT(waited, 0);
	for (size_t i = 0; i < n; i++) {
		CHECK_INT(writes[i].index, expected[i].index);
		CHECK_INT(writes[i].value, expected[i].value);
	}
}

int main(void) {
	CHECK_INT(panel_ssd1286.sleep(true), 0);
	CHECK_INT(count, 2);
	CHECK_INT(writes[0].index, 0x07);
	CHECK_INT(writes[0].value, 0x0000);
	CHECK_INT(writes[1].index, 0x10);
	CHECK_INT(writes[1].value, 0x1f93);
	check_wake(0x6830);

	const struct panel_mode mirrored = {.mirror_x = true};
	CHECK_INT(panel_ssd1286.set_mode(&mirrored), 0);
	count = 0;
	fail_at = 4;
	CHECK_INT(panel_ssd1286.sleep(false), -EIO);
	CHECK_INT(count, 4);
	fail_at = SIZE_MAX;
	check_wake(0x6820);
	return check_result("ssd1286 sleep and wake");
}
