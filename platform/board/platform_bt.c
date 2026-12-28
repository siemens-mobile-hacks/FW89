/* SPDX-License-Identifier: MIT */
#include <board.h>
#include <platform/bluetooth.h>
#include <hal/bluetooth.h>

#if __has_include(<fw89_bt_script.h>)
#include <fw89_bt_script.h>
#else
static inline const uint8_t *bt_bundled_script(size_t *size) {
	*size = 0;
	return NULL;
}
#endif

const uint8_t *platform_bt_script(size_t *size) {
	return bt_bundled_script(size);
}

bool platform_bt_present(void) {
	return fw89_board()->bluetooth != FW89_BT_NONE;
}

int platform_bt_open(void) {
	return hal_bt_open();
}

int platform_bt_set_baud(uint32_t baud) {
	return hal_bt_set_baud(baud);
}

void platform_bt_close(void) {
	hal_bt_close();
}

int platform_bt_write(const uint8_t *data, size_t size) {
	return hal_bt_write(data, size, true);
}

int platform_bt_write_polled(const uint8_t *data, size_t size) {
	return hal_bt_write(data, size, false);
}

int platform_bt_read(uint8_t *data, size_t size) {
	return hal_bt_read(data, size);
}

void platform_bt_dump(const char *why) {
	hal_bt_dump(why);
}

void platform_bt_wait(size_t count, unsigned timeout_ms) {
	hal_bt_wait(count, timeout_ms);
}

void platform_bt_wait_idle(size_t count, unsigned timeout_ms) {
	hal_bt_wait_idle(count, timeout_ms);
}

void platform_bt_wait_sound(size_t count, unsigned timeout_ms) {
	hal_bt_wait_sound(count, timeout_ms);
}

void platform_bt_kick(void) {
	hal_bt_kick();
}
