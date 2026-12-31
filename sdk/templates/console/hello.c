/* SPDX-License-Identifier: MIT */
/*
 * A console program (sdk/guide.md): "hello [NAME]..." in the terminal, or opened from Files.
 * It greets each argument, then echoes what is typed until the input ends or Ctrl-C kills it.
 */
#include <stdio.h>
#include <string.h>

#include <fw89/package.h>

FW89_CONSOLE_PROGRAM(FW89_APP_NAME, FW89_APP_VERSION);
FW89_STACK_SIZE(16384);

int main(int argc, char **argv) {
	if (argc < 2)
		printf("hello, world\n");
	for (int i = 1; i < argc; i++)
		printf("hello, %s\n", argv[i]);
	char line[128];
	while (fgets(line, sizeof(line), stdin)) {
		line[strcspn(line, "\n")] = 0;
		printf("you typed: %s\n", line);
	}
	return 0;
}
