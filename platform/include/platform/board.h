/* SPDX-License-Identifier: MIT */
/* Which phone FW89 runs on, as the detection at start found it (D84, hal/board.h). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The board's name: "el71", "e71", "s75", "s68", "c81". */
const char *platform_board_name(void);

/* The image's name: "sgold2-240x320", "sgold2-132x176". */
const char *platform_board_image(void);

/* The phone as fw89_device_info() reports it (sdk/include/fw89/device.h). */
struct platform_board_device {
	const char *model; /* "S75" */
	const char *chip;  /* "PMB8876" */
	unsigned int hardware_id;
	bool slider;   /* over the number keys */
	bool has_card; /* physical slot, even when empty */
};
void platform_board_device(struct platform_board_device *out);

/* The phone's keys with a role that does something everywhere (enum input_role): what Settings calls
 * the role's key, the string keys.key.<name>, or NULL where the phone has no such key. unset: it
 * does nothing until the user gives it an action. */
const char *platform_board_key(unsigned int role, bool *unset);

/* What the detection read, as one line without a newline ("chip 1b00 rev 13, flash cs0 ...");
 * truncated to size. Returns the length it needed. */
size_t platform_board_detection(char *buf, size_t size);

/* Two optional two-byte BCD emergency numbers from the read-only device settings. */
bool platform_board_ecc(uint8_t records[4]);
