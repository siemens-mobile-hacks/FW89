/* SPDX-License-Identifier: MIT */
/*
 * The UI on the host, for the golden tests (check.sh tier "host"): LVGL renders into an
 * off-screen frame buffer of the board's size, time is simulated, and a walk file
 * (test/ui/<name>.walk, shared with the emulator walk test/emu/uidemo.py) drives the keys.
 *
 *   ui_host_<board> --walk FILE --out DIR [--goldens DIR] [--prefix P] [--update]
 *              [--root DIR]
 *
 * --root DIR: "{root}" in a line becomes DIR (the source tree, for the walks' pictures).
 *
 * Walk file lines (# comments):
 *   cfg KEY=VALUE...     fw89 test-cfg
 *   status KEY=VALUE...  fw89 ui-status
 *   px N|partial         since the last key or status, flush at most N pixels or less than a screen
 *   alert ARGS...        fw89 ui-alert
 *   key NAME[:long|:MS]  a role (soft_left, center, up, end, app_switcher, volume_up, ...) or
 *                        0-9, star, hash; held 120 ms, 1500 ms with :long or MS ms, as the
 *                        emulator does
 *   down NAME, up NAME   (host) only a key's press, or only its release: something can happen
 *                        between them, or one of them be missing
 *   keys NAME press|hold TARGET   (host) what a key is set to in Settings, Keys ("act:back",
 *                        "app:files", ...); "keys forget": read from the file again, as at a start
 *   look cards|list      (host) how the switcher looks (Settings, Display, Running apps)
 *   type DIGITS          one short key per digit
 *   wait MS              time passes (a fifth of it in real time too, for an app's thread)
 *   shot NAME            the screen must equal GOLDENS/<P>NAME.png (--update writes it)
 *   shot-frame NAME [untitled]  for a screen whose text changes with FW89 (commands, licences):
 *                        only the title without its count, the soft keys and how full the body is
 *                        (tools/emu/screen.py compare_frame)
 *   expect PATH          the front path (ui-state) must be PATH
 *   await PATH           time passes until the front path is PATH (a timer), at most 10 s
 *   inbox ...            (host) what a Bluetooth device sends (inbox.c)
 *   update-page STATE    (host) the updater's screen, whose texts must be whole (update_page.c)
 *   ui CMD ARGS...       a UI console command, on the UI thread ("ui pictures open FILE")
 *   until CMD ARGS...    time passes until the UI console command returns 0 ("until pictures
 *                        idle": an app's threads are done), at most 10 s
 *   svc speed            start with empty key 7 in the test output directory
 *   svc contacts         start without contacts, in a directory of the test output
 *   svc telephony        a stand-in for services/telephony on the host bus: it answers the PIN,
 *                        call and radio requests with 0 and queues what it got ("radio off");
 *                        and one for powerd, which queues "screen off" (POWERD_REQ_SCREEN_OFF)
 *                        and "vibrate STRENGTH MS" or "vibrate pattern N MS" (POWERD_REQ_VIBRATE)
 *                        and ignores the rest
 *   svc telephony refuse ERRNO|0  from now on the stand-in answers the call requests with
 *                        -ERRNO (ENETDOWN, ENETUNREACH, EBUSY, ...), or 0 again
 *   saw TEXT             the stand-in's next request must be TEXT ("dial 8916", "hangup", ...);
 *                        "screen off" then sends powerd's POWERD_EVT_SCREEN off to the UI
 *   svc sound [sgold]      svc telephony, and one for audiod: "saw" also gets "ring TONE level L
 *                        loops N", "ring off", "beep ID level L" and the ringing's vibration.
 *                        sgold: powerd offers the SL65's vibration patterns, not the EL71's
 *   headset volume 0..20  audiod's event for a headset's own volume keys
 *   song-error TITLE|-   (host) mediad goes on to the song TITLE (-: one that isn't in the library), which
 *                        audiod can't open
 *   powerd battery PERCENT none|low|empty [charging]  powerd's battery event, as it publishes it
 *   powerd alert low|empty                            powerd's alert event (empty: the countdown)
 *   powerd screen off|on                              powerd's screen event
 *   powerd autolock                                   powerd's event for the automatic lock
 *   powerd unsaved                                    the disk was too full for the brightness
 *   card mounted|failed|removed   (host) storaged's event about the memory card
 *   slider open|between|closed   the slider reaches that position
 *   headset short|hold   the wired headset's button
 *   headset in|out       a wired headset is plugged in, or not ("svc telephony", and an audiod
 *                        that says only this)
 *   autoanswer 0|1       Settings > SIM and network > Answer automatically
 *   minute HH:MM         the fixed clock moves on by itself, unlike "cfg clock", which builds the
 *                        screen again
 *   sms lost             a text message couldn't be saved
 *   pin ok|wrong|blocked|error|asked TRIES            telephony's TELEPHONY_EVT_PIN
 *   sms NUMBER WORD      a text message arrives (test/host/ui/sms.c's mailbox)
 *   sms WHAT             its mailbox is full, or has room again; the next sends fail, or work; or
 * one arrives with a part behind it that isn't told puk ok|wrong|blocked|error|asked TRIES
 * telephony's TELEPHONY_EVT_PUK simcode OP ok|wrong|blocked|error TRIES          telephony's
 * TELEPHONY_EVT_SIM_CODE phone …              Settings > SIM and network
 * (test/host/ui/phone_model.c) heap KIB             free heap for the status bar (default 1536 KiB)
 *   cpu PCT LEVEL        from now on the CPU (platform/cpu.h's counters, for the status bar's CPU
 *                        widget) runs PCT % of the time at the cap (Settings > Processor) and
 *                        waits the rest at LEVEL (6.5, 52, 104 or 208 MHz)
 *   sleep S OS FAST KEYS VETOES STOP  deep sleep: seconds asleep, seconds kept awake by a
 *                        timer, 208 MHz and the keypad's light, cpu_sleep_veto bits, cpu_sleep_stop
 *   imei DIGITS|unknown  the IMEI platform/imei.h gives from now on (at first the emulator's
 *                        default test one, 490154203237518)
 *   text @KEY|TEXT       (host) a visible label reads so: the string KEY, or TEXT; more than one
 *                        with | between them: any of them
 *   recorded SECONDS     (host) the screen is being recorded, and the clip is that long
 *   label WORD dots|fits|waits|moves  (host) the visible label that begins with WORD is cut off
 *                        with dots, is whole, scrolls but is at its beginning, or has moved on
 *   rests MS             (host) neither the UI's tick nor an LVGL timer is due within the next MS
 *   woken                (host) another thread called ui_port_wake() since the last "rests"
 *   host-only LINE       LINE here only (the emulator skips it); emu-only LINE is skipped here
 * --texts LANG runs the walk in that language to look at its texts only: what the screen cuts with
 * "…" is printed, and it fails if that is one of the interface's own strings, or with --uncut
 * whatever it is, also if it only shows by scrolling. Nothing else fails.
 * The screen is written to OUT/<P>NAME.png either way. Exit status 1 on any mismatch.
 * Every SDK function is linked in through the API table (sdk/fw89_api_table.h).
 */
#include <fw89/system/settings.h>
#include <errno.h>
#include <mqueue.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <platform/cpu.h>
#include <platform/imei.h>
#include <platform/input.h>
#include <platform/logs.h>
#include <platform/display.h>
#include <platform/board.h>
#include <platform/rtc.h>
#include <platform/sgold_storage.h>

#include "bus/bus.h"
#include "bus/types.h"
#include "fw89_api_table.h"
#include "sdk_port.h"
#include "storaged/storaged.h"
#include "telephony/telephony.h"
#include "lodepng.h"

void lodepng_free(void *ptr);
#include "lvgl.h"
#include "src/widgets/label/lv_label_private.h"
#include "audiod/audiod.h"
#include "powerd/powerd.h"
#include "ui/core.h"
#include "ui/keys.h"
#include <fw89/system/ussd.h>
#include <telephony/ussd.h>
#include <fw89/ui.h>
#include <fw89/system/idle.h>

#include <fw89/system/speed.h>
#include "ui/port.h"
#include "ui_assert.h"

/* Stand-ins for installed apps that some runners don't link. */
#define HOST_WIDGET(owner, id, title) \
	__attribute__((weak)) FW89_IMAGE_WIDGET(owner, id, "both", title)
HOST_WIDGET(music, "player", "extras.player");
HOST_WIDGET(alarm, "alarm", "extras.alarm");
HOST_WIDGET(notes, "note", "extras.pinned");
HOST_WIDGET(calendar, "reminder", "extras.upcoming");
#undef HOST_WIDGET

enum rtc_state rtc_state(void) {
	return RTC_STATE_OK;
}

void rtc_set_zone(const struct rtc_zone *zone) {
	(void)zone;
}

static uint32_t now_ms;

/* The CPU's counters (platform/cpu.h) as the walk's "cpu" line has them run. */
static struct {
	struct cpu_snapshot s;
	unsigned pct;
	enum cpu_level level;
} fake_cpu = {.pct = 100};

static enum cpu_level fake_cpu_max = CPU_LEVEL_208M;
static size_t fake_heap_free = 1536 * 1024;

size_t ui_heap_free(void) {
	return fake_heap_free;
}

int cpu_max_set(enum cpu_level max) {
	if (max != CPU_LEVEL_52M && max != CPU_LEVEL_104M && max != CPU_LEVEL_208M)
		return -EINVAL;
	fake_cpu_max = max;
	return 0;
}

enum cpu_level cpu_max(void) {
	return fake_cpu_max;
}

bool input_held_at_start(unsigned int key) {
	(void)key;
	return false;
}

/* A letter keyboard: the codes 128 + what input_letter() gives. */
static bool keycaps_ru;
bool input_has_letters(void) {
	return false; /* the row of Settings, Keyboard is the SK65's alone */
}
int input_letter(unsigned int key) {
	return key >= 128 ? (int)key - 128 : 0;
}
bool input_letters_ru(void) {
	return keycaps_ru;
}
void input_letters_set_ru(bool ru) {
	keycaps_ru = ru;
}

void cpu_stats_snapshot(struct cpu_snapshot *out) {
	uint64_t now = (uint64_t)now_ms * 1000u, d = now - fake_cpu.s.now_us;
	fake_cpu.s.wait_us[fake_cpu.level] += d * (100 - fake_cpu.pct) / 100;
	fake_cpu.s.now_us = now;
	fake_cpu.s.max = (uint8_t)fake_cpu_max;
	*out = fake_cpu.s;
}

/* The walk's "sleep" line. */
static struct cpu_sleep_stats fake_sleep;

void cpu_sleep_stats(struct cpu_sleep_stats *out) {
	*out = fake_sleep;
}

/* The IMEI (platform/imei.h): the emulator's default test one, or the walk's "imei" line's. */
static char fake_imei[PLATFORM_IMEI_DIGITS + 1] = "490154203237518";

enum platform_imei_status platform_imei(char out[16]) {
	strcpy(out, fake_imei);
	return fake_imei[0] ? PLATFORM_IMEI_OK : PLATFORM_IMEI_BLANK;
}

enum platform_imei_status platform_imei_from(char out[16], enum platform_imei_source *from) {
	if (from)
		*from = fake_imei[0] ? PLATFORM_IMEI_FROM_OTP : PLATFORM_IMEI_FROM_NONE;
	return platform_imei(out);
}

const char *platform_imei_source_name(enum platform_imei_source from) {
	return from == PLATFORM_IMEI_FROM_OTP ? "otp" : "none";
}

/* The system log's ring (platform/logs.h): fixed lines, so the System log page's golden holds. */
int platform_log_text(void (*emit)(const char *text, size_t n, void *ctx), void *ctx) {
	static const char text[] =
	        "2026-12-06 12:00:00 up=0.000 FW89 0000000 board=host\n"
	        "2026-12-06 12:00:01 up=1.250 data: /data sieffs\n"
#define MORE(n) "2026-12-06 12:00:1" n " up=1" n ".000 powerd: battery mv=3905 percent=77 charger=none\n"
	        MORE("0") MORE("1") MORE("2") MORE("3") MORE("4") MORE("5") MORE("6") MORE("7")
#undef MORE
	        "2026-12-06 12:00:20 up=20.000 data: Музыка\n"
	        "2026-12-06 12:00:22 up=22.500 fw89_main: ui 0\n";
	emit(text, sizeof(text) - 1, ctx);
	return (int)sizeof(text) - 1;
}

/* The exit log (platform/logs.h) for the Developer walk: turn-offs and crashes, newest first, texts
   as platform/logs and NuttX's dump write them. */
static const struct {
	uint32_t time;
	bool crash;
	const char *name;
} exits[] = {
        {1798209480, false, "Switch-off"},
        {1798209420, true, "Data Abort A0001234"},
        {1798205000, false, "Watchdog max"},
        {1798200000, true, "fw89_main: mm/umm_heap.c:142 panic"},
        {1798140000, false, "Switch-off"},
        {1798120000, false, "VBATT low"},
        {1798060000, false, "Switch-off"},
        {1798020000, false, "Switch-off"},
        {1797960000, true, "Undefined Instruction 00000004"},
        {1797940000, false, "Watchdog max"},
        {1797900000, false, "Switch-off"},
        {1766700000, false, "REG 2a low"},
        {0, false, "No reason"},
        {0, false, "Undefined"},
};
#define N_EXITS (sizeof(exits) / sizeof(exits[0]))

int platform_exit_newest(uint32_t *ids, unsigned max) {
	unsigned n = max < N_EXITS ? max : N_EXITS;
	for (unsigned i = 0; i < n; i++)
		ids[i] = 100 + i;
	return (int)n;
}

int platform_exit_read(uint32_t id, uint32_t *time, char *name, size_t name_size, char *text,
        size_t text_size) {
#define AT "2026-12-25 14:37:00 up=93.210 "
	static const char crash[] =
	        "Data_Abort! Address: 0xA0001234\n#41 CPU fault 0x0205 counter 93210\n"
	        "2026-12-25 14:37:00\nFW89 0.1.0 0123abcd-debug 2026-12-24 FW89 EL71\n"
	        "addr=a0001234 id=52 cpsr=6000001f\n"
	        "r0  00000000 a80040cc\nr2  00000008 30000000\nr4  a83c220a 00000000\n"
	        "r6  00000002 00000000\nr8  00000000 a8019118\nr10 a05272ec 00000001\n"
	        "r12 00000224 a83c2158\nr14 a00e3308 a0001234\n\ntask: fw89_main\n"
	        "where: arm/arm_dataabort.c:169 panic\n\nlast lines:\n"
	        "2026-12-25 14:36:52 up=85.020 storaged: mounted /card\n"
	        "2026-12-25 14:36:55 up=88.410 mediad: scan 1 in 2370 ms, 214 files, 3 read\n"
	        "2026-12-25 14:36:59 up=92.900 ui: started agave\n" AT
	        "arm_dataabort: Data abort. PC: a0001234 FAR: 30000000 FSR: 00000005\n\ndump:\n" AT
	        "dump_assert_info: Assertion failed panic: at file: arm/arm_dataabort.c:169 task: "
	        "fw89_main\n" AT
	        "up_dump_register: R0: 00000000 R1: a80040cc R2: 00000008  R3: 30000000\n" AT
	        "up_dump_register: CPSR: 6000001f\n" AT "dump_stackinfo: User Stack:\n" AT
	        "dump_stackinfo:   base: 0xa83ba3b0\n" AT "dump_stackinfo:   size: 00032744\n" AT
	        "dump_stackinfo:     sp: 0xa83c2158\n" AT
	        "stack_dump: 0xa83c2158: 0000001c a83c2174 0000001c a83c2174 00000002 a05b750f "
	        "a83c2200 a83c2205\n" AT "stack_dump: 0xa83c2178: deadbeef deadbeef deadbeef deadbeef "
	                                 "deadbeef deadbeef deadbeef deadbeef\n" AT
	        "stack_dump: 0xa83c2198: deadbeef deadbeef deadbeef deadbeef 00000000 00000000 "
	        "00000000 00000000\n" AT
	        "dump_task:       8     8 100 FIFO     Task    -   Waiting Semaphore  0000000000000000 "
	        "0xa81838a0      8144      4588    56.3%      0.0%   fw89_main\n";
#undef AT
	const unsigned i = id - 100;
	if (time)
		*time = exits[i].time;
	if (name)
		snprintf(name, name_size, "%s", exits[i].name);
	if (text)
		snprintf(text, text_size, "%s",
		        exits[i].crash ? crash
		                       : "TurnOff! Shutdown_By_Register\n#42 turn-off 0x0006 counter 1840\n"
		                         "2026-12-25 14:38:00 (next start)\n"
		                         "FW89 0.1.0 0123abcd-debug 2026-12-24 FW89 EL71\n");
	return exits[i].crash;
}

static bool log_on = true;

bool platform_log_enabled(void) {
	return log_on;
}

int platform_log_set(bool on) {
	log_on = on;
	return 0;
}

/* No drive whose format was cut (platform/sgold_storage.h, D125). */
unsigned fw89_storage_cut(const char *points[], unsigned max) {
	(void)points;
	(void)max;
	return 0;
}

bool fw89_storage_failed(void) {
	return false;
}

bool fw89_storage_readonly(void) {
	return false;
}

static bool torch_lit;

bool display_torch_available(void) {
	struct platform_board_device device;
	platform_board_device(&device);
	return !strcmp(device.model, "EL71") || !strcmp(device.model, "S75");
}

bool display_torch_on(void) {
	return torch_lit;
}

int display_torch_set(bool enable) {
	if (!display_torch_available())
		return -ENODEV;
	torch_lit = enable;
	return 0;
}

/* The panel (platform/display.h), for javad's frame buffer: the runner's screen. */
void display_get_info(struct display_info *info) {
	*info = (struct display_info){.width = UI_SCREEN_W, .height = UI_SCREEN_H, .panel = "host"};
}

#define BUF_ROWS        (UI_DENSITY_COMPACT ? 44 : 40)
#define SHORT_MS        120
#define LONG_MS         1500
#define REPEAT_DELAY_MS 500
#define REPEAT_MS       150
#define LONG_PRESS_MS   700

/* Only in the runner that has Messages (sms.c). */
__attribute__((weak)) uint32_t sms_arrive(const char *number, const char *text);
__attribute__((weak)) uint32_t sms_command(const char *what);

static uint16_t fb[UI_MAX_W * UI_MAX_H];
static uint16_t buf1[UI_MAX_W * BUF_ROWS], buf2[UI_MAX_W * BUF_ROWS];
static int failures;

/* The telephony stand-in ("svc telephony"): its requests, in order, for "saw". */
static struct bus *tel_bus, *powerd_bus, *storaged_bus, *audiod_bus;
static bool headset_in;
static bool sounds; /* "svc sound": what rings is told to "saw" too */
static bool sgold_patterns; /* "svc sound sgold" */
static struct storaged_usb_status usb;
static char usb_unsaved[STORAGED_USB_NAMES];
static struct storaged_format card_format;
static int card_format_refused;
static char tel_ops[32][48];
static unsigned tel_n;
static int tel_reply; /* the call requests' answer: 0 or -errno ("svc telephony refuse") */
static pthread_mutex_t tel_lock = PTHREAD_MUTEX_INITIALIZER;

/* phone_model.c, in the runner with Settings: another part of telephony's stand-in. */
void runner_note(const char *text);
__attribute__((weak)) bool phone_command(int argc, char *argv[]);
__attribute__((weak)) void phone_code_answer(unsigned op, bool ok);
__attribute__((weak)) bool inbox_command(int argc, char *argv[]); /* inbox.c */
__attribute__((weak)) bool widget_command(const char *action);    /* widgets.c */
__attribute__((weak)) bool song_command(const char *out, const char *title); /* song.c */
__attribute__((weak)) bool update_page_command(const char *state); /* update_page.c */

void runner_note(const char *text) {
	pthread_mutex_lock(&tel_lock);
	if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
		snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "%s", text);
	pthread_mutex_unlock(&tel_lock);
}

/* The host SDK has no USSD service. Only the call walkthrough binary wraps it. */
static uint32_t ussd_id, ussd_own;
static struct fw89_ussd ussd;

static int ussd_request(const char *op, const char *text) {
	pthread_mutex_lock(&tel_lock);
	if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
		snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "%s%s", op, text);
	int ret = tel_reply;
	pthread_mutex_unlock(&tel_lock);
	if (!ret)
		ussd = (struct fw89_ussd){.status = -EINPROGRESS};
	return ret;
}

int __wrap_fw89_ussd_start(const char *code, uint32_t *id) {
	int ret = ussd_request("ussd ", code);
	if (!ret)
		*id = ussd_id = ++ussd_own;
	return ret;
}

int __wrap_fw89_ussd_reply(uint32_t id, const char *text) {
	return id == ussd_id ? ussd_request("reply ", text) : -ENOENT;
}

int __wrap_fw89_ussd_cancel(uint32_t id) {
	return id == ussd_id ? ussd_request("cancel", "") : -ENOENT;
}

int __wrap_fw89_ussd_get_result(uint32_t id, struct fw89_ussd *out) {
	if (id != ussd_id)
		return -ENOENT;
	*out = ussd;
	return 0;
}

static void telephony_serve(void) {
	static const char *const ops[] = {
	        "dial", "answer", "hangup", "reject", "clear", "dtmf", "hold", "retrieve", "join"};
	struct bus_msg m;

	for (;;) {
		ssize_t n = bus_recv(tel_bus, &m, BUS_FOREVER);

		if (n < 0)
			return;
		if (m.h.kind != BUS_K_REQUEST && m.h.kind != BUS_K_CALL)
			continue;
		if (m.h.type == TELEPHONY_REQ_CALL && n >= (ssize_t)sizeof(struct telephony_call_req)) {
			struct telephony_call_req c;

			memcpy(&c, m.data, sizeof(c));
			c.text[sizeof(c.text) - 1] = '\0';
			pthread_mutex_lock(&tel_lock);
			if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "%s%s%s",
				         c.op < sizeof(ops) / sizeof(ops[0]) ? ops[c.op] : "?",
				         c.text[0] ? " " : "",
				         c.op < sizeof(ops) / sizeof(ops[0]) ? c.text : "");
			int reply = tel_reply;
			pthread_mutex_unlock(&tel_lock);
			bus_reply(tel_bus, &m, reply, NULL, 0);
		} else if (m.h.type == TELEPHONY_REQ_RADIO && n >= (ssize_t)sizeof(struct telephony_radio_req)) {
			pthread_mutex_lock(&tel_lock);
			if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "radio %s", m.data[0] ? "on" : "off");
			pthread_mutex_unlock(&tel_lock);
			bus_reply(tel_bus, &m, 0, NULL, 0);
		} else if (m.h.type == TELEPHONY_REQ_PIN) {
			pthread_mutex_lock(&tel_lock);
			if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "pin");
			pthread_mutex_unlock(&tel_lock);
			bus_reply(tel_bus, &m, 0, NULL, 0);
		} else if (m.h.type == TELEPHONY_REQ_UNBLOCK) {
			struct telephony_unblock u;

			memcpy(&u, m.data, sizeof(u));
			pthread_mutex_lock(&tel_lock);
			if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "unblock %s %s", u.puk, u.pin);
			pthread_mutex_unlock(&tel_lock);
			bus_reply(tel_bus, &m, 0, NULL, 0);
		} else if (m.h.type == TELEPHONY_REQ_SIM_CODE) {
			struct telephony_sim_code c;

			memcpy(&c, m.data, sizeof(c));
			pthread_mutex_lock(&tel_lock);
			if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "simcode %u %s%s%s", c.op, c.now,
				         c.next[0] ? " " : "", c.next);
			int reply = tel_reply;
			pthread_mutex_unlock(&tel_lock);
			bus_reply(tel_bus, &m, reply, NULL, 0);
		} else {
			bus_reply(tel_bus, &m, -ENOSYS, NULL, 0);
		}
	}
}

static void audiod_serve(void) {
	struct bus_msg m;
	struct audiod_msg a;

	while (bus_recv(audiod_bus, &m, BUS_FOREVER) >= 0) {
		memcpy(&a, m.data, sizeof(a) < sizeof(m.data) ? sizeof(a) : sizeof(m.data));
		pthread_mutex_lock(&tel_lock);
		if (sounds && m.h.type == AUDIOD_REQ_RING && tel_n < sizeof(tel_ops) / sizeof(tel_ops[0])) {
			if (a.u.ring.on)
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "ring %d level %d loops %d%s%s",
				        a.u.ring.tone, a.u.ring.level, a.u.ring.loops,
				        a.u.ring.flags & AUDIOD_RING_RISING ? " rising" : "",
				        a.u.ring.flags & AUDIOD_RING_SPEAKER ? " speaker" : "");
			else
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "ring off%s",
				        a.u.ring.flags & AUDIOD_RING_RESUME ? " resume" : "");
		} else if (m.h.type == AUDIOD_REQ_BEEP && sounds &&
		           (a.u.value >> 8 || a.u.value == AUDIOD_BEEP_CALL_ALARM) &&
		           (a.u.value & 0xFF) != AUDIOD_BEEP_KEY && tel_n < sizeof(tel_ops) / sizeof(tel_ops[0])) {
			snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "beep %u level %u",
			        (unsigned)a.u.value & 0xFF, (unsigned)a.u.value >> 8);
		}
		struct audiod_status st = {.volume = AUDIOD_VOLUME_DEFAULT,
		        .output = headset_in ? AUDIOD_OUT_HEADSET : AUDIOD_OUT_SPEAKER};
		pthread_mutex_unlock(&tel_lock);
		if (m.h.kind != BUS_K_REQUEST && m.h.kind != BUS_K_CALL)
			continue;
		if (m.h.type == AUDIOD_REQ_STATUS)
			bus_reply(audiod_bus, &m, 0, &st, sizeof(st));
		else
			bus_reply(audiod_bus, &m, m.h.type == AUDIOD_REQ_RING ? 0 : -ENOSYS, NULL, 0);
	}
}

static void powerd_serve(void) {
	struct bus_msg m;

	for (;;) {
		ssize_t n = bus_recv(powerd_bus, &m, BUS_FOREVER);

		if (n < 0)
			return;
		if (m.h.type == POWERD_REQ_SCREEN_OFF) {
			pthread_mutex_lock(&tel_lock);
			if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "screen off");
			pthread_mutex_unlock(&tel_lock);
		}
		int status = -ENOSYS;
		bool asked = m.h.kind == BUS_K_REQUEST || m.h.kind == BUS_K_CALL;
		if (m.h.type == POWERD_REQ_VIBRATE && n >= (ssize_t)sizeof(struct powerd_req) &&
		        (asked || sounds)) {
			struct powerd_req req;

			memcpy(&req, m.data, sizeof(req));
			pthread_mutex_lock(&tel_lock);
			if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "vibrate %s%d %d",
				        req.id & POWERD_VIBRATE_PATTERN ? "pattern " : "",
				        (int)req.id & ~(POWERD_VIBRATE_PATTERN | POWERD_VIBRATE_NOTE), (int)req.value);
			pthread_mutex_unlock(&tel_lock);
			req.value = req.value ? 78 : 0;
			if (asked)
				bus_reply(powerd_bus, &m, 0, &req, sizeof(req));
			continue;
		}
		if (m.h.type == POWERD_REQ_PATTERNS && asked) {
			struct powerd_req req = {.id = POWERD_PATTERN_STANDARD, .value = 0xFC};
			if (sgold_patterns)
				req = (struct powerd_req){.id = POWERD_PATTERN_QUICK,
				        .value = 1 << POWERD_PATTERN_PULSE | 1 << POWERD_PATTERN_SWELL |
				                 1 << POWERD_PATTERN_QUICK};

			bus_reply(powerd_bus, &m, 0, &req, sizeof(req));
			continue;
		}
		if (asked)
			bus_reply(powerd_bus, &m, status, NULL, 0);
	}
}

static void storaged_serve(void) {
	struct bus_msg m;

	while (bus_recv(storaged_bus, &m, BUS_FOREVER) >= 0) {
		if (m.h.kind != BUS_K_REQUEST && m.h.kind != BUS_K_CALL)
			continue;
		pthread_mutex_lock(&tel_lock);
		if (m.h.type == STORAGED_REQ_USB) {
			bus_reply(storaged_bus, &m, 0, &usb, sizeof(usb));
		} else if (m.h.type == STORAGED_REQ_USB_UNSAVED) {
			bus_reply(storaged_bus, &m, 0, usb_unsaved, sizeof(usb_unsaved));
		} else if (m.h.type == STORAGED_REQ_USB_ACTION) {
			if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "usb %s",
				        m.data[0] == STORAGED_USB_SYNC ? "sync" :
				        m.data[0] == STORAGED_USB_ADB_ON ? "adb-on" :
				        m.data[0] == STORAGED_USB_ADB_OFF ? "adb-off" :
				        m.data[0] == STORAGED_USB_DISKS_ON ? "share" : "disconnect");
			bus_reply(storaged_bus, &m, 0, NULL, 0);
		} else if (m.h.type == STORAGED_REQ_FORMAT) {
			if (tel_n < sizeof(tel_ops) / sizeof(tel_ops[0]))
				snprintf(tel_ops[tel_n++], sizeof(tel_ops[0]), "format card");
			bus_reply(storaged_bus, &m, card_format_refused, NULL, 0);
			card_format.busy = !card_format_refused;
		} else if (m.h.type == STORAGED_REQ_FORMAT_AT) {
			bus_reply(storaged_bus, &m, 0, &card_format, sizeof(card_format));
		} else {
			bus_reply(storaged_bus, &m, -ENOSYS, NULL, 0);
		}
		pthread_mutex_unlock(&tel_lock);
	}
}

/* "usb PHASE [KEY=N ...]": storaged's event; the numbers stay for the next one. "lost" as the first
   key: the event doesn't arrive. */
static bool usb_event(int ac, char *av[]) {
	static const char *const phases[] = {"off", "listing", "connected", "finishing", "saving",
	                                     "reconnecting", "disconnected", "adb"};
	struct bus_msg m = {.h = {.sender = BUS_EP_STORAGED, .kind = BUS_K_EVENT, .type = STORAGED_EVT_USB}};
	bool ok = false, lost = false;

	pthread_mutex_lock(&tel_lock);
	for (uint8_t i = 0; i < sizeof(phases) / sizeof(phases[0]); i++) {
		if (!strcmp(av[1], phases[i])) {
			if (usb.phase != i)
				usb.percent = usb.writes = 0;
			usb.phase = i;
			usb.has_adb = true;
			usb.disks = i != STORAGED_USB_ADB && i != STORAGED_USB_DISCONNECTED;
			usb.adb = i != STORAGED_USB_DISCONNECTED;
			ok = true;
		}
	}
	for (int i = 2; ok && i < ac; i++) {
		char *eq = strchr(av[i], '=');
		uint32_t n = eq ? (uint32_t)strtoul(eq + 1, NULL, 10) : 0;
		if (!strcmp(av[i], "lost"))
			lost = true;
		else if (!strncmp(av[i], "adb=", 4))
			usb.adb = n;
		else if (!strncmp(av[i], "percent=", 8))
			usb.percent = (uint8_t)n;
		else if (!strncmp(av[i], "writes=", 7))
			usb.writes = n;
		else if (!strncmp(av[i], "failures=", 9))
			usb.failures = (uint16_t)n;
		else if (!strncmp(av[i], "left=", 5)) /* names, a comma before each */
			for (char *c = usb_unsaved; (*c = av[i][5 + c - usb_unsaved]); c++)
				*c = *c == ',' ? '\n' : *c;
		else if (!strncmp(av[i], "twice=", 6))
			usb.twice = (uint16_t)n;
		else if (!strncmp(av[i], "files=", 6))
			usb.files = n;
		else if (!strncmp(av[i], "read=", 5))
			usb.read_kib = n;
		else if (!strncmp(av[i], "written=", 8))
			usb.written_kib = n;
		else if (!strncmp(av[i], "unsaved=", 8))
			usb.unsaved_kib = n;
		else
			ok = false;
	}
	memcpy(m.data, &usb, sizeof(usb));
	pthread_mutex_unlock(&tel_lock);
	if (ok && !lost)
		ui_sdk_bus_in(&m);
	return ok;
}

/* The bus's queues outlive the process unless unlinked: at exit, and on a crash or a kill. */
static char queue_names[10][48];

static void unlink_queues(void) {
	for (unsigned i = 0; i < sizeof(queue_names) / sizeof(queue_names[0]); i++)
		if (queue_names[i][0])
			mq_unlink(queue_names[i]);
}

static void unlink_queues_and_die(int sig) {
	unlink_queues();
	signal(sig, SIG_DFL);
	raise(sig);
}

static int standin_start(void) {
	static const int fatal[] = {SIGINT, SIGTERM, SIGHUP, SIGSEGV, SIGBUS, SIGABRT, SIGFPE, SIGILL};
	static const enum bus_endpoint eps[] = {BUS_EP_TELEPHONY, BUS_EP_UI, BUS_EP_POWERD,
	                                          BUS_EP_STORAGED, BUS_EP_AUDIOD};
	char prefix[32];
	pthread_t th;

	snprintf(prefix, sizeof(prefix), "/fw89uh%d.", (int)getpid());
	if (bus_set_prefix(prefix) < 0)
		return -1;
	for (unsigned i = 0; i < sizeof(eps) / sizeof(eps[0]); i++) {
		snprintf(queue_names[2 * i], sizeof(queue_names[0]), "%s%s", prefix,
		         bus_endpoint_name(eps[i]));
		snprintf(queue_names[2 * i + 1], sizeof(queue_names[0]), "%s%s.r", prefix,
		         bus_endpoint_name(eps[i]));
	}
	atexit(unlink_queues);
	for (unsigned i = 0; i < sizeof(fatal) / sizeof(fatal[0]); i++)
		signal(fatal[i], unlink_queues_and_die);
	tel_bus = bus_open(BUS_EP_TELEPHONY, 0);
	if (!tel_bus)
		return -1;
	if (pthread_create(&th, NULL, (void *(*)(void *))telephony_serve, NULL) != 0)
		return -1;
	pthread_detach(th);
	powerd_bus = bus_open(BUS_EP_POWERD, 0);
	if (!powerd_bus || pthread_create(&th, NULL, (void *(*)(void *))powerd_serve, NULL) != 0)
		return -1;
	pthread_detach(th);
	storaged_bus = bus_open(BUS_EP_STORAGED, 0);
	if (!storaged_bus || pthread_create(&th, NULL, (void *(*)(void *))storaged_serve, NULL) != 0)
		return -1;
	pthread_detach(th);
	sdk_port_init(bus_open(BUS_EP_UI, 0));
	return sdk_port_bus() ? 0 : -1;
}

/* "--data": the settings' and the apps' files are in the output directory, none at first. */
static void data_start(const char *dir) {
	static const char *const files[] = {"alarm/list", "app-camera", "app-market", "app-sounds",
	        "calculator/prefs", "calendar/events-v2", "calendar/reminded", "calendar/reminders",
	        "contacts/vcf", "keys/layout", "messages/draft", "mainmenu/widget", "missed/unseen",
	        "notes/0.txt", "notes/pin", "shell/home"};
	for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		char path[512];
		snprintf(path, sizeof(path), "%s/%s", dir, files[i]);
		unlink(path);
	}
	sdk_port_set_dirs(dir, dir);
}

static int sound_start(bool tell) {
	pthread_t th;
	if (standin_start() < 0)
		return -1;
	audiod_bus = bus_open(BUS_EP_AUDIOD, 0);
	if (!audiod_bus || pthread_create(&th, NULL, (void *(*)(void *))audiod_serve, NULL) != 0)
		return -1;
	pthread_detach(th);
	sounds = tell;
	return 0;
}

/* "saw TEXT": the stand-in's next request, in order. */
static int telephony_saw(const char *text, bool last) {
	char got[48] = "";

	pthread_mutex_lock(&tel_lock);
	if (sounds) {
		/* The stand-ins are threads of their own: only the order of one's requests is known. */
		size_t word = strcspn(text, " ") + 1;
		unsigned at = 0, left = 0;
		while (at < tel_n && strcmp(tel_ops[at], text))
			at++;
		bool found = at < tel_n;
		for (unsigned i = 0; found && i < tel_n; i++)
			if (i > at || (i < at && strncmp(tel_ops[i], text, word)))
				memmove(tel_ops[left++], tel_ops[i], sizeof(tel_ops[0]));
		if (found)
			tel_n = left;
		else if (last)
			for (unsigned i = 0; i < tel_n; i++)
				printf("the stand-ins got: %s\n", tel_ops[i]);
		pthread_mutex_unlock(&tel_lock);
		return found ? 0 : -2;
	}
	if (tel_n) {
		strcpy(got, tel_ops[0]);
		memmove(tel_ops, tel_ops + 1, --tel_n * sizeof(tel_ops[0]));
	}
	pthread_mutex_unlock(&tel_lock);
	if (!strcmp(got, text))
		return 0;
	/* The UI sends from its own thread only between the walk's advances: nothing late. */
	return got[0] ? -1 : -2;
}

void ui_assert_failed(void) {
	fprintf(stderr, "ui_host: LVGL assert\n");
	abort();
}

static atomic_uint wakes;

void ui_port_wake(void) {
	wakes++;
}

uint32_t ui_port_us(void) {
	return now_ms * 1000u;
}

static bool recorded; /* the screen, by the recorder */
static unsigned recorded_s;

bool ui_port_record(bool active, unsigned indicator, bool paused, unsigned seconds) {
	(void)indicator;
	(void)paused;
	recorded = active;
	recorded_s = seconds;
	return true;
}
const uint16_t *ui_port_frame(uint32_t *frames) {
	*frames = 0;
	return recorded ? fb : NULL;
}

void ui_port_alarm(int64_t utc) {
	(void)utc;
}

int64_t ui_port_alarm_started(void) {
	return 0;
}

int ui_port_stock_zone(uint8_t *region, int8_t *quarters) {
	(void)region;
	(void)quarters;
	return -ENOENT;
}

void ui_port_switch_off(void) {
	printf("ui_host: switch off\n");
}

void ui_port_restart(void) {
	printf("ui_host: restart\n");
}

void ui_port_freeze(void) {
	printf("ui_host: freeze\n");
}

void ui_port_lit(void) {
}

void ui_pause(void) {
}

/* 2026-12-06 14:41 UTC (apps/organizer/world_time.c). */
time_t ui_test_time(time_t *t);
time_t ui_test_time(time_t *t) {
	(void)t;
	return 1796568060;
}

static uint32_t tick(void) {
	return now_ms;
}

/* Pixels and areas flushed since the last key or status update (the "px" step and --px). */
static uint32_t key_px, key_changed;
static unsigned key_areas;
static char key_list[512];

static void reset_pixels(void) {
	key_px = key_changed = 0;
	key_areas = 0;
	key_list[0] = 0;
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) {
	const uint16_t *p = (const uint16_t *)px;
	key_px += (uint32_t)lv_area_get_size(a);
	key_areas++;
	size_t len = strlen(key_list);
	snprintf(key_list + len, sizeof(key_list) - len, " %ld,%ld-%ld,%ld", (long)a->x1, (long)a->y1,
	        (long)a->x2, (long)a->y2);
	for (int32_t y = a->y1; y <= a->y2; y++)
		for (int32_t x = a->x1; x <= a->x2; x++) {
			key_changed += fb[y * UI_SCREEN_W + x] != *p;
			fb[y * UI_SCREEN_W + x] = *p++;
		}
	lv_display_flush_ready(d);
}

/* Time passes in 10 ms steps, with LVGL's timers and the UI's ticks. */
static void advance(uint32_t ms) {
	for (uint32_t t = 0; t < ms; t += 10) {
		now_ms += 10;
		lv_timer_handler();
		ui_core_tick();
	}
}

static void key_event(enum fw89_key_type type, uint8_t role, uint8_t code, uint8_t count) {
	struct fw89_key k = {.type = type, .role = role, .code = code, .repeat_count = count};
	ui_core_key(&k);
	lv_timer_handler();
}

static const char *const roles[] = {"none", "soft_left", "soft_right", "center", "up", "down",
        "left", "right", "end", "app_switcher", "music", "play_pause", "volume_up", "volume_down",
        "send", "camera"};

static bool parse_key(const char *name, uint8_t *role, uint8_t *code) {
	*role = FW89_KEY_ROLE_NONE;
	*code = 0;
	if (name[0] >= '0' && name[0] <= '9' && !name[1]) {
		*code = (uint8_t)(FW89_KEY_CODE_0 + name[0] - '0');
		return true;
	}
	if (!strcmp(name, "star")) {
		*code = FW89_KEY_CODE_STAR;
		return true;
	}
	if (!strcmp(name, "hash")) {
		*code = FW89_KEY_CODE_HASH;
		return true;
	}
	if (name[0] == '~') { /* the letter keyboard: ~a, ~, and the names below */
		static const struct {
			const char *name;
			uint8_t key;
		} others[] = {{"shift", INPUT_LETTER_SHIFT}, {"alt", INPUT_LETTER_ALT}, {"symbol", INPUT_LETTER_SYMBOL},
		        {"backspace", INPUT_LETTER_BACKSPACE}, {"enter", INPUT_LETTER_ENTER}, {"space", ' '}};
		for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); i++)
			if (!strcmp(name + 1, others[i].name))
				*code = 128 + others[i].key;
		if (name[1] && !name[2])
			*code = (uint8_t)(128 + name[1]);
		return *code;
	}
	for (unsigned i = 1; i < sizeof(roles) / sizeof(roles[0]); i++) {
		if (!strcmp(name, roles[i])) {
			*role = (uint8_t)i;
			/* Any code: the UI acts on roles. */
			*code = (uint8_t)(100 + i);
			return true;
		}
	}
	return false;
}

/* A key held for hold ms, with the platform's repeats and long press (platform/input). */
static void press(uint8_t role, uint8_t code, uint32_t hold) {
	bool repeats = role != FW89_KEY_ROLE_END;
	uint32_t t = 0;
	uint8_t count = 0;
	bool long_sent = false;
	reset_pixels();
	key_event(FW89_KEY_PRESS, role, code, 0);
	while (t + 10 <= hold) {
		advance(10);
		t += 10;
		if (repeats && t >= REPEAT_DELAY_MS && (t - REPEAT_DELAY_MS) % REPEAT_MS == 0)
			key_event(FW89_KEY_REPEAT, role, code, ++count);
		if (!long_sent && t >= LONG_PRESS_MS) {
			key_event(FW89_KEY_LONG_PRESS, role, code, 0);
			long_sent = true;
		}
	}
	key_event(FW89_KEY_RELEASE, role, code, 0);
	advance(100);
}

static int write_png(const char *path) {
	static uint8_t rgb[UI_MAX_W * UI_MAX_H * 3];
	for (size_t i = 0; i < (size_t)UI_SCREEN_W * UI_SCREEN_H; i++) {
		uint16_t c = fb[i];
		uint8_t r = c >> 11, g = (c >> 5) & 0x3F, b = c & 0x1F;
		rgb[i * 3] = (uint8_t)(r << 3 | r >> 2);
		rgb[i * 3 + 1] = (uint8_t)(g << 2 | g >> 4);
		rgb[i * 3 + 2] = (uint8_t)(b << 3 | b >> 2);
	}
	return (int)lodepng_encode24_file(path, rgb, UI_SCREEN_W, UI_SCREEN_H);
}

static bool same_png(const char *a, const char *b, unsigned *diff) {
	unsigned char *pa = NULL, *pb = NULL;
	unsigned wa, ha, wb, hb;
	bool same = false;
	*diff = 0;
	if (lodepng_decode24_file(&pa, &wa, &ha, a) || lodepng_decode24_file(&pb, &wb, &hb, b))
		goto out;
	if (wa != wb || ha != hb)
		goto out;
	for (size_t i = 0; i < (size_t)wa * ha; i++)
		if (memcmp(pa + i * 3, pb + i * 3, 3))
			(*diff)++;
	same = *diff == 0;
out:
	lodepng_free(pa);
	lodepng_free(pb);
	return same;
}

#define SHOT_BIG    (UI_SCREEN_H == 320)
#define SHOT_STATUS (UI_SQUARE ? 0u : SHOT_BIG ? 22u : 14u)
#define SHOT_TITLE  (UI_SQUARE ? 18u : SHOT_BIG ? 48u : 32u)
#define SHOT_KEYS   (UI_SCREEN_H - UI_BAR_SOFTKEY)

/* --redraw: what a step left on the screen that a redraw of all of it doesn't show, or NULL. */
static const char *stale(lv_display_t *d) {
	static uint16_t was[UI_MAX_W * UI_MAX_H];
	static char msg[96];
	uint32_t px = key_px, changed = key_changed;
	unsigned areas = key_areas, n = 0;
	int first = -1;

	lv_refr_now(d);
	memcpy(was, fb, sizeof(was));
	lv_obj_invalidate(lv_screen_active());
	lv_refr_now(d);
	key_px = px;
	key_changed = changed;
	key_areas = areas;
	for (int i = 0; i < UI_SCREEN_W * UI_SCREEN_H; i++)
		if (was[i] != fb[i]) {
			if (first < 0)
				first = i;
			n++;
		}
	if (!n)
		return NULL;
	snprintf(msg, sizeof(msg), "%u stale pixels, the first at %d,%d", n, first % UI_SCREEN_W,
	        first / UI_SCREEN_W);
	return msg;
}

static int by_colour(const void *a, const void *b) {
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return (x > y) - (x < y);
}

/* The pixels of rows from..to that are not of their most common colour, *paper. */
static unsigned ink(const unsigned char *rgb, unsigned from, unsigned to, uint32_t *paper) {
	static uint32_t colours[UI_MAX_W * UI_MAX_H];
	unsigned n = 0, most = 0, run = 0;
	for (size_t i = (size_t)from * UI_SCREEN_W; i < (size_t)to * UI_SCREEN_W; i++)
		colours[n++] = (uint32_t)rgb[i * 3] << 16 | (uint32_t)rgb[i * 3 + 1] << 8 | rgb[i * 3 + 2];
	qsort(colours, n, sizeof(colours[0]), by_colour);
	for (unsigned i = 0; i < n; i++) {
		run = i && colours[i] == colours[i - 1] ? run + 1 : 1;
		if (run > most) {
			most = run;
			*paper = colours[i];
		}
	}
	return n - most;
}

/* NULL when the frames match, or what differs. */
static const char *frame_differs(const char *shot, const char *golden, bool titled) {
	unsigned char *a = NULL, *b = NULL;
	unsigned wa, ha, wb, hb;
	const char *why = NULL;
	if (lodepng_decode24_file(&a, &wa, &ha, shot) || lodepng_decode24_file(&b, &wb, &hb, golden) ||
	        wa != UI_SCREEN_W || wb != wa || ha != UI_SCREEN_H || hb != ha) {
		why = "no golden of the screen's size";
		goto out;
	}
	for (unsigned y = SHOT_STATUS; titled && y < SHOT_TITLE; y++)
		if (memcmp(a + (size_t)y * wa * 3, b + (size_t)y * wa * 3, (size_t)(wa * 3 / 5) * 3))
			why = "the title differs";
	size_t keys = (size_t)SHOT_KEYS * wa * 3;
	if (memcmp(a + keys, b + keys, (size_t)(ha - SHOT_KEYS) * wa * 3))
		why = "the soft keys differ";
	unsigned top = titled ? SHOT_TITLE : SHOT_STATUS;
	uint32_t paper = 0, golden_paper = 0;
	unsigned got = ink(a, top, SHOT_KEYS, &paper), want = ink(b, top, SHOT_KEYS, &golden_paper);
	if (paper != golden_paper)
		why = "the background differs";
	if (!want || 2 * got < want || got > 2 * want)
		why = "the body is much emptier or fuller";
out:
	lodepng_free(a);
	lodepng_free(b);
	return why;
}

static int split(char *line, char *argv[], int max) {
	int n = 0;
	for (char *t = strtok(line, " \t\r\n"); t && n < max; t = strtok(NULL, " \t\r\n"))
		argv[n++] = t;
	return n;
}

static bool shows(const lv_obj_t *o, const char *text) {
	if (lv_obj_is_hidden(o))
		return false;
	if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), text))
		return true;
	for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++)
		if (shows(lv_obj_get_child(o, (int32_t)i), text))
			return true;
	return false;
}

static const lv_obj_t *label_with(const lv_obj_t *o, const char *word) {
	const lv_obj_t *found = NULL;
	if (lv_obj_is_hidden(o))
		return NULL;
	if (lv_obj_check_type(o, &lv_label_class) &&
	        !strncmp(lv_label_get_text(o), word, strlen(word)))
		return o;
	for (uint32_t i = 0; i < lv_obj_get_child_count(o) && !found; i++)
		found = label_with(lv_obj_get_child(o, (int32_t)i), word);
	return found;
}

static const char *label_state(const char *word) {
	const lv_obj_t *o = label_with(lv_screen_active(), word);
	if (!o)
		return "not there";
	if (lv_label_get_long_mode(o) == LV_LABEL_LONG_MODE_SCROLL)
		return ((const lv_label_t *)o)->offset.x ? "moves" : "waits";
	const char *text = lv_label_get_text(o);
	size_t n = strlen(text);
	return n >= 3 && !strcmp(text + n - 3, "...") ? "dots" : "fits";
}

static const char *texts; /* --texts */
static int cut_strings;
static bool uncut; /* --uncut */
static bool texts_off; /* the walk's "texts off" */

static bool own_string(const char *text) {
	for (int t = 0; t < UI_STR_TABLES; t++) {
		for (int i = 0; i < ui_str_tables[t].count; i++) {
			const char *v = ui_str_tables[t].rows[i].values[ui_lang_get()];
			if (v && !strcmp(v, text))
				return true;
		}
	}
	return false;
}

static void cut_texts(const lv_obj_t *o, const char *walk, int lineno) {
	static char seen[256][96];
	static unsigned seen_n;
	if (lv_obj_is_hidden(o))
		return;
	if (!lv_obj_get_parent(o))
		lv_obj_update_layout(o);
	const lv_label_t *l = (const lv_label_t *)o;
	if (lv_obj_check_type(o, &lv_label_class) && l->dot_begin != UINT32_MAX) {
		char text[96];
		/* LVGL keeps the bytes that its dots and their end replaced. */
		bool more = memchr(l->dot, 0, sizeof(l->dot)) == NULL;
		snprintf(text, sizeof(text), "%.*s%.*s%s", (int)l->dot_begin, l->text, (int)sizeof(l->dot),
		        l->dot, more ? l->text + l->dot_begin + sizeof(l->dot) : "");
		for (unsigned i = 0; i < seen_n; i++)
			if (!strcmp(seen[i], text))
				return;
		if (seen_n < sizeof(seen) / sizeof(seen[0]))
			strcpy(seen[seen_n++], text);
		bool own = uncut || own_string(text);
		cut_strings += own;
		lv_point_t size;
		lv_text_get_size(&size, text, lv_obj_get_style_text_font(o, 0), 0, 0, LV_COORD_MAX,
		        LV_TEXT_FLAG_NONE);
		printf("%s %s:%d: %s (%d of %d px)\n", own ? "CUT" : "cut", walk, lineno, text,
		        (int)lv_obj_get_content_width(o), (int)size.x);
	}
	if (uncut && lv_obj_check_type(o, &lv_label_class) &&
	        lv_label_get_long_mode(o) == LV_LABEL_LONG_MODE_SCROLL) {
		lv_point_t size;
		lv_text_get_size(&size, l->text, lv_obj_get_style_text_font(o, 0), 0, 0, LV_COORD_MAX,
		        LV_TEXT_FLAG_NONE);
		if (size.x > lv_obj_get_content_width(o)) {
			cut_strings++;
			printf("CUT %s:%d: %s (%d of %d px)\n", walk, lineno, l->text,
			        (int)lv_obj_get_content_width(o), (int)size.x);
		}
	}
	for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++)
		cut_texts(lv_obj_get_child(o, (int32_t)i), walk, lineno);
}

static void fail(const char *walk, int lineno, const char *what) {
	if (texts)
		return;
	printf("FAIL %s:%d: %s\n", walk, lineno, what);
	failures++;
}

static void check_large_icons(const char *walk, int lineno) {
	char what[400];
	if (!ui_icon_lost[0])
		return;
	snprintf(what, sizeof(what),
	        "FW89 drew the icon \"%s\" at the hero size, which the image lacks: "
	        "tools/ui/large_icons.py didn't find the use. Name it in [use] of "
	        "assets/icons/large.toml: \"FILE.c: THE ICON'S ARGUMENT\" = [\"%s\"]",
	        ui_icon_lost, ui_icon_lost);
	fail(walk, lineno, what);
	ui_icon_lost[0] = '\0';
}

static bool glyph_metrics(void) {
	struct fw89_glyph g;
	for (int style = FW89_TEXT_CAPTION; style <= FW89_TEXT_BODY_STRONG; ++style) {
		if (!fw89_text_get_glyph(style, 'W', &g) || !g.width || !g.height || !g.pixels ||
		        (g.bits_per_pixel != 1 && g.bits_per_pixel != 4) || !g.ascent || g.ascent > g.line_height ||
		        g.line_height != fw89_text_line_height(style) || g.advance != fw89_text_part_width(style, "W", 1) ||
		        !fw89_text_get_glyph(style, ' ', &g) || !g.advance ||
		        g.advance != fw89_text_part_width(style, " ", 1))
			return false;
	}
	return !fw89_text_get_glyph(FW89_TEXT_BODY, '\t', &g) &&
	        !fw89_text_get_glyph(FW89_TEXT_BODY, 0x110000, &g) &&
	        !fw89_text_get_glyph(FW89_TEXT_CLOCK, 'W', &g) &&
	        !fw89_text_get_glyph(FW89_TEXT_BODY, 'W', NULL);
}

int main(int argc, char *argv[]) {
	const char *walk = NULL, *out = NULL, *goldens = NULL, *prefix = "", *root = NULL;
	bool data = false, update = false, px_log = false, redraw = false;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--walk") && i + 1 < argc)
			walk = argv[++i];
		else if (!strcmp(argv[i], "--out") && i + 1 < argc)
			out = argv[++i];
		else if (!strcmp(argv[i], "--goldens") && i + 1 < argc)
			goldens = argv[++i];
		else if (!strcmp(argv[i], "--prefix") && i + 1 < argc)
			prefix = argv[++i];
		else if (!strcmp(argv[i], "--root") && i + 1 < argc)
			root = argv[++i];
		else if (!strcmp(argv[i], "--texts") && i + 1 < argc)
			texts = argv[++i];
		else if (!strcmp(argv[i], "--uncut"))
			uncut = true;
		else if (!strcmp(argv[i], "--update"))
			update = true;
		else if (!strcmp(argv[i], "--data"))
			data = true;
		else if (!strcmp(argv[i], "--data-kept"))
			sdk_port_set_dirs(out, out); /* after --out: those of the walk before, as at a restart */
		else if (!strcmp(argv[i], "--px"))
			px_log = true;
		else if (!strcmp(argv[i], "--redraw"))
			redraw = true;
		else {
			fprintf(stderr,
			        "usage: %s --walk FILE --out DIR [--goldens DIR] [--prefix P] [--root DIR] [--data|--data-kept] [--update] [--texts LANG [--uncut]] "
			        "[--px] [--redraw]\n",
			        argv[0]);
			return 2;
		}
	}
	if (!walk || !out) {
		fprintf(stderr, "ui_host: --walk and --out are required\n");
		return 2;
	}
	mkdir(out, 0777);
	extern const struct fw89_api fw89_api;
	if (fw89_api.count != FW89_API_COUNT || fw89_api.version != FW89_SDK_VERSION) {
		fprintf(stderr, "ui_host: the SDK table is broken\n");
		return 1;
	}

#if UI_DENSITY_COMPACT
	if (getenv("FW89_TEST_SQUARE"))
		ui_screen_width = ui_screen_height = 130;
#endif
	lv_init();
	lv_tick_set_cb(tick);
	lv_display_t *d = lv_display_create(UI_SCREEN_W, UI_SCREEN_H);
	lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(d, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(d, flush);
	if (data)
		data_start(out);
	ui_core_init();
	if (!glyph_metrics()) {
		fprintf(stderr, "ui_host: SDK glyph metrics mismatch\n");
		return 1;
	}
	advance(100);

	FILE *f = fopen(walk, "r");
	if (!f) {
		fprintf(stderr, "ui_host: %s: %s\n", walk, strerror(errno));
		return 2;
	}
	char line[1024];
	int lineno = 0, shots = 0;
	while (fgets(line, sizeof(line), f)) {
		char *av[16], msg[1200];
		check_large_icons(walk, lineno);
		lineno++;
		char *hash = strstr(line, " #");
		if (line[0] == '#')
			continue;
		/* The final # in "saw dtmf #" is the keypad tone. */
		if (hash && strncmp(line, "saw dtmf #", 10))
			*hash = '\0';
		for (char *at; root && (at = strstr(line, "{root}"));) {
			char tail[256];
			snprintf(tail, sizeof(tail), "%s", at + 6);
			snprintf(at, sizeof(line) - (size_t)(at - line), "%s%s", root, tail);
		}
		if (texts && !texts_off) {
			cut_texts(lv_screen_active(), walk, lineno - 1);
			cut_texts(lv_layer_top(), walk, lineno - 1);
		}
		const char *left = redraw ? stale(d) : NULL;
		if (left)
			fail(walk, lineno - 1, left);
		int ac = split(line, av, 16);
		if (ac > 1 && !strcmp(av[0], "host-only")) {
			memmove(av, av + 1, (size_t)(ac - 1) * sizeof(av[0]));
			ac--;
		}
		if (!ac)
			continue;
		if (!strcmp(av[0], "svc") && ac >= 2 && !strcmp(av[1], "sound")) {
			sgold_patterns = ac == 3 && !strcmp(av[2], "sgold");
			if (sound_start(true) < 0)
				fail(walk, lineno, "no stand-ins");
			continue;
		}
		if (!strcmp(av[0], "headset") && ac == 2 && (!strcmp(av[1], "in") || !strcmp(av[1], "out"))) {
			if (!audiod_bus && sound_start(false) < 0)
				fail(walk, lineno, "no stand-ins");
			pthread_mutex_lock(&tel_lock);
			headset_in = av[1][0] == 'i';
			pthread_mutex_unlock(&tel_lock);
			continue;
		}
		if (!strcmp(av[0], "keys") && ac == 2 && !strcmp(av[1], "forget")) {
			ui_keys_forget();
			continue;
		}
		if (!strcmp(av[0], "keys") && ac == 4) {
			struct fw89_target t = {0};
			uint8_t role, code;
			snprintf(t.id, sizeof(t.id), "%s", av[3]);
			if (!parse_key(av[1], &role, &code) || fw89_keys_set(role, !strcmp(av[2], "hold"), &t))
				fail(walk, lineno, "the key can't be set");
			continue;
		}
		if (!strcmp(av[0], "look") && ac == 2) {
			if (fw89_system_setting_set(FW89_SYSTEM_SETTING_SWITCHER_LIST, !strcmp(av[1], "list")))
				fail(walk, lineno, "the setting was refused");
			continue;
		}
		if (!strcmp(av[0], "autoanswer") && ac == 2) {
			if (fw89_system_setting_set(FW89_SYSTEM_SETTING_AUTO_ANSWER, av[1][0] == '1'))
				fail(walk, lineno, "the setting was refused");
			continue;
		}
		if (!strcmp(av[0], "headset") && ac == 2 && (!strcmp(av[1], "short") || !strcmp(av[1], "hold"))) {
			struct bus_msg m = {.h = {.sender = BUS_EP_AUDIOD, .kind = BUS_K_EVENT, .type = AUDIOD_EVT_BUTTON}};
			uint32_t value = av[1][0] == 'h' ? AUDIOD_BUTTON_HOLD : AUDIOD_BUTTON_SHORT;

			memcpy(m.data, &value, sizeof(value));
			ui_sdk_bus_in(&m);
			advance(100);
			continue;
		}
		if (!strcmp(av[0], "headset") && ac == 3 && !strcmp(av[1], "volume")) {
			struct bus_msg m = {.h = {.sender = BUS_EP_AUDIOD, .kind = BUS_K_EVENT, .type = AUDIOD_EVT_VOLUME}};
			memcpy(m.data, &(uint32_t){(uint32_t)atoi(av[2])}, sizeof(uint32_t));
			ui_sdk_bus_in(&m);
			continue;
		}
		if (!strcmp(av[0], "song-error") && ac >= 2) {
			char title[200] = "";
			for (int i = 1; i < ac; i++)
				snprintf(title + strlen(title), sizeof(title) - strlen(title), "%s%s", i > 1 ? " " : "", av[i]);
			if (!song_command || !song_command(out, title))
				fail(walk, lineno, "the song can't be announced");
			continue;
		}
		if (!strcmp(av[0], "svc") && ac == 3 && !strcmp(av[1], "provider")) {
			if (!widget_command || !widget_command(av[2]))
				fail(walk, lineno, "widget provider state");
			continue;
		}
		if (!strcmp(av[0], "svc") && ac == 3 && !strcmp(av[1], "widget")) {
			bool pinned = !strcmp(av[2], "pinned");
			if ((!pinned && strcmp(av[2], "reminder")) ||
			        fw89_idle_set(false, pinned ? FW89_IDLE_PINNED : FW89_IDLE_REMINDER))
				fail(walk, lineno, "could not set the idle screen's widget");
			continue;
		}
		/* "svc note phone|card FILE TEXT": a file of Notes there, "-" for none. The card's is seen
		   with card=1. */
		if (!strcmp(av[0], "svc") && ac == 5 && !strcmp(av[1], "note")) {
			static char apps[320];
			char file[400];
			snprintf(apps, sizeof(apps), "%s/card-apps", out);
			sdk_port_set_card_dir(out, apps);
			mkdir(apps, 0777);
			snprintf(file, sizeof(file), "%s/notes", !strcmp(av[2], "card") ? apps : out);
			mkdir(file, 0777);
			snprintf(file + strlen(file), sizeof(file) - strlen(file), "/%s", av[3]);
			remove(file);
			FILE *f = strcmp(av[4], "-") ? fopen(file, "wb") : NULL;
			if (strcmp(av[4], "-") && (!f || fputs(av[4], f) < 0 || fclose(f)))
				fail(walk, lineno, "could not write the note");
			continue;
		}
		if (!strcmp(av[0], "svc") && ac == 2 && !strcmp(av[1], "speed")) {
			sdk_port_set_dirs(out, out);
			if (speed_write(7, NULL))
				fail(walk, lineno, "could not reset test speed dial");
			continue;
		}
		if (!strcmp(av[0], "svc") && ac == 2 && !strcmp(av[1], "contacts")) {
			static char dir[320], file[360];
			snprintf(dir, sizeof(dir), "%s/%scontacts", out, prefix);
			snprintf(file, sizeof(file), "%s/contacts/vcf", dir);
			mkdir(dir, 0777);
			remove(file);
			snprintf(file, sizeof(file), "%s/messages/draft", dir);
			remove(file);
			snprintf(file, sizeof(file), "%s/missed/unseen", dir);
			remove(file);
			for (int i = 0; i < 3; i++) {
				snprintf(file, sizeof(file), "%s/calls/%d", dir, i);
				remove(file);
			}
			sdk_port_set_dirs(dir, dir);
			for (unsigned i = 1; i <= 9; i++)
				if (speed_write(i, NULL))
					fail(walk, lineno, "could not reset test speed dial");
			continue;
		}
		if (!strcmp(av[0], "cfg") || !strcmp(av[0], "status") || !strcmp(av[0], "alert")) {
			if (!strcmp(av[0], "status"))
				reset_pixels();
			av[0] = !strcmp(av[0], "cfg")      ? "test-cfg"
			        : !strcmp(av[0], "status") ? "ui-status"
			                                   : "ui-alert";
			char forced[16];
			for (int i = 1; texts && i < ac; i++)
				if (!strncmp(av[i], "lang=", 5)) {
					snprintf(forced, sizeof(forced), "lang=%s", texts);
					av[i] = forced;
				}
			if (ui_core_command(ac, av) < 0)
				fail(walk, lineno, "command failed");
			advance(100);
		} else if (!strcmp(av[0], "key") && ac == 2) {
			char *colon = strchr(av[1], ':');
			uint32_t hold = SHORT_MS;
			if (colon && !strcmp(colon, ":long"))
				hold = LONG_MS;
			else if (colon)
				hold = (uint32_t)strtoul(colon + 1, NULL, 10);
			uint8_t role, code;
			if (colon)
				*colon = '\0';
			if (!parse_key(av[1], &role, &code)) {
				fail(walk, lineno, "unknown key");
				continue;
			}
			press(role, code, hold);
			if (px_log) {
				char path[96];
				ui_front_path(path, sizeof(path));
				printf("px: %s:%d %s %s px %lu changed %lu areas %u:%s\n", walk, lineno, av[1],
				        path, (unsigned long)key_px, (unsigned long)key_changed, key_areas, key_list);
			}
		} else if ((!strcmp(av[0], "down") || !strcmp(av[0], "up")) && ac == 2) {
			uint8_t role, code;
			if (parse_key(av[1], &role, &code))
				key_event(av[0][0] == 'd' ? FW89_KEY_PRESS : FW89_KEY_RELEASE, role, code, 0);
			else
				fail(walk, lineno, "unknown key");
		} else if (!strcmp(av[0], "px") && ac == 2) {
			unsigned long max = !strcmp(av[1], "partial")
			                            ? (unsigned long)UI_SCREEN_W * UI_SCREEN_H - 1
			                            : strtoul(av[1], NULL, 10);
			if (key_px > max) {
				snprintf(msg, sizeof(msg), "redrew %lu pixels in %u areas, more than %lu",
				        (unsigned long)key_px, key_areas, max);
				fail(walk, lineno, msg);
			}
		} else if (!strcmp(av[0], "type") && ac == 2) {
			for (const char *p = av[1]; *p; p++) {
				char k[2] = {*p, 0};
				uint8_t role, code;
				if (parse_key(*p == '*' ? "star" : k, &role, &code))
					press(role, code, SHORT_MS);
			}
		} else if (!strcmp(av[0], "svc") && ac == 2 && !strcmp(av[1], "telephony")) {
			if (standin_start() < 0)
				fail(walk, lineno, "no telephony stand-in");
		} else if (!strcmp(av[0], "svc") && ac == 4 && !strcmp(av[1], "telephony") &&
		           !strcmp(av[2], "refuse")) {
			static const struct {
				const char *name;
				int err;
			} errs[] = {{"0", 0}, {"ENETDOWN", ENETDOWN}, {"ENETUNREACH", ENETUNREACH},
			            {"ENOTCONN", ENOTCONN}, {"EPERM", EPERM}, {"EBUSY", EBUSY},
			            {"EACCES", EACCES}, {"EAGAIN", EAGAIN}};
			unsigned i = 0;

			while (i < sizeof(errs) / sizeof(errs[0]) && strcmp(av[3], errs[i].name))
				i++;
			if (i == sizeof(errs) / sizeof(errs[0])) {
				fail(walk, lineno, "unknown errno");
			} else {
				pthread_mutex_lock(&tel_lock);
				tel_reply = -errs[i].err;
				pthread_mutex_unlock(&tel_lock);
			}
		} else if (!strcmp(av[0], "text") && ac >= 2) {
			for (int i = 2; i < ac; i++) /* words, as split() left them */
				av[i][-1] = ' ';
			bool on = false;
			char *rest = av[1];
			for (char *one; !on && (one = strsep(&rest, "|"));) {
				const char *text = one[0] == '@' ? ui_tr(one + 1) : one;
				on = shows(lv_screen_active(), text) || shows(lv_layer_top(), text) ||
				     shows(lv_layer_sys(), text);
			}
			if (!on)
				fail(walk, lineno, "the text is not on the screen");
		} else if (!strcmp(av[0], "recorded") && ac == 2) {
			if (!recorded || recorded_s != strtoul(av[1], NULL, 10))
				fail(walk, lineno, "the clip has another length, or nothing records");
		} else if (!strcmp(av[0], "label") && ac == 3) {
			const char *state = label_state(av[1]);
			if (strcmp(state, av[2])) {
				snprintf(msg, sizeof(msg), "the label %s is \"%s\", expected \"%s\"", av[1], state,
				        av[2]);
				fail(walk, lineno, msg);
			}
		} else if (!strcmp(av[0], "ussd") && ac == 3) {
			if (!strcmp(av[1], "expect")) {
				const char *text = av[2][0] == '@' ? ui_tr(av[2] + 1) : av[2];
				if (!ui_front()->text || strcmp(text, ui_front()->text))
					fail(walk, lineno, "unexpected USSD response text");
				continue;
			}
			struct bus_msg m = {.h = {.sender = BUS_EP_TELEPHONY, .kind = BUS_K_EVENT,
			                          .type = TELEPHONY_EVT_USSD}};
			/* "network", "network-ask": a session of the network's. */
			static uint32_t network_id = TELEPHONY_USSD_NETWORK;
			if (!strncmp(av[1], "network", 7))
				ussd_id = ++network_id;
			uint32_t id = ussd_id - (!strcmp(av[1], "stale") ? 1 : 0);
			if (id == ussd_id) {
				ussd.status = !strcmp(av[1], "timeout") ? -ETIMEDOUT :
				              !strcmp(av[1], "gone")    ? -ECONNABORTED :
				                                          0;
				ussd.more = !strcmp(av[1], "prompt") || !strcmp(av[1], "network-ask");
				snprintf(ussd.text, sizeof(ussd.text), "%s", av[2]);
			}
			memcpy(m.data, &id, sizeof(id));
			if (strcmp(av[1], "dropped"))
				ui_sdk_bus_in(&m);
			advance(100);
		} else if (!strcmp(av[0], "saw") && ac >= 2) {
			/* The UI's request is a synchronous call made while the key was pressed;
			   the stand-in's thread needs a moment. */
			char text[48] = "";
			int r = -2;

			for (int i = 1; i < ac; i++) {
				if (i > 1)
					strncat(text, " ", sizeof(text) - strlen(text) - 1);
				strncat(text, av[i], sizeof(text) - strlen(text) - 1);
			}
			for (int i = 0; i < 200 && r == -2; i++) {
				usleep(1000);
				r = telephony_saw(text, i == 199);
			}
			if (r != 0) {
				snprintf(msg, sizeof(msg), "the stand-in got another request than '%s'",
				         text);
				fail(walk, lineno, msg);
			} else if (!strcmp(text, "screen off")) {
				struct bus_msg m = {.h = {.sender = BUS_EP_POWERD, .kind = BUS_K_EVENT,
				                          .type = POWERD_EVT_SCREEN}};
				struct powerd_screen sc = {.state = POWERD_SCREEN_OFF};

				memcpy(m.data, &sc, sizeof(sc));
				ui_sdk_bus_in(&m);
				advance(100);
			}
		} else if (!strcmp(av[0], "space") && ac >= 2) {
			/* "space KIB [ro]": storaged's answer about /data */
			struct bus_msg m = {.h = {.sender = BUS_EP_STORAGED, .kind = BUS_K_REPLY,
			                          .type = STORAGED_REQ_SPACE}};
			struct storaged_space room = {.free_kib = (uint32_t)strtoul(av[1], NULL, 10),
			                              .read_only = ac > 2};
			memcpy(m.data, &room, sizeof(room));
			ui_sdk_bus_in(&m);
			advance(300);
		} else if (!strcmp(av[0], "card") && ac == 2) {
			/* "card mounted|failed|removed": storaged's event */
			static const char *const states[] = {[STORAGED_MOUNTED] = "mounted",
			                                     [STORAGED_FAILED] = "failed",
			                                     [STORAGED_NONE] = "removed"};
			struct storaged_card c = {.generation = 1};
			struct bus_msg m = {.h = {.sender = BUS_EP_STORAGED, .kind = BUS_K_EVENT,
			                          .type = STORAGED_EVT_MOUNTED}};
			for (unsigned i = 0; i < sizeof(states) / sizeof(states[0]); i++)
				if (states[i] && !strcmp(av[1], states[i]))
					c.state = (uint8_t)i;
			memcpy(m.data, &c, sizeof(c));
			ui_sdk_bus_in(&m);
			advance(300);
		} else if (!strcmp(av[0], "format") && ac == 3) {
			/* "format refuse ERRNO", "format at PERCENT", "format done ERRNO" */
			int n = atoi(av[2]);
			pthread_mutex_lock(&tel_lock);
			if (!strcmp(av[1], "refuse"))
				card_format_refused = -n;
			else if (!strcmp(av[1], "at"))
				card_format.percent = (uint8_t)n;
			else
				card_format = (struct storaged_format){.error = (int16_t)-n};
			pthread_mutex_unlock(&tel_lock);
			advance(700);
		} else if (!strcmp(av[0], "usb") && ac >= 2) {
			if (!usb_event(ac, av))
				fail(walk, lineno, "unknown USB state");
			advance(300);
		} else if ((!strcmp(av[0], "pin") || !strcmp(av[0], "puk")) && ac == 3) {
			static const char *const results[] = {"ok", "wrong", "blocked", "error", "asked"};
			struct bus_msg m = {.h = {.sender = BUS_EP_TELEPHONY, .kind = BUS_K_EVENT,
			                          .type = av[0][1] == 'u' ? TELEPHONY_EVT_PUK :
			                                                    TELEPHONY_EVT_PIN}};
			struct telephony_pin_result r = {.tries = (uint8_t)strtoul(av[2], NULL, 10)};

			while (r.result < 5 && strcmp(av[1], results[r.result]))
				r.result++;
			if (r.result == 5)
				fail(walk, lineno, "unknown PIN result");
			memcpy(m.data, &r, sizeof(r));
			ui_sdk_bus_in(&m);
			advance(100);
		} else if (!strcmp(av[0], "update-page") && ac == 2 && update_page_command) {
			if (!update_page_command(av[1]))
				fail(walk, lineno, "the updater's page");
			advance(50);
		} else if (!strcmp(av[0], "inbox") && ac >= 2 && inbox_command) {
			if (!inbox_command(ac, av))
				fail(walk, lineno, "unknown inbox line");
			advance(300);
		} else if (!strcmp(av[0], "phone") && phone_command) {
			if (!phone_command(ac, av)) {
				fail(walk, lineno, "unknown phone line");
			} else if (!strcmp(av[1], "network")) {
				struct bus_msg m = {.h = {.sender = BUS_EP_TELEPHONY, .kind = BUS_K_EVENT,
				                          .type = TELEPHONY_EVT_NETWORK}};
				ui_sdk_bus_in(&m);
			}
			advance(100);
		} else if (!strcmp(av[0], "simcode") && ac == 4) {
			static const char *const results[] = {"ok", "wrong", "blocked", "error"};
			struct bus_msg m = {.h = {.sender = BUS_EP_TELEPHONY, .kind = BUS_K_EVENT,
			                          .type = TELEPHONY_EVT_SIM_CODE}};
			struct telephony_sim_code_result r = {.op = (uint8_t)strtoul(av[1], NULL, 10),
			        .tries = (uint8_t)strtoul(av[3], NULL, 10)};

			while (r.result < 4 && strcmp(av[2], results[r.result]))
				r.result++;
			if (r.result == 4)
				fail(walk, lineno, "unknown SIM code result");
			if (phone_code_answer)
				phone_code_answer(r.op, r.result == 0);
			memcpy(m.data, &r, sizeof(r));
			ui_sdk_bus_in(&m);
			advance(100);
		} else if (!strcmp(av[0], "sms") && (ac == 2 || ac == 3) && sms_arrive) {
			struct bus_msg m = {.h = {.sender = BUS_EP_TELEPHONY, .kind = BUS_K_EVENT,
			                          .type = TELEPHONY_EVT_SMS}};
			bool lost = ac == 2 && !strcmp(av[1], "lost");
			uint32_t id = lost ? 0 : ac == 3 ? sms_arrive(av[1], av[2]) : sms_command(av[1]);

			if (lost)
				m.h.type = TELEPHONY_EVT_SMS_LOST;
			memcpy(m.data, &id, sizeof(id));
			ui_sdk_bus_in(&m);
			advance(100);
		} else if (!strcmp(av[0], "powerd") && ac == 3 && !strcmp(av[1], "screen") &&
		           (!strcmp(av[2], "off") || !strcmp(av[2], "on"))) {
			struct bus_msg m = {.h = {.sender = BUS_EP_POWERD, .kind = BUS_K_EVENT,
			                          .type = POWERD_EVT_SCREEN}};
			struct powerd_screen sc = {
			        .state = av[2][1] == 'f' ? POWERD_SCREEN_OFF : POWERD_SCREEN_ON};

			memcpy(m.data, &sc, sizeof(sc));
			ui_sdk_bus_in(&m);
			advance(100);
		} else if (!strcmp(av[0], "slider") && ac == 2 &&
		           (!strcmp(av[1], "open") || !strcmp(av[1], "between") ||
		                   !strcmp(av[1], "closed"))) {
			ui_appmgr_slider(av[1][0] == 'o'   ? UI_SLIDER_OPEN
			                 : av[1][0] == 'c' ? UI_SLIDER_CLOSED
			                                   : UI_SLIDER_BETWEEN,
			        false);
			advance(100);
		} else if (!strcmp(av[0], "minute") && ac == 2) {
			int h = 0, min = 0;
			if (sscanf(av[1], "%d:%d", &h, &min) != 2)
				fail(walk, lineno, "minute HH:MM");
			ui_test.clock_min = h * 60 + min;
			advance(100);
		} else if (!strcmp(av[0], "powerd") && ac == 2 && !strcmp(av[1], "autolock")) {
			ui_sdk_bus_in(&(struct bus_msg){.h = {.sender = BUS_EP_POWERD, .kind = BUS_K_EVENT,
			                                        .type = POWERD_EVT_AUTOLOCK}});
			advance(100);
		} else if (!strcmp(av[0], "powerd") && ac == 2 && !strcmp(av[1], "unsaved")) {
			struct bus_msg m = {.h = {.sender = BUS_EP_POWERD, .kind = BUS_K_EVENT,
			                          .type = POWERD_EVT_UNSAVED}};
			memcpy(m.data, &(struct powerd_req){POWERD_SET_BRIGHTNESS, -ENOSPC},
			        sizeof(struct powerd_req));
			ui_sdk_bus_in(&m);
			advance(100);
		} else if (!strcmp(av[0], "powerd") && ac >= 3) {
			static const char *const alerts[] = {"none", "low", "empty"};
			const char *name = !strcmp(av[1], "battery") && ac >= 4 ? av[3] : av[2];
			struct bus_msg m = {.h = {.sender = BUS_EP_POWERD, .kind = BUS_K_EVENT}};
			uint8_t alert = 0;

			while (alert < 3 && strcmp(name, alerts[alert]))
				alert++;
			if (alert == 3) {
				fail(walk, lineno, "unknown alert");
			} else if (!strcmp(av[1], "battery") && ac >= 4) {
				struct powerd_battery b = {
				        .mv = 3700,
				        .percent = (uint8_t)strtoul(av[2], NULL, 10),
				        .alert = alert,
				        .charging = ac == 5 && !strcmp(av[4], "charging"),
				};
				m.h.type = POWERD_EVT_BATTERY;
				memcpy(m.data, &b, sizeof(b));
				ui_sdk_bus_in(&m);
			} else if (!strcmp(av[1], "alert") && alert) {
				struct powerd_alert a = {.alert = alert, .seconds = POWERD_EMPTY_COUNTDOWN_S};
				m.h.type = POWERD_EVT_ALERT;
				memcpy(m.data, &a, sizeof(a));
				ui_sdk_bus_in(&m);
			} else {
				fail(walk, lineno, "bad powerd line");
			}
			advance(100);
		} else if (!strcmp(av[0], "imei") && ac == 2) {
			if (!strcmp(av[1], "unknown"))
				fake_imei[0] = '\0';
			else if (strlen(av[1]) == PLATFORM_IMEI_DIGITS)
				strcpy(fake_imei, av[1]);
			else
				fail(walk, lineno, "imei <15 digits>|unknown");
		} else if (!strcmp(av[0], "heap") && ac == 2) {
			char *end;
			unsigned long kib = strtoul(av[1], &end, 10);
			if (end == av[1] || *end || kib > 16 * 1024)
				fail(walk, lineno, "heap KIB (0..16384)");
			else
				fake_heap_free = kib * 1024;
		} else if (!strcmp(av[0], "cpu") && ac == 3) {
			static const char *const levels[CPU_LEVELS] = {"6.5", "52", "104", "208"};
			struct cpu_snapshot now;
			int level = 0;
			while (level < CPU_LEVELS && strcmp(av[2], levels[level]))
				level++;
			unsigned pct = (unsigned)strtoul(av[1], NULL, 10);
			if (level == CPU_LEVELS || pct > 100) {
				fail(walk, lineno, "cpu PCT 6.5|52|104|208");
			} else {
				cpu_stats_snapshot(&now); /* the time so far at the old rates */
				fake_cpu.pct = pct;
				fake_cpu.level = (enum cpu_level)level;
			}
		} else if (!strcmp(av[0], "sleep") && ac == 7) {
			fake_cpu.s.sleep_us = strtoull(av[1], NULL, 10) * 1000000u;
			fake_sleep.awake_us[CPU_AWAKE_OS] = strtoull(av[2], NULL, 10) * 1000000u;
			fake_sleep.awake_us[CPU_SLEEP_BUSY_FAST] = strtoull(av[3], NULL, 10) * 1000000u;
			fake_sleep.awake_us[CPU_SLEEP_BUSY_KEYS] = strtoull(av[4], NULL, 10) * 1000000u;
			fake_sleep.vetoes = (uint8_t)strtoul(av[5], NULL, 10);
			fake_sleep.stop = (uint8_t)strtoul(av[6], NULL, 10);
		} else if (!strcmp(av[0], "elapse") && ac == 2) {
			/* Jump the monotonic clock between samples without playing hours of frames. */
			now_ms += (uint32_t)strtoul(av[1], NULL, 10);
			ui_core_tick();
		} else if (!strcmp(av[0], "rests") && ac == 2) {
			lv_timer_handler();
			uint32_t next = LV_MIN(ui_core_tick(), lv_timer_get_time_until_next());
			if (next < strtoul(av[1], NULL, 10)) {
				snprintf(msg, sizeof(msg), "the next tick is due in %u ms", (unsigned)next);
				fail(walk, lineno, msg);
			}
			wakes = 0;
		} else if (!strcmp(av[0], "woken") && ac == 1) {
			if (!wakes)
				fail(walk, lineno, "nothing woke the UI");
		} else if (!strcmp(av[0], "texts") && ac == 2) {
			texts_off = !strcmp(av[1], "off");
		} else if (!strcmp(av[0], "wait") && ac == 2) {
			uint32_t ms = (uint32_t)strtoul(av[1], NULL, 10);
			advance(ms);
			usleep(ms * 200); /* and a fifth of it in real time, for a thread of an app's */
		} else if (!strcmp(av[0], "await") && ac == 2) {
			char path[96];
			uint32_t waited = 0;
			for (ui_front_path(path, sizeof(path)); strcmp(path, av[1]) && waited < 10000;
			        ui_front_path(path, sizeof(path))) {
				advance(10);
				waited += 10;
				usleep(1000); /* real time for a thread of an app's (a download) */
			}
			if (strcmp(path, av[1])) {
				snprintf(msg, sizeof(msg), "front is %s after 10 s, expected %s", path, av[1]);
				fail(walk, lineno, msg);
			}
		} else if (!strcmp(av[0], "until") && ac >= 2) {
			uint32_t waited = 0;
			int r;
			while ((r = ui_core_command(ac - 1, av + 1)) > 0 && waited < 10000) {
				advance(10);
				waited += 10;
				usleep(1000);
			}
			if (r != 0)
				fail(walk, lineno, r < 0 ? "command failed" : "not done after 10 s");
			advance(100);
		} else if (!strcmp(av[0], "ui") && ac >= 2) {
			/* A UI console command, on the UI thread as on the phone. */
			if (ui_core_command(ac - 1, av + 1) < 0)
				fail(walk, lineno, "command failed");
			advance(100);
		} else if (!strcmp(av[0], "expect") && ac == 2) {
			char path[96];
			ui_front_path(path, sizeof(path));
			if (strcmp(path, av[1])) {
				snprintf(msg, sizeof(msg), "front is %s, expected %s", path, av[1]);
				fail(walk, lineno, msg);
			}
		} else if ((!strcmp(av[0], "shot") && ac == 2) ||
		           (!strcmp(av[0], "shot-frame") &&
		                   (ac == 2 || (ac == 3 && !strcmp(av[2], "untitled"))))) {
			char png[512], gold[512];
			const char *why;
			unsigned diff;
			lv_refr_now(d);
			snprintf(png, sizeof(png), "%s/%s%s.png", out, prefix, av[1]);
			if (write_png(png)) {
				fail(walk, lineno, "cannot write the screenshot");
				continue;
			}
			shots++;
			if (!goldens)
				continue;
			snprintf(gold, sizeof(gold), "%s/%s%s.png", goldens, prefix, av[1]);
			if (update) {
				mkdir(goldens, 0777);
				write_png(gold);
			} else if (!strcmp(av[0], "shot-frame")) {
				if ((why = frame_differs(png, gold, ac == 2))) {
					snprintf(msg, sizeof(msg), "%s differs from %s: %s", png, gold, why);
					fail(walk, lineno, msg);
				}
			} else if (!same_png(png, gold, &diff)) {
				snprintf(msg, sizeof(msg), "%s differs from %s (%u pixels)", png, gold, diff);
				fail(walk, lineno, msg);
			}
		} else if (!strcmp(av[0], "emu-only")) {
			continue;
		} else {
			fail(walk, lineno, "bad line");
		}
	}
	check_large_icons(walk, lineno);
	fclose(f);
	lv_mem_monitor_t mon;
	lv_mem_monitor(&mon);
	printf("ui_host %s: %d screenshots, LVGL heap max used %lu of %lu bytes\n", UI_DENSITY, shots,
	        (unsigned long)mon.max_used, (unsigned long)mon.total_size);
	printf("%s ui_host %s\n", failures ? "FAIL" : "PASS", UI_DENSITY);
	return failures || cut_strings ? 1 : 0;
}
