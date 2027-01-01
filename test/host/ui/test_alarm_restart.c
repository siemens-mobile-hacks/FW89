/* SPDX-License-Identifier: MIT */
/* The alarm engine (ui/sdk/alarm.c) with a faked clock: over restarts, in a phone that the RTC's alarm
 * or the charger started, snoozed and unanswered, its file of the versions before, and what it arms
 * the RTC for. */
#undef NDEBUG
#include <fw89/system/app.h>
#include <fw89/system/contacts.h>
#include <fw89/system/fs.h>
#include <fw89/system/reminder.h>
#include <fw89/clock.h>
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

time_t test_time(time_t *t);
#define time(p) test_time(p)
#include "../../../ui/sdk/alarm.c"
#undef time

void ui_sdk_notify(uint32_t events) {
	(void)events;
}

static int read_list(struct alarm_entry *list) {
	int n = fw89_alarm_list(NULL, 0);
	if (n > 0)
		memcpy(list, f.alarms, (size_t)n * sizeof(*list));
	return n;
}

static int replace_list(const struct alarm_entry *list, unsigned count) {
	struct fw89_alarm alarms[FW89_ALARM_MAX_COUNT];
	int n = fw89_alarm_list(alarms, FW89_ALARM_MAX_COUNT);
	if (n < 0)
		return n;
	for (unsigned i = 0; i < count; i++) {
		struct fw89_alarm a = {.id = i < (unsigned)n ? alarms[i].id : 0,
		        .minute_of_day = list[i].minute, .days = list[i].days, .enabled = list[i].on};
		strcpy(a.label, list[i].label);
		int err = fw89_alarm_save(&a);
		if (err)
			return err;
	}
	for (unsigned i = count; i < (unsigned)n; i++)
		assert(!fw89_alarm_delete(alarms[i].id));
	return 0;
}

#define PATH "test-alarm-restart.bin"
/* 2026-12-08, a Tuesday, 07:00 UTC. */
#define SEVEN INT64_C(1796713200)

/* The reminders share the alarms' clock, dialog and RTC alarm; their names clash. */
#define f            reminder_f
#define loaded       reminder_loaded
#define load         reminder_load
#define save         reminder_save
#define unanswered   reminder_unanswered
#define missed       reminder_missed
#define forget       reminder_forget
#include <fw89/timer.h>
#include "reminder.c"
#undef f
#undef loaded
#undef load
#undef save
#undef unanswered
#undef missed
#undef forget

#define f        missed_f
#define file     missed_file
#define loaded   missed_loaded
#define load     missed_load
#define check    missed_check
#define complete missed_complete
#define path_of  missed_path_of
#define read_file missed_read_file
#define show     missed_show
#include "missed.c"
#undef f
#undef file
#undef loaded
#undef load
#undef check
#undef complete
#undef path_of
#undef read_file
#undef show

struct ui_power ui_power;
struct ui_test_cfg ui_test = {.clock_min = -1};
struct ui_call ui_call;

bool ui_call_live(void) {
	return ui_call.st.state != FW89_CALL_NONE && ui_call.st.state != FW89_CALL_ENDED;
}
static int64_t now_s, moves_s, rtc, rtc_started;
static int64_t rtc_at_off;
static uint32_t ms;
static int zone;
static enum ui_sysmodal modal;
static unsigned told_writes, rings, writes, notices, overs, switched_on;
static unsigned write_takes; /* seconds */
static char notice[80];

time_t test_time(time_t *t) { (void)t; return (time_t)now_s; }
int ui_zone_offset(int64_t at) { (void)at; return zone; }
time_t ui_clock_now(int64_t *moved_by) { *moved_by = moves_s; return (time_t)now_s; }
void ui_port_alarm(int64_t utc) { rtc = utc; }
static const struct stock_alarm *stock;
static int stock_reads;
bool stock_alarm_read(const char *path, struct stock_alarm *out) {
	(void)path;
	stock_reads++;
	if (stock)
		*out = *stock;
	return stock;
}
int64_t ui_port_alarm_started(void) { return rtc_started; }

int fw89_app_get_file_path(const char *app, const char *name, char *path, size_t len) {
	if (!strcmp(app, "calendar")) {
		snprintf(path, len, "%s.%s", PATH, name);
		return 0;
	}
	if (!strcmp(app, "missed")) {
		snprintf(path, len, "%s.missed", PATH);
		return 0;
	}
	assert(!strcmp(app, "alarm"));
	snprintf(path, len, "%s%s%s", PATH, strcmp(name, "list") ? "." : "",
	        !strcmp(name, "list") ? "" : !strcmp(name, "told") ? "told" : "bad");
	return 0;
}
int fw89_file_open_legacy(const char *path, bool (*whole)(const char *, void *), void *ctx) {
	int fd = open(path, O_RDONLY);
	if (fd < 0 && errno == ENOENT && whole) {
		char tmp[160];
		snprintf(tmp, sizeof(tmp), "%s.tmp", path);
		if (!access(tmp, F_OK)) {
			if (whole(tmp, ctx)) {
				assert(!rename(tmp, path));
				fd = open(path, O_RDONLY);
			} else {
				assert(!unlink(tmp));
				return -ENOENT;
			}
		}
	}
	return fd < 0 ? -errno : fd;
}
int fw89_file_replace(const char *path, const void *data, size_t len) {
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	assert(fd >= 0 && write(fd, data, len) == (ssize_t)len);
	close(fd);
	writes += !strstr(path, ".told");
	told_writes += strstr(path, ".told") != NULL;
	now_s += write_takes;
	ms += write_takes * 1000;
	return 0;
}
void ui_now(int *h, int *m, int *wd, int *md, int *mo, int *y) {
	(void)h, (void)m, (void)wd, (void)md, (void)mo, (void)y;
	abort();
}
uint32_t ui_ms(void) { return ms; }
uint32_t ui_tick_until(uint32_t at) { return (int32_t)(at - ms) > 0 ? at - ms : 0; }
uint32_t ui_next_minute_ms(void) { return 60000 - (uint32_t)(now_s % 60) * 1000; }
void ui_time_text(char *buf, size_t len, int h, int m) { snprintf(buf, len, "%d:%02d", h, m); }
enum ui_sysmodal ui_sysmodal_get(void) { return modal; }
void ui_sysmodal_show(enum ui_sysmodal m, int value) {
	(void)value;
	rings += m == UI_SYS_ALARM;
	modal = m;
}
void ui_sysmodal_close(void) { modal = UI_SYS_NONE; }
void ui_status_changed(void) {}
void ui_ring_alarm(bool on) { (void)on; }
void ui_ring_reminder(void) {}
void ui_ring_alarm_in_call(void) {}
static struct fw89_birthday born = {.remind_at_minute = -1};
uint32_t fw89_contact_generation(void) { return 0; }
int sdk_birthdays(void (*each)(uint32_t id, const struct fw89_birthday *b, void *ctx), void *ctx) {
	if (born.month && born.remind_at_minute >= 0)
		each(5, &born, ctx);
	return 0;
}
int fw89_contact_get(uint32_t id, struct fw89_contact *c) {
	assert(id == 5);
	strcpy(c->name, "Ann");
	return 0;
}
int fw89_contact_search_by_birthday(unsigned month, unsigned day, uint32_t *ids, unsigned max) {
	bool hit = born.month == month && born.day == day;
	if (hit && max)
		ids[0] = 5;
	return hit;
}
int fw89_contact_birthday(uint32_t id, struct fw89_birthday *b) {
	assert(id == 5);
	*b = born;
	return 0;
}
static void (*notice_read)(void);
bool ui_notice_keep(const char *title, const char *text, const char *label, void (*run)(void),
        void (*read)(void)) {
	(void)title, (void)label, (void)run;
	snprintf(notice, sizeof(notice), "%s", text);
	notices++;
	notice_read = read;
	return true;
}
static void format_when(char *buf, size_t len, uint32_t when, bool full) {
	int32_t day = (int32_t)(when / 86400);
	char time[16];
	ui_time_text(time, sizeof(time), (int)(when / 3600 % 24), (int)(when / 60 % 60));
	if (full)
		snprintf(buf, len, "day %d, %s", (int)day, time);
	else if (day == now_s / 86400)
		snprintf(buf, len, "%s", time);
	else
		snprintf(buf, len, "day %d", (int)day);
}
int fw89_format_message_time(uint32_t when, char *buf, size_t len) {
	format_when(buf, len, when, true);
	return 0;
}
int fw89_format_date_time_short(uint32_t when, char *buf, size_t len) {
	format_when(buf, len, when, false);
	return 0;
}
int fw89_contact_find_by_number(const char *number, uint32_t *id, char *name, size_t len) {
	(void)number, (void)name, (void)len, (void)id;
	return 0;
}
int fw89_app_start(const char *id, const char *arg) { (void)id, (void)arg; return 0; }
const struct fw89_app_definition *fw89_app_at(unsigned i) { (void)i; return NULL; }
void ui_power_alarm(bool on) {
	overs += !on;
	if (!on)
		rtc_at_off = rtc;
}
void ui_power_switch_on(void) { switched_on++; }
void ui_power_switched_on(void) { ui_power.charge_mode = ui_power.alarm_mode = false; modal = UI_SYS_NONE; }
void ui_toast_show(const char *text, uint16_t icon) { (void)text, (void)icon; }
const char *ui_tr(const char *key) { return key; }
const char *fw89_trn(const char *key, long n, char *buf, size_t len) {
	(void)key;
	snprintf(buf, len, "%ld", n);
	return buf;
}
fw89_screen *ui_front(void) {
	static fw89_screen s;
	return &s;
}

enum mode { NORMAL, ALARM, CHARGE };

static void tick_all(void) {
	ui_alarm_tick();
	ui_missed_tick();
}

/* The user closes the notice: it never comes back. */
static void read_notice(void) {
	unsigned before = notices;
	assert(item_shown);
	notice_read();
	assert(notices == before && access(PATH ".missed", F_OK) == 0);
}

static void phone_starts_as(enum mode mode, int64_t alarm) {
	f = (struct alarm_file){.version = VERSION, .options = {.level = 12, .snooze = 9}};
	loaded = ringing = over = false;
	load_err = 0;
	checked = ring_after = -1;
	told = behind = 0;
	told_new = false;
	armed = -2;
	moved_s = moves_s = 0;
	pending_n = 0;
	memset(&reminder_f, 0, sizeof(reminder_f));
	reminder_f.version = 1;
	reminder_loaded = shown = next.known = false;
	free(missed_f);
	missed_f = NULL;
	missed_loaded = unsaved = call_shown = item_shown = resave = false;
	rtc_started = alarm;
	ui_power = (struct ui_power){.alarm_mode = mode == ALARM, .charge_mode = mode == CHARGE,
	        .starting = mode != NORMAL};
	modal = mode == ALARM ? UI_SYS_BOOT : mode == CHARGE ? UI_SYS_CHARGING : UI_SYS_NONE;
	rings = writes = notices = overs = switched_on = 0;
	tick_all();
}

static void phone_starts(void) {
	phone_starts_as(NORMAL, 0);
}

/* Seconds go by, a tick in each. */
static void pass(int seconds) {
	while (seconds--) {
		now_s++;
		ms += 1000;
		tick_all();
	}
}

static void key(uint8_t role, enum fw89_key_type type) {
	struct fw89_key k = {.code = role, .role = role, .type = type};
	ui_alarm_key(&k);
	tick_all();
}

static void alarm_at(int minute, uint8_t days) {
	unlink(PATH);
	phone_starts();
	assert(!replace_list(&(struct alarm_entry){.minute = (uint16_t)minute, .days = days,
	                                .on = true, .label = "Up"}, 1));
	ui_alarm_tick();
}

static uint32_t old_check(const void *d, size_t len) { return check_of(d, len); }

static void check_files(void) {
	struct {
		uint32_t version;
		struct alarm_policy options;
		uint32_t count;
		struct alarm_entry alarms[FW89_ALARM_MAX_COUNT];
		uint32_t tail[2];
	} d = {.version = 1, .options = {.level = 12, .snooze = 10}, .count = 1,
	        .alarms = {{.minute = 420, .days = 0x7F, .on = true}}};
	const size_t v1 = offsetof(struct alarm_file, taken);
	now_s = SEVEN;
	for (d.version = 1; d.version <= 2; d.version++) {
		size_t len = v1 + (d.version - 1) * 4;
		d.tail[0] = 12345;
		d.tail[d.version - 1] = old_check(&d, len);
		fw89_file_replace(PATH, &d, len + 4);
		phone_starts();
		assert(f.count == 1 && f.alarms[0].minute == 420 && f.options.snooze == 10 && rings == 1);
	}
	phone_starts(); /* restarted while it rang */
	assert(rings == 1);
	stop();
	assert(writes == 1);
	phone_starts();
	assert(f.count == 1 && rings == 0);
	now_s += 3600;
	phone_starts();
	assert(rings == 0);

	/* The next day's, stopped after its minute: nothing is written. */
	now_s = SEVEN + 86400;
	phone_starts();
	assert(rings == 1);
	now_s += 60;
	stop();
	assert(writes == 0);
	phone_starts();
	assert(rings == 0);
	assert(access(PATH ".bad", F_OK) != 0);

	d.version = 2;
	d.tail[1] = 1;
	fw89_file_replace(PATH, &d, v1 + 8);
	phone_starts();
	assert(f.count == 0 && !access(PATH ".bad", F_OK));
	unlink(PATH ".bad");
}

/* The RTC is armed for the next one while this one rings, and follows every change. */
static void check_arming(void) {
	now_s = SEVEN - 3600;
	alarm_at(420, 0x7F);
	assert(rtc == SEVEN);
	zone = 60; /* moved an hour to the east: it is 07:00 there */
	pass(1);
	assert(rtc == SEVEN + 86400 - 3600 && !rings);
	zone = 0;
	pass(1);
	assert(rtc == SEVEN);
	now_s -= 86400, moves_s -= 86400;
	pass(1);
	assert(rtc == SEVEN - 86400 && !rings);
	now_s += 86400, moves_s += 86400;
	pass(3600);
	assert(rings == 1 && rtc == SEVEN + 86400);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	assert(modal == UI_SYS_NONE && !switched_on && !overs);
	struct alarm_entry off = f.alarms[0];
	off.on = false;
	assert(!replace_list(&off, 1));
	pass(1);
	assert(rtc == -1);
}

static void check_snooze(void) {
	now_s = SEVEN - 60;
	alarm_at(420, 0);
	pass(60);
	assert(rings == 1 && rtc == -1); /* once */
	key(FW89_KEY_ROLE_DOWN, FW89_KEY_PRESS);
	assert(modal == UI_SYS_NONE && rtc == now_s + 540);
	struct fw89_next_alarm next_alarm;
	assert(!fw89_alarm_get_next(&next_alarm) && next_alarm.unix_time == rtc);
	/* The clock is set meanwhile: nine minutes stay nine minutes. */
	now_s += 7200, moves_s += 7200;
	pass(1);
	int64_t at = now_s + 539;
	assert(rtc == at);
	/* Switched off, the phone starts for it. */
	now_s = at + 8;
	phone_starts_as(ALARM, at);
	assert(rings == 1 && !strcmp(ui_alarm_label(), "Up") && rtc == -1);
	key(FW89_KEY_ROLE_CENTER, FW89_KEY_PRESS);
	assert(overs == 1 && rtc == now_s + 540 && modal == UI_SYS_BOOT);
	/* The user switches it on first; it rings there. */
	now_s += 100;
	phone_starts();
	assert(!rings && rtc == now_s + 440);
	pass(440);
	assert(rings == 1);
	key(FW89_KEY_ROLE_END, FW89_KEY_PRESS);
	phone_starts();
	assert(!rings && rtc == -1 && !notices);
	/* Long past when the phone comes on again: it was missed. */
	now_s = SEVEN - 60 + 86400;
	alarm_at(420, 0);
	pass(60);
	key(FW89_KEY_ROLE_SEND, FW89_KEY_PRESS);
	now_s += 7200;
	phone_starts();
	assert(!rings && notices == 1 && !strcmp(notice, "7:00  Up"));
	phone_starts(); /* unread, it is there again */
	assert(!rings && notices == 1 && !strcmp(notice, "7:00  Up"));
	now_s += 86400;
	phone_starts();
	assert(!strncmp(notice, "day ", 4) && strstr(notice, ", 7:00  Up"));
	now_s -= 86400;
	read_notice();
	phone_starts();
	assert(!rings && !notices);
}

/* An alarm whose minute begins while another change is being written rings all the same. */
static void check_slow_write(void) {
	now_s = SEVEN - 60;
	alarm_at(420, 0x7F);
	pass(58);
	struct fw89_alarm other = {.minute_of_day = 600, .enabled = true};
	write_takes = 5;
	assert(!fw89_alarm_save(&other));
	write_takes = 0;
	pass(1);
	assert(rings == 1 && modal == UI_SYS_ALARM);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	pass(60);
	assert(rings == 1);
}

static void check_keys(void) {
	now_s = SEVEN - 60;
	alarm_at(420, 0);
	pass(60);
	key(FW89_KEY_ROLE_VOLUME_UP, FW89_KEY_PRESS);
	assert(modal == UI_SYS_ALARM);
	key(FW89_KEY_ROLE_VOLUME_UP, FW89_KEY_RELEASE);
	assert(modal == UI_SYS_NONE && rtc == now_s + 540);
	pass(540);
	assert(rings == 2);
	/* A key held since before it rang does nothing. */
	key(FW89_KEY_ROLE_VOLUME_UP, FW89_KEY_LONG_PRESS);
	key(FW89_KEY_ROLE_VOLUME_UP, FW89_KEY_RELEASE);
	assert(modal == UI_SYS_ALARM);
	key(FW89_KEY_ROLE_PLAY_PAUSE, FW89_KEY_PRESS);
	key(FW89_KEY_ROLE_PLAY_PAUSE, FW89_KEY_LONG_PRESS);
	assert(modal == UI_SYS_NONE && rtc == -1);
	key(FW89_KEY_ROLE_PLAY_PAUSE, FW89_KEY_RELEASE);
	pass(1200);
	assert(rings == 2);
}

static void check_unanswered(void) {
	now_s = SEVEN - 60;
	alarm_at(420, 0x7F);
	pass(60 + 59);
	assert(rings == 1 && modal == UI_SYS_ALARM && !notices);
	pass(1);
	assert(modal == UI_SYS_NONE && notices == 1 && !strcmp(notice, "7:00  Up"));
	pass(1200);
	assert(rings == 1);
	read_notice();
	/* Repeated: twice at most. */
	now_s = SEVEN - 60 + 86400;
	alarm_at(420, 0x7F);
	struct fw89_alarm_options policy;
	fw89_alarm_get_options(&policy);
	assert(!policy.auto_snooze);
	policy.auto_snooze = true;
	assert(!fw89_alarm_set_options(&policy));
	pass(60 + 60);
	assert(rings == 1 && !notices && rtc == now_s + 540);
	pass(600);
	assert(rings == 2 && !notices);
	pass(600);
	assert(rings == 3 && notices == 1 && !strcmp(notice, "7:00  Up"));
	pass(1200);
	assert(rings == 3 && rtc == SEVEN + 2 * 86400);
	read_notice();
}

/* Started by the RTC's alarm: it rings, and the phone stays off unless the user wants it. */
static void check_alarm_mode(void) {
	now_s = SEVEN - 3600;
	alarm_at(420, 0x7F);
	/* Nothing is due: the alarm was another firmware's. */
	phone_starts_as(ALARM, now_s - 5);
	assert(!rings && overs == 1);
	pass(5);
	assert(overs == 1);

	/* The start took over a minute, and it went off in the minute before. */
	now_s = SEVEN + 130;
	phone_starts_as(ALARM, SEVEN + 62);
	assert(rings == 1 && rtc == SEVEN + 86400);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	assert(modal == UI_SYS_ALARM_ASK && !overs);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	assert(overs == 1 && !switched_on);
	phone_starts_as(ALARM, SEVEN + 62); /* a second start can't ring it again */
	assert(!rings && overs == 1);

	now_s = SEVEN + 86400 + 5;
	phone_starts_as(ALARM, SEVEN + 86400);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	pass(59);
	assert(!overs);
	pass(1);
	assert(overs == 1 && !switched_on);

	now_s = SEVEN + 2 * 86400 + 5;
	phone_starts_as(ALARM, SEVEN + 2 * 86400);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	key(FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_PRESS);
	assert(switched_on == 1 && !overs && !ui_power.alarm_mode);

	now_s = SEVEN + 3 * 86400 + 5;
	phone_starts_as(ALARM, SEVEN + 3 * 86400);
	key(FW89_KEY_ROLE_END, FW89_KEY_PRESS);
	assert(switched_on == 1 && !overs);

	/* Nobody is there: told when the phone is on again, and once. */
	now_s = SEVEN + 4 * 86400 + 5;
	phone_starts_as(ALARM, SEVEN + 4 * 86400);
	pass(60);
	assert(rings == 1 && overs == 1 && !notices && rtc == SEVEN + 5 * 86400);
	now_s += 7200;
	phone_starts();
	assert(notices == 1 && !strcmp(notice, "7:00  Up"));
	read_notice();
	phone_starts();
	assert(!notices);

	/* Snoozed: the RTC has it before the phone goes off. */
	now_s = SEVEN + 5 * 86400 + 5;
	phone_starts_as(ALARM, SEVEN + 5 * 86400);
	key(FW89_KEY_ROLE_DOWN, FW89_KEY_PRESS);
	assert(overs == 1 && rtc_at_off == now_s + 540);
	now_s += 540;
	phone_starts_as(ALARM, now_s);
	assert(rings == 1);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	assert(overs == 1 && rtc_at_off == SEVEN + 6 * 86400);

	/* The charging screen rings too, and comes back. */
	now_s = SEVEN + 6 * 86400 - 60;
	phone_starts_as(CHARGE, 0);
	assert(modal == UI_SYS_CHARGING && rtc == SEVEN + 6 * 86400);
	pass(60);
	assert(rings == 1);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	assert(modal == UI_SYS_ALARM_ASK);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	assert(modal == UI_SYS_CHARGING && overs == 1);
}

static const char *reminded(void) {
	static struct ui_reminder_card card;
	ui_reminder_card(&card);
	return ui_reminder_shown() && modal == UI_SYS_ALARM ? card.title : "";
}

static void check_reminders(void) {
	const int32_t day = (int32_t)(SEVEN / 86400);
	struct fw89_reminder r[2] = {
	        {.day = day, .minute = 435, .before = 15, .text = "Dentist"}, /* 7:00, with the alarm */
	        {.day = day, .minute = 480, .before = 0, .repeat = FW89_REMINDER_DAILY, .text = "Pill"}};
	stock = NULL;
	now_s = SEVEN - 60;
	alarm_at(420, 0);
	assert(!fw89_reminder_replace_all(r, 2));
	/* An interrupted first write ending on a record boundary is incomplete. */
	assert(!rename(PATH ".reminders", PATH ".reminders.tmp"));
	assert(!truncate(PATH ".reminders.tmp", sizeof(*r)));
	unsigned count;
	assert(!list_read(&count) && !count);
	assert(!fw89_file_replace(PATH ".reminders", r, sizeof(r)));
	unsigned before = writes;
	assert(!fw89_reminder_replace_all(r, 2) && writes == before);
	r[1].minute = 1440;
	assert(fw89_reminder_replace_all(r, 2) == -EINVAL);
	pass(1);
	assert(rtc == SEVEN);

	/* Republish in the counted format after reading the older file. */
	assert(!unlink(PATH ".reminders"));
	r[1].minute = 480;
	assert(!fw89_reminder_replace_all(r, 2));
	/* The alarm first, then the appointment; the RTC has the next one already. */
	pass(59);
	assert(modal == UI_SYS_ALARM && !ui_reminder_shown() && rtc == SEVEN + 3600);
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	assert(!strcmp(reminded(), "Dentist"));
	/* Up is a longer time; a snooze outlives a restart, and the phone starts for it. */
	key(FW89_KEY_ROLE_UP, FW89_KEY_PRESS);
	key(FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_PRESS);
	assert(modal == UI_SYS_NONE && rtc == now_s + 900);
	int64_t at = rtc;
	assert(!rename(PATH ".reminded", PATH ".reminded.tmp"));
	assert(!rename(PATH ".reminders", PATH ".reminders.tmp"));
	phone_starts();
	assert(!rings && rtc == at);
	now_s = at + 20;
	phone_starts_as(ALARM, at);
	assert(!strcmp(reminded(), "Dentist") && !overs);
	/* Closed in a phone that is off: off again without a question. */
	key(FW89_KEY_ROLE_END, FW89_KEY_PRESS);
	assert(modal == UI_SYS_BOOT && overs == 1 && !switched_on && rtc_at_off == SEVEN + 3600);
	phone_starts();
	assert(!rings);

	/* Nobody is there: told when the phone is on, and once. */
	now_s = SEVEN + 3600 + 5;
	phone_starts_as(ALARM, SEVEN + 3600);
	assert(!strcmp(reminded(), "Pill"));
	pass(44);
	assert(!overs);
	pass(1);
	assert(overs == 1 && !notices && rtc == SEVEN + 3600 + 86400);
	now_s += 600;
	phone_starts();
	assert(!rings && notices == 1 && !strcmp(notice, "Pill\ncal.today, 8:00"));
	read_notice();
	phone_starts();
	assert(!rings && !notices);

	/* An alarm that comes while one shows takes its place, and gives it back. */
	now_s = SEVEN + 3600 + 86400 - 420;
	pass(1);
	assert(!replace_list(&(struct alarm_entry){.minute = 480, .on = true, .label = "Up"}, 1));
	r[1].minute = 474;
	assert(!fw89_reminder_replace_all(r, 2));
	pass(60 + 30);
	assert(!strcmp(reminded(), "Pill"));
	key(FW89_KEY_ROLE_CENTER, FW89_KEY_PRESS); /* for five minutes */
	pass(300);
	assert(!strcmp(reminded(), "Pill"));
	key(FW89_KEY_ROLE_VOLUME_UP, FW89_KEY_PRESS); /* only silence */
	assert(!strcmp(reminded(), "Pill"));
	pass(30);
	assert(modal == UI_SYS_ALARM && !ui_reminder_shown());
	key(FW89_KEY_ROLE_END, FW89_KEY_PRESS);
	assert(!strcmp(reminded(), "Pill") && !notices);
	pass(45);
	assert(notices == 1 && modal == UI_SYS_NONE);
	read_notice();
	unlink(PATH ".reminders");

	/* A birthday, every year. */
	born = (struct fw89_birthday){.month = 12, .day = 24, .remind_at_minute = 540};
	next.known = false;
	unlink(PATH);
	phone_starts();
	int64_t eve = (int64_t)reminder_days(2026, 12, 24) * 86400 + 9 * 3600;
	assert(rtc == eve);
	now_s = eve - 30;
	pass(30);
	assert(!strcmp(reminded(), "Ann"));
	key(FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_PRESS); /* a day, as on the stock */
	assert(rtc == now_s + 86400);
	pass(1);
	now_s = rtc;
	ms += 86400000;
	pass(1);
	assert(!strcmp(reminded(), "Ann"));
	/* A call takes its place; five minutes later it is back. */
	ui_alarm_interrupted();
	assert(modal == UI_SYS_NONE && !ui_reminder_shown());
	pass(301);
	assert(!strcmp(reminded(), "Ann"));
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	assert(modal == UI_SYS_NONE && rtc == (int64_t)reminder_days(2027, 12, 24) * 86400 + 9 * 3600);
	born = (struct fw89_birthday){.remind_at_minute = -1};
	unlink(PATH ".reminded");
}

/* A snoozed reminder goes with its appointment, and keeps its distance when the clock is set. */
static void check_snoozed_reminder(void) {
	const int32_t day = (int32_t)(SEVEN / 86400);
	struct fw89_reminder r[2] = {{.day = day, .minute = 435, .before = 15, .text = "Dentist"},
	        {.day = day, .minute = 480, .repeat = FW89_REMINDER_DAILY, .text = "Pill"}};
	now_s = SEVEN - 60;
	unlink(PATH);
	phone_starts();
	assert(!fw89_reminder_replace_all(r, 2));
	pass(60);
	assert(!strcmp(reminded(), "Dentist"));
	key(FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_PRESS);
	assert(rtc == now_s + 300);
	/* Reminded of earlier: it is still that appointment. */
	r[0].before = 60;
	assert(!fw89_reminder_replace_all(r, 2));
	pass(1);
	assert(rtc == now_s + 299);
	/* The clock was three hours fast. */
	now_s -= 10800, moves_s -= 10800;
	pass(1);
	assert(rtc == now_s + 298);
	int64_t at = rtc;
	phone_starts(); /* and it is stored so */
	assert(rtc == at);
	now_s += 10800, moves_s += 10800;
	pass(1);
	assert(rtc == now_s + 297);
	/* Moved to another time: the old one doesn't come back. */
	r[0].minute = 1000;
	assert(!fw89_reminder_replace_all(r, 2));
	pass(1);
	assert(rtc == SEVEN + 3600);
	phone_starts();
	assert(rtc == SEVEN + 3600);
	/* A daily one is snoozed; its appointment is deleted. */
	now_s = SEVEN + 3600 - 5;
	pass(5);
	assert(!strcmp(reminded(), "Pill"));
	key(FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_PRESS);
	pass(301);
	assert(!strcmp(reminded(), "Pill"));
	key(FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_PRESS);
	assert(!fw89_reminder_replace_all(r, 0));
	pass(400);
	assert(!ui_reminder_shown() && rtc == -1);
	/* A birthday whose contact is gone. */
	born = (struct fw89_birthday){.month = 12, .day = 24, .remind_at_minute = 540};
	next.known = false;
	now_s = (int64_t)reminder_days(2026, 12, 24) * 86400 + 9 * 3600 - 5;
	pass(5);
	assert(!strcmp(reminded(), "Ann"));
	key(FW89_KEY_ROLE_SOFT_LEFT, FW89_KEY_PRESS);
	born.month = 11;
	next.known = false;
	ms += 86400000, now_s += 86400;
	pass(1);
	assert(!ui_reminder_shown() && !notices);
	born = (struct fw89_birthday){.remind_at_minute = -1};
	unlink(PATH ".reminders");
	unlink(PATH ".reminded");
}

/* More at one time than can wait: all of them are told. */
static void check_many_reminders(void) {
	const int32_t day = (int32_t)(SEVEN / 86400);
	struct fw89_reminder r[30] = {0};
	for (unsigned i = 0; i < 30; i++) {
		r[i] = (struct fw89_reminder){.day = day, .minute = 420};
		snprintf(r[i].text, sizeof(r[i].text), "R%u", i);
	}
	now_s = SEVEN - 5;
	unlink(PATH);
	phone_starts();
	assert(!fw89_reminder_replace_all(r, 30));
	pass(5);
	/* Eight wait for the dialog, sixteen are missed ones, and the last notice counts six. */
	for (unsigned i = 0; i < DUE_MAX; i++) {
		assert(ui_reminder_shown());
		key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	}
	assert(!ui_reminder_shown());
	bool seen[30] = {false};
	for (unsigned i = 0; i < 16; i++) {
		unsigned n;
		assert(item_shown && sscanf(notice, "R%u\n", &n) == 1 && !seen[n]);
		seen[n] = true;
		notice_read();
	}
	assert(item_shown && !strcmp(notice, "6"));
	notice_read();
	assert(!item_shown);
	unlink(PATH ".reminders");
	unlink(PATH ".reminded");
	unlink(PATH ".missed");
}

static void files_gone(void) {
	unlink(PATH);
	unlink(PATH ".reminders");
	unlink(PATH ".reminded");
	unlink(PATH ".missed");
	unlink(PATH ".told");
}

static bool told_next(const char *text) {
	bool is = item_shown && !strcmp(notice, text);
	if (!is)
		printf("notice: %s\n", item_shown ? notice : "none");
	if (item_shown)
		notice_read();
	return is;
}

/* What was due while the phone had no power is told once it is on. */
static void check_no_power(void) {
	const int32_t day = (int32_t)(SEVEN / 86400);
	const struct alarm_entry a[2] = {{.minute = 420, .days = 0x7F, .on = true, .label = "Up"},
	        {.minute = 450, .on = true, .label = "Bus"}};
	struct fw89_reminder r[2] = {{.day = day, .minute = 480, .before = 0, .text = "Dentist"},
	        {.day = day - 9, .minute = 510, .repeat = FW89_REMINDER_DAILY, .text = "Pill"}};
	files_gone();
	told_writes = 0;
	now_s = SEVEN - 7200;
	phone_starts();
	assert(!replace_list(a, 2) && !fw89_reminder_replace_all(r, 2));
	pass(3600);
	assert(told_writes == 1); /* the first start's only: nothing was due */
	now_s = SEVEN + 3 * 3600;
	phone_starts();
	assert(!rings && !ui_reminder_shown());
	assert(told_next("7:00  Up") && told_next("7:30  Bus") && told_next("Dentist\ncal.today, 8:00") &&
	        told_next("Pill\ncal.today, 8:30") && !item_shown);
	assert(!f.alarms[1].on && rtc == SEVEN + 86400);
	phone_starts();
	assert(!notices && !rings);

	/* What rang or showed, and was answered later than in its minute, isn't told again. */
	now_s = SEVEN + 86400 - 5;
	phone_starts();
	pass(5 + 50);
	assert(rings == 1);
	now_s += 60;
	key(FW89_KEY_ROLE_SOFT_RIGHT, FW89_KEY_PRESS);
	assert(modal == UI_SYS_NONE && !notices);
	now_s = SEVEN + 86400 + 1800;
	phone_starts();
	assert(!notices && !rings);
	/* Nor what was entered with a time that is past, or what the clock was set over. */
	now_s = SEVEN + 86400 + 4 * 3600;
	phone_starts();
	assert(told_next("Pill\ncal.today, 8:30") && !item_shown);
	struct alarm_entry more[2] = {a[0], {.minute = 600, .days = 0x7F, .on = true}};
	assert(!replace_list(more, 2));
	r[0] = (struct fw89_reminder){.day = day + 1, .minute = 630, .text = "Dentist"};
	assert(!fw89_reminder_replace_all(r, 2));
	pass(1);
	phone_starts();
	assert(!notices);
	now_s += 22 * 3600, moves_s += 22 * 3600;
	pass(1);
	phone_starts();
	assert(!notices && !rings);

	/* Off for long: the last of a daily one, and nothing that is older than three days. */
	now_s = SEVEN + 9 * 86400 + 600;
	r[0] = (struct fw89_reminder){.day = day + 9, .minute = 500, .text = "Old"};
	r[1] = (struct fw89_reminder){.day = day + 11, .minute = 500, .text = "New"};
	assert(!fw89_reminder_replace_all(r, 2) && !replace_list(a, 1));
	phone_starts();
	assert(told_next("7:00  Up") && !item_shown);
	now_s = SEVEN + 13 * 86400 + 600;
	phone_starts();
	assert(told_next("7:00  Up") && !strncmp(notice, "New", 3));
	read_notice();
	assert(!item_shown);

	/* The clock was lost with the battery: told when the network sets it. */
	now_s = 1000000000;
	phone_starts();
	pass(60);
	assert(!notices);
	int64_t to = SEVEN + 14 * 86400 + 600;
	moves_s += to - now_s, now_s = to;
	pass(1);
	assert(!rings && told_next("7:00  Up") && !item_shown);
	phone_starts();
	assert(!notices);

	/* It went off while it rang. */
	now_s = SEVEN + 15 * 86400 - 5;
	phone_starts();
	pass(10);
	assert(rings == 1);
	now_s += 7200;
	phone_starts();
	assert(!rings && told_next("7:00  Up") && !item_shown);

	/* An FW89 before this one kept no such minute: nothing is told. */
	unlink(PATH ".told");
	told_writes = 0;
	now_s = SEVEN + 16 * 86400 + 600;
	phone_starts();
	assert(!notices && told_writes == 1);
	/* On the charger first: told once the phone is on. */
	now_s = SEVEN + 17 * 86400 + 600;
	phone_starts_as(CHARGE, 0);
	pass(5);
	assert(!notices && !rings);
	now_s += 600;
	phone_starts();
	assert(told_next("7:00  Up") && !item_shown);
	files_gone();
}

static void check_stock(void) {
	static const struct stock_alarm seven = {
	        .alarm = {.minute = 420, .days = 0x7F, .on = true}, .snooze = 5, .auto_snooze = true};
	struct alarm_entry a[FW89_ALARM_MAX_COUNT];
	struct fw89_alarm_options o;
	now_s = SEVEN - 3600;
	unlink(PATH);
	phone_starts();
	assert(!read_list(a) && access(PATH, F_OK)); /* no stock alarm: nothing is written */

	stock = &seven;
	phone_starts();
	assert(read_list(a) == 1 && a[0].minute == 420 && a[0].on && rtc == SEVEN);
	fw89_alarm_get_options(&o);
	assert(o.snooze_minutes == 5 && o.auto_snooze);
	/* Once: from then on the alarms are FW89's. */
	assert(!replace_list(a, 0));
	stock_reads = 0;
	phone_starts();
	assert(!stock_reads && !read_list(a));
	stock = NULL;
}

static void check_sdk_ids(void) {
	files_gone();
	now_s = SEVEN - 3600;
	phone_starts();
	struct fw89_alarm a = {.minute_of_day = 420, .enabled = true}, b = a;
	struct fw89_next_alarm next_alarm;
	assert(fw89_alarm_get_next(&next_alarm) == -ENOENT);
	assert(!fw89_alarm_save(&a) && a.id);
	assert(!fw89_alarm_save(&b) && b.id && a.id != b.id);
	assert(fw89_alarm_list(NULL, 0) == 2);
	assert(fw89_alarm_list(NULL, 1) == -EINVAL);
	struct fw89_alarm list[2] = {{0}, {.id = UINT32_MAX}};
	assert(fw89_alarm_list(list, 1) == 2 && list[0].id == a.id && list[1].id == UINT32_MAX);
	assert(!fw89_alarm_get_next(&next_alarm) && next_alarm.unix_time == SEVEN);
	b.minute_of_day = 480;
	assert(!fw89_alarm_save(&b));
	assert(!fw89_alarm_delete(a.id));
	phone_starts();
	assert(fw89_alarm_delete(a.id) == -ENOENT && fw89_alarm_save(&a) == -ENOENT);
	assert(fw89_alarm_list(list, 2) == 1 && list[0].id == b.id);
	assert(!fw89_alarm_get_next(&next_alarm) && next_alarm.unix_time == SEVEN + 3600);
	assert(fw89_alarm_set_options(&(struct fw89_alarm_options){0}) == -EINVAL);
	struct fw89_reminder r = {.day = SEVEN / 86400, .minute = 480, .before = 15, .text = "Visit"};
	struct fw89_next_reminder reminder;
	assert(!fw89_reminder_replace_all(&r, 1));
	assert(!fw89_reminder_get_next(&reminder) && reminder.unix_time == SEVEN + 2700);
	assert(!strcmp(reminder.text, "Visit"));
}

int main(void) {
	check_sdk_ids();
	files_gone();
	check_reminders();
	check_snoozed_reminder();
	check_many_reminders();
	check_no_power();
	check_stock();
	check_files();
	check_arming();
	check_snooze();
	check_slow_write();
	check_keys();
	check_unanswered();
	check_alarm_mode();
	files_gone();
	return 0;
}
