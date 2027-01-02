/* SPDX-License-Identifier: MIT */
/*
 * FW89's host of the CLDC HotSpot VM: the JVMSPI functions the VM calls (jvmspi.h of the
 * phoneME build, doc/java.md) and the loop that runs it in slave mode, as MIDP's host does.
 *
 * The VM is single-threaded and cooperative: its threads are switched by the tick timer of
 * javacall.c. System.exit() is the VM's own JVM_Stop(), from a native method in a time slice. A
 * stop request stops the VM between two time slices (stop_vm()), and the run goes on to
 * JVM_CleanUp(), which frees the Java heap. JVMSPI_Exit() only reports fatal startup
 * errors there, where the VM cannot continue. A time slice ends at the latest at the next
 * tick (the interpreter checks for one at every branch and call, compiled code at every branch
 * back), so a stop reaches a Java
 * thread that never waits too; only native code that does not return keeps it out (javad then
 * reports the run stuck).
 *
 * A fatal error of the VM (its BREAKPOINT: the "Internal Error" it reports) must not stop
 * the phone: the phoneME build turns every BREAKPOINT into a call of
 * jvm_fw89_fatal() (third_party/j2me/patches), which ends the thread the VM runs on. So the
 * VM has a thread of its own here, and vm_run() joins it: the run ends with -EIO and the
 * reason in its output, and the VM is cleaned up on a thread under the same guard: a second
 * error in the clean-up ends that too. Not covered is what the VM's asserts would have
 * caught (the build has them off), nor a wrong pointer: those are data aborts, and NuttX
 * stops the phone for those.
 */
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <fw89_vm_build.h>
#include <jvm.h>
#include <jvmspi.h>
#include <sni.h>
#include <platform/board.h>
#include <platform/cpu.h>
#include <platform/imei.h>
#include <platform/jazelle.h>

#include "java/java.h"
#include "java_internal.h"
#include "inflate.h"
#include "keyscan.h"
#include "output_rate.h"
#include "path_text.h"
#include "siemens_property.h"
#include "vm_heap.h"
#include "vm_report.h"
#include "stock_version.h"

uint32_t vm_last_ms;

/* Jazelle (doc/java.md "Jazelle"): the run uses it. phoneME's heap compaction, which defines
   it (patch 0014), flushes moved methods from the instruction cache when it is set: Jazelle
   reads bytecodes through it. */
extern int jvm_fw89_jazelle;
/* phoneME patch 0014: the throwers Jazelle's null and bounds handlers go to. */
extern void interpreter_jazelle_throw_NullPointerException(void);
extern void interpreter_jazelle_throw_ArrayIndexOutOfBoundsException(void);

/* The VM's C stack pointer saved when a time slice switched to a Java thread (phoneME's
   InterpreterSkeleton). Nothing clears it when the slice ends. */
extern void *_primordial_sp;

#ifdef FW89_DIAGNOSTICS
#if !FW89_VM_PRODUCT
/* The VM's own report of an internal error (phoneME's utilities/Debug.cpp), by its C++ name:
   it prints it and hits its BREAKPOINT. */
extern void _Z28report_should_not_reach_herePKci(const char *file_name, int line_no);
#endif
static bool fatal_test; /* the next run reports one: the emulator test's case for the guard */
static bool hang_test; /* the next run takes its stop late: the emulator test's stuck run */
#define HANG_TEST_MS (JAVA_MIDLET_STOP_MS + JAVA_VM_STOP_MS + 3000)
#endif

static struct {
	struct bus *bus;
	volatile bool stop;
	bool stopped; /* stop_vm() ran */
	bool exited; /* JVMSPI_Exit was called: a fatal error, the VM cannot go on */
	int exit_code;
	bool live; /* a CLDC program: its output is announced while it runs. Nobody reads a MIDlet's. */
	struct java_output_rate output;
} running;

static void output(const char *s, size_t n) {
	java_output_write(s, n);
	running.output.fresh = running.live;
}

#define BODY_STACK_BYTES (JAVA_VM_STACK_BYTES + 64u * 1024u) /* the VM's frames and its own */

#define NATIVE_SAMPLE_MS 250
static size_t native_low; /* the run's least free native memory seen */

void java_native_sample(void) {
	struct mallinfo mi = mallinfo();
	if ((size_t)mi.fordblks < native_low)
		native_low = mi.fordblks;
}

/* The run's suite asked for the Siemens platform string (Native.siemensPlatform); each run
   starts without. */
static bool siemens_platform;

/* Starts the VM and runs it to its end (on the thread of the run). */
static void park_hidden(void);
static long pause_delay;
static int run(const jchar *classpath, const char *main, bool midlet, char *argv[]) {
	int code;

	size_t heap = JAVA_HEAP_BYTES;
	if (midlet)
		heap = java_heap_capacity(BODY_STACK_BYTES, heap_probe);
	else if (!heap_probe(heap).free_bytes)
		heap = 0;
	if (!heap) {
		static const char message[] = "Not enough memory to start Java. Close other apps.\n";
		java_output_write(message, sizeof(message) - 1);
		struct mallinfo mi = mallinfo();
		printf("javad: no MIDlet heap: free %lu largest %lu\n", (unsigned long)mi.fordblks,
		        (unsigned long)mi.mxordblk);
		return -ENOMEM;
	}
	siemens_platform = false;
	JVM_Initialize();
	JVM_SetConfig(JVM_CONFIG_SLAVE_MODE, KNI_TRUE);
	JVM_SetConfig(JVM_CONFIG_HEAP_CAPACITY, heap);
	if (JVM_Start(classpath, (char *)(midlet ? JAVA_MIDP_MAIN : main), midlet ? 2 : 0,
	        midlet ? argv : NULL) != 0) {
		code = running.exited ? running.exit_code : -EINVAL;
		if (JVM_IsStarted())
			JVM_CleanUp();
		if (code > 0)
			code = -EINVAL;
		return code;
	}
	/* The heap chosen and the native memory left beside it (doc/java.md "MIDlet heap on the
	   S66"), then its lowest while the run goes on, sampled every NATIVE_SAMPLE_MS. */
	struct mallinfo mi = mallinfo();
	native_low = mi.fordblks;
	struct timespec sampled;
	clock_gettime(CLOCK_MONOTONIC, &sampled);
	if (midlet)
		printf("javad: MIDlet heap %lu bytes, native free %lu largest %lu\n", (unsigned long)heap,
		        (unsigned long)mi.fordblks, (unsigned long)mi.mxordblk);
	for (;;) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		if ((now.tv_sec - sampled.tv_sec) * 1000 + (now.tv_nsec - sampled.tv_nsec) / 1000000 >=
		        NATIVE_SAMPLE_MS) {
			sampled = now;
			java_native_sample();
		}
		/* JE again: the tick cleared it (javacall.c) to bring a Java thread out of Jazelle. */
		if (jvm_fw89_jazelle)
			jazelle_vm_resume();
		jlong timeout = JVM_TimeSlice();
		JVMSPI_BlockedThreadInfo *blocked;
		int count;

		if (timeout <= -2)
			break;
		blocked = SNI_GetBlockedThreads(&count);
		JVMSPI_CheckEvents(blocked, count, timeout);
		/* Stopped: the VM's threads are gone, and the next time slice would be its error. */
		if (running.stopped)
			break;
		if (midlet && pause_delay >= 0)
			park_hidden();
	}
	if (midlet)
		printf("javad: native free low %lu\n", (unsigned long)native_low);
	code = JVM_CleanUp();
	if (running.stop)
		code = -EINTR;
	else {
		if (running.exited)
			code = running.exit_code;
		/* The program's own: a negative one would be an errno of vm_run()'s. */
		if (code < 0)
			code = code & 0xff ? code & 0xff : 1;
	}
	return code;
}

static bool vm_armed; /* the VM runs under the guard: the next fatal error is caught */
static bool vm_ended; /* the thread of the VM returned: it was not ended by a fatal error */
static char vm_fatal_what[64];

/* javad's idle floor (D70): 52 MHz while a run goes on and its screen is shown, 6.5 MHz
   otherwise. The VM's thread sets floor_run, javad's thread floor_hidden. */
static pthread_mutex_t floor_lock = PTHREAD_MUTEX_INITIALIZER;
static bool floor_run, floor_hidden;

static void floor_apply(void) {
	cpu_request(CPU_CLIENT_JAVA, floor_run && !floor_hidden ? CPU_LEVEL_52M : CPU_LEVEL_6M5);
}

static void floor_running(bool run) {
	pthread_mutex_lock(&floor_lock);
	floor_run = run;
	floor_apply();
	pthread_mutex_unlock(&floor_lock);
}

static long long hidden_at;
static long long mono_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* The longest a MIDlet may keep its pause waiting with its hideNotify(). */
#define HIDE_NOTIFY_MS 2000

/* Pauses the VM and the music it plays while the run is hidden. */
static void park_hidden(void) {
	pthread_mutex_lock(&floor_lock);
	long long due = floor_hidden ? mono_ms() - hidden_at - pause_delay : -1;
	pthread_mutex_unlock(&floor_lock);
	if (due < 0 || (due < HIDE_NOTIFY_MS && !midp_front_heard()))
		return;
	bool music = midp_midi_pause();
	vm_park_ticks(true);
	printf("javad: parked\n");
	for (;;) {
		pthread_mutex_lock(&floor_lock);
		bool hidden = floor_hidden;
		pthread_mutex_unlock(&floor_lock);
		if (!hidden || running.stop || midp_exit_requested())
			break;
		midp_wait(-1);
	}
	if (music && !running.stop && !midp_exit_requested())
		midp_midi_resume();
	vm_park_ticks(false);
	printf("javad: unparked\n");
}
void vm_shown(bool shown) {
	pthread_mutex_lock(&floor_lock);
	bool changed = floor_hidden == shown;
	if (changed && !shown)
		hidden_at = mono_ms();
	floor_hidden = !shown;
	floor_apply();
	pthread_mutex_unlock(&floor_lock);
	if (changed)
		midp_wake();
}

struct vm_body {
	const jchar *classpath;
	const char *main;
	bool midlet;
	char **argv;
	int code;
};

#ifdef FW89_DIAGNOSTICS
/* The VM prints a character at a time; the console gets whole lines, so that other threads'
   lines (the telephony stack's log) never land inside one. */
static char console_line[128];
static size_t console_len;

static void console_flush(void) {
	if (console_len == 0)
		return;
	fwrite(console_line, 1, console_len, stdout);
	fflush(stdout);
	console_len = 0;
}
#endif

/* The phoneME build's BREAKPOINT (GlobalDefinitions_gcc.hpp): the VM cannot go on. It is
   called under the VM's scheduler lock, with its frames on the stack: nothing of the VM is
   unwound, the thread simply ends, and JVM_CleanUp() frees the heap and the classes from
   another thread afterwards. */
void jvm_fw89_fatal(const char *what) {
	char line[96];

	if (!vm_armed)
		return; /* not under vm_run(): the instruction after it stops the phone */
	vm_armed = false;
	snprintf(vm_fatal_what, sizeof(vm_fatal_what), "%s", what);
	/* The VM's message is in the output already (JVMSPI_PrintRaw); this line ends it. */
	snprintf(line, sizeof(line), "VM fatal error: %s\n", what);
	java_output_write(line, strlen(line));
	pthread_exit(NULL);
}

/* A handler of Jazelle's that should never run did (hal/jazelle_vm.h): the VM's fatal error. */
static void jazelle_fatal(int reason, uint32_t lr) {
	char what[64];
	snprintf(what, sizeof(what), "Jazelle %s at %08lx", jazelle_vm_fatal_name(reason),
	        (unsigned long)lr);
	jvm_fw89_fatal(what);
	abort(); /* not under vm_run(): there is nothing to go back to */
}

/* The run uses Jazelle: the CPU has it (or a application image, whose emulator runs exercise the
   switch's way without it), JAVA_JAZELLE_FILE is there and JAVA_NOJAZELLE_FILE is not. */
static bool jazelle_wanted(void) {
#ifdef FW89_SGOLD_FULL
	/* No PMB8875 DBX qualification. Use phoneME's software interpreter. */
	return false;
#endif
	if (access(JAVA_JAZELLE_FILE, F_OK) != 0 || access(JAVA_NOJAZELLE_FILE, F_OK) == 0)
		return false;
#ifdef FW89_DIAGNOSTICS
	return true;
#else
	return jazelle_present();
#endif
}

/* Runs the VM, on the thread of struct vm_body. */
static void *body_main(void *arg) {
	struct vm_body *body = arg;

	body->code = run(body->classpath, body->main, body->midlet, body->argv);
	vm_ended = true;
	return NULL;
}

static void *cleanup_main(void *arg) {
	(void)arg;
	JVM_CleanUp();
	vm_ended = true;
	return NULL;
}

/* What body_main does, on a thread of its own: its code, or -EIO after a fatal error of
   the VM. */
static int guarded(void *(*fn)(void *), struct vm_body *body, pthread_t *thread) {
	pthread_attr_t attr;
	int ret;

	vm_armed = true;
	vm_ended = false;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, BODY_STACK_BYTES);
	/* Below every thread of the phone: one that never waits (a MIDlet's busy loop) gets the
	 * processor only when nothing else wants it. NuttX has no time slicing, and at the
	 * priority of the rest a busy MIDlet starved powerd, which switched the phone off. */
	pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
	pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
	struct sched_param sp = {.sched_priority = JAVA_VM_PRIORITY};
	pthread_attr_setschedparam(&attr, &sp);
	ret = pthread_create(thread, &attr, fn, body);
	if (ret != 0) {
		/* Without the priority (the policy is not there): as the thread that starts it. */
		pthread_attr_setinheritsched(&attr, PTHREAD_INHERIT_SCHED);
		ret = pthread_create(thread, &attr, fn, body);
	}
	pthread_attr_destroy(&attr);
	if (ret != 0) {
		vm_armed = false;
		return -ret;
	}
	pthread_join(*thread, NULL);
	vm_armed = false;
#ifdef FW89_DIAGNOSTICS
	console_flush(); /* a last line without its newline */
#endif
	return vm_ended ? body->code : -EIO;
}

void vm_stop(void) {
	running.stop = true;
	midp_wake();
}

void JVMSPI_PrintRaw(const char *s, int length) {
	output(s, (size_t)length);
#ifdef FW89_DIAGNOSTICS
	/* Application images also log what the VM says: its error reports stop the phone, and the
	 emulator tests expect a program's lines on the console. */
	for (int i = 0; i < length; i++) {
		console_line[console_len++] = s[i];
		if (s[i] == '\n' || console_len == sizeof(console_line))
			console_flush();
	}
#endif
}

void JVMSPI_Exit(int code) {
	running.exit_code = code;
	running.exited = true;
	java_output_notify(running.bus);
}

jboolean JVMSPI_CheckExit(void) {
	return KNI_TRUE;
}

void JVMSPI_DisplayUsage(char *message) {
	java_output_write(message, strlen(message));
	java_output_write("\n", 1);
}

/* The rest of the properties MIDlets read (doc/java-siemens-api.md). */
static const char *const java_properties[][2] = {
	/* Connector finds "file:" (and FW89's other protocols) as fw89.j2me.<protocol>.Protocol in
	   midp20.jar (phoneME patch 0008). */
	{"javax.microedition.io.Connector.protocolpath.fallback", "fw89"},
	{"microedition.profiles", "MIDP-2.0"},
	{"microedition.jtwi.version", "1.0"},
	/* MIDP lets it be null, but stock jars build their locale from it (Blog2Go). */
	{"microedition.locale", "en-US"},
	{"microedition.io.file.FileConnection.version", "1.0"},
	{"fileconn.dir.photos", "file:///0:/Pictures/"},
	{"fileconn.dir.tones", "file:///0:/Sounds/"},
	{"fileconn.dir.videos", "file:///0:/Videos/"},
	{"microedition.media.version", "1.1"},
	/* JSR-135 defines them, and stock jars compare them without a null check (Blog2Go). */
	{"supports.mixing", "false"},
	{"supports.audio.capture", "false"},
	{"supports.video.capture", "false"},
	{"supports.recording", "false"},
};

/* The stock phones give their 15-digit IMEI, and stock games parse it without a null check
   (Wappo 2 binds its saved settings to it): the phone's own, or telephony's test IMEI. */
static char *java_imei(void) {
	static char imei[PLATFORM_IMEI_DIGITS + 1];

	if (platform_imei(imei) != PLATFORM_IMEI_OK)
		strcpy(imei, PLATFORM_IMEI_FALLBACK);
	return imei;
}

void java_siemens_platform(void) {
	siemens_platform = true;
}

static const char *stock_model(void) {
	struct platform_board_device dev;
	platform_board_device(&dev);
	return dev.model;
}

char *JVMSPI_GetSystemProperty(const char *name) {
	if (strcmp(name, "microedition.configuration") == 0)
		return "CLDC-1.1";
	/* FW89's own string stays as shipped: Mobipocket Reader binds its books to it (D68). */
	if (strcmp(name, "microedition.platform") == 0) {
		static char text[32];
		if (!siemens_platform)
			return "FW89 (phoneME CLDC HotSpot)";
		const char *model = stock_model();
		snprintf(text, sizeof(text), "SIE-%s/%s", model, java_stock_version(model));
		return text;
	}
	/* The stock's spelling, and the only one phoneME's ISO 8859-1 fast path takes. */
	if (strcmp(name, "microedition.encoding") == 0)
		return "ISO8859_1";
	if (strcmp(name, "microedition.hostname") == 0)
		return "fw89";
	if (strcmp(name, "fw89.input") == 0)
		return java_locale_get().russian_input ? "ru" : "en";
	for (size_t i = 0; i < sizeof(java_properties) / sizeof(java_properties[0]); i++) {
		if (strcmp(name, java_properties[i][0]) == 0)
			return (char *)java_properties[i][1];
	}
	if (strncasecmp(name, "com.siemens.", 12) != 0)
		return NULL;
	const struct java_locale locale = java_locale_get();
	const struct siemens_phone phone = {.imei = java_imei(), .version = java_stock_version(stock_model()),
	        .language = locale.russian ? "ru" : "en", .h24 = !locale.h12};
	return (char *)siemens_property(name, &phone);
}

void JVMSPI_SetSystemProperty(const char *name, const char *value) {
	(void)name;
	(void)value;
}

void JVMSPI_FreeSystemProperty(const char *value) {
	(void)value;
}

/* JVM_Stop() between two time slices. It is meant for native code, where the stack of a Java
   thread runs on top of the slice's: with _primordial_sp set it switches back to the frame the
   slice saved there, which is gone once JVM_TimeSlice() has returned (the phone then branched
   to whatever the stack holds now). Without it, it is the VM's stop before any thread ran: the
   threads are ended and it returns. */
static void stop_vm(void) {
	_primordial_sp = NULL;
	JVM_Stop(-EINTR);
	running.stopped = true;
}

static void take_stop(void) {
#ifdef FW89_DIAGNOSTICS
	if (hang_test) {
		/* As native code that does not return would: javad finds the run stuck, and it ends
		   afterwards. */
		hang_test = false;
		for (long t = 0; t < HANG_TEST_MS; t += 100)
			usleep(100u * 1000u);
	}
#endif
	stop_vm();
}

/* After every time slice. The VM's own timer may want the thread back in timeout ms
   (-1: no limit); a MIDlet's event loop that waits in getEvent() is unblocked by its event or
   its deadline; a stop request or an event wakes the wait. */
void JVMSPI_CheckEvents(JVMSPI_BlockedThreadInfo *blocked_threads, int blocked_threads_count,
        jlong timeout) {
	midp_events_check(blocked_threads, blocked_threads_count);
#ifdef FW89_DIAGNOSTICS
	if (fatal_test) {
		/* With the VM started, as a damaged one would: the guard ends the run, and the
		   clean-up is tried afterwards. */
		fatal_test = false;
#if FW89_VM_PRODUCT
		/* A product VM reports nothing through BREAKPOINT itself: the test takes the
		   macro's path (third_party/j2me/patches/0007). */
		jvm_fw89_fatal("breakpoint");
#else
		_Z28report_should_not_reach_herePKci("fw89: the test of the guard (vm.c)", 0);
#endif
	}
#endif
	if (running.stop) {
		take_stop();
		return;
	}
	long ms = midp_next_deadline();
	if (timeout >= 0 && (ms < 0 || timeout < ms))
		ms = timeout;
	if (running.output.fresh) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		long due = java_output_due(&running.output, now.tv_sec * 1000LL + now.tv_nsec / 1000000);
		if (due == 0)
			java_output_notify(running.bus);
		else if (ms < 0 || due < ms)
			ms = due;
	}
	/* The wait ends by itself at least every second: a deadline the VM keeps to itself
	   must not be missed. */
	if (ms < 0 || ms > 1000)
		ms = 1000;
	midp_wait(ms);
	/* The list is taken again: a thread unblocked above is no longer in it, and unblocking
	   it a second time (a wake-up came in the wait) corrupts the VM's list of blocked
	   threads: the next run through it hits a NULL thread. */
	blocked_threads = SNI_GetBlockedThreads(&blocked_threads_count);
	midp_events_check(blocked_threads, blocked_threads_count);
	if (running.stop)
		take_stop();
}

static void report(const char *class_name, int class_len, const char *message) {
	char line[160];
	vm_report_line(line, sizeof(line), class_name, class_len, message);
	output(line, strlen(line));
	output("\n", 1);
}

int JVMSPI_HandleUncaughtException(const int isolate_id, const char *exception_class_name,
        const int exception_class_name_length, const char *message, const int flags,
        int *exit_code) {
	(void)isolate_id;
	report(exception_class_name, exception_class_name_length, message);
	if (flags & JVMSPI_LAST_THREAD) {
		*exit_code = 1;
		return JVMSPI_ABORT;
	}
	return JVMSPI_IGNORE;
}

int JVMSPI_HandleOutOfMemory(const int isolate_id, const int limit, const int reserve,
        const int used, const int alloc_size, const int flags, int *exit_code) {
	char line[160];
	(void)isolate_id;
	(void)flags;
	(void)exit_code;
	snprintf(line, sizeof(line), "Out of memory: limit %d reserve %d used %d asked %d\n", limit,
	        reserve, used, alloc_size);
	output(line, strlen(line));
	/* We have freed no Java memory. RETRY just collects the same live objects forever,
	   preventing the VM from returning to the host for a stop. Let the thread handle
	   OutOfMemoryError instead (the default action in ObjectHeap::handle_out_of_memory): games
	   catch it. One that doesn't ends in JVMSPI_HandleUncaughtException(). */
	return JVMSPI_IGNORE;
}

/* The VM (patch 0027), before it takes a class from the first jar of the class path. */
int jvm_fw89_suite_class(const char *name, int len) {
	return java_suite_class(name, (size_t)len);
}

void vm_prepare(void) {
	memset(&running, 0, sizeof(running));
	midp_events_clear();
	java_suite_classes_clear();
}

int vm_run(struct bus *bus, const char *path, const char *main) {
	/* FW89's MIDP classes come before the jar's: a suite can't replace the platform's (MIDP 2.0),
	   and games bring empty copies of the vendors' APIs that would. jvm_fw89_suite_class() names
	   the exceptions. */
	jchar classpath[JAVA_PATH_MAX + sizeof(JAVA_MIDP_JAR) + 2];
	char cp[sizeof(classpath) / sizeof(classpath[0])];
	char suite[40];
	char *argv[2];
	struct timespec start, end;
	bool midlet = main[0] == 0;
	size_t n;
	int code;

	clock_gettime(CLOCK_MONOTONIC, &start);
	/* The suite's name, for the record stores' directory: the jar's name without ".jar". */
	const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	n = strlen(base);
	if (n >= sizeof(suite)) {
		code = -ENAMETOOLONG;
		goto out;
	}
	snprintf(suite, sizeof(suite), "%.*s", (int)java_suite_len(base), base);
	midp_set_suite(midlet ? suite : "", midlet ? path : "");
	pause_delay = -1;
	if (midlet) {
		char opt[sizeof(JAVA_OPTIONS_DIR) + sizeof(suite)], line[64];
		snprintf(opt, sizeof(opt), "%s/%s", JAVA_OPTIONS_DIR, suite);
		FILE *f = fopen(opt, "r");
		while (f && fgets(line, sizeof(line), f)) {
			if (!strcmp(line, "background=pause\n"))
				pause_delay = 0;
			if (!strcmp(line, "background=delay\n"))
				pause_delay = 5000;
		}
		if (f)
			fclose(f);
	}

	if (midlet)
		snprintf(cp, sizeof(cp), "%s;%s", JAVA_MIDP_JAR, path);
	else
		snprintf(cp, sizeof(cp), "%s", path);
	if (strlen(cp) >= sizeof(classpath) / sizeof(classpath[0])) {
		code = -ENAMETOOLONG;
		goto out;
	}
	java_path_utf16(cp, classpath);

	running.bus = bus;
	running.live = !midlet;
#ifdef FW89_DIAGNOSTICS
	/* A file named "trace" in JAVA_OWN_DIR switches on the VM's trace of the classes and the
	   jars it loads; the debug console shows it (JVMSPI_PrintRaw). */
#if !FW89_VM_PRODUCT
	if (access(JAVA_TRACE_FILE, F_OK) == 0) {
		extern bool Verbose, VerboseClassLoading, TraceClassLoading, TraceJarCache;
		Verbose = VerboseClassLoading = TraceClassLoading = TraceJarCache = true;
	}
#endif
	/* A file named "fatal" makes the next run end in the VM's own report of an internal
	   error: the emulator test's case for the guard. The file is used up. */
	if (access(JAVA_FATAL_FILE, F_OK) == 0) {
		unlink(JAVA_FATAL_FILE);
		fatal_test = true;
	}
	/* A file named "hang": the next run takes its stop HANG_TEST_MS late. Used up too. */
	if (access(JAVA_HANG_FILE, F_OK) == 0) {
		unlink(JAVA_HANG_FILE);
		hang_test = true;
	}
#endif
	/* The VM's dynamic compiler (doc/java.md "Speed") is on unless JAVA_NOJIT_FILE is there:
	   the way back to the interpreter alone for a program the compiler doesn't run right. */
	{
		extern bool UseCompiler;
		UseCompiler = access(JAVA_NOJIT_FILE, F_OK) != 0;
	}
	/* The MIDlet launcher gets the suite's name and the jar's path. */
	argv[0] = suite;
	argv[1] = (char *)path;
	{
		static bool jazelle_ready;
		if (!jazelle_ready) {
			jazelle_vm_init(interpreter_jazelle_throw_NullPointerException,
			        interpreter_jazelle_throw_ArrayIndexOutOfBoundsException, jazelle_fatal);
			jazelle_ready = true;
		}
		jvm_fw89_jazelle = jazelle_wanted();
		if (jvm_fw89_jazelle) {
			printf("javad: Jazelle on%s\n", jazelle_present() ? "" : " (no Jazelle: BXJ is BX)");
			jazelle_vm_start();
		}
	}
	/* While a suite runs and is shown, idle keeps SDRAM and the PLL clocks (D70). */
	floor_running(true);
	{
		struct vm_body body = {.classpath = classpath, .main = main, .midlet = midlet,
		                       .argv = argv, .code = -EIO};
		pthread_t thread;

		code = guarded(body_main, &body, &thread);
		if (code == -EIO && !vm_ended) {
			/* A fatal error of the VM: its state is not to be trusted now, so the clean-up
			   runs on a thread under the guard too; its own error ends that thread and
			   leaves the rest (the heap stays allocated until the phone restarts). */
			if (JVM_IsStarted())
				(void)guarded(cleanup_main, &body, &thread);
		}
	}
	if (jvm_fw89_jazelle) {
		struct jazelle_vm_stats st;
		jazelle_vm_stop();
		jvm_fw89_jazelle = 0;
		jazelle_vm_stats(&st);
		printf("javad: Jazelle off: %lu preempts, %lu configurations, %lu spills, %lu null, "
		       "%lu bounds\n", (unsigned long)st.disabled, (unsigned long)st.config_calls,
		        (unsigned long)st.spills, (unsigned long)st.nulls, (unsigned long)st.bounds);
	}
	midp_files_close();
	midp_vibra_stop();
	midp_midi_stop();
	floor_running(false);
out:
	clock_gettime(CLOCK_MONOTONIC, &end);
	vm_last_ms = (uint32_t)(end.tv_sec - start.tv_sec) * 1000u + end.tv_nsec / 1000000u -
	        start.tv_nsec / 1000000u;
	java_output_notify(bus);
	vm_prepare();
	return code;
}
