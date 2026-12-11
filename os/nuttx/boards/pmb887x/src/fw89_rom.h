/* SPDX-License-Identifier: MIT */
#pragma once

/* Mounts the image's own read-only files on /rom, if it carries any: fw89_rom.c. */
int fw89_rom_mount(void);
