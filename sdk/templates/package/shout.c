/* SPDX-License-Identifier: MIT */
/*
 * A console program of a package (sdk/guide.md): "shout WORD..." prints each word upper-cased
 * and reversed with the textutil library, then the package's own resource file.
 */
#include <stdio.h>
#include <string.h>

#include <fw89/package.h>

#include "library/textutil.h"

FW89_CONSOLE_PROGRAM(FW89_APP_NAME, FW89_APP_VERSION);
FW89_REQUIRES("textutil", "1.0");

int main(int argc, char **argv) {
	char buf[64];
	for (int i = 1; i < argc; i++) {
		snprintf(buf, sizeof(buf), "%s", argv[i]);
		textutil_upper(buf);
		textutil_reverse(buf);
		printf("%s\n", buf);
	}
	FILE *f = fopen("/app/share/shout/motd.txt", "r");
	if (f) {
		while (fgets(buf, sizeof(buf), f))
			fputs(buf, stdout);
		fclose(f);
	}
	return 0;
}
