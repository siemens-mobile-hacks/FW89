/* SPDX-License-Identifier: MIT */
/* Made-up sensors in the form of tools/re/stock_sgold_camera.py's private header: register 1 tells
 * that one is there, 20 gets each mode's number and more, 31 the brightness. */
#pragma once
#include <siecamera_epson.h>

struct fw89_sgold_phone {
	char name[6];
	bool old_bus;
	uint8_t count, sensors[7];
};
#ifdef FW89_SGOLD_CAMERA_IMPLEMENTATION
#define LE(v) (v) & 0xff, (v) >> 8
static const uint8_t fw89_sgold_camera_code[] = {SIECAMERA_END,
        /* 1: probe */ SIECAMERA_EXPECT, LE(1), LE(0xff), LE(0x55), LE(0x55), 0, SIECAMERA_END,
        /* 12: init */ SIECAMERA_SPEED, 2, SIECAMERA_END,
        /* 15: off */ SIECAMERA_POWER, SIECAMERA_PART_BUS, SIECAMERA_POWER, SIECAMERA_PART_CLOCK,
        SIECAMERA_POWER, SIECAMERA_PART_RESET, SIECAMERA_POWER, SIECAMERA_PART_SUPPLY,
        SIECAMERA_END,
#define MODE(n) SIECAMERA_WRITE, 1, 0x20, 0x10 + (n), SIECAMERA_END
        /* 24 */ MODE(0), /* 29 */ MODE(3), /* 34 */ MODE(4), /* 39 */ MODE(7),
#define BRIGHT(n) SIECAMERA_WRITE, 1, 0x31, (n), SIECAMERA_END
        /* 44 */ BRIGHT(0), BRIGHT(1), BRIGHT(2), BRIGHT(3), BRIGHT(4), BRIGHT(5), BRIGHT(6)};
static const uint16_t fw89_sgold_camera_select[] = {0, 44, 49, 54, 59, 64, 69, 74};
#define SENSOR(w, h)                                                                          \
	{.id = 7, .bus = 0x30, .input = 0x20, .width = (w), .height = (h), .probe = 1, .init = 12, \
	        .off = 15, .mode = {24, 24, 24, 29, 34, 29, 29, 39}, .bright = 1}
static const struct siecamera_script_sensor fw89_sgold_camera_sensors[] = {
        SENSOR(1280, 1024), SENSOR(1280, 960), SENSOR(640, 480), SENSOR(352, 288)};
static const struct fw89_sgold_phone fw89_sgold_camera_phones[] = {{"s65", 1, 2, {1, 0}},
        {"s66", 1, 2, {1, 0}},
        {"cx75", 0, 1, {0}}, {"cx65", 1, 1, {2}}, {"c65", 1, 1, {3}}, {"sp65", 0, 0, {0}}};
#endif
