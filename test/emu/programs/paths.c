/* SPDX-License-Identifier: MIT */
/* A console program's own folder (fw89_app_get_path), and what it may not ask for. */
#include <stdio.h>

#include <fw89/fs.h>
#include <fw89/package.h>

FW89_CONSOLE_PROGRAM("paths", "1.0");

int main(void) {
	char path[128];
	int err = fw89_app_get_path("sub/file", path, sizeof(path));
	printf("paths: %s %d\n", path, err);
	printf("paths: outside %d\n", fw89_app_get_path("../notes/pin", path, sizeof(path)));
	return 0;
}
