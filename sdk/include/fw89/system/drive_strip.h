/* SPDX-License-Identifier: MIT */
#pragma once
#include <fw89/app.h>
#include <fw89/fs.h>

/* Files' compact drive indicators in the title bar. The list hides these
 * once it scrolls, leaving the full width to the folder name. */
void fw89_title_drives(fw89_screen *s, unsigned visible, unsigned current);
