/* SPDX-License-Identifier: MIT */
/*
 * Debug-build commands on the serial console: one line per command, "fw89 <name> [args]" (the
 * "fw89 " prefix is optional for FW89's own names). Every other line, and "nsh LINE", runs in NSH
 * (platform/shell.h, D100) on the same thread. Each command prints its results as "<name>: ..." lines. The UI's
 * commands (ui/include/ui/ui.h: ui-state, test-cfg, ...) run on the UI thread, the others on the
 * command thread (32 KiB of stack). Its stack lines, from procfs (CONFIG_STACK_COLORATION in debug
 * builds):
 *   fw89: stack <used> of <size>              "fw89 stack [fill LEFT]": the command thread's
 *                                             high-water mark (after using the stack down to
 *                                             LEFT bytes above its bottom)
 *   fw89: stack unknown                       the same without stack coloration
 *   fw89: stack high <command> <used> of <size>
 *                                             <command> took the mark above 3/4 of the stack
 */
#pragma once

#include <stdbool.h>

/* Reads and runs commands from stdin on the command thread; returns only at end of input. */
void debug_cmd_loop(void);

/* The commands. */
int display_test(int argc, char *argv[]);
int backlight_stress_cmd(int argc, char *argv[]);
int key_log(int argc, char *argv[]);
int fs_cmd(int argc, char *argv[]);
int card_cmd(int argc, char *argv[]);
int flash_refuse_cmd(int argc, char *argv[]);
#ifndef FW89_RAMBOOT
int rww_cmd(int argc, char *argv[]);
#endif
int tone(int argc, char *argv[]);
int w2182_audio_cmd(int argc, char *argv[]);
int w2182_dump_cmd(int argc, char *argv[]);
int audio_watch_cmd(int argc, char *argv[]);
struct bus *debug_audio_client(void);
/* "fw89 audio call on": audiod takes the phone for in a call, without telephony. */
bool debug_audio_call(void);
int dsp_bench_cmd(int argc, char *argv[]);
int ff_bench_cmd(int argc, char *argv[]);
/* camera-dump and camera-bench (camera_cmd.c, debug builds with the direct camera). */
int camera_cmd(int argc, char *argv[]);
/* camera-record (camera_record_cmd.c, debug builds with a camera). */
int camera_record_cmd(int argc, char *argv[]);
/* "fw89 mic [SECONDS]": audiod's microphone capture, its level, pitch and continuity
   (audio_cmd.c). */
int mic_cmd(int argc, char *argv[]);
int dsp_info_cmd(int argc, char *argv[]);
int dsp_power(int argc, char *argv[]);
int dsp_hang_cmd(int argc, char *argv[]);
int dsp_mem_cmd(int argc, char *argv[]);
int audio_cmd(int argc, char *argv[]);
int play_cmd(int argc, char *argv[]);
int debug_decode_hash(char *path, char *backend, char digest[65]);
int decode_cmd(int argc, char *argv[]);
int media_cmd(int argc, char *argv[]);
int power_info_cmd(int argc, char *argv[]);
int crash_beep_cmd(int argc, char *argv[]);
int power_cmd(int argc, char *argv[]);
int poweroff_cmd(int argc, char *argv[]) __attribute__((noreturn));
int restart_cmd(int argc, char *argv[]) __attribute__((noreturn));
int time_cmd(int argc, char *argv[]);
int wdt_hang_cmd(int argc, char *argv[]);
int hang_cmd(int argc, char *argv[]);
int wdt_cmd(int argc, char *argv[]);
int logs_cmd(int argc, char *argv[]);
int dmesg_cmd(int argc, char *argv[]);
int powerd_cmd(int argc, char *argv[]);
int svc_test(int argc, char *argv[]);
int java_cmd(int argc, char *argv[]);
int net_cmd(int argc, char *argv[]);
int bt_cmd(int argc, char *argv[]);
int httpd_cmd(int argc, char *argv[]);
int cpu_info_cmd(int argc, char *argv[]);
int wakeups_cmd(int argc, char *argv[]);
int cpu_cmd(int argc, char *argv[]);
int governor_cmd(int argc, char *argv[]);
int cpu_hold_cmd(int argc, char *argv[]);

/* Debug builds: PLAY_PAUSE held plays the test tone on the headset (dsp_cmd.c). */
int tone_keys_start(void);
