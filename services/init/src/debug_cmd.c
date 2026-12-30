/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>

#include <bus/bus.h>
#ifdef FW89_JAVA
#include <java/java.h>
#endif
#include <platform/board.h>
#include <platform/cpu.h>
#include <platform/display.h>
#include <platform/dsp.h>
#include <platform/flashmap.h>
#include <platform/gfxstats.h>
#include <platform/logs.h>
#include <platform/pmic.h>
#if defined(FW89_DIAGNOSTICS) && defined(FW89_ERASE_DRIVES)
#include <platform/sgold_storage.h>
#endif
#ifdef FW89_TELEPHONY
#include <siegsm/gsm_l1.h>
#include <siegsm/sim.h>
#include <telephony/broadcast.h>
#include <telephony/sms.h>
#include <telephony/telephony.h>
#endif
#include <obexd/obexd.h>
#include <platform/paging.h>
#include <platform/shell.h>
#include <ui/ui.h>

#include "debug_cmd.h"
#ifdef FW89_DIAGNOSTICS
#include "adb/adb.h"
#endif
#include "httpd.h"

/* Room for card paths with spaces (card_cmd.c). */
#define MAX_ARGS 32

/* Commands run on their own thread: the init task's 4 KiB stack was too small for a FLAC decode
   (doc/apps-store.md), which then corrupted the heap. */
#define CMD_STACK_SIZE (32 * 1024)
/* A command that takes the thread's high-water mark above this prints a warning. */
#define CMD_STACK_WARN (CMD_STACK_SIZE * 3 / 4)

static size_t stack_high;

static void __attribute__((noinline)) stack_touch(size_t n) {
	char buf[n];

	memset(buf, 0, n);
	__asm__ volatile("" : : "r"(buf) : "memory");
}

static void stack_check(const char *cmd) {
	size_t size, used;
	void *base;

	if (platform_shell_stack(&size, &used, &base) || used <= stack_high)
		return;
	stack_high = used;
	if (used > CMD_STACK_WARN)
		printf("fw89: stack high %s %zu of %zu\n", cmd, used, size);
}

/* "stack": the high-water mark; "stack fill LEFT": use the stack down to about LEFT bytes above its
   bottom, to test the warning and NuttX's margin check (CONFIG_STACKCHECK_MARGIN). */
/* One value of a /proc/<pid>/<file> line "<key><spaces><value>". */
static bool proc_value(const char *pid, const char *file, const char *key, char *out, size_t len) {
	char path[32], line[64];
	bool found = false;

	snprintf(path, sizeof(path), "/proc/%s/%s", pid, file);
	FILE *f = fopen(path, "r");
	if (!f)
		return false;
	while (!found && fgets(line, sizeof(line), f)) {
		if (strncmp(line, key, strlen(key)))
			continue;
		const char *v = line + strlen(key);
		while (*v == ' ')
			v++;
		strlcpy(out, v, len);
		out[strcspn(out, "\r\n")] = '\0';
		found = true;
	}
	fclose(f);
	return found;
}

/* "stack all": every thread's high-water mark, "fw89: stack <pid> <name> <used> of <size>", NEAR
   when less than STACK_NEAR bytes stay unused of a stack more than half used (a stack smaller
   than that is judged by its share); then "fw89: stack all done <threads> near <n>". */
#define STACK_NEAR 1024

static int stack_all(void) {
	DIR *d = opendir("/proc");
	unsigned threads = 0, near = 0;

	if (!d) {
		printf("fw89: stack unknown\n");
		return -1;
	}
	for (struct dirent *e; (e = readdir(d));) {
		char name[24], size[16], used[16];
		if (e->d_name[0] < '0' || e->d_name[0] > '9' ||
		        !proc_value(e->d_name, "stack", "StackSize:", size, sizeof(size)) ||
		        !proc_value(e->d_name, "stack", "StackUsed:", used, sizeof(used)))
			continue;
		if (!proc_value(e->d_name, "status", "Name:", name, sizeof(name)))
			strlcpy(name, "?", sizeof(name));
		long s = strtol(size, NULL, 10), u = strtol(used, NULL, 10);
		bool tight = s - u < STACK_NEAR && u * 2 > s;
		printf("fw89: stack %s %s %ld of %ld%s\n", e->d_name, name, u, s, tight ? " NEAR" : "");
		threads++;
		near += tight;
	}
	closedir(d);
	printf("fw89: stack all done %u near %u\n", threads, near);
	return 0;
}

/* "stack overflow": a thread "stack-ovf" writes OVF_PAST bytes past the bottom of its stack and
   sleeps; the switch away from it must stop the phone with "PANIC stack overflow: stack-ovf"
   (NuttX patch 0008, D83). Its stack is the top of a block of its own, so what it overwrites is
   that block's bottom. */
#define OVF_STACK 2048
#define OVF_BELOW 512
#define OVF_PAST  64

static void *overflow_thread(void *arg) {
	char here;
	uintptr_t bottom = (uintptr_t)arg;

	pthread_setname_np(pthread_self(), "stack-ovf");
	syslog(LOG_INFO, "hang: mark-overflow\n");
	stack_touch((uintptr_t)&here - bottom + OVF_PAST);
	usleep(100 * 1000);
	printf("fw89: stack overflow not caught\n");
	return NULL;
}

static int stack_overflow(void) {
	char *block = malloc(OVF_BELOW + OVF_STACK);
	pthread_attr_t attr;
	pthread_t thread;

	if (!block)
		return -1;
	pthread_attr_init(&attr);
	pthread_attr_setstack(&attr, block + OVF_BELOW, OVF_STACK);
	int ret = pthread_create(&thread, &attr, overflow_thread, block + OVF_BELOW);
	pthread_attr_destroy(&attr);
	if (ret) {
		printf("fw89: stack overflow thread %d\n", -ret);
		free(block);
		return -1;
	}
	pthread_join(thread, NULL);
	free(block);
	return -1;
}

static int stack_cmd(int argc, char *argv[]) {
	size_t size, used;
	void *base;
	char here;

	if (argc == 2 && strcmp(argv[1], "all") == 0)
		return stack_all();
	if (argc == 2 && strcmp(argv[1], "overflow") == 0)
		return stack_overflow();
	if (platform_shell_stack(&size, &used, &base)) {
		printf("fw89: stack unknown\n");
		return -1;
	}
	if (argc == 3 && strcmp(argv[1], "fill") == 0) {
		uintptr_t left = strtoul(argv[2], NULL, 0), top = (uintptr_t)&here;
		if (top - (uintptr_t)base > left)
			stack_touch(top - (uintptr_t)base - left);
		platform_shell_stack(&size, &used, &base);
	}
	printf("fw89: stack %zu of %zu\n", used, size);
	return 0;
}

/* heap [leave KIB | release]: the heap's use; leave holds native memory, the largest free block
   first, then ever smaller pieces down to 64 bytes, until about KIB are free (checking that what
   runs out fails gracefully: "leave 0" leaves no block a program could use); release frees it.
   The held blocks are chained through their first word, so holding takes no memory of its own
   (an array of them could not grow once the heap was cut into small pieces). */
#define HOLD_BLOCK 4096u
#define HOLD_MIN 64u
#define HOLD_OVERHEAD 16u /* about a heap node's header */
static void *held;

static bool hold(size_t n) {
	void **p = malloc(n);

	if (!p)
		return false;
	*p = held;
	held = p;
	return true;
}

static void heap_leave(size_t want) {
	for (;;) {
		struct mallinfo m = mallinfo();
		size_t largest = (size_t)m.mxordblk;

		if ((size_t)m.fordblks <= want + HOLD_BLOCK || largest <= want + HOLD_BLOCK ||
		    !hold(largest - want - HOLD_OVERHEAD))
			break;
	}
	for (size_t piece = HOLD_BLOCK; piece >= HOLD_MIN; piece /= 2) {
		struct mallinfo m = mallinfo();
		size_t budget = (size_t)m.fordblks > want ? (size_t)m.fordblks - want : 0;

		while (budget >= piece + HOLD_OVERHEAD && hold(piece))
			budget -= piece + HOLD_OVERHEAD;
	}
}

static int heap_cmd(int argc, char *argv[]) {
	if (argc == 3 && strcmp(argv[1], "leave") == 0) {
		heap_leave((size_t)strtoul(argv[2], NULL, 10) * 1024u);
	} else if (argc == 2 && strcmp(argv[1], "release") == 0) {
		while (held) {
			void *next = *(void **)held;

			free(held);
			held = next;
		}
	}
	struct mallinfo mi = mallinfo();
	printf("fw89: heap used=%lu free=%lu largest=%lu\n", (unsigned long)mi.uordblks,
	        (unsigned long)mi.fordblks, (unsigned long)mi.mxordblk);
	return 0;
}

/* free: the heap (NuttX's mallinfo) and, with Java, the MIDlet heap the VM would take now
   (java_midp_heap_bytes()). */
static int free_cmd(int argc, char *argv[]) {
	struct mallinfo mi = mallinfo();

	(void)argc;
	(void)argv;
	printf("fw89: free heap %lu used %lu free %lu largest %lu\n", (unsigned long)mi.arena,
	        (unsigned long)mi.uordblks, (unsigned long)mi.fordblks, (unsigned long)mi.mxordblk);
#ifdef FW89_JAVA
	printf("fw89: free midlet-heap %lu\n", (unsigned long)java_midp_heap_bytes());
#endif
	return 0;
}

/* paging [drop]: the RAM-boot pager's state and counters (platform/paging.h, D89); drop unmaps
   every page and empties the frames. */
static int paging_cmd(int argc, char *argv[]) {
	static const char *const states[] = {"none", "resident", "card"};
	struct paging_stats s;

	if (argc == 2 && !strcmp(argv[1], "drop"))
		paging_drop();
	else if (argc != 1)
		return -1;
	paging_get_stats(&s);
	printf("fw89: paging %s%s pages %lu frames %lu mapped %lu held %lu runs %lu heap %lu\n",
	        s.state < 3 ? states[s.state] : "?", s.card_gone ? " card-gone" : "",
	        (unsigned long)s.pages, (unsigned long)s.frames, (unsigned long)s.mapped,
	        (unsigned long)s.held, (unsigned long)s.runs, (unsigned long)s.heap_bytes);
	printf("fw89: paging soft %lu hard %lu evictions %lu retries %lu fill-us %llu fill-max-us %lu\n",
	        (unsigned long)s.soft, (unsigned long)s.hard, (unsigned long)s.evictions,
	        (unsigned long)s.retries, (unsigned long long)s.fill_us, (unsigned long)s.fill_max_us);
	printf("fw89: paging locked-code %lu pc %08lx irq-off %lu pc %08lx\n",
	        (unsigned long)s.locked_code, (unsigned long)s.last_locked_pc,
	        (unsigned long)s.irq_off, (unsigned long)s.last_irq_off_pc);
	return 0;
}

/* obex last: the last OBEX request that failed on the file system (doc/obex.md). */
static int obex_cmd(int argc, char *argv[]) {
	char line[600];

	if (argc != 2 || strcmp(argv[1], "last"))
		return -1;
	if (obexd_last_failure(line, sizeof(line)))
		printf("fw89: obex last %s\n", line);
	else
		printf("fw89: obex last none\n");
	return 0;
}

#ifdef FW89_TELEPHONY
/* sim-pin PIN: gives the SIM its PIN as an app does (TELEPHONY_REQ_PIN on the bus, what
   fw89_telephony_pin sends); the card's answer is on the console ("telephony: pin ..."). */
static int sim_pin_cmd(int argc, char *argv[]) {
	struct telephony_pin p = {{0}};
	struct bus_msg reply;
	size_t n;

	if (argc != 2)
		return -1;
	struct bus *b = bus_open(BUS_EP_TEST0, 0);
	if (!b)
		return -1;
	n = strlen(argv[1]);
	memcpy(p.pin, argv[1], n < sizeof(p.pin) ? n : sizeof(p.pin) - 1);
	n = (size_t)bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_PIN, &p, sizeof(p), &reply, 500);
	bus_close(b);
	if ((ssize_t)n < 0)
		return -1;
	printf("fw89: sim-pin %d\n", reply.h.status);
	return reply.h.status;
}
#endif

#ifdef FW89_TELEPHONY
static int cbch_cmd(int argc, char *argv[]) {
	if (argc == 2 && !strcmp(argv[1], "off")) {
		int rc = telephony_broadcast_subscribe(NULL, 0);
		printf("cbch: off %d\n", rc);
		return rc;
	}
	if (argc != 3)
		return -EINVAL;
	char *end;
	unsigned long n = strtoul(argv[2], &end, 10);
	if (!*argv[2] || *end || n > UINT16_MAX)
		return -EINVAL;
	if (!strcmp(argv[1], "subscribe")) {
		uint16_t topic = n;
		int rc = telephony_broadcast_subscribe(&topic, 1);
		printf("cbch: subscribe %d\n", rc);
		return rc;
	}
	if (!strcmp(argv[1], "read")) {
		struct telephony_broadcast out;
		int rc = telephony_broadcast_read(n, &out);
		if (rc)
			printf("cbch: read %d\n", rc);
		else
			printf("cbch: id=%u serial=%u page=%u/%u text=%s\n", out.id, out.serial,
			        out.page, out.pages, out.text);
		return rc;
	}
	return -EINVAL;
}

/* Debug-only explicit SMS operations for the isolated two-phone test. */
static int sms_cmd(int argc, char *argv[]) {
	bool report = argc == 4 && !strcmp(argv[1], "send-report");
	if (argc == 4 && (report || !strcmp(argv[1], "send") || !strcmp(argv[1], "send2"))) {
		uint32_t id = 0;
		unsigned limit = !strcmp(argv[1], "send2") ? 2 : 1;
		int rc = telephony_sms_submit_report(argv[2], argv[3], limit, report, &id);
		printf("sms: send %d id=%lu\n", rc, (unsigned long)id);
		return rc;
	}
	if (argc == 3 && !strcmp(argv[1], "sim-view")) {
		struct telephony_sms_reader *reader = NULL;
		struct telephony_sms msg;
		unsigned index = (unsigned)strtoul(argv[2], NULL, 10);
		int rc;
		do {
			rc = telephony_sms_sim_next(&reader, &msg);
			if (rc == -EAGAIN)
				usleep(25000);
		} while (rc == -EAGAIN || (rc > 0 && index--));
		telephony_sms_sim_close(reader);
		if (rc > 0)
			printf("sms: slot=%d unread=%u text=%s\n", rc, msg.unread, msg.text);
		else
			printf("sms: view %d\n", rc);
		return rc > 0 ? 0 : rc;
	}
	if (argc == 3 && (!strcmp(argv[1], "get") || !strcmp(argv[1], "sim"))) {
		struct telephony_sms m;
		unsigned index = (unsigned)strtoul(argv[2], NULL, 10);
		int rc;
		if (!strcmp(argv[1], "sim")) {
			uint32_t ticket;
			rc = telephony_sms_sim_start(index, &ticket);
			if (!rc) {
				for (unsigned i = 0; i < 100; i++) {
					rc = telephony_sms_sim_poll(ticket, &m);
					if (rc != -EAGAIN)
						break;
					usleep(50000);
				}
			}
		} else {
			rc = telephony_sms_get(index, &m);
		}
		if (rc == 0)
			printf("sms: id=%lu state=%u error=%ld unread=%u number=%s text=%s\n",
			        (unsigned long)m.id, m.state, (long)m.error, m.unread, m.number, m.text);
		else
			printf("sms: get %d\n", rc);
		return rc;
	}
	return -1;
}

/* call dial NUMBER | answer | hangup | reject | clear | hold | retrieve | dtmf DIGITS: as an app does
   (TELEPHONY_REQ_CALL on the bus, what fw89_telephony_dial and friends send); the call's
   progress is on the console ("telephony: call ..."). */
static int call_cmd(int argc, char *argv[]) {
	static const struct {
		const char *name;
		uint8_t op;
		bool text;
	} ops[] = {{"dial", TELEPHONY_CALL_DIAL, true}, {"answer", TELEPHONY_CALL_ANSWER, false},
	        {"hangup", TELEPHONY_CALL_HANGUP, false}, {"reject", TELEPHONY_CALL_REJECT, false},
	        {"clear", TELEPHONY_CALL_CLEAR, false}, {"dtmf", TELEPHONY_CALL_DTMF, true},
	        {"hold", TELEPHONY_CALL_HOLD, false}, {"retrieve", TELEPHONY_CALL_RETRIEVE, false}};
	struct telephony_call_req c = {0};
	struct bus_msg reply;
	size_t n;
	unsigned i = 0;

	while (i < sizeof(ops) / sizeof(ops[0]) && (argc < 2 || strcmp(argv[1], ops[i].name)))
		i++;
	if (i == sizeof(ops) / sizeof(ops[0]) || argc != (ops[i].text ? 3 : 2))
		return -1;
	struct bus *b = bus_open(BUS_EP_TEST0, 0);
	if (!b)
		return -1;
	c.op = ops[i].op;
	if (ops[i].text) {
		n = strlen(argv[2]);
		memcpy(c.text, argv[2], n < sizeof(c.text) ? n : sizeof(c.text) - 1);
	}
	n = (size_t)bus_call(b, BUS_EP_TELEPHONY, TELEPHONY_REQ_CALL, &c, sizeof(c), &reply, 500);
	bus_close(b);
	if ((ssize_t)n < 0)
		return -1;
	printf("fw89: call %s %d\n", ops[i].name, reply.h.status);
	return reply.h.status;
}
#endif

#ifdef FW89_TELEPHONY
/* radio [on|off]: layer 1 stopped or started again under the running stack, without a rebuild
   (the owner's way out on hardware, doc/hardware-bringup.md). "radio: <on|off> <0|-errno>". */
static int radio_cmd(int argc, char *argv[]) {
	int ret = 0;

	/* radio tx [on|off]: the bench's transmit switch, kept for the next start
	   (telephony_transmit_user(), decisions D38) */
	if (argc >= 2 && strcmp(argv[1], "tx") == 0) {
		if (argc == 3 && (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0))
			ret = telephony_transmit_user(strcmp(argv[2], "on") == 0);
		else if (argc != 2) {
			printf("radio: usage radio tx [on|off]\n");
			return -1;
		}
		printf("radio: tx %s now %d\n", telephony_transmit_on() ? "on" : "off", ret);
		return ret;
	}
	if (argc == 2 && (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "off") == 0))
		ret = telephony_radio(strcmp(argv[1], "on") == 0);
	else if (argc != 1) {
		printf("radio: usage radio [on|off]\n");
		return -1;
	}
	printf("radio: %s %d\n", telephony_radio_on() ? "on" : "off", ret);
	if (argc == 1)
		telephony_radio_timing();
	return ret;
}

#endif

#ifdef CPU_SCCU_SLEEP
#ifdef FW89_TELEPHONY
static void sleep_l1(void) {
	struct gsm_l1_sleep_info l1;
	struct gsm_l1_afc_track_info afc;

	gsm_l1_sleep_info(&l1);
	gsm_l1_afc_track(&afc);
	printf("sleep: l1 drx=%d plan=%d period=%u si3_period=%u block=%u page_mode=%u blocks=%lu "
	       "decoded=%lu crc_bad=%lu lost=%lu bcch=%lu sleeps=%lu frames=%lu "
	       "timing_moves=%lu timing_moved=%ld afc_updates=%lu early1=%lu early2=%lu rounds=%lu rf_off=%lu rf_off_frames=%lu\n",
	        l1.drx, l1.plan, l1.period, l1.si3_period, l1.block, l1.page_mode, (unsigned long)l1.blocks,
	        (unsigned long)l1.decoded, (unsigned long)l1.crc_bad, (unsigned long)l1.lost, (unsigned long)l1.bcch, (unsigned long)l1.sleeps, (unsigned long)l1.frames,
	        (unsigned long)afc.timing_moves, (long)afc.timing_moved, (unsigned long)afc.updates,
	        (unsigned long)l1.early[0], (unsigned long)l1.early[1], (unsigned long)l1.rounds,
	        (unsigned long)l1.rf_off, (unsigned long)l1.rf_off_frames);
}
#endif

/* sleep [on|off]: the SCCU sleep (D86, platform/cpu.h; on at boot) allowed or not, until the
   next start, and its counts since boot or the last cpu-info reset:
   "sleep: <on|off> veto=<user,cable,usb|-> client=<0|1> ref=<valid|-> refs=<n> ref_failed=<n> timer=<0|1> rtc_syncs=<n>"
   "sleep: sleeps=<n> early=<n> abandoned=<n> missed=<n> dma=<n> frames=<n> longest=<frames> ms=<asleep>
    stm_lost_ms=<n> short_os=<n> limited_os=<n> short_wdt=<n>"
   "sleep: os_limit <task, or timer function in hex>=<sleeps it refused or shortened> ..."
   "sleep: l1 drx=<0|1> plan=<0|1> period=<BS_PA_MFRMS of the plan|0> si3_period=<the cell's|0>
    block=<n> page_mode=<0-2> blocks=<n> decoded=<n> crc_bad=<n> lost=<n> bcch=<n> sleeps=<n> frames=<n>
   timing_moves=<n> timing_moved=<ticks> afc_updates=<n> early1=<n> early2=<n> rounds=<n>
   rf_off=<n> rf_off_frames=<n>" */
static int sleep_cmd(int argc, char *argv[]) {
	struct cpu_sleep_stats z;

	if (argc == 2 && (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "off") == 0))
		cpu_sleep_veto(CPU_SLEEP_VETO_USER, strcmp(argv[1], "off") == 0);
	else if (argc != 1) {
		printf("sleep: usage sleep [on|off]\n");
		return -1;
	}
	cpu_sleep_stats(&z);
	bool user = z.vetoes & (1u << CPU_SLEEP_VETO_USER), cable = z.vetoes & (1u << CPU_SLEEP_VETO_CABLE);
	bool usb = z.vetoes & (1u << CPU_SLEEP_VETO_USB);
	printf("sleep: %s veto=%s%s client=%d ref=%s refs=%lu ref_failed=%lu "
	       "timer=%d rtc_syncs=%lu\n", user ? "off" : "on",
	        user && cable ? "user,cable" : user ? "user" : cable ? "cable" : usb ? "" : "-",
	        usb ? (user || cable ? ",usb" : "usb") : "", z.client,
	        z.ref_valid ? "valid" : "-", (unsigned long)z.refs, (unsigned long)z.ref_failed,
	        z.timer, (unsigned long)z.rtc_syncs);
	printf("sleep: sleeps=%lu early=%lu abandoned=%lu missed=%lu dma=%lu frames=%lu longest=%lu ms=%llu "
	       "stm_lost_ms=%llu short_os=%lu limited_os=%lu short_wdt=%lu short_bt=%lu "
	       "short_uart=%lu\n",
	        (unsigned long)z.sleeps, (unsigned long)z.early, (unsigned long)z.abandoned,
	        (unsigned long)z.missed, (unsigned long)z.dma, (unsigned long)z.frames, (unsigned long)z.longest,
	        (unsigned long long)(z.slept_us / 1000), (unsigned long long)(z.stm_lost_us / 1000),
	        (unsigned long)z.short_os, (unsigned long)z.limited_os,
	        (unsigned long)z.short_wdt, (unsigned long)z.short_bt,
	        (unsigned long)z.short_uart);
	printf("sleep: os_limit");
	for (unsigned int i = 0; i < sizeof(z.os_limit) / sizeof(z.os_limit[0]); i++)
		if (z.os_limit[i].n)
			printf(" %s=%lu", z.os_limit[i].who, (unsigned long)z.os_limit[i].n);
	printf("\n");
#ifdef FW89_TELEPHONY
	sleep_l1();
#endif
	return 0;
}
#endif

#ifdef FW89_TELEPHONY
/* telephony report [SECONDS|off]: services/telephony's report now ("telephony: heap ..." to
   "telephony: l1ctl ..."), or every SECONDS from now on, or no more:
   "telephony: report every <seconds> <0|-errno>", "telephony: report off <0|-errno>".
   telephony subrange up|down (E71): the Bright's sub-range one step, as the camp's watch moves
   it (saved into EEFULL 5436, the next radio start takes it): "telephony: subrange <0|-errno>".
   telephony afc learn: the AFC learning's sample at the next idle camp update, without its
   hold-off and conditions, saved into EEFULL 5439 (a test of that write):
   "telephony: afc learn <0|-errno>", then the report's "l1 afc learn saved" line.
   telephony afc OFFSET: OFFSET (the oscillator model's units, -30000..30000; 0 ends it) added to
   the AFC's correction for the cell searches from now on, a hardware test of the receiver's
   frequency (doc/hw/gsm-l1-rf-bright6pla.md, "Hardware test"): "telephony: afc trial <n> <0|-errno>". */
static int telephony_cmd(int argc, char *argv[]) {
	char *end = NULL;
	unsigned long s = 0;
	int ret;

	if (argc == 3 && strcmp(argv[1], "subrange") == 0 &&
	        (strcmp(argv[2], "up") == 0 || strcmp(argv[2], "down") == 0)) {
		ret = telephony_subrange_step(strcmp(argv[2], "up") == 0 ? 1 : -1);
		printf("telephony: subrange %d\n", ret);
		return ret;
	}
	if (argc == 3 && strcmp(argv[1], "afc") == 0 && strcmp(argv[2], "learn") == 0) {
		ret = telephony_afc_learn();
		printf("telephony: afc learn %d\n", ret);
		return ret;
	}
	if (argc == 3 && strcmp(argv[1], "afc") == 0) {
		long v = strtol(argv[2], &end, 10);

		if (*end != '\0' || v < -30000 || v > 30000) {
			printf("telephony: usage telephony afc OFFSET (-30000..30000, 0 ends it)\n");
			return -1;
		}
		ret = telephony_afc_trial(v);
		printf("telephony: afc trial %ld %d\n", v, ret);
		return ret;
	}
	if (argc < 2 || argc > 3 || strcmp(argv[1], "report") != 0) {
		printf("telephony: usage telephony report [SECONDS|off] | telephony subrange up|down | "
		       "telephony afc OFFSET | telephony afc learn\n");
		return -1;
	}
	if (argc == 2) {
		telephony_report();
		return 0;
	}
	if (strcmp(argv[2], "off") != 0) {
		s = strtoul(argv[2], &end, 10);
		if (*end != '\0' || s > 86400) {
			printf("telephony: usage telephony report [SECONDS|off]\n");
			return -1;
		}
	}
	ret = telephony_report_every((unsigned)s);
	if (s)
		printf("telephony: report every %lu %d\n", s, ret);
	else
		printf("telephony: report off %d\n", ret);
	return ret;
}

/* sim info: Developer → SIM card in words, without the card's numbers (apps/developer/sim.c).
   sim atr|status|lose N: "atr" starts the card now unless it is up (three attempts, about 0.3 s
   without a card) and hands one that answers to the stack; "status" only reports; "lose N" makes
   the line lose the card's answer to the next N commands (platform/sim.h sim_test_lose_answers).
   One line each: "sim: <atr|status|lose> <0|-errno>: <state>, ATR ..., STAT ..., starts <n>,
   recoveries <n>" (platform/sim.h sim_describe).
   sim pmic-stock (S68, S75): the stock's boot values of PMIC 0x07, 0x0D and 0x0E, which FW89
   leaves at power-on values, for a "sim atr" after it (doc/hw/sim.md fact 20):
   "sim: pmic-stock <0|-errno>: 07 0x.. 0d 0x.. 0e 0x.. before, now 09 00 10". */
static int sim_cmd(int argc, char *argv[]) {
	struct sim_status s;
	char line[256];
	int ret = 0;

	if (argc == 2 && strcmp(argv[1], "info") == 0) {
		char *args[] = {"developer", "sim", NULL};
		return ui_command(2, args);
	}
#ifndef FW89_SGOLD_FULL
	if (argc == 2 && strcmp(argv[1], "pmic-stock") == 0) {
		uint8_t before[3] = {0};

		ret = pmic_stock_boot_rest(before);
		printf("sim: pmic-stock %d: 07 0x%02x 0d 0x%02x 0e 0x%02x before, now 09 00 10\n", ret,
		        before[0], before[1], before[2]);
		return ret;
	}
#endif
	if (argc == 3 && strcmp(argv[1], "lose") == 0) {
		sim_test_lose_answers((unsigned int)strtoul(argv[2], NULL, 0));
	} else if (argc != 2 || (strcmp(argv[1], "atr") != 0 && strcmp(argv[1], "status") != 0)) {
		printf("sim: usage sim info|atr|status|pmic-stock|lose N\n");
		return -1;
	}
	if (strcmp(argv[1], "atr") == 0)
		ret = telephony_sim_probe();
	sim_status(&s);
	sim_describe(&s, line, sizeof(line));
	printf("sim: %s %d: %s, starts %lu, recoveries %lu\n", argv[1], ret, line,
	       (unsigned long)s.starts, (unsigned long)s.recoveries);
	return ret;
}
#endif

/* "board: <b> image=<image>, <what the detection found>" (D84). */
static int board_cmd(int argc, char *argv[]) {
	char facts[160];

	(void)argc;
	(void)argv;
	platform_board_detection(facts, sizeof(facts));
	printf("board: %s image=%s, %s\n", platform_board_name(), platform_board_image(), facts);
	return 0;
}

/*
 * "display-info": the panel driver, its id read, the module's strap and what it selects, and
 * the DMA timeouts recovered (doc/hw/display.md facts 44, 68-69, 74).
 *   display: panel <name> <w>x<h> id 0x<id> <unread|ok|mismatch> strap <0xNN|none>
 *            detected <name|none> recoveries <n> vsync <high><low> <present|absent>|vsync none
 * vsync: the stock's loopback check (DIF_VD 100 driven high, then low, GPIO 108 read each time);
 * "present" is the stock's 1 then 0 (fact 73).
 */
static int display_info_cmd(int argc, char *argv[]) {
	struct display_info info;
	char strap[16] = "none", vsync[32] = "none";

	(void)argc;
	(void)argv;
	display_get_info(&info);
	if (info.panel_strap >= 0)
		snprintf(strap, sizeof(strap), "0x%02x", (unsigned int)info.panel_strap);
	if (info.vd_loopback >= 0)
		snprintf(vsync, sizeof(vsync), "%u%u %s", (unsigned int)info.vd_loopback & 1u,
		        (unsigned int)info.vd_loopback >> 1 & 1u,
		        info.vd_loopback == DISPLAY_VSYNC_PRESENT ? "present" : "absent");
	printf("display: panel %s %ux%u id 0x%04lx %s strap %s detected %s recoveries %u vsync %s\n",
	        info.panel ? info.panel : "none", info.width, info.height,
	        (unsigned long)info.panel_id,
	        !info.panel_id_read     ? "unread"
	        : info.panel_id_matches ? "ok"
	                                : "mismatch",
	        strap, info.detected ? info.detected : "none", info.recoveries, vsync);
	return 0;
}

#ifndef FW89_SGOLD_FULL
/*
 * "display-standby-test" (the UI paused): the owner's check whether the panel keeps its picture
 * through the stock deep standby (doc/hw/display.md, open questions). Deep standby (stock case
 * 5), about 2 s, the stock wake-up (case 0) without drawing anything, about 5 s to look, then the
 * UI resumes and redraws everything.
 *   display-standby-test: deep standby now, wake-up in 2 s
 *   display-standby-test: awake, nothing redrawn: look for 5 s
 *   display-standby-test: redrawing
 *   display-standby-test: done | FAIL <step> <errno>
 */
static int display_standby_test_cmd(int argc, char *argv[]) {
	char resume[] = "ui-resume";
	char *resume_argv[] = {resume};
	int ret;

	(void)argc;
	(void)argv;
	printf("display-standby-test: deep standby now, wake-up in 2 s\n");
	fflush(stdout);
	if ((ret = display_sleep(true)) < 0) {
		printf("display-standby-test: FAIL standby %d\n", -ret);
		ui_command(1, resume_argv);
		return -1;
	}
	sleep(2);
	ret = display_sleep(false);
	if (ret < 0)
		printf("display-standby-test: FAIL wake-up %d\n", -ret);
	else
		printf("display-standby-test: awake, nothing redrawn: look for 5 s\n");
	fflush(stdout);
	sleep(5);
	printf("display-standby-test: redrawing\n");
	fflush(stdout);
	ui_command(1, resume_argv);
	if (ret == 0)
		printf("display-standby-test: done\n");
	return ret < 0 ? -1 : 0;
}
#endif

#if defined(FW89_DIAGNOSTICS) && defined(FW89_ERASE_DRIVES)
/* "erase-delay MS": Erase drives sleeps MS after each block (test/emu/erase_drives_test.py). */
static int erase_delay_cmd(int argc, char *argv[]) {
	if (argc < 2) {
		printf("erase-delay: usage: fw89 erase-delay MS\n");
		return -1;
	}
	unsigned ms = (unsigned)strtoul(argv[1], NULL, 0);
	fw89_storage_test_delay(ms);
	printf("erase-delay: %u ms\n", ms);
	return 0;
}
#endif

#ifdef FW89_DIAGNOSTICS
/* "gfx-stats [reset]": the graphics path's counters since the last reset (platform/gfxstats.h). */
static int gfx_stats_cmd(int argc, char *argv[]) {
	if (argc > 1 && !strcmp(argv[1], "reset")) {
		gfx_stats_reset();
		printf("gfx-stats: reset\n");
		return 0;
	}
	gfx_stats_print();
	return 0;
}

/*
 * "gfx-argb [rgb|argb]": one full-screen ARGB8888 picture (a MIDlet's pixels: a hue sweep across,
 * brightness down, a white grid every 8 pixels) put on the panel two ways, each timed RUNS times:
 * converted to RGB565 by the CPU (javad's loop) then sent, and sent as ARGB with the DIF's
 * converting bit map (display_flush_argb). It ends with the CPU's picture ("rgb") or the DIF's
 * (default) on the screen, for screenshots that should be equal.
 *   gfx-argb: <w>x<h> conv avg <us> rgb565 avg <us> argb avg <us> runs <n>
 */
static int gfx_argb_cmd(int argc, char *argv[]) {
	enum {
		RUNS = 5
	};
	struct display_info info;
	display_get_info(&info);
	int w = (int)info.width, h = (int)info.height, ret = 0;
	bool rgb_last = argc > 1 && !strcmp(argv[1], "rgb");
	uint32_t *argb = malloc((size_t)w * h * 4);
	uint16_t *rgb = malloc((size_t)w * h * 2);
	if (!argb || !rgb) {
		free(argb);
		free(rgb);
		printf("gfx-argb: FAIL alloc\n");
		return -1;
	}
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			unsigned v = 255u - (unsigned)(y * 255 / (h - 1)), s = (unsigned)(x * 6 * 255 / w);
			unsigned f = s % 255u, r, g, b;
			switch (s / 255u) {
			case 0: r = 255, g = f, b = 0; break;
			case 1: r = 255 - f, g = 255, b = 0; break;
			case 2: r = 0, g = 255, b = f; break;
			case 3: r = 0, g = 255 - f, b = 255; break;
			case 4: r = f, g = 0, b = 255; break;
			default: r = 255, g = 0, b = 255 - f; break;
			}
			uint32_t px = 0xff000000u | (r * v / 255u) << 16 | (g * v / 255u) << 8 | b * v / 255u;
			argb[y * w + x] = x % 8 == 0 || y % 8 == 0 ? 0xffffffffu : px;
		}
	uint32_t conv = 0, t565 = 0, t8888 = 0;
	for (int i = 0; i < RUNS && ret >= 0; i++) {
		if (rgb_last) {
			uint32_t t = gfx_now();
			ret = display_flush_argb(0, 0, w - 1, h - 1, argb);
			t8888 += gfx_now() - t;
		}
		uint32_t t = gfx_now();
		for (int j = 0; j < w * h; j++) {
			uint32_t p = argb[j];
			rgb[j] = (uint16_t)((p >> 8 & 0xf800) | (p >> 5 & 0x7e0) | (p >> 3 & 0x1f));
		}
		conv += gfx_now() - t;
		t = gfx_now();
		if (ret >= 0)
			ret = display_flush(0, 0, w - 1, h - 1, rgb);
		t565 += gfx_now() - t;
		if (!rgb_last && ret >= 0) {
			t = gfx_now();
			ret = display_flush_argb(0, 0, w - 1, h - 1, argb);
			t8888 += gfx_now() - t;
		}
	}
	free(argb);
	free(rgb);
	if (ret < 0) {
		printf("gfx-argb: FAIL flush %d\n", ret);
		return -1;
	}
	printf("gfx-argb: %dx%d conv avg %lu rgb565 avg %lu argb avg %lu runs %d\n", w, h,
	        (unsigned long)(conv / RUNS), (unsigned long)(t565 / RUNS),
	        (unsigned long)(t8888 / RUNS), RUNS);
	return 0;
}

/* "gfx-proto [NAME on|off]": the spike's prototype switches (doc/display-path.md). */
static int gfx_proto_cmd(int argc, char *argv[]) {
	if (argc == 3 && (!strcmp(argv[2], "on") || !strcmp(argv[2], "off")) &&
	        gfx_proto_set(argv[1], !strcmp(argv[2], "on")) < 0) {
		printf("gfx-proto: FAIL unknown %s\n", argv[1]);
		return -1;
	}
	if (argc != 1 && argc != 3) {
		printf("gfx-proto: FAIL usage: gfx-proto [dma2d|direct|area|yuv|javalvgl on|off]\n");
		return -1;
	}
	gfx_proto_print();
	return 0;
}
#endif

#ifdef FW89_DIAGNOSTICS
static int dsp_hang_cmd(int argc, char *argv[]) {
	(void)argv;
	if (argc != 1) {
		printf("dsp-hang: usage: fw89 dsp-hang\n");
		return -1;
	}
	int ret = dsp_debug_hang();

	printf("dsp-hang: %d\n", ret);
	return ret < 0 ? -1 : 0;
}
#endif

/* screen: the command draws or reads keys itself, so the UI stops drawing and taking keys
   first (until "fw89 ui-resume"). */
static const struct {
	const char *name;
	int (*run)(int argc, char *argv[]);
	bool screen;
} commands[] = {
        {"display-test", display_test, true},
        {"display-info", display_info_cmd, false},
#if defined(FW89_DIAGNOSTICS) && defined(FW89_ERASE_DRIVES)
        {"erase-delay", erase_delay_cmd, false},
#endif
#ifdef FW89_DIAGNOSTICS
        {"gfx-stats", gfx_stats_cmd, false},
        {"gfx-proto", gfx_proto_cmd, false},
        {"gfx-argb", gfx_argb_cmd, true},
#endif
        {"backlight-stress", backlight_stress_cmd, false},
        {"key-log", key_log, true},
        {"fs", fs_cmd, false},
        {"card", card_cmd, false},
#if defined(FW89_DIAGNOSTICS) && defined(FW89_DIRECT_CAMERA)
        {"camera-dump", camera_cmd, false},
        {"camera-bench", camera_cmd, false},
#endif
#if defined(FW89_DIAGNOSTICS) && defined(FW89_HAS_CAMERA)
        {"camera-record", camera_record_cmd, false},
#endif
        {"ffbench", ff_bench_cmd, false},
        {"audio", audio_cmd, false},
        {"mic", mic_cmd, false},
        {"play", play_cmd, false},
        {"decode", decode_cmd, false},
        {"media", media_cmd, false},
        {"board", board_cmd, false},
        {"cpu-info", cpu_info_cmd, false},
        {"wakeups", wakeups_cmd, false},
        {"governor", governor_cmd, false},
        {"cpu-hold", cpu_hold_cmd, false},
        {"cpu", cpu_cmd, false},
        {"poweroff", poweroff_cmd, false},
        {"time", time_cmd, false},
        {"wdt-hang", wdt_hang_cmd, false},
        {"hang", hang_cmd, false},
        {"wdt", wdt_cmd, false},
        {"logs", logs_cmd, false},
        {"dmesg", dmesg_cmd, false},
#ifdef FW89_DIAGNOSTICS
        {"adb", adb_control, false},
        {"install", ui_adb_command, false},
#endif
        {"powerd", powerd_cmd, false},
        {"svc-test", svc_test, false},
#ifdef FW89_JAVA
        {"java", java_cmd, false},
#endif
        {"net", net_cmd, false},
        {"httpd", httpd_cmd, false},
        {"stack", stack_cmd, false},
        {"heap", heap_cmd, false},
        {"free", free_cmd, false},
        {"paging", paging_cmd, false},
        {"obex", obex_cmd, false},
#if !defined(FW89_SGOLD_FULL) || !defined(FW89_RAMBOOT)
        {"restart", restart_cmd, false},
        {"crash-beep", crash_beep_cmd, false},
        {"power-info", power_info_cmd, false},
        {"power", power_cmd, false},
#endif
#ifdef CPU_SCCU_SLEEP
        {"sleep", sleep_cmd, false},
#endif
#ifdef FW89_TELEPHONY
        {"sim-pin", sim_pin_cmd, false},
        {"call", call_cmd, false},
        {"sms", sms_cmd, false},
        {"cbch", cbch_cmd, false},
        {"radio", radio_cmd, false},
        {"sim", sim_cmd, false},
        {"telephony", telephony_cmd, false},
#endif
#ifdef FW89_BLUETOOTH
        {"bt", bt_cmd, false},
#endif
        {"flash-refuse", flash_refuse_cmd, false},
#ifndef FW89_RAMBOOT
        {"rww", rww_cmd, false},
#endif
#ifndef FW89_SGOLD_FULL /* the SGOLD2 phones' DSP, W2182 and PMIC */
        {"display-standby-test", display_standby_test_cmd, true},
        {"w2182-audio", w2182_audio_cmd, true},
        {"w2182-dump", w2182_dump_cmd, true},
        {"audio-watch", audio_watch_cmd, false},
        {"dsp-info", dsp_info_cmd, false},
        {"dsp-power", dsp_power, false},
        {"dsp-mem", dsp_mem_cmd, false},
        {"tone", tone, false},
#ifdef FW89_DIAGNOSTICS
        {"dsp-bench", dsp_bench_cmd, false},
#endif
#endif
#ifdef FW89_DIAGNOSTICS
        {"dsp-hang", dsp_hang_cmd, false},
#endif
};

static int split(char *line, char *argv[]) {
	int argc = 0;

	for (char *tok = strtok(line, " \t\r\n"); tok && argc < MAX_ARGS; tok = strtok(NULL, " \t\r\n")) {
		argv[argc++] = tok;
		/* install has a single path argument. Preserve spaces in it. */
		if ((argc == 1 || (argc == 2 && !strcmp(argv[0], "fw89"))) && !strcmp(tok, "install")) {
			char *path = strtok(NULL, "\r\n");
			if (path) {
				path += strspn(path, " \t");
				size_t n = strlen(path);
				if (n >= 2 && (*path == '\'' || *path == '"') && path[n - 1] == *path) {
					path[n - 1] = 0;
					path++;
				}
				argv[argc++] = path;
			}
			break;
		}
	}
	return argc;
}

#ifdef FW89_DIAGNOSTICS
static const char *console_at(unsigned index) {
	if (!index)
		return "help";
	index--;
	unsigned n = sizeof(commands) / sizeof(commands[0]);
	return index < n ? commands[index].name : ui_command_at(index - n);
}
#endif

static bool is_fw89_command(const char *name) {
	if (!strcmp(name, "help") || ui_is_command(name))
		return true;
	for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
		if (!strcmp(commands[i].name, name))
			return true;
	return false;
}

/* A console line for NSH: not "fw89 ...", not a bare FW89 command name, or after "nsh ". */
static bool shell_line(char *line, bool local, int *result) {
	size_t skip = strspn(line, " \t");
	size_t len = strcspn(line + skip, " \t\r\n");
	char name[32];

	if (!len)
		return false;
	if (len < sizeof(name)) {
		memcpy(name, line + skip, len);
		name[len] = '\0';
		if (!strcmp(name, "nsh"))
			line += skip + len;
		else if (!strcmp(name, "fw89") || is_fw89_command(name))
			return false;
	}
	line[strcspn(line, "\r\n")] = '\0';
	*result = local ? platform_shell_local(line) : platform_shell_run(line);
	if (*result == -ENOSYS)
		return false;
	fflush(stdout);
	return true;
}

static int dispatch(char *line, bool shell, bool local) {
	char *argv[MAX_ARGS];
	int rc = 0;
	if (shell && shell_line(line, local, &rc))
		return rc;
	int argc = split(line, argv);
	char **args = argv;

	if (argc > 0 && strcmp(args[0], "fw89") == 0) {
		args++;
		argc--;
	}
	if (argc == 0)
		return rc;
	if (!strcmp(args[0], "help")) {
		printf("fw89 <command> [args]\nFirmware: help");
		for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
			printf(" %s", commands[i].name);
		printf("\n");
		ui_command_help();
		fflush(stdout);
		return rc;
	}
	if (ui_is_command(args[0])) {
#ifdef FW89_DIAGNOSTICS
		if (local)
			rc = ui_adb_command(argc, args);
		else
#endif
			rc = ui_command(argc, args);
		fflush(stdout);
		return rc;
	}
	size_t i = 0;
	while (i < sizeof(commands) / sizeof(commands[0]) && strcmp(commands[i].name, args[0]))
		i++;
	if (i == sizeof(commands) / sizeof(commands[0])) {
		printf("fw89: unknown command %s\n", args[0]);
		rc = 127;
	} else {
		if (commands[i].screen)
			ui_pause();
#ifdef FW89_DIAGNOSTICS
		if (local && (!strcmp(args[0], "httpd") ||
		                     (!strcmp(args[0], "adb") && argc == 3 && !strcmp(args[1], "pan") &&
		                             !strcmp(args[2], "on"))))
			rc = adb_listener_command(argc, args);
		else
#endif
			rc = commands[i].run(argc, args);
		stack_check(args[0]);
	}
	fflush(stdout);
	return rc;
}
#ifdef FW89_DIAGNOSTICS
int adb_command(char *line) {
	if (!strcmp(line, "screencap -p") || !strcmp(line, "screencap '-p'") ||
	        !strcmp(line, "screencap"))
		return adb_screenshot();
	if (!strncmp(line, "input keyevent ", 15))
		return adb_keyevent(line + 15);
	return dispatch(line, true, true);
}
#endif

static void *cmd_thread(void *arg) {
	char line[384];
	(void)arg;
	platform_log_unlogged();
#ifdef FW89_DIAGNOSTICS
	ui_console_register(console_at, obexd_wake);
#endif
	for (;;) {
#ifdef FW89_DIAGNOSTICS
		if (ui_console_take(line, sizeof(line))) {
			dispatch(line, false, false);
			ui_console_done();
		}
#endif
		/* Serves AT and OBEX until a line comes, or the UI's terminal queues one (obexd_wake()). */
		int rc = obexd_readline(line, sizeof(line), -1);
		if (rc < 0 && !fgets(line, sizeof(line), stdin))
			break;
#ifdef FW89_DIAGNOSTICS
		bool automatic = rc > 0 && !strcmp(line, "fw89 adb serial auto");
		if (automatic || (rc > 0 && !strcmp(line, "fw89 adb serial"))) {
			obexd_binary(adb_serial, automatic);
			continue;
		}
#endif
		if (rc)
			dispatch(line, true, false);
	}
	return NULL;
}

void debug_cmd_loop(void) {
	pthread_attr_t attr;
	pthread_t thread;
	int ret;

	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, CMD_STACK_SIZE);
	pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
	ret = pthread_create(&thread, &attr, cmd_thread, NULL);
	pthread_attr_destroy(&attr);
	if (ret != 0) {
		printf("fw89: command thread %d\n", -ret);
		return;
	}
	pthread_join(thread, NULL);
}
