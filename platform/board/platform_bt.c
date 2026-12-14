/* SPDX-License-Identifier: MIT */
#include <platform/bluetooth.h>
#include <hal/bluetooth.h>

int platform_bt_open(void) {
	return hal_bt_open();
}

void platform_bt_close(void) {
	hal_bt_close();
}

int platform_bt_write(const uint8_t *data, size_t size) {
	return hal_bt_write(data, size);
}

int platform_bt_read(uint8_t *data, size_t size) {
	return hal_bt_read(data, size);
}

void platform_bt_dump(const char *why) {
	hal_bt_dump(why);
}
