/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>

#include "debug_cmd.h"

/* Room for card paths with spaces (card_cmd.c). */
#define MAX_ARGS 32

static const struct {
	const char *name;
	int (*run)(int argc, char *argv[]);
} commands[] = {
        {"display-test", display_test},
        {"key-log", key_log},
        {"fs", fs_cmd},
        {"card", card_cmd},
        {"rww", rww_cmd},
        {"tone", tone},
        {"dsp-info", dsp_info_cmd},
        {"dsp-power", dsp_power},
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
		size_t i = 0;
		while (i < sizeof(commands) / sizeof(commands[0]) && strcmp(commands[i].name, args[0]))
			i++;
		if (i == sizeof(commands) / sizeof(commands[0]))
			printf("fw89: unknown command %s\n", args[0]);
		else
			commands[i].run(argc, args);
		fflush(stdout);
	}
}
