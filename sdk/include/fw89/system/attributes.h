/* SPDX-License-Identifier: MIT */
/* File attribute bits shared by the card and phone drives. Only the
 * capabilities returned for a path may be changed. */
#pragma once

enum fw89_attribute {
	FW89_ATTR_READONLY = 1,
	FW89_ATTR_HIDDEN = 2,
	FW89_ATTR_SYSTEM = 4,
	FW89_ATTR_ARCHIVE = 32
};
int fw89_attributes(const char *path, unsigned *mask);
int fw89_attributes_change(const char *path, unsigned set, unsigned clear);
