/* SPDX-License-Identifier: MIT */
/* The alarms over a restart (ui/sdk/alarm.c): one stopped in its own minute doesn't ring again when
 * the phone starts in that minute, one still ringing does; and the file of the version before. */
#undef NDEBUG
#include <assert.h>

#include "../../../ui/sdk/alarm.c"

#define PATH "test-alarm-restart.bin"

struct ui_power ui_power;
static int clock_h = 7, clock_m;
static enum ui_sysmodal modal;
static unsigned rings, writes;

int fw89_fs_app_path(const char *app, const char *name, char *path, size_t len) {
	assert(!strcmp(app, "alarm"));
	snprintf(path, len, "%s%s", PATH, strcmp(name, "list") ? ".bad" : "");
	return 0;
}
int fw89_fs_open(const char *path, bool (*whole)(const char *, void *), void *ctx) {
	int fd = open(path, O_RDONLY);
	(void)whole, (void)ctx;
	return fd < 0 ? -errno : fd;
}
int fw89_fs_replace(const char *path, const void *data, size_t len) {
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	assert(fd >= 0 && write(fd, data, len) == (ssize_t)len);
	close(fd);
	writes++;
	return 0;
}
void ui_now(int *h, int *m, int *wd, int *md, int *mo, int *y) {
	*h = clock_h, *m = clock_m, *wd = 2, *md = 8, *mo = 11, *y = 2026;
}
uint32_t ui_ms(void) { return 1000; }
uint32_t ui_tick_until(uint32_t at) { return at > 1000 ? at - 1000 : 0; }
uint32_t ui_next_minute_ms(void) { return 60000; }
void ui_clock_text(char *buf, size_t len) { snprintf(buf, len, "%d:%02d", clock_h, clock_m); }
enum ui_sysmodal ui_sysmodal_get(void) { return modal; }
void ui_sysmodal_show(enum ui_sysmodal m, int value) {
	(void)value;
	rings += m == UI_SYS_ALARM;
	modal = m;
}
void ui_sysmodal_close(void) { modal = UI_SYS_NONE; }
void ui_status_changed(void) {}
struct ui_call ui_call;
bool ui_call_shown;
void ui_ring_alarm(bool on) { (void)on; }
fw89_screen *ui_front(void) {
	static fw89_screen s;
	return &s;
}

static void phone_starts(void) {
	f = (struct alarm_file){.version = VERSION, .options = {.level = 12, .snooze = 10}};
	loaded = ringing = false;
	checked = -1;
	pending_n = 0;
	modal = UI_SYS_NONE;
	rings = writes = 0;
	ui_alarm_tick();
}

int main(void) {
	/* The file of version 1: as now, without the last stopped alarm. */
	struct alarm_file d = {.version = 1, .options = {.level = 12, .snooze = 10}, .count = 1,
	        .alarms = {{.minute = 420, .days = 0x7F, .on = true}}};
	const size_t v1 = offsetof(struct alarm_file, stopped);
	d.stopped = check_of(&d, v1);
	fw89_fs_replace(PATH, &d, v1 + sizeof(d.check));

	phone_starts();
	assert(f.count == 1 && f.alarms[0].minute == 420 && rings == 1);
	phone_starts(); /* restarted while it rang */
	assert(rings == 1);
	stop();
	assert(writes == 1);
	phone_starts();
	assert(f.count == 1 && rings == 0);
	clock_h = 8;
	phone_starts();
	assert(rings == 0);

	/* The next day's, stopped after its minute: nothing is written. */
	clock_h = 7;
	f.stopped = 0;
	assert(!save(&f));
	phone_starts();
	assert(rings == 1);
	clock_m = 1;
	stop();
	assert(writes == 0);
	phone_starts();
	assert(rings == 0);
	assert(access(PATH ".bad", F_OK) != 0);
	unlink(PATH);
	return 0;
}
