/* SPDX-License-Identifier: MIT */
static const char *const log_dir = "/data/fw89var/logs";
static const char *const card_log_dir = "/card/fw89var/logs";

const char *demo_log_dir(void) {
	return log_dir[0] ? log_dir : card_log_dir;
}
