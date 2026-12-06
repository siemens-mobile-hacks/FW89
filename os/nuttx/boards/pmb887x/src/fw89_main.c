/* SPDX-License-Identifier: MIT */
/*
 * Stand-in for FW89's init task in the fw89 configuration, until the services and the UI bring
 * the real fw89_main (T2.2 and later). "fw89_main: stub" is matched by test/emu/nuttx_nsh.py.
 */
#include <nuttx/config.h>

#include <stdio.h>
#include <unistd.h>

int fw89_main(int argc, char *argv[]);

int fw89_main(int argc, char *argv[]) {
	(void)argc;
	(void)argv;

	printf("fw89_main: stub\n");
	fflush(stdout);
	for (;;)
		sleep(60);
	return 0;
}
