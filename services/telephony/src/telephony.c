/* SPDX-License-Identifier: MIT */
/*
 * services/telephony (D30): runs OsmocomBB's layer23 app, "both" (the mobile app with the
 * modem app's GPRS stack, D64), in its own thread on the configuration
 * /data/fw89var/telephony/both.cfg.
 * Every image has it (D66), which makes the image AGPL-3.0 as a whole.
 *
 * Layer 1 is platform/gsm-l1, reached through l1.c on the in-process L1CTL transport.
 *
 * The app logs what its -d names: DMM, the mobility management, at info, whose lines tell the
 * registration story on the console (the SIM read, the location update, the return to idle);
 * everything else stays at its default level. (At debug, a phone with no network got two lines
 * per power scan for as long as it searched.)
 *
 * A missing configuration is written on the first start (DEFAULT_CONFIG): the emulator's
 * registration story, also what a phone with its own SIM does when its layer 1 finds a network.
 *
 * The Osmocom code's exit() (a configuration it cannot read, no memory, a failed start) ends
 * only the app's thread: the screen stays on, the layer 1 goes back to idle, and the console
 * says so.
 *
 * Serial lines:
 *   telephony: start <app> <0|-errno>
 *   telephony: the app exited <status>
 *   telephony: wrote /data/fw89var/telephony/<app>.cfg
 *   telephony: imei <digits> (eeprom <76|5009>)   (the OTP gave none, the EEPROM did)
 *   telephony: imei unknown (<why>), using the test IMEI 358900000000890
 *   telephony: imei of <path> <updated|not updated> <0|-errno>   (a config with the test IMEI)
 *   telephony: transmit <on|off> | transmit refused (<why>, block <id>, <-errno>)   (at start)
 *   telephony: location updating of <path> <on|off> <0|-errno>   (the line turned over)
 *   telephony: transmit setting <on|off> <0|-errno> (from the next start) | transmit setting
 *              refused (<why>, block <id>, <-errno>)   (fw89 radio tx on|off, Developer → GSM
 *              transmit: TELEPHONY_REQ_TRANSMIT)
 *   telephony: summary <1|5|30> heap used=<bytes> grown=<+-bytes> free=<bytes> largest=<bytes> pm=<n> fbsb=<n>
 *              ccch_mode=<n> dm_est=<n> data_ind=<n> [stack=<bytes>/<bytes>, release, at 30]
 *   the report (fw89 telephony report [SECONDS|off]), ending with its l1ctl line:
 *   telephony: heap <seconds> used=<bytes> grown=<+-bytes> free=<bytes> largest=<bytes>
 *   telephony: l1 requests reset=<n> pm=<n> fbsb=<n> ... sim=<n> sched_resets=<n> | indications reset=<n> pm=<n> ...
 *   (debug) telephony: cell blocks ..., and the packet channel's lines while it runs (l1.c)
 *   (release) telephony: stack used=<bytes> of <bytes> (<bytes> reserved by the OS)
 *   telephony: l1ctl tx=<n> tx_dropped=<n> rx=<n> rx_dropped=<n> l1_dropped=<n> shed=<n>
 *   telephony: memory reserve=<bytes> used=<bytes> peak=<bytes> served=<n> refused=<n>
 *              episodes=<n> short=<0|1>
 *   telephony: reserve <bytes> <0|-errno>   (at start: the stack's own memory for when the heap is
 *              short, doc/gsm.md "When memory runs out"; its episodes' lines are osmo_mem.c's)
 *   telephony: <off|searching|unregistered|registered|roaming> <operator|-> signal <0-4>
 *   telephony: dial refused <-errno> (<why>)
 *   telephony: event <kind> <detail> [(<n> more held back)]   (below, telephony_diag_event())
 *   telephony: state transmit <on|off|refused (<why>, block <id>, <-errno>)> radio <on|off>
 *              <registration>[ (<limit>)] mm "<state>[/<idle substate>]" lu <attempts>/<cause>
 *              gmm <none|idle|attaching|attached> attach-failed <n>/<cause> cell <arfcn|->
 *              rxlev <dBm|-> plmn <mcc-mnc|-> afc <0xvalue> <afc status> subrange <status>
 *              [<applied>-><next>]
 *
 * When layer 1 refuses to start, the app is not started: "telephony: start both <-errno>", the
 * status "off", and every call and PIN request answered -ENETDOWN at once (status.c).
 *
 * A DSP restart (D123, platform/dsp.h dsp_on_restart()): the layer's set-up on the DSP is gone, so
 * the layer restarts as at "fw89 radio off" and "on", and a call it carried drops:
 *   telephony: dsp <hung|restarted> (<why>), layer 1 restarts
 *   telephony: layer 1 restarted after the DSP's: off <0|-errno> on <0|-errno>
 *   telephony: layer 1 tried again <0|-errno>   (every 10 s when it did not come up)
 *
 * GSM off (TELEPHONY_REQ_RADIO, the user's choice in the settings namespace "telephony"): layer 1
 * stops, or never starts when it is off at start ("telephony: l1 start 0, radio off"); the stack
 * runs on with its SIM, its scan waiting, and the status is "gsm off". Turned on, the layer starts
 * and the stack's scan goes on.
 */
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <siegsm/l23/osmo_exit.h>
#include <siegsm/l23/osmo_l1ctl_inproc.h>
#include <siegsm/l23/osmo_l23_status.h>
#include <siegsm/l23/osmo_mem.h>
#include <siegsm/gsm_l1.h>
#include <platform/dsp.h>
#include <platform/imei.h>
#include <platform/version.h>
#include <platform/paths.h>
#include <safefile/safefile.h>
#include <settings/settings.h>
#include <telephony/telephony.h>
#include <telephony/network.h>

#include <siegsm/l1.h>
#include "channels.h"
#include "config.h"
#include "diag.h"
#include "network.h"
#include "status.h"

#define APP "both"
int osmo_both_main(int argc, char **argv);

#define CONFIG FW89_VAR_TELEPHONY "/" APP ".cfg"
/* Where the configuration goes when /data is read-only (an S75 whose flash FW89 can't write). */
#define CONFIG_TMP "/tmp/" APP ".cfg"
static const char config_kept[] = CONFIG;
static const char *config_path = config_kept;
#define STACK_SIZE 16384
/* Above the UI (100) and the apps: the stack answers a block's request within ten frames (46 ms),
 * and a page's rendering or a TLS handshake in an app must not take that time from it (traced:
 * with a TLS handshake running, every uplink block came late and the download stalled). */
#define STACK_PRIORITY 120
#define STACK_FILL 0xA5
/* The stack's reserve (osmo_mem.c): what it needs to go on through a GPRS attach and the cell's
 * traffic while another program holds the whole heap (measured with fw89 heap leave 0:
 * doc/gsm.md, "When memory runs out"). */
#define STACK_RESERVE (48u * 1024u)

/* The Osmocom app's configuration (its vty_interface.c has every command): the SIM through
 * layer 1 (the emulator's virtual card, or the phone's own), any network, every band of the
 * phone's EEPROM (gsm_l1_band_mask(); GSM 850 is on the S66 only), and a location update wherever a
 * cell lets it. The IMEI is the phone's own, from its flash's OTP or else the EEPROM
 * (platform/imei.h, doc/hw/imei.md), or the test one when that is unknown. "no location-updating"
 * keeps the stack to receiving: the line follows whether this session may transmit
 * (transmit_decide()) at every start.
 *
 * The GPRS side: a PDP context for the internet APN on the stack's TUN device, attached once the
 * SIM is read.
 *
 * Every image may transmit unless a application build's bench switch is off (telephony_transmit_user(),
 * D38 as amended 2026-12-21) or the start refused it (no IMEI, no transmit calibration). Without it
 * the location-updating line keeps the stack to receiving: it finds the cell, reads its system
 * information and the SIM, and asks for no channel. */
static const char DEFAULT_CONFIG[] =
	"ms 1\n"
	" mncc-handler internal\n"
	" sim reader\n"
	" network-selection-mode auto\n"
	" imei %s 0\n"
	" imei-fixed\n"
	" %slocation-updating\n"
	" support\n"
	"  gsm-850\n"
	" apn internet\n"
	"  tun-device fw89tun0\n"
	"  type-support v4\n"
	"  no shutdown\n"
	" no shutdown\n";

/* The phone's IMEI, or the test one (logged) when the boot could not read it. */
static const char *config_imei(void) {
	static char imei[PLATFORM_IMEI_DIGITS + 1];
	enum platform_imei_source from;
	enum platform_imei_status st = platform_imei_from(imei, &from);

	if (st == PLATFORM_IMEI_OK && from != PLATFORM_IMEI_FROM_OTP)
		printf("telephony: imei %s (%s)\n", imei, platform_imei_source_name(from));
	if (st != PLATFORM_IMEI_OK) {
		printf("telephony: imei unknown (%s), using the test IMEI " PLATFORM_IMEI_FALLBACK "\n",
		       platform_imei_why(st));
		strcpy(imei, PLATFORM_IMEI_FALLBACK);
	}
	return imei;
}

/* A configuration written before the phone's IMEI was read has the test one: it gets the
 * phone's. Any other imei line is the user's and stays. */
static void update_config_imei(const char *path, const char *imei) {
	static const char old[] = "\n imei " PLATFORM_IMEI_FALLBACK " ";
	char text[2048];
	ssize_t n;
	int fd;

	if (!strcmp(imei, PLATFORM_IMEI_FALLBACK) || (fd = open(path, O_RDONLY)) < 0)
		return;
	n = read(fd, text, sizeof(text) - 1);
	close(fd);
	if (n <= 0 || n == (ssize_t)sizeof(text) - 1)
		return;
	text[n] = '\0';
	char *at = strstr(text, old);
	if (!at)
		return;
	memcpy(at + strlen("\n imei "), imei, PLATFORM_IMEI_DIGITS);
	int ret = safefile_replace(path, text, (size_t)n);
	printf("telephony: imei of %s %s %d\n", path, ret == 0 ? "updated" : "not updated", ret);
}

static bool transmit; /* this session may transmit (transmit_decide()) */
static enum telephony_transmit_refusal transmit_refused; /* at this start */
/* Why, for the state line: NULL when transmitting or off by the setting. */
static const char *transmit_why;
static unsigned int transmit_block;
static int transmit_err;

int telephony_config_line(const char *path, const char *from, const char *to) {
	/* static: fw89_main's 8 KiB stack can't hold them (its TLS block at the base was overwritten) */
	static char text[2048], out[2048 + 4];
	ssize_t n;
	int fd;

	if ((fd = open(path, O_RDONLY)) < 0)
		return -errno;
	n = read(fd, text, sizeof(text) - 1);
	close(fd);
	if (n <= 0 || n >= (ssize_t)sizeof(text) - 4)
		return -EFBIG;
	text[n] = '\0';
	char *at = strstr(text, from);
	if (!at)
		return -ENOENT;
	size_t head = (size_t)(at - text), len = (size_t)n - head - strlen(from);

	memcpy(out, text, head);
	memcpy(out + head, to, strlen(to));
	memcpy(out + head + strlen(to), at + strlen(from), len);
	return safefile_replace(path, out, head + strlen(to) + len);
}

/* The location update follows whether this session may transmit: an existing configuration's
 * line is turned over when it says the other. Any other text stays the user's. */
static void update_config_lupd(const char *path) {
	static const char yes[] = "\n location-updating\n", no[] = "\n no location-updating\n";
	int ret = telephony_config_line(path, transmit ? no : yes, transmit ? yes : no);

	if (ret != -ENOENT)
		printf("telephony: location updating of %s %s %d\n", path, transmit ? "on" : "off", ret);
}

static int default_config(const char *path) {
	/* static, as in telephony_config_line() */
	static char text[sizeof(DEFAULT_CONFIG) + PLATFORM_IMEI_DIGITS + 4];
	size_t len = (size_t)snprintf(text, sizeof(text), DEFAULT_CONFIG, config_imei(),
	                              transmit ? "" : "no ");

	return telephony_config_prepare(path, text, len);
}

#define STACK_FILL 0xA5

static uint8_t stack[STACK_SIZE] __attribute__((aligned(8)));

static pthread_t stack_tid;
static pid_t stack_pid;
#ifndef FW89_DIAGNOSTICS
static uintptr_t stack_sp; /* the stack thread's sp at its start, for the report */
#endif

/* exit() and _exit() come here (api/osmo_exit.h: the wrap covers the whole firmware). The
 * Osmocom app's own thread, or any other of its task group: the firmware goes on. Other tasks
 * (a console program, platform/program.h) exit as usual. */
static void app_exited(int status) {
	if (getpid() != stack_pid)
		return;
	printf("telephony: the app exited %d%s\n", status,
	       pthread_equal(pthread_self(), stack_tid) ? "" : " (another thread)");
	fflush(stdout);
	l1_stop();
	telephony_status_stack_gone();
	pthread_exit(NULL);
}

static void *stack_thread(void *arg) {
#ifdef __NuttX__
	pthread_setname_np(pthread_self(), "gsm");
#endif
	char *argv[8] = {APP, "-c", (char *)config_path};
	int argc = 3;

	(void)arg;
	argv[argc++] = "-d";
#ifdef FW89_DIAGNOSTICS
	/* The debug console follows the stack at the pace the console drains (a line per packet
	 * costs the stack its block pace, traced: every uplink block then came too late), so the
	 * per-block lines of the packet layer stay off. The mask is category,level pairs separated
	 * by colons; a line is shown from its level up (libosmocore: 1 debug, 3 info, 5 notice,
	 * 7 error, 8 fatal). MM stays at info for the SIM's subscriber reads (the MSISDN line is
	 * what tells a phone's number on the console). The packet traffic is summarized by
	 * telephony: gprs lines (l1.c). Layer 1's control messages (DL1C) from notice: at info
	 * every request and confirmation of a cell search is a line, most of a hardware log. */
	argv[argc++] = "DMM,3:DL1C,5:DGMM,5:DSM,3:DRLCMAC,5:DRSL,8";
#else
	argv[argc++] = "DMM,3";
#endif
	argv[argc] = NULL;
	stack_tid = pthread_self(); /* before the app can exit on its configuration */
	stack_pid = getpid();
#ifdef FW89_DIAGNOSTICS
	{
		int policy;
		struct sched_param sp;

		(void)pthread_getschedparam(stack_tid, &policy, &sp);
		printf("telephony: stack thread priority %d (%s)\n", sp.sched_priority,
		       policy == SCHED_FIFO ? "fifo" : policy == SCHED_RR ? "rr" : "other");
	}
#endif
#ifndef FW89_DIAGNOSTICS
	stack_sp = (uintptr_t)&arg;
#endif
	osmo_both_main(argc, argv);
	printf("telephony: the app returned\n");
	fflush(stdout);
	l1_stop();
	telephony_status_stack_gone();
	return NULL;
}

/* The OS keeps per-thread data at the low end of the stack, so the fill starts above it. */
__attribute__((unused)) /* a application build repaints the stack: nothing to measure */
static size_t stack_used(size_t *reserved) {
	size_t i = 0, free = 0;

	while (i < STACK_SIZE && stack[i] != STACK_FILL)
		i++;
	*reserved = i;
	while (i + free < STACK_SIZE && stack[i + free] == STACK_FILL)
		free++;
	return STACK_SIZE - *reserved - free;
}

/*
 * The report: a summary line at 1, 5 and 30 s after the start, and the whole report (the heap,
 * layer 1's counters, the stack, the in-process transport) when the console asks for it, once
 * or every few seconds (fw89 telephony report; the GPRS data flow is followed from it,
 * doc/hw/gsm-l1-dsp.md). It also comes by itself after an event that matters (diag.h: a failed
 * location update or GPRS attach, a lost camp, a search with no cell, a refused request or
 * transmitter): the event's line, the state line, then the report, so each failure carries the
 * state in a log that rotates. Each kind is logged the first time, then at most once every ten
 * minutes with the count held back: a phone that fails for hours keeps its console.
 */
static pthread_mutex_t report_lock = PTHREAD_MUTEX_INITIALIZER;
/* Posted by an event or a new period (telephony_diag_event() never waits for report_lock). */
static sem_t report_wake;
static bool report_thread_up;
static unsigned report_every; /* seconds, 0: no periodic report */
/* Events waiting for the report thread, by kind: taken by telephony_diag_event() under diag_lock
 * only, so a caller never waits for the console. */
static pthread_mutex_t diag_lock = PTHREAD_MUTEX_INITIALIZER;
static struct diag_limit diag_limits[DIAG_KINDS];
static struct {
	bool pending;
	uint32_t held;
	char detail[64];
} diag_pending[DIAG_KINDS];
static struct diag_seen diag_seen;
static uint64_t report_next_ms, start_ms;
static size_t heap_base;

/* The shared heap's growth since telephony started, not telephony's own use: negative once the
 * stack has freed its configuration's command tables (osmo_port.c) or other services freed more
 * than was allocated meanwhile. Printed as grown=; used= is the heap in use. */
static long heap_grown(const struct mallinfo *mi) {
	return (long)mi->uordblks - (long)heap_base;
}

static uint64_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static unsigned uptime_s(void) {
	return (unsigned)((now_ms() - start_ms) / 1000u);
}

static void state_line(void) {
	static const char *const regs[] = {"off", "searching", "unregistered", "registered",
	                                   "roaming", "pin-required", "gsm-off"};
	static const char *const gmms[] = {"none", "idle", "attaching", "attached"};
	struct telephony_status st;
	struct l23_state l23;
	struct gsm_l1_rx_info rx;
	struct gsm_l1_subrange_info sr;
	char tx[80], reg[48], cell[8], rxlev[8], sub[40];

	if (transmit)
		snprintf(tx, sizeof(tx), "on");
	else if (transmit_why)
		snprintf(tx, sizeof(tx), "refused (%s, block %u, %d)", transmit_why, transmit_block,
		         transmit_err);
	else
		snprintf(tx, sizeof(tx), "off");
	if (telephony_status(&st) != 0)
		snprintf(reg, sizeof(reg), "no-stack");
	else
		snprintf(reg, sizeof(reg), "%s%s%s%s",
		         st.registration < sizeof(regs) / sizeof(regs[0]) ? regs[st.registration] : "?",
		         st.limit ? " (" : "", telephony_limit_name(st.limit), st.limit ? ")" : "");
	(void)osmo_l23_state(&l23);
	gsm_l1_rx_info(&rx);
	gsm_l1_subrange(&sr);
	snprintf(cell, sizeof(cell), "%d", l23.arfcn);
	snprintf(rxlev, sizeof(rxlev), "%d", l23.rxlev_dbm);
	if (sr.status == GSM_L1_SUBRANGE_OK)
		snprintf(sub, sizeof(sub), "%s %u->%u", gsm_l1_subrange_name(sr.status), sr.applied,
		         sr.next);
	else
		snprintf(sub, sizeof(sub), "%s", gsm_l1_subrange_name(sr.status));
	printf("telephony: state transmit %s radio %s %s mm \"%s%s%s\" lu %u/%u gmm %s "
	       "attach-failed %lu/%u cell %s rxlev %s plmn %s afc 0x%04x %s subrange %s\n",
	       tx, l1_radio_on() ? "on" : "off", reg, l23.mm[0] ? l23.mm : "-",
	       l23.mm_idle[0] ? "/" : "", l23.mm_idle, l23.lu_attempts, l23.lu_cause,
	       l23.gmm < sizeof(gmms) / sizeof(gmms[0]) ? gmms[l23.gmm] : "?",
	       (unsigned long)l23.attach_failures, l23.attach_cause, l23.arfcn >= 0 ? cell : "-",
	       l23.rxlev_dbm > -128 ? rxlev : "-", l23.plmn[0] ? l23.plmn : "-", rx.afc,
	       gsm_l1_afc_name(rx.afc_status), sub);
}

void telephony_diag_event(int kind, const char *fmt, ...) {
	uint32_t held;
	va_list ap;

	if (kind < 0 || kind >= DIAG_KINDS)
		return;
	pthread_mutex_lock(&diag_lock);
	if (diag_limit_take(&diag_limits[kind], now_ms(), &held)) {
		diag_pending[kind].pending = true;
		diag_pending[kind].held = held;
		va_start(ap, fmt);
		vsnprintf(diag_pending[kind].detail, sizeof(diag_pending[kind].detail), fmt, ap);
		va_end(ap);
		pthread_mutex_unlock(&diag_lock);
		sem_post(&report_wake);
		return;
	}
	pthread_mutex_unlock(&diag_lock);
}

void telephony_diag_poll(void) {
	struct l23_state now;

	if (osmo_l23_state(&now) != 0)
		return;
	unsigned events = diag_edges(&diag_seen, &now);

	if (events & (1u << DIAG_LU_FAILED))
		telephony_diag_event(DIAG_LU_FAILED, "attempt %u cause %u cell %d", now.lu_attempts,
		                     now.lu_cause, now.arfcn);
	/* Not transmitting, the configuration has no location update and Osmocom calls that a
	   failed registration: limited service by design, not a failure. */
	if ((events & (1u << DIAG_LU_REJECTED)) && transmit)
		telephony_diag_event(DIAG_LU_REJECTED, "cause %u cell %d", now.lu_cause, now.arfcn);
	if (events & (1u << DIAG_ATTACH_FAILED))
		telephony_diag_event(DIAG_ATTACH_FAILED, "count %lu cause %u",
		                     (unsigned long)now.attach_failures, now.attach_cause);
	if (events & (1u << DIAG_COVERAGE_LOST))
		telephony_diag_event(DIAG_COVERAGE_LOST, "searching");
	if (events & (1u << DIAG_NO_CELL))
		telephony_diag_event(DIAG_NO_CELL, "search ended with no cell");
}

static void report_locked(void);

/* The events waiting, each on its line, then the state and the report once for them all. */
static bool diag_print_locked(void) {
	bool any = false;

	for (int k = 0; k < DIAG_KINDS; k++) {
		char detail[sizeof(diag_pending[0].detail)];
		uint32_t held;

		pthread_mutex_lock(&diag_lock);
		bool pending = diag_pending[k].pending;

		diag_pending[k].pending = false;
		held = diag_pending[k].held;
		memcpy(detail, diag_pending[k].detail, sizeof(detail));
		pthread_mutex_unlock(&diag_lock);
		if (!pending)
			continue;
		if (held)
			printf("telephony: event %s %s (%lu more held back)\n", diag_kind_name(k), detail,
			       (unsigned long)held);
		else
			printf("telephony: event %s %s\n", diag_kind_name(k), detail);
		any = true;
	}
	if (any) {
		state_line();
		report_locked();
	}
	return any;
}

static void report_locked(void) {
	struct mallinfo mi = mallinfo();
	struct osmo_l1ctl_inproc_stats st;

	printf("telephony: heap %u used=%lu grown=%+ld free=%lu largest=%lu\n", uptime_s(),
	       (unsigned long)mi.uordblks, heap_grown(&mi), (unsigned long)mi.fordblks,
	       (unsigned long)mi.mxordblk);
	l1_report();
	l1_report_timing();
#ifndef FW89_DIAGNOSTICS /* NuttX's application build repaints new stacks with its own pattern */
	size_t reserved, used = stack_used(&reserved);

	printf("telephony: stack used=%lu of %u (%lu reserved by the OS)\n", (unsigned long)used,
	       STACK_SIZE, (unsigned long)reserved);
#endif
	struct osmo_mem_stats ms;

	osmo_mem_stats(&ms);
	printf("telephony: memory reserve=%lu used=%lu peak=%lu served=%lu refused=%lu episodes=%lu "
	       "short=%d\n", (unsigned long)ms.reserve, (unsigned long)ms.used, (unsigned long)ms.peak,
	       ms.served, ms.refused, ms.episodes, ms.short_now);
	osmo_l1ctl_inproc_stats(&st);
	printf("telephony: l1ctl tx=%lu tx_dropped=%lu rx=%lu rx_dropped=%lu l1_dropped=%lu shed=%lu\n",
	       (unsigned long)st.tx, (unsigned long)st.tx_dropped, (unsigned long)st.rx,
	       (unsigned long)st.rx_dropped, (unsigned long)l1_dropped(), (unsigned long)st.shed);
	fflush(stdout);
}

void telephony_report(void) {
	pthread_mutex_lock(&report_lock);
	report_locked();
	pthread_mutex_unlock(&report_lock);
}

int telephony_subrange_step(int dir) {
	return gsm_l1_subrange_step(dir);
}

int telephony_afc_learn(void) {
	return gsm_l1_afc_learn();
}

int telephony_afc_trial(long offset) {
	if (!l1_radio_on())
		return -ENOTCONN;
	gsm_l1_afc_trial((int32_t)offset);
	return 0;
}

int telephony_report_every(unsigned seconds) {
	int ret = 0;

	pthread_mutex_lock(&report_lock);
	if (!report_thread_up) {
		ret = -ENOTCONN;
	} else {
		report_every = seconds;
		report_next_ms = now_ms() + (uint64_t)seconds * 1000u;
		sem_post(&report_wake);
	}
	pthread_mutex_unlock(&report_lock);
	return ret;
}

static void summary(unsigned at) {
	struct mallinfo mi = mallinfo();
	char l1[96];

	l1_brief(l1, sizeof(l1));
	printf("telephony: summary %u heap used=%lu grown=%+ld free=%lu largest=%lu %s", at,
	       (unsigned long)mi.uordblks, heap_grown(&mi), (unsigned long)mi.fordblks,
	       (unsigned long)mi.mxordblk, l1);
#ifndef FW89_DIAGNOSTICS
	if (at == 30) {
		size_t reserved;

		printf(" stack=%lu/%u", (unsigned long)stack_used(&reserved), STACK_SIZE);
	}
#endif
	printf("\n");
#ifndef FW89_DIAGNOSTICS
	if (at == 30 && (stack_sp < (uintptr_t)stack || stack_sp > (uintptr_t)stack + STACK_SIZE))
		printf("telephony: the app runs on another stack (sp %08lx, not %p..%p)\n",
		       (unsigned long)stack_sp, stack, stack + STACK_SIZE);
#endif
	fflush(stdout);
}

static void *report_thread(void *arg) {
	static const unsigned at[] = {1, 5, 30};
	const size_t n_at = sizeof(at) / sizeof(at[0]);
	size_t i = 0;

	(void)arg;
	pthread_mutex_lock(&report_lock);
	for (;;) {
		if (diag_print_locked())
			continue;
		uint64_t now = now_ms(), next = UINT64_MAX;

		if (i < n_at)
			next = start_ms + at[i] * 1000u;
		if (report_every && report_next_ms < next)
			next = report_next_ms;
		if (now >= next) {
			if (i < n_at && now >= start_ms + at[i] * 1000u) {
				summary(at[i++]);
			} else {
				report_locked();
				report_next_ms += (uint64_t)report_every * 1000u;
				if (report_next_ms <= now)
					report_next_ms = now + (uint64_t)report_every * 1000u;
			}
			continue;
		}
		pthread_mutex_unlock(&report_lock);
		if (next == UINT64_MAX) {
			sem_wait(&report_wake);
		} else {
			struct timespec ts = {.tv_sec = (time_t)(next / 1000u),
			                      .tv_nsec = (long)(next % 1000u) * 1000000L};

			sem_clockwait(&report_wake, CLOCK_MONOTONIC, &ts);
		}
		pthread_mutex_lock(&report_lock);
	}
	return NULL;
}

static int report_start(void) {
	pthread_t tid;
	int ret;

	sem_init(&report_wake, 0, 0);
	ret = pthread_create(&tid, NULL, report_thread, NULL);
	if (ret != 0)
		return -ret;
	pthread_detach(tid);
	pthread_mutex_lock(&report_lock);
	report_thread_up = true;
	pthread_mutex_unlock(&report_lock);
	return 0;
}

/* Key 2, "transmit", was the switch of Developer until 2026-12-21: a kept "off" is ignored. */
enum { KEY_RADIO = 1, KEY_OLD_TRANSMIT, KEY_RECEIVE_ONLY, KEY_SMS_REFERENCE, KEY_ACCESS };

static const struct settings_key keys[] = {
	SETTINGS_KEY_BOOL(KEY_RADIO, "radio", true),
	SETTINGS_KEY_BOOL(KEY_OLD_TRANSMIT, "transmit", true),
	SETTINGS_KEY_BOOL(KEY_RECEIVE_ONLY, "receive_only", false),
	SETTINGS_KEY_INT(KEY_SMS_REFERENCE, "sms_reference", -1, -1, 255),
	SETTINGS_KEY_BLOB(KEY_ACCESS, "access_point", "", 0, sizeof(struct telephony_access)),
};

static const struct settings_ns telephony_ns = {
	.name = "telephony",
	.id = SETTINGS_NS_TELEPHONY,
	.version = 1,
	.keys = keys,
	.n_keys = sizeof(keys) / sizeof(keys[0]),
};

static struct settings *set;
static pthread_mutex_t set_lock = PTHREAD_MUTEX_INITIALIZER;

/* Opened when there is a file to read or a change to keep: a phone that never turned GSM off
 * writes nothing. */
static struct settings *settings(bool create) {
	if (!set && (create || access(FW89_VAR_SETTINGS "/telephony", F_OK) == 0))
		set = settings_open(&telephony_ns, FW89_VAR_SETTINGS, NULL);
	return set;
}

static bool radio_setting(void) {
	pthread_mutex_lock(&set_lock);
	bool on = settings(false) ? settings_get_bool(set, KEY_RADIO) : true;
	pthread_mutex_unlock(&set_lock);
	return on;
}

int telephony_sms_reference(void) {
	pthread_mutex_lock(&set_lock);
	int last = settings(false) ? settings_get_int(set, KEY_SMS_REFERENCE) : -1;
	pthread_mutex_unlock(&set_lock);
	return last;
}

int telephony_sms_reference_keep(uint8_t last) {
	pthread_mutex_lock(&set_lock);
	int ret = settings(true) ? settings_set_int(set, KEY_SMS_REFERENCE, last) : -errno;
	pthread_mutex_unlock(&set_lock);
	return ret;
}

int telephony_access_kept(struct telephony_access *out) {
	pthread_mutex_lock(&set_lock);
	size_t n = settings(false) ? settings_get_blob(set, KEY_ACCESS, out, sizeof(*out)) : 0;
	pthread_mutex_unlock(&set_lock);
	return n == sizeof(*out) && !out->name[sizeof(out->name) - 1] &&
	       !out->user[sizeof(out->user) - 1] && !out->password[sizeof(out->password) - 1];
}

int telephony_access_keep(const struct telephony_access *a) {
	pthread_mutex_lock(&set_lock);
	int ret = settings(true) ? settings_set_blob(set, KEY_ACCESS, a ? a : (const void *)"",
	                                   a ? sizeof(*a) : 0) :
	                           -errno;
	pthread_mutex_unlock(&set_lock);
	return ret;
}

/* When a layer 1 that did not come up after a DSP restart is tried again (now_ms()), or 0. */
#define DSP_RETRY_MS 10000u
#define DSP_WAIT_MS 500
static uint64_t dsp_retry_ms;
static atomic_bool dsp_retry_off; /* the radio was switched by hand: not tried again */
static atomic_bool switched_off;  /* telephony_radio_off() */
static pthread_mutex_t off_lock = PTHREAD_MUTEX_INITIALIZER; /* its order with radio_on() */
#define RADIO_ON_MS 3000u /* the worker's turn, and the layer's start */

void telephony_channels_keep(void) {
	if (config_path == config_kept)
		(void)telephony_channels_save(TELEPHONY_CHANNELS);
}

/* Never after telephony_radio_off(): the phone goes off. */
static int radio_set(bool on) {
	pthread_mutex_lock(&off_lock);
	int ret = atomic_load(&switched_off) ? -ESHUTDOWN : l1_radio_set(on);
	pthread_mutex_unlock(&off_lock);
	return ret;
}

int telephony_radio_user(bool on) {
	int ret;

	pthread_mutex_lock(&set_lock);
	ret = settings(true) ? settings_set_bool(set, KEY_RADIO, on) : -errno;
	pthread_mutex_unlock(&set_lock);
	printf("telephony: gsm %s %d\n", on ? "on" : "off", ret);
	fflush(stdout);
	if (ret < 0)
		return ret;
	atomic_store(&dsp_retry_off, true);
	telephony_status_user_off(!on);
	ret = radio_set(on);
	if (!on)
		telephony_channels_keep();
	/* Off holds even without a layer: it is down already. */
	return on && ret != 0 ? -ENETDOWN : 0;
}

/* Why this phone may not transmit (the phone's own IMEI unknown, or its transmit calibration
 * failing its check), or NULL; *block the block at fault, *kind the reason for the UI. */
static const char *transmit_refusal(unsigned int *block, int *err,
        enum telephony_transmit_refusal *kind) {
	char imei[PLATFORM_IMEI_DIGITS + 1];
	enum platform_imei_status st = platform_imei(imei);

	*block = 0;
	*err = 0;
	*kind = TELEPHONY_TX_ALLOWED;
	if (st != PLATFORM_IMEI_OK) {
		*err = -EPERM;
		*kind = TELEPHONY_TX_NO_IMEI;
		return platform_imei_why(st);
	}
	*err = gsm_l1_transmit_check(block);
	if (*err < 0)
		*kind = TELEPHONY_TX_NO_CALIBRATION;
	return *err < 0 ? "calibration" : NULL;
}

/* Always, but for a application build's bench switch (fw89 radio tx off). */
static bool transmit_setting(void) {
#ifdef FW89_DIAGNOSTICS
	pthread_mutex_lock(&set_lock);
	bool want = settings(false) ? !settings_get_bool(set, KEY_RECEIVE_ONLY) : true;
	pthread_mutex_unlock(&set_lock);
	return want;
#else
	return true;
#endif
}

/* At the start: the bench switch, then the checks. One line
 * either way, the console's record of what this session may do. */
static void transmit_decide(void) {
	bool want = transmit_setting();
	unsigned int block;
	int err;
	enum telephony_transmit_refusal kind = TELEPHONY_TX_ALLOWED;
	const char *why = want ? transmit_refusal(&block, &err, &kind) : NULL;

	transmit_refused = kind;
	transmit = want && !why && gsm_l1_set_transmit(true) == 0;
	if (!transmit)
		(void)gsm_l1_set_transmit(false);
	transmit_why = why;
	transmit_block = why ? block : 0;
	transmit_err = why ? err : 0;
	if (why) {
		printf("telephony: transmit refused (%s, block %u, %d)\n", why, block, err);
		telephony_diag_event(DIAG_TX_REFUSED, "at start (%s, block %u, %d)", why, block, err);
	} else {
		printf("telephony: transmit %s\n", transmit ? "on" : "off");
	}
}

static int transmit_set(bool on, enum telephony_transmit_refusal *kind) {
	unsigned int block;
	int err = 0, ret;
	const char *why = on ? transmit_refusal(&block, &err, kind) : NULL;

	if (why) {
		printf("telephony: transmit setting refused (%s, block %u, %d)\n", why, block, err);
		telephony_diag_event(DIAG_TX_REFUSED, "setting on (%s, block %u, %d)", why, block, err);
		return -EPERM;
	}
	pthread_mutex_lock(&set_lock);
	ret = settings(true) ? settings_set_bool(set, KEY_RECEIVE_ONLY, !on) : -errno;
	pthread_mutex_unlock(&set_lock);
	printf("telephony: transmit setting %s %d (from the next start)\n", on ? "on" : "off", ret);
	return ret;
}

int telephony_transmit_user(bool on) {
	enum telephony_transmit_refusal kind;

	return transmit_set(on, &kind);
}

int telephony_transmit_request(uint8_t op, struct telephony_transmit *out) {
	int ret = op == TELEPHONY_TX_GET ? 0 : -ENOTSUP;

	*out = (struct telephony_transmit){.setting = transmit_setting(), .on = transmit,
	        .refused = (uint8_t)transmit_refused};
	return ret;
}

bool telephony_transmit_on(void) {
	return transmit;
}

static int radio_on(void) {
	int ret = radio_set(true);

	for (unsigned int i = 0; ret == 0 && i < RADIO_ON_MS / 50u && !l1_radio_on() && !atomic_load(&switched_off); i++)
		usleep(50 * 1000);
	return ret != 0 ? ret : l1_radio_on() ? 0 : -EIO;
}

int telephony_radio(bool on) {
	atomic_store(&dsp_retry_off, true);
	return on ? radio_on() : l1_radio(false);
}

int telephony_radio_off(uint32_t detach_ms) {
	pthread_mutex_lock(&off_lock);
	atomic_store(&switched_off, true);
	pthread_mutex_unlock(&off_lock);
	return l1_radio_off(detach_ms);
}

bool telephony_radio_on(void) {
	return l1_radio_on();
}

void telephony_radio_timing(void) {
	l1_report_timing();
}

/* Noted from any context (also the frame interrupt at a hang); the status thread acts at the
   stack's next turn, or at once after a restart, which comes in a thread (platform/dsp.h): the
   status thread waits for events, and a hang may leave the stack's loop still. */
static volatile int dsp_event = -1;
static volatile enum dsp_restart_reason dsp_why;

static void dsp_restarted(void *ctx, enum dsp_restart_event event, enum dsp_restart_reason why) {
	(void)ctx;
	if (event == DSP_EVENT_DEAD)
		return;
	dsp_why = why;
	dsp_event = event;
	if (event == DSP_EVENT_RESTARTED)
		telephony_status_wake();
}

static int dsp_retry(void) {
	if (atomic_exchange(&dsp_retry_off, false) || atomic_load(&switched_off) || !dsp_retry_ms ||
	        l1_radio_on()) {
		dsp_retry_ms = 0;
		return -1;
	}
	uint64_t now = now_ms();

	if (now < dsp_retry_ms)
		return (int)(dsp_retry_ms - now);
	int on = radio_on();

	printf("telephony: layer 1 tried again %d\n", on);
	fflush(stdout);
	if (on == 0 || on == -ENOTCONN) {
		dsp_retry_ms = 0;
		return -1;
	}
	dsp_retry_ms = now_ms() + DSP_RETRY_MS;
	return DSP_RETRY_MS;
}

int telephony_dsp_poll(void) {
	int event = dsp_event;

	/* Before the subscription, or while the layer was started again: nobody noted it. */
	if (event < 0 && l1_radio_on() && dsp_is_hung())
		event = DSP_EVENT_HUNG;
	if (event < 0)
		return dsp_retry();
	/* The layer is still starting: it starts again once it is up. */
	if (event == DSP_EVENT_HUNG && !l1_radio_on() && l1_radio_wanted() && !atomic_load(&switched_off))
		return DSP_WAIT_MS;
	if (!l1_radio_on() || atomic_load(&switched_off)) {
		dsp_event = -1;
		return dsp_retry();
	}
	printf("telephony: dsp %s (%s), layer 1 restarts\n",
	        event == DSP_EVENT_HUNG ? "hung" : "restarted", dsp_restart_reason_name(dsp_why));
	fflush(stdout);
	atomic_store(&dsp_retry_off, false);
	/* No detach: the channel and what was set up for it are gone. */
	int off = l1_radio_off(0);
	int on = radio_on();

	/* The restart that the layer's stop or start made is part of this one. */
	dsp_event = -1;
	printf("telephony: layer 1 restarted after the DSP's: off %d on %d\n", off, on);
	fflush(stdout);
	dsp_retry_ms = on == 0 ? 0 : now_ms() + DSP_RETRY_MS;
	return dsp_retry();
}

int telephony_start(void) {
	pthread_attr_t attr;
	pthread_t stack_tid;
	struct sched_param stack_prio = {.sched_priority = STACK_PRIORITY};
	bool radio = radio_setting();
	int ret;

	heap_base = (size_t)mallinfo().uordblks;
	start_ms = now_ms();
	transmit_decide();
	ret = telephony_status_init();
	if (ret != 0)
		goto out;
	telephony_status_user_off(!radio);
	osmo_l1ctl_inproc_set_software_version(FW89_RELEASE_MAJOR, FW89_RELEASE_MINOR);
	l1_radio_initial(radio && !atomic_load(&switched_off));
	ret = l1_start();
	if (atomic_load(&switched_off))
		(void)l1_radio_off(0);
	if (ret != 0) {
		/* Without layer 1 the app could never read the SIM or find a cell: it is not started,
		 * and the requests are refused at once (status.c, radio off). */
		telephony_status_start(true);
		goto out;
	}
	/* Only the app reads the configuration, so a read-only /data stops nothing before this. */
	ret = default_config(CONFIG);
	if (ret == -EROFS) {
		config_path = CONFIG_TMP;
		ret = default_config(CONFIG_TMP);
	}
	if (ret == TELEPHONY_CONFIG_KEPT) {
		update_config_imei(config_path, config_imei());
		update_config_lupd(config_path);
	} else if (ret == TELEPHONY_CONFIG_WRITTEN) {
		printf("telephony: wrote %s\n", config_path);
	} else {
		l1_stop();
		telephony_status_start(true);
		goto out;
	}
	telephony_channels_recover(TELEPHONY_CHANNELS);
	telephony_network_start(config_path);
	stack_pid = getpid();
	osmo_port_set_exit_hook(app_exited);
	/* Before the app's first allocation; without it the stack runs on the heap alone. */
	printf("telephony: reserve %u %d\n", STACK_RESERVE, osmo_mem_reserve(STACK_RESERVE));
	memset(stack, STACK_FILL, sizeof(stack));
	pthread_attr_init(&attr);
	pthread_attr_setstack(&attr, stack, sizeof(stack));
	if (pthread_attr_setschedparam(&attr, &stack_prio) == 0 && pthread_attr_setschedpolicy(&attr, SCHED_FIFO) == 0)
		(void)pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	ret = -pthread_create(&stack_tid, &attr, stack_thread, NULL);
	if (ret != 0) { /* without its own priority: the creator's */
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		ret = -pthread_create(&stack_tid, &attr, stack_thread, NULL);
	}
	pthread_attr_destroy(&attr);
	if (ret == 0) {
		pthread_detach(stack_tid);
		(void)report_start();
		dsp_on_restart(dsp_restarted, NULL);
		telephony_status_start(!radio);
	}
out:
	printf("telephony: start %s %d\n", APP, ret);
	fflush(stdout);
	return ret;
}
