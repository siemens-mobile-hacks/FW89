/* SPDX-License-Identifier: MIT */
/*
 * RAM-boot builds with Java (FW89_RAMBOOT_JAVA) carry FW89's MIDP 2.0 classes in the payload and
 * write them to JAVA_MIDP_JAR before javad starts: their /data is the phone's own FFS, with the
 * changes in RAM, and has no FW89 files.
 *
 * Console line: fw89_main: midp <k> KiB in /data/java/lib (or the error)
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>

#include "java/java.h"
#include "ram_java.h"

struct ram_file {
	const char *name;
	const uint8_t *data;
	uint32_t size;
};

extern const struct ram_file ram_java_lib[];

void ram_java_install(void) {
	const struct ram_file *jar = &ram_java_lib[0];

	mkdir(JAVA_DIR, 0755);
	mkdir(JAVA_LIB_DIR, 0755);
	FILE *f = fopen(JAVA_MIDP_JAR, "wb");
	size_t done = f ? fwrite(jar->data, 1, jar->size, f) : 0;
	if (!f || fclose(f) != 0 || done != jar->size) {
		printf("fw89_main: midp FAIL %d\n", -errno);
		return;
	}
	printf("fw89_main: midp %lu KiB in " JAVA_LIB_DIR "\n", (unsigned long)(jar->size >> 10));
}
