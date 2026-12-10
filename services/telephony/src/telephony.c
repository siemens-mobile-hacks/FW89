/* SPDX-License-Identifier: MIT */
/*
 * services/telephony (S8.3, D30): runs OsmocomBB's layer23 app, mobile, modem or both (the
 * build's FW89_TELEPHONY; both is the mobile app with the modem app's GPRS stack, D63), in its
 * own thread on the configuration /data/telephony/<app>.cfg. Only telephony builds have it;
 * such an image is AGPL-3.0 as a whole.
 *
 * Layer 1 is platform/gsm-l1, reached through l1.c on the in-process L1CTL transport.
 *
 * The app logs what its -d names at debug: DMM, the mobility management, whose lines tell the
 * registration story on the console (the SIM read, the location update, the return to idle);
 * everything else stays at its default level.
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
 *   telephony: wrote /data/telephony/<app>.cfg
 *   telephony: heap <seconds> used=<bytes> free=<bytes> largest=<bytes>
 *   telephony: stack used=<bytes> of <bytes> (<bytes> reserved by the OS)
 *   telephony: l1 requests reset=<n> pm=<n> fbsb=<n> ... sim=<n> sched_resets=<n> | indications reset=<n> pm=<n> ...
 *   telephony: l1ctl tx=<n> tx_dropped=<n> rx=<n> rx_dropped=<n> l1_dropped=<n>
 *   telephony: <off|searching|unregistered|registered|roaming> <operator|-> signal <0-4>
 */
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <osmo_exit.h>
#include <osmo_l1ctl_inproc.h>
#include <telephony/telephony.h>

#include "l1.h"
#include "status.h"

#if defined(FW89_TELEPHONY_BOTH)
#define APP "both"
int osmo_both_main(int argc, char **argv);
#define APP_MAIN osmo_both_main
#elif defined(FW89_TELEPHONY_MOBILE)
#define APP "mobile"
int osmo_mobile_main(int argc, char **argv);
#define APP_MAIN osmo_mobile_main
#else
#define APP "modem"
int osmo_modem_main(int argc, char **argv);
#define APP_MAIN osmo_modem_main
#endif

#define CONFIG "/data/telephony/" APP ".cfg"
#define STACK_SIZE 16384
/* Above the UI (100) and the apps: the stack answers a block's request within ten frames (46 ms),
 * and a page's rendering or a TLS handshake in an app must not take that time from it (traced:
 * with the browser's handshake running, every uplink block came late and the download stalled). */
#define STACK_PRIORITY 120
#define STACK_FILL 0xA5

/* The Osmocom app's configuration (its vty_interface.c has every command): the SIM through
 * layer 1 (the emulator's virtual card, or the phone's own), any network, every band but GSM 850
 * (the app's defaults, common/support.c), and a location update wherever a cell lets it. The
 * IMEI is a test one until the phone's own is read from its protected data
 * (doc/telephony-plan.md). "no location-updating" keeps the stack to receiving.
 *
 * The both build adds the GPRS side, as the modem app's configuration below has it: a PDP
 * context for the internet APN on the stack's TUN device, attached once the SIM is read. */
#ifndef FW89_TELEPHONY_MODEM
static const char DEFAULT_CONFIG[] =
	"ms 1\n"
	" mncc-handler internal\n"
	" sim reader\n"
	" network-selection-mode auto\n"
	" imei 358900000000890 0\n"
	" imei-fixed\n"
	" location-updating\n"
	" support\n"
	"  no gsm-850\n"
#ifdef FW89_TELEPHONY_BOTH
	" apn internet\n"
	"  tun-device fw89tun0\n"
	"  type-support v4\n"
	"  no shutdown\n"
#endif
	" no shutdown\n";
#endif

#ifdef FW89_TELEPHONY_MODEM
/* The modem app: the same SIM, a PDP context for the internet APN, and the channel it syncs to
 * (read_arfcn_option): the emulator's built-in cell until the app searches for itself. */
static const char DEFAULT_MODEM_CONFIG[] =
	"! fw89-arfcn 512\n"
	"ms 1\n"
	" sim reader\n"
	" imei 358900000000890 0\n"
	" imei-fixed\n"
	" apn internet\n"
	"  tun-device fw89tun0\n"
	"  type-support v4\n"
	"  no shutdown\n"
	" no shutdown\n";
#endif

static int write_default_config(void) {
	int fd, ret;

	if (mkdir("/data/telephony", 0755) != 0 && errno != EEXIST)
		return -errno;
	fd = open(CONFIG, O_WRONLY | O_CREAT | O_EXCL, 0644);
	if (fd < 0)
		return -errno;
#ifdef FW89_TELEPHONY_MODEM
	const char *text = DEFAULT_MODEM_CONFIG;
#else
	const char *text = DEFAULT_CONFIG;
#endif
	size_t len = strlen(text);

	ret = write(fd, text, len) == (ssize_t)len ? 0 : -EIO;
	close(fd);
	return ret;
}
#define STACK_FILL 0xA5

static uint8_t stack[STACK_SIZE] __attribute__((aligned(8)));

static pthread_t stack_tid;
#ifndef FW89_DEBUG
static uintptr_t stack_sp; /* the stack thread's sp at its start, for the report */
#endif

/* exit() and _exit() of the Osmocom code come here (api/osmo_exit.h). The app's own thread, or
 * any other: the firmware goes on. */
static _Noreturn void app_exited(int status) {
	printf("telephony: the app exited %d%s\n", status,
	       pthread_equal(pthread_self(), stack_tid) ? "" : " (another thread)");
	fflush(stdout);
	l1_stop();
	pthread_exit(NULL);
}

#ifdef FW89_TELEPHONY_MODEM
/* The modem app syncs to one channel, its "-a" (a test app: no cell search of its own, an
 * upstream FIXME), so the configuration names it in a comment the VTY skips: "! fw89-arfcn N". */
static char arfcn_arg[8];
static bool arfcn_set;

static void read_arfcn_option(void) {
	FILE *f = fopen(CONFIG, "r");
	char line[96];

	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		int n;

		if (sscanf(line, "! fw89-arfcn %d", &n) == 1 && n >= 0 && n <= 1023) {
			snprintf(arfcn_arg, sizeof(arfcn_arg), "%d", n);
			arfcn_set = true;
		}
	}
	fclose(f);
}
#endif

static void *stack_thread(void *arg) {
	char *argv[8] = {APP, "-c", CONFIG};
	int argc = 3;

	(void)arg;
#ifdef FW89_TELEPHONY_MODEM
	if (arfcn_set) {
		argv[argc++] = "-a";
		argv[argc++] = arfcn_arg;
	}
#endif
	argv[argc++] = "-d";
#ifdef FW89_DEBUG
	/* The debug console follows the stack at the pace the console drains (a line per packet
	 * costs the stack its block pace, traced: every uplink block then came too late), so the
	 * per-block lines of the packet layer stay off. The mask is category,level pairs separated
	 * by colons; a line is shown from its level up (libosmocore: 1 debug, 3 info, 5 notice,
	 * 7 error, 8 fatal). MM stays at info for the SIM's subscriber reads (the MSISDN line is
	 * what tells a phone's number on the console). The packet traffic is summarized by
	 * telephony: gprs lines (l1.c). */
#ifdef FW89_TELEPHONY_BOTH
	/* The both app tells both stories: MM as the mobile app's, GMM as the modem app's, and
	 * RR, RLC/MAC and SM at info. */
	argv[argc++] = "DMM,3:DGMM,3:DSM,3:DRLCMAC,3:DRR,3:DRSL,8";
#else
	argv[argc++] = "DMM,3:DL1C,3:DGMM,5:DSM,3:DRLCMAC,5:DRSL,8";
#endif
#else
	argv[argc++] = "DMM";
#endif
	argv[argc] = NULL;
	stack_tid = pthread_self(); /* before the app can exit on its configuration */
#ifdef FW89_DEBUG
	{
		int policy;
		struct sched_param sp;

		(void)pthread_getschedparam(stack_tid, &policy, &sp);
		printf("telephony: stack thread priority %d (%s)\n", sp.sched_priority,
		       policy == SCHED_FIFO ? "fifo" : policy == SCHED_RR ? "rr" : "other");
	}
#endif
#ifndef FW89_DEBUG
	stack_sp = (uintptr_t)&arg;
#endif
	APP_MAIN(argc, argv);
	printf("telephony: the app returned\n");
	fflush(stdout);
	l1_stop();
	return NULL;
}

/* The OS keeps per-thread data at the low end of the stack, so the fill starts above it. */
__attribute__((unused)) /* a debug build repaints the stack: nothing to measure */
static size_t stack_used(size_t *reserved) {
	size_t i = 0, free = 0;

	while (i < STACK_SIZE && stack[i] != STACK_FILL)
		i++;
	*reserved = i;
	while (i + free < STACK_SIZE && stack[i + free] == STACK_FILL)
		free++;
	return STACK_SIZE - *reserved - free;
}

static void heap_report(unsigned seconds, size_t base) {
	struct mallinfo mi = mallinfo();

	printf("telephony: heap %u used=%lu free=%lu largest=%lu\n", seconds,
	       (unsigned long)((size_t)mi.uordblks - base), (unsigned long)mi.fordblks,
	       (unsigned long)mi.mxordblk);
}

static void *report_thread(void *arg) {
	static const unsigned at[] = {1, 5, 30};
	size_t base = (size_t)arg;
	unsigned now = 0;

	for (size_t i = 0; i < sizeof(at) / sizeof(at[0]); i++) {
		sleep(at[i] - now);
		now = at[i];
		heap_report(now, base);
		l1_report();
	}
#ifdef FW89_DEBUG
	/* NuttX's debug build repaints new stacks with its own pattern: nothing to measure. */
	printf("telephony: stack %u bytes (not measured in a debug build)\n", STACK_SIZE);
#else
	size_t reserved, used = stack_used(&reserved);
	printf("telephony: stack used=%lu of %u (%lu reserved by the OS)\n", (unsigned long)used,
	       STACK_SIZE, (unsigned long)reserved);
	if (stack_sp < (uintptr_t)stack || stack_sp > (uintptr_t)stack + STACK_SIZE)
		printf("telephony: the app runs on another stack (sp %08lx, not %p..%p)\n",
		       (unsigned long)stack_sp, stack, stack + STACK_SIZE);
#endif
	struct osmo_l1ctl_inproc_stats st;
	osmo_l1ctl_inproc_stats(&st);
	printf("telephony: l1ctl tx=%lu tx_dropped=%lu rx=%lu rx_dropped=%lu l1_dropped=%lu\n",
	       (unsigned long)st.tx, (unsigned long)st.tx_dropped, (unsigned long)st.rx,
	       (unsigned long)st.rx_dropped, (unsigned long)l1_dropped());
	fflush(stdout);
	/* Then every ten seconds: the heap and the layer 1's counters while the service runs (the
	 * GPRS data flow is followed from them, doc/hw/gsm-l1-dsp.md). */
	for (;;) {
		sleep(10);
		heap_report(now += 10, base);
		l1_report();
		fflush(stdout);
	}
	return NULL;
}

int telephony_start(void) {
	pthread_attr_t attr;
	pthread_t stack_tid, report_tid;
	struct sched_param stack_prio = {.sched_priority = STACK_PRIORITY};
	size_t base = (size_t)mallinfo().uordblks;
	int ret;

	if (access(CONFIG, R_OK) != 0) {
		ret = errno == ENOENT ? write_default_config() : -errno;
		if (ret == 0)
			printf("telephony: wrote %s\n", CONFIG);
		if (ret != 0)
			goto out;
	}
	ret = l1_start();
	if (ret != 0)
		goto out;
#ifdef FW89_TELEPHONY_MODEM
	read_arfcn_option();
#endif
	osmo_port_set_exit_hook(app_exited);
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
		if (pthread_create(&report_tid, NULL, report_thread, (void *)base) == 0)
			pthread_detach(report_tid);
		telephony_status_start();
	}
out:
	printf("telephony: start %s %d\n", APP, ret);
	fflush(stdout);
	return ret;
}
