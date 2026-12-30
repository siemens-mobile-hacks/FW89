// SPDX-License-Identifier: MIT
#include "adb.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int run(char *line) {
	if (!strncmp(line, "export ANDROID_LOG_TAGS=", 24) && strstr(line, "; exec logcat"))
		line = strstr(line, "; exec logcat") + 7;
	if (!strcmp(line, "fw89 dmesg -w") || !strcmp(line, "dmesg -w") ||
	        !strcmp(line, "fw89 dmesg -f"))
		return adb_logs(true);
	if (!strncmp(line, "logcat", 6) && (!line[6] || line[6] == ' '))
		return adb_logs(!strstr(line, "-d"));
	return adb_command(line);
}
int adb_service(const char *name) {
	if (!strcmp(name, "sync:"))
		return adb_sync();
	char line[1024];
	const char *cmd = strchr(name, ':') + 1;
	if (!strncmp(name, "shell,v2", 8) && !memcmp(cmd - 5, ",raw:", 5)) {
#ifdef FW89_DIAGNOSTICS
		if (!strcmp(cmd, "fw89 adb control"))
			return adb_display();
		if (!strcmp(cmd, "fw89 install-ram"))
			return adb_install_ram(false);
		if (!strcmp(cmd, "fw89 install -"))
			return adb_install_ram(true);
#endif
#ifdef FW89_ADB_PAN
		if (!strcmp(cmd, "fw89 adb internet"))
			return adb_internet();
#endif
	}
	if (!strcmp(name, "reboot:"))
		cmd = "fw89 restart";
	if (*cmd) {
		if (strlen(cmd) >= sizeof line) {
			fprintf(stderr, "Command too long\n");
			return 2;
		}
		return run(strcpy(line, cmd));
	}
	for (;;) {
		write(1, "fw89$ ", 6);
		unsigned n = 0;
		for (;;) {
			char ch;
			if (read(0, &ch, 1) != 1 || ch == 4)
				return 0;
			if (ch == '\r' || ch == '\n') {
				write(1, "\r\n", 2);
				break;
			}
			if (ch == 3) {
				n = 0;
				write(1, "^C\r\n", 4);
				break;
			}
			if (ch == 127 || ch == 8) {
				if (n) {
					--n;
					write(1, "\b \b", 3);
				}
				continue;
			}
			if (ch >= 32 && n < sizeof line - 1) {
				line[n++] = ch;
				write(1, &ch, 1);
			}
		}
		line[n] = 0;
		if (!strcmp(line, "exit"))
			return 0;
		if (n)
			run(line);
		fflush(stdout);
		fflush(stderr);
	}
}
