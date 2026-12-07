/* SPDX-License-Identifier: MIT */
/*
 * Debug-build commands on the serial console: one line per command, "fw89 <name> [args]" (the
 * "fw89 " prefix is optional). Each command prints its results as "<name>: ..." lines. The UI's
 * commands (ui/include/ui/ui.h: ui-state, test-cfg, ...) run on the UI thread.
 */
#pragma once

/* Reads and runs commands from stdin; returns only at end of input. */
void debug_cmd_loop(void);

/* The commands. */
int display_test(int argc, char *argv[]);
int key_log(int argc, char *argv[]);
int fs_cmd(int argc, char *argv[]);
int card_cmd(int argc, char *argv[]);
#ifndef FW89_RAMBOOT
int rww_cmd(int argc, char *argv[]);
#endif
int tone(int argc, char *argv[]);
int dsp_info_cmd(int argc, char *argv[]);
int dsp_power(int argc, char *argv[]);
int audio_cmd(int argc, char *argv[]);
int media_cmd(int argc, char *argv[]);
int power_info_cmd(int argc, char *argv[]);
int poweroff_cmd(int argc, char *argv[]) __attribute__((noreturn));
int time_cmd(int argc, char *argv[]);
int wdt_hang_cmd(int argc, char *argv[]);
int powerd_cmd(int argc, char *argv[]);
int svc_test(int argc, char *argv[]);

/* Debug builds: PLAY_PAUSE held plays the test tone on the headset (dsp_cmd.c). */
int tone_keys_start(void);
