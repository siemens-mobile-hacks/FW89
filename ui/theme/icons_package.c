/* SPDX-License-Identifier: MIT */
/* The icons package's library: ui/theme/icons.c pins it to learn when the package's files, the
 * icon packs, can be read. */
#include <fw89/package.h>

FW89_LIBRARY("icons", "1.0");

const char fw89_icons[] = "icons";
FW89_EXPORT(fw89_icons);
