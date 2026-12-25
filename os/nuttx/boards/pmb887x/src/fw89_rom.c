/* SPDX-License-Identifier: MIT */
/*
 * /rom: files carried in the image itself, read only (doc/decisions.md D68): FW89's MIDP 2.0
 * classes, which javad reads as JAVA_MIDP_JAR, and the icon packs (ui/theme/icons.c).
 * tools/romfs.py makes the ROMFS image and the userland links it in as fw89_rom ... fw89_rom_end
 * (services/init/CMakeLists.txt); an image without it has no /rom. A RAM disk over the image's own
 * bytes, so nothing is copied: ROMFS reads through the disk's XIP base, from the flash in a flash
 * image and from SDRAM in a RAM-boot one, and a RAM boot's /data is not written for it.
 *
 * Console lines:
 *   rom: /rom romfs, <k> KiB
 *   rom: FAIL <step> <error>
 */
#include <nuttx/config.h>

#include <stdint.h>
#include <sys/mount.h>
#include <syslog.h>

#include <nuttx/drivers/ramdisk.h>
#include <nuttx/fs/fs.h>

#include "fw89_rom.h"

#define ROM_MINOR 0
#define ROM_DEV "/dev/ram0"
#define ROM_SECTOR 512

extern const uint8_t fw89_rom[] __attribute__((weak));
extern const uint8_t fw89_rom_end[] __attribute__((weak));

int fw89_rom_mount(void) {
	if (!fw89_rom || !fw89_rom_end)
		return 0;
	uint32_t size = (uint32_t)(fw89_rom_end - fw89_rom);
	int ret = romdisk_register(ROM_MINOR, fw89_rom, size / ROM_SECTOR, ROM_SECTOR);
	if (ret < 0) {
		syslog(LOG_ERR, "rom: FAIL register %d\n", ret);
		return ret;
	}
	ret = nx_mount(ROM_DEV, "/rom", "romfs", MS_RDONLY, NULL);
	if (ret < 0) {
		syslog(LOG_ERR, "rom: FAIL mount %d\n", ret);
		return ret;
	}
	syslog(LOG_INFO, "rom: /rom romfs, %lu KiB\n", (unsigned long)(size >> 10));
	return 0;
}
