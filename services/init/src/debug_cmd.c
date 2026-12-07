/* SPDX-License-Identifier: MIT */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <ui/ui.h>

#include "debug_cmd.h"

/* Room for card paths with spaces (card_cmd.c). */
#define MAX_ARGS 32

/* screen: the command draws or reads keys itself, so the UI stops drawing and taking keys
   first (until "fw89 ui-resume"). */
static const struct {
	const char *name;
	int (*run)(int argc, char *argv[]);
	bool screen;
} commands[] = {
        {"display-test", display_test, true},
        {"key-log", key_log, true},
        {"fs", fs_cmd, false},
        {"card", card_cmd, false},
#ifndef FW89_RAMBOOT
        {"rww", rww_cmd, false},
#endif
        {"tone", tone, false},
        {"dsp-info", dsp_info_cmd, false},
        {"dsp-power", dsp_power, false},
        {"audio", audio_cmd, false},
        {"media", media_cmd, false},
        {"power-info", power_info_cmd, false},
        {"poweroff", poweroff_cmd, false},
        {"time", time_cmd, false},
        {"wdt-hang", wdt_hang_cmd, false},
        {"powerd", powerd_cmd, false},
        {"svc-test", svc_test, false},
};

static int split(char *line, char *argv[]) {
	int argc = 0;

	for (char *tok = strtok(line, " \t\r\n"); tok && argc < MAX_ARGS; tok = strtok(NULL, " \t\r\n"))
		argv[argc++] = tok;
	return argc;
}

void debug_cmd_loop(void) {
	char line[384];

	while (fgets(line, sizeof(line), stdin)) {
		char *argv[MAX_ARGS];
		int argc = split(line, argv);
		char **args = argv;

		if (argc > 0 && strcmp(args[0], "fw89") == 0) {
			args++;
			argc--;
		}
		if (argc == 0)
			continue;
		if (ui_is_command(args[0])) {
			ui_command(argc, args);
			fflush(stdout);
			continue;
		}
		size_t i = 0;
		while (i < sizeof(commands) / sizeof(commands[0]) && strcmp(commands[i].name, args[0]))
			i++;
		if (i == sizeof(commands) / sizeof(commands[0]))
			printf("fw89: unknown command %s\n", args[0]);
		else {
			if (commands[i].screen)
				ui_pause();
			commands[i].run(argc, args);
		}
		fflush(stdout);
	}
}
