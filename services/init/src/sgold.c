/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <ui/ui.h>

int fw89_main(int argc, char **argv) {
	(void)argc;
	(void)argv;
	int error = ui_start();
	printf("shell failed %d\n", error);
	return error;
}
