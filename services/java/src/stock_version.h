/* SPDX-License-Identifier: MIT */
/*
 * The newest stock firmware of each phone FW89 runs on (doc/java.md "System properties", D68):
 * com.siemens.OSVersion, and the version in "SIE-<model>/<version>" for a suite that asks for
 * the Siemens platform string. From the dumps' model records (tools/fw_scan.py) and the boards'
 * own stock firmware (doc/hw/firmware-versions.md, doc/sgold-port.md).
 */
#pragma once

#include <stddef.h>
#include <string.h>

struct java_stock_version {
	const char *model; /* as the board descriptor names it (platform_board_device) */
	const char *version;
};

static const struct java_stock_version java_stock_versions[] = {
        {"EL71", "45"}, {"E71", "45"},  {"S75", "52"},  {"S68", "52"},  {"S66", "54"},
        {"S65", "58"},  {"SP65", "50"}, {"CX65", "50"}, {"CX70", "56"}, {"M65", "58"},
        {"C75", "24"},  {"ME75", "24"}, {"CX75", "25"}, {"M75", "25"},  {"SK65", "50"},
        {"C65", "56"},  {"C6V", "25"},  {"C72", "22"},  {"CF75", "23"}, {"SL65", "53"},
        {"C81", "51"},
};

/* The model's version; "0" for a phone that matches no board (still a number: MicroReader and
   Slovarik parse it without a guard). */
static inline const char *java_stock_version(const char *model) {
	for (size_t i = 0; i < sizeof(java_stock_versions) / sizeof(java_stock_versions[0]); i++)
		if (model && strcmp(model, java_stock_versions[i].model) == 0)
			return java_stock_versions[i].version;
	return "0";
}
