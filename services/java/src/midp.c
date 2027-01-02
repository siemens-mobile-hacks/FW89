/* SPDX-License-Identifier: MIT */
/*
 * FW89's MIDP natives (services/java/midp/src/fw89/midp/Native.java): the screen, the event
 * queue, the record stores' files. The VM finds them by their JNI names at their first call
 * (the patch of phoneME's Natives.cpp). A native reads its arguments from the VM's frame with
 * KNI, one-based, and returns with KNI_Return*; a native that must wait blocks its Java
 * thread with SNI_BlockThread() and is re-entered with the same arguments when the host's
 * loop (vm.c, JVMSPI_CheckEvents) finds its event or its deadline: the reentry data tells
 * the two calls apart.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <semaphore.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <time.h>
#include <unistd.h>

#include <kni.h>
#include <sni.h>

#include "bus/bus.h"
#include "platform/display.h"
#include "powerd/powerd.h"
#include "audiod/audiod.h"
#include "midi/midi.h"
#include "tags/tags.h"

#include "java/java.h"
#include "array.h"
#include "inflate.h"
#include "path_rule.h"
#include "path_text.h"
#include "span.h"
#include "java_internal.h"
#include "keyscan.h"
#include "jpeg.h"

#define FW89_NATIVES(X) \
	X(screenWidth, jint) X(screenHeight, jint) X(flushGame, jboolean) X(flush, void) X(window, jboolean) \
	X(getEvent, jint) X(monotonicMs, jlong) \
	X(open, jint) X(read, jint) X(write, jint) X(seek, jint) X(length, jint) X(close, jint) \
	X(remove, jint) X(rename, jint) X(exists, jint) X(list, jobject) X(mkdir, jint) \
	X(vibrate, jboolean) X(backlight, void) X(playTone, void) X(wake, void) X(rmsDir, jobject) \
	X(stat, jint) X(space, jlong) X(truncate, jint) X(keyScan, jint) X(jpegDecode, jint) X(siemensPlatform, void) \
	X(openLink, jint) \
	FW89_MIDI_NATIVES(X) FW89_GFX_NATIVES(X)

/* Drawing (gfx_kni.c, doc/java.md "Speed"). */
#define FW89_GFX_NATIVES(X) \
	X(collide, jboolean) X(imageCopy, jint) X(fill, void) X(blit, jboolean) X(blit16, jboolean) \
	X(tiles, jint) X(line, void) X(glyph, void) X(triangle, void) X(arc, void) X(textWidth, jint) \
	X(text, jboolean) X(pngDecode, jint)

/* MIDI (doc/java.md "Sound"), kept apart from the rest. */
#define FW89_MIDI_NATIVES(X) \
	X(midiPlay, jint) X(midiStatus, jint) X(midiStop, jint) X(midiLevel, jint) \
	X(midiDuration, jint)

#define DECLARE(n, t) extern t Java_fw89_midp_Native_##n(void);
FW89_NATIVES(DECLARE)
#undef DECLARE

void *fw89_m3g_lookup_native(const char *name);

static char suite[40]; /* the suite's directory in JAVA_RMS_DIR; empty for a CLDC program */
static char suite_dir[sizeof(JAVA_RMS_DIR) + sizeof(suite)];
static char suite_options[sizeof(JAVA_OPTIONS_DIR) + sizeof(suite)];
static char suite_jar[JAVA_PATH_MAX + 1];
struct path_rule midp_rule = {{"/data", "/card"}, suite_dir, suite_jar, suite_options};

static long long now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

#ifdef FW89_DIAGNOSTICS
static long long launch, scan_start, scan_end;
static bool first_flush;

static void startup_report(void) {
	if (first_flush) {
		first_flush = false;
		printf("javad: startup pre %ld scan %ld first %ld ms\n", (long)(scan_start - launch),
		        (long)(scan_end - scan_start), (long)(now_ms() - launch));
	}
}

#else
static inline void startup_report(void) {}
#endif

void midp_set_suite(const char *name, const char *path) {
#ifdef FW89_DIAGNOSTICS
	launch = scan_start = scan_end = now_ms();
	first_flush = name[0] != 0;
#endif
	const char *file = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;

	/* "GAME.JAR" once kept its ending here: what it saved stays its. Not for "Game.jar", whose
	   name with its ending is the same directory on /data, which folds case. */
	snprintf(suite_dir, sizeof(suite_dir), "%s/%s", JAVA_RMS_DIR, file);
	bool kept = strcmp(file + strlen(name), ".jar") != 0 && access(suite_dir, F_OK) == 0;
	/* "..jar" and "...jar" would name the folder of all suites, and the one above it. */
	kept = kept || strcmp(name, ".") == 0 || strcmp(name, "..") == 0;
	snprintf(suite, sizeof(suite), "%s", kept ? file : name);
	snprintf(suite_dir, sizeof(suite_dir), "%s/%s", JAVA_RMS_DIR, suite);
	snprintf(suite_options, sizeof(suite_options), "%s/%s", JAVA_OPTIONS_DIR, name);
	snprintf(suite_jar, sizeof(suite_jar), "%s", path);
	if (!path_normal(suite_jar))
		suite_jar[0] = 0;
}

/* The VM asks for a native by its JNI name at its first call (Natives.cpp). A CLDC program has no
   class of FW89's on its class path: one that declares these is its own. */
void *fw89_java_lookup_native(const char *name) {
	static const struct {
		const char *name;
		void *fn;
	} table[] = {
#define ENTRY(n, t) { "Java_fw89_midp_Native_" #n, (void *)Java_fw89_midp_Native_##n },
		FW89_NATIVES(ENTRY)
#undef ENTRY
	};
	if (!suite[0])
		return NULL;
	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
		if (strcmp(table[i].name, name) == 0)
			return table[i].fn;
	}
	return fw89_m3g_lookup_native(name); /* M3G, m3g_kni.c */
}

/* --- KNI helpers -------------------------------------------------------------------------- */

/* A path a native takes, with the NUL: as long as javad runs a jar from. */
#define PATH_BYTES (JAVA_PATH_MAX + 1)

/* The String parameter index as a path in out: 0, -ENAMETOOLONG, or -EINVAL when it is null,
   empty or has a NUL in it. */
static int param_path(int index, char out[PATH_BYTES]) {
	jchar utf16[JAVA_PATH_MAX];
	jint len;

	KNI_StartHandles(1);
	KNI_DeclareHandle(str);
	KNI_GetParameterAsObject(index, str);
	len = jvm_fw89_kind(str) == 'T' ? KNI_GetStringLength(str) : 0;
	if (len > 0 && len <= JAVA_PATH_MAX)
		KNI_GetStringRegion(str, 0, len, utf16);
	KNI_EndHandles();
	if (len > JAVA_PATH_MAX)
		return -ENAMETOOLONG;
	int n = java_path_utf8(utf16, len > 0 ? (size_t)len : 0, out, PATH_BYTES);
	return n < 0 ? n : 0;
}

/* The same as a path the suite may use so (path_rule.h), else -EACCES. */
static int param_file(int index, char out[PATH_BYTES], enum path_use use) {
	int bad = param_path(index, out);
	return bad ? bad : path_check(&midp_rule, out, use);
}

/* --- Events ------------------------------------------------------------------------------- */

#define EV_MAGIC 0x4d494450u /* "MIDP" */
#define EV_QUEUE 64

struct waiter {
	unsigned magic;
	long long deadline; /* ms of the monotonic clock, 0: forever */
	unsigned wakes; /* the wake-ups when the thread blocked */
};

static pthread_mutex_t ev_lock = PTHREAD_MUTEX_INITIALIZER;
static struct midp_event ev_queue[EV_QUEUE];
static int ev_head, ev_count;
static bool exit_requested;
static bool front_running; /* the event loop took a front event and hasn't asked for the next one */
static long long ev_deadline_next; /* the nearest waiter's deadline, 0: none */
static sem_t ev_sem = SEM_INITIALIZER(0);
static unsigned ev_wakes; /* Java's wake() calls: they end every getEvent() wait */

/* Whether the same event waits already. Lock held. */
static bool ev_waiting(const struct midp_event *ev) {
	for (int i = 0; i < ev_count; i++) {
		const struct midp_event *q = &ev_queue[(ev_head + i) % EV_QUEUE];
		if (q->type == ev->type && q->a == ev->a && q->b == ev->b && q->c == ev->c)
			return true;
	}
	return false;
}

static void ev_post(const struct midp_event *ev) {
	pthread_mutex_lock(&ev_lock);
	bool fresh = ev_count == 0;
	if (ev->type == MIDP_EV_EXIT)
		exit_requested = true;
	if (ev->type == MIDP_EV_REPEAT && ev_waiting(ev)) {
		/* A MIDlet that is busy for long: the repeats would take the place of the release. */
	} else if (ev_count < EV_QUEUE) {
		ev_queue[(ev_head + ev_count) % EV_QUEUE] = *ev;
		ev_count++;
	} else if (ev->type == MIDP_EV_EXIT || ev->type == MIDP_EV_FRONT) {
		/* Preserve a queued exit even if the screen changes while the queue is full. */
		struct midp_event *last = &ev_queue[(ev_head + ev_count - 1) % EV_QUEUE];
		if (last->type != MIDP_EV_EXIT)
			*last = *ev;
	}
	pthread_mutex_unlock(&ev_lock);
	if (fresh || ev->type == MIDP_EV_EXIT)
		midp_wake();
}

void midp_event_post(const struct midp_event *ev) {
	ev_post(ev);
}

void midp_exit_post(void) {
	const struct midp_event ev = {.type = MIDP_EV_EXIT};
	ev_post(&ev);
}

bool midp_exit_requested(void) {
	pthread_mutex_lock(&ev_lock);
	bool requested = exit_requested;
	pthread_mutex_unlock(&ev_lock);
	return requested;
}

bool midp_front_heard(void) {
	pthread_mutex_lock(&ev_lock);
	bool heard = !front_running;
	for (int i = 0; i < ev_count; i++)
		heard = heard && ev_queue[(ev_head + i) % EV_QUEUE].type != MIDP_EV_FRONT;
	pthread_mutex_unlock(&ev_lock);
	return heard;
}

void midp_events_clear(void) {
	pthread_mutex_lock(&ev_lock);
	ev_head = ev_count = 0;
	exit_requested = front_running = false;
	ev_deadline_next = 0;
	pthread_mutex_unlock(&ev_lock);
}

void midp_wake(void) {
	sem_post(&ev_sem);
}

static bool ev_take(struct midp_event *ev) {
	bool got = false;
	pthread_mutex_lock(&ev_lock);
	bool heard = front_running;
	front_running = false;
	if (ev_count > 0) {
		*ev = ev_queue[ev_head];
		ev_head = (ev_head + 1) % EV_QUEUE;
		ev_count--;
		front_running = ev->type == MIDP_EV_FRONT;
		got = true;
	}
	pthread_mutex_unlock(&ev_lock);
	if (heard)
		midp_wake(); /* the VM's loop may wait for it (vm.c, park_hidden) */
	return got;
}

void midp_events_check(const void *blocked_threads, int count) {
	const JVMSPI_BlockedThreadInfo *blocked = blocked_threads;
	int avail;
	unsigned wakes;
	long long nearest = 0;

	pthread_mutex_lock(&ev_lock);
	avail = ev_count;
	wakes = ev_wakes;
	pthread_mutex_unlock(&ev_lock);
	for (int i = 0; i < count; i++) {
		const struct waiter *w = blocked[i].reentry_data;
		if (!w || w->magic != EV_MAGIC)
			continue;
		bool ready = false;
		if (avail > 0) {
			avail--;
			ready = true;
		} else if (w->deadline && now_ms() >= w->deadline) {
			ready = true;
		} else if (wakes != w->wakes) {
			ready = true;
		}
		if (w->deadline && (nearest == 0 || w->deadline < nearest))
			nearest = w->deadline;
		if (ready)
			SNI_UnblockThread(blocked[i].thread_id);
	}
	ev_deadline_next = nearest;
}

long midp_next_deadline(void) {
	if (ev_deadline_next == 0)
		return -1;
	long ms = (long)(ev_deadline_next - now_ms());
	return ms > 0 ? ms : 0;
}

void midp_wait(long ms) {
	struct timespec abs;
	long long deadline = 0;

	/* A thread is ready (JVM_TimeSlice() returned 0): a timed wait would sleep to the next
	   system tick, up to 10 ms, because NuttX arms its watchdog even for a time already past. */
	if (ms == 0) {
		sem_trywait(&ev_sem);
		return;
	}
	if (ms >= 0) {
		deadline = now_ms() + ms;
		clock_gettime(CLOCK_REALTIME, &abs);
		abs.tv_sec += ms / 1000;
		abs.tv_nsec += (ms % 1000) * 1000000L;
		if (abs.tv_nsec >= 1000000000L) {
			abs.tv_sec++;
			abs.tv_nsec -= 1000000000L;
		}
	}
	for (;;) {
		int ret = ms < 0 ? sem_wait(&ev_sem) : sem_timedwait(&ev_sem, &abs);
		if (ret == 0)
			return;
		if (errno != EINTR)
			return;
		if (deadline && now_ms() >= deadline)
			return;
	}
}

static int screen_size(int *w, int *h) {
	int ret = java_frame_size(w, h);
	if (ret != 0) {
		struct display_info info;
		display_get_info(&info);
		*w = info.width;
		*h = info.height;
		ret = *w > 0 && *h > 0 ? 0 : -ENODEV;
	}
	return ret;
}

jint Java_fw89_midp_Native_screenWidth(void) {
	int w, h;
	KNI_ReturnInt(screen_size(&w, &h) == 0 ? w : 0);
}

jint Java_fw89_midp_Native_screenHeight(void) {
	int w, h;
	KNI_ReturnInt(screen_size(&w, &h) == 0 ? h : 0);
}

jboolean Java_fw89_midp_Native_flushGame(void) {
	jint stride = KNI_GetParameterAsInt(3);
	jint x = KNI_GetParameterAsInt(4), y = KNI_GetParameterAsInt(5);
	jint w = KNI_GetParameterAsInt(6), h = KNI_GetParameterAsInt(7);
	bool ok = false;
	KNI_StartHandles(2);
	KNI_DeclareHandle(src);
	KNI_DeclareHandle(screen);
	KNI_GetParameterAsObject(1, src);
	KNI_GetParameterAsObject(2, screen);
	jint count, capacity;
	const jint *from = java_array(src, 'I', &count);
	jint *to = java_array(screen, 'I', &capacity);
	if (from && to)
		ok = java_frame_game(from, to, count, capacity, stride, x, y, w, h);
	KNI_EndHandles();
	if (ok) {
		java_frame_announce();
		startup_report();
	}
	KNI_ReturnBoolean(ok);
}

void Java_fw89_midp_Native_flush(void) {
	jint offset = KNI_GetParameterAsInt(2), scan = KNI_GetParameterAsInt(3);
	jint x = KNI_GetParameterAsInt(4), y = KNI_GetParameterAsInt(5);
	jint w = KNI_GetParameterAsInt(6), h = KNI_GetParameterAsInt(7);
	jint len;
	jint *rgb;

	if (w <= 0 || h <= 0 || scan < w)
		return;
	KNI_StartHandles(1);
	KNI_DeclareHandle(arr);
	KNI_GetParameterAsObject(1, arr);
	rgb = java_array(arr, 'I', &len);
	if (rgb && java_rows_ok(offset, h, scan, w, len))
		java_frame_write(rgb, len, offset, scan, x, y, w, h);
	KNI_EndHandles();
	java_frame_announce();
	startup_report();
}

/* window(w, h, x, y, dw, dh, smooth): where flushes go on the screen and how large, and whether
   scaling blends (D74, "Scaling" in doc/java.md); the next flush shows it. False when it does not fit or cannot be scaled. */
jboolean Java_fw89_midp_Native_window(void) {
	KNI_ReturnBoolean(java_frame_window(KNI_GetParameterAsInt(1), KNI_GetParameterAsInt(2),
	                          KNI_GetParameterAsInt(3), KNI_GetParameterAsInt(4),
	                          KNI_GetParameterAsInt(5), KNI_GetParameterAsInt(6),
	                          KNI_GetParameterAsBoolean(7)) == 0);
}

/* Fills the int[] of parameter 1 with an event. */
static void event_return(const struct midp_event *ev) {
	jint len;
	jint *out;

	KNI_StartHandles(1);
	KNI_DeclareHandle(arr);
	KNI_GetParameterAsObject(1, arr);
	out = java_array(arr, 'I', &len);
	if (out && len >= 4) {
		out[0] = ev->type;
		out[1] = ev->a;
		out[2] = ev->b;
		out[3] = ev->c;
	}
	KNI_EndHandles();
}

jint Java_fw89_midp_Native_getEvent(void) {
	jint timeout = KNI_GetParameterAsInt(2);
	struct waiter *w = SNI_GetReentryData(NULL);
	struct midp_event ev;

	if (w == NULL) {
		if (ev_take(&ev)) {
			event_return(&ev);
			KNI_ReturnInt(1);
		}
		if (timeout == 0)
			KNI_ReturnInt(0);
		w = SNI_AllocateReentryData(sizeof(*w));
		if (!w)
			KNI_ReturnInt(0);
		w->magic = EV_MAGIC;
		w->deadline = timeout < 0 ? 0 : now_ms() + timeout;
		pthread_mutex_lock(&ev_lock);
		w->wakes = ev_wakes;
		pthread_mutex_unlock(&ev_lock);
		SNI_BlockThread();
		KNI_ReturnInt(0);
	}
	if (!ev_take(&ev))
		KNI_ReturnInt(0);
	event_return(&ev);
	KNI_ReturnInt(1);
}

/* The time for Java's delays and deadlines. */
jlong Java_fw89_midp_Native_monotonicMs(void) {
	KNI_ReturnLong(now_ms());
}

/* --- Files -------------------------------------------------------------------------------- */

/* The descriptors the running MIDlet holds: a stopped VM runs no finally block, so the run's
   end closes what is left (midp_files_close). Only the VM's thread uses them. */
#define FILES_MAX 32
static int files[FILES_MAX];
static int files_count;

/* A descriptor belongs to the whole task group: any other number is javad's or a service's. */
static bool file_known(int fd) {
	for (int i = 0; i < files_count; i++) {
		if (files[i] == fd)
			return true;
	}
	return false;
}

static bool file_forget(int fd) {
	for (int i = 0; i < files_count; i++) {
		if (files[i] == fd) {
			files[i] = files[--files_count];
			return true;
		}
	}
	return false;
}

void midp_files_close(void) {
	while (files_count > 0)
		close(files[--files_count]);
}

jint Java_fw89_midp_Native_open(void) {
	char path[PATH_BYTES];
	jint mode = KNI_GetParameterAsInt(2);
	int flags = mode == 1 ? O_RDONLY : mode == 2 ? O_WRONLY | O_CREAT | O_TRUNC : O_RDWR | O_CREAT;
	int fd;

	int bad = param_file(1, path, mode == 1 ? PATH_READ : PATH_WRITE);
	if (bad)
		KNI_ReturnInt(bad);
	if (files_count == FILES_MAX)
		KNI_ReturnInt(-EMFILE);
	/* /data lists a new file from its first fsync: RecordStore keeps a new store open, and
	 * listRecordStores() must list it. */
	fd = flags & O_CREAT ? open(path, flags | O_EXCL, 0644) : -1;
	if (fd >= 0)
		fsync(fd);
	else if (!(flags & O_CREAT) || errno == EEXIST)
		fd = open(path, flags, 0644);
	if (fd < 0)
		KNI_ReturnInt(-errno);
	files[files_count++] = fd;
	KNI_ReturnInt(fd);
}

jint Java_fw89_midp_Native_read(void) {
	jint fd = KNI_GetParameterAsInt(1), off = KNI_GetParameterAsInt(3), len = KNI_GetParameterAsInt(4);
	jint alen;
	jbyte *buf;
	ssize_t n = -1;

	if (!file_known(fd))
		KNI_ReturnInt(-EBADF);
	KNI_StartHandles(1);
	KNI_DeclareHandle(arr);
	KNI_GetParameterAsObject(2, arr);
	buf = java_array(arr, 'B', &alen);
	if (buf && java_span_ok(off, len, alen))
		n = read(fd, buf + off, len);
	KNI_EndHandles();
	KNI_ReturnInt(n >= 0 ? (jint)n : -EINVAL);
}

jint Java_fw89_midp_Native_write(void) {
	jint fd = KNI_GetParameterAsInt(1), off = KNI_GetParameterAsInt(3), len = KNI_GetParameterAsInt(4);
	jint alen;
	jbyte *buf;
	ssize_t n = -1;

	if (!file_known(fd))
		KNI_ReturnInt(-EBADF);
	KNI_StartHandles(1);
	KNI_DeclareHandle(arr);
	KNI_GetParameterAsObject(2, arr);
	buf = java_array(arr, 'B', &alen);
	if (buf && java_span_ok(off, len, alen))
		n = write(fd, buf + off, len);
	KNI_EndHandles();
	KNI_ReturnInt(n >= 0 ? (jint)n : -EINVAL);
}

jint Java_fw89_midp_Native_seek(void) {
	jint fd = KNI_GetParameterAsInt(1);
	jlong pos = KNI_GetParameterAsLong(2);
	if (!file_known(fd))
		KNI_ReturnInt(-EBADF);
	off_t off = lseek(fd, (off_t)pos, SEEK_SET);
	KNI_ReturnInt(off >= 0 ? 0 : -errno);
}

jint Java_fw89_midp_Native_length(void) {
	jint fd = KNI_GetParameterAsInt(1);
	struct stat st;
	if (!file_known(fd))
		KNI_ReturnInt(-EBADF);
	int ret = fstat(fd, &st);
	KNI_ReturnInt(ret == 0 ? (jint)st.st_size : -errno);
}

jint Java_fw89_midp_Native_close(void) {
	jint fd = KNI_GetParameterAsInt(1);
	if (!file_forget(fd))
		KNI_ReturnInt(-EBADF); /* not the MIDlet's: javad's own, or closed already */
	KNI_ReturnInt(close(fd) == 0 ? 0 : -errno);
}

jint Java_fw89_midp_Native_remove(void) {
	char path[PATH_BYTES];
	int bad = param_file(1, path, PATH_REMOVE);
	if (bad)
		KNI_ReturnInt(bad);
	/* FileConnection.delete() takes empty directories too. */
	if (remove(path) == 0 || rmdir(path) == 0)
		KNI_ReturnInt(0);
	KNI_ReturnInt(-errno);
}

jint Java_fw89_midp_Native_rename(void) {
	char from[PATH_BYTES], to[PATH_BYTES];
	int bad = param_file(1, from, PATH_REMOVE);
	if (!bad)
		bad = param_file(2, to, PATH_REMOVE);
	if (bad)
		KNI_ReturnInt(bad);
	KNI_ReturnInt(rename(from, to) == 0 ? 0 : -errno);
}

jint Java_fw89_midp_Native_exists(void) {
	char path[PATH_BYTES];
	struct stat st;
	int bad = param_file(1, path, PATH_READ);
	if (bad)
		KNI_ReturnInt(bad);
	KNI_ReturnInt(stat(path, &st) == 0 ? 1 : 0);
}

/* The names in the directory, null when it cannot be read; OutOfMemoryError rather than a part of
   them, which would hide a record store. */
jobject Java_fw89_midp_Native_list(void) {
	char path[PATH_BYTES];
	char **names = NULL;
	int count = 0, room = 0;
	bool full = false;
	DIR *dir;
	struct dirent *e;

	if (param_file(1, path, PATH_READ) || !(dir = opendir(path)))
		return NULL;
	bool root = strcmp(path, midp_rule.drives[0]) == 0 || strcmp(path, midp_rule.drives[1]) == 0;
	while (!full && (e = readdir(dir)) != NULL) {
		if (e->d_name[0] == '.' || (root && path_reserved(e->d_name)))
			continue;
		if (count == room) {
			char **more = realloc(names, (size_t)(room + 64) * sizeof(*names));
			if (!more) {
				full = true;
				break;
			}
			names = more;
			room += 64;
		}
		names[count] = strdup(e->d_name);
		if (names[count])
			count++;
		else
			full = true;
	}
	closedir(dir);
	KNI_StartHandles(2);
	KNI_DeclareHandle(arr);
	KNI_DeclareHandle(str);
	if (!full) {
		SNI_NewArray(SNI_STRING_ARRAY, count, arr);
		full = KNI_IsNullHandle(arr);
	}
	for (int i = 0; i < count; i++) {
		if (!full) {
			KNI_NewStringUTF(names[i], str);
			full = KNI_IsNullHandle(str);
		}
		if (!full)
			KNI_SetObjectArrayElement(arr, i, str);
		free(names[i]);
	}
	free(names);
	if (full) {
		KNI_ReleaseHandle(arr);
		KNI_ThrowNew("java/lang/OutOfMemoryError", NULL);
	}
	KNI_EndHandlesAndReturnObject(arr);
}

jint Java_fw89_midp_Native_mkdir(void) {
	char path[PATH_BYTES];
	int bad = param_file(1, path, PATH_MKDIR);
	if (bad)
		KNI_ReturnInt(bad);
	KNI_ReturnInt(mkdir(path, 0755) == 0 ? 0 : -errno);
}

/* stat(path, long[3]): the size, the time of the last change in ms since 1970 and the flags
   (1: a directory, 2: writable). 0, or -errno. */
jint Java_fw89_midp_Native_stat(void) {
	char path[PATH_BYTES];
	struct stat st;
	jlong *out;
	jint len;
	int ret;

	int bad = param_file(1, path, PATH_READ);
	if (bad)
		KNI_ReturnInt(bad);
	ret = stat(path, &st) == 0 ? 0 : -errno;
	KNI_StartHandles(1);
	KNI_DeclareHandle(arr);
	KNI_GetParameterAsObject(2, arr);
	out = java_array(arr, 'J', &len);
	if (len < 3)
		out = NULL;
	if (out && ret == 0) {
		out[0] = (jlong)st.st_size;
		out[1] = (jlong)st.st_mtime * 1000;
		out[2] = (S_ISDIR(st.st_mode) ? 1 : 0) | (st.st_mode & S_IWUSR ? 2 : 0);
	}
	KNI_EndHandles();
	KNI_ReturnInt(out ? ret : -EINVAL);
}

/* space(path, free): the bytes free (free != 0) or in all of the file system path is on, or
   -errno. */
jlong Java_fw89_midp_Native_space(void) {
	char path[PATH_BYTES];
	jint free_bytes = KNI_GetParameterAsInt(2);
	struct statfs st;

	int bad = param_file(1, path, PATH_READ);
	if (bad)
		KNI_ReturnLong(bad);
	if (statfs(path, &st) != 0)
		KNI_ReturnLong(-errno);
	KNI_ReturnLong((jlong)st.f_bsize * (jlong)(free_bytes ? st.f_bavail : st.f_blocks));
}

jint Java_fw89_midp_Native_truncate(void) {
	jint fd = KNI_GetParameterAsInt(1);
	jlong len = KNI_GetParameterAsLong(2);
	if (!file_known(fd))
		KNI_ReturnInt(-EBADF);
	KNI_ReturnInt(ftruncate(fd, (off_t)len) == 0 ? 0 : -errno);
}

/* --- The suite's record stores ------------------------------------------------------------ */

/* The suite's record stores' directory, with the trailing slash. */
jobject Java_fw89_midp_Native_rmsDir(void) {
	char path[128];

	snprintf(path, sizeof(path), "%s/%s/", JAVA_RMS_DIR, suite);
	KNI_StartHandles(1);
	KNI_DeclareHandle(str_h);
	KNI_NewStringUTF(path, str_h);
	KNI_EndHandlesAndReturnObject(str_h);
}

/* The phones the suite at the path was written for (keyscan.h's bits), or -errno. */
jint Java_fw89_midp_Native_keyScan(void) {
	char path[PATH_BYTES];
	int bad = param_file(1, path, PATH_READ);
#ifdef FW89_DIAGNOSTICS
	scan_start = now_ms();
#endif
	int bits = bad ? bad : java_keyscan(path, JAVA_MIDP_JAR);
#ifdef FW89_DIAGNOSTICS
	scan_end = now_ms();
#endif
	KNI_ReturnInt(bits);
}

void Java_fw89_midp_Native_siemensPlatform(void) {
	java_siemens_platform();
	KNI_ReturnVoid();
}

jint Java_fw89_midp_Native_openLink(void) {
	char url[PATH_BYTES];
	int err = param_path(1, url);
	if (!err)
		err = java_link_set(url);
	if (!err)
		bus_publish(javad_bus(), BUS_TOPIC_JAVA, JAVA_EVT_LINK, NULL, 0);
	KNI_ReturnInt(err);
}

/* jpegDecode(data, off, len, pixels, size): size[0..1] is the width and height; with pixels
   null they are filled in, otherwise pixels gets size[0] * size[1] ARGB pixels. 0 or -1. */
jint Java_fw89_midp_Native_jpegDecode(void) {
	jint off = KNI_GetParameterAsInt(2), len = KNI_GetParameterAsInt(3);
	jint dlen, plen, slen;
	int ret = -1;

	KNI_StartHandles(3);
	KNI_DeclareHandle(data);
	KNI_DeclareHandle(pixels);
	KNI_DeclareHandle(size);
	KNI_GetParameterAsObject(1, data);
	KNI_GetParameterAsObject(4, pixels);
	KNI_GetParameterAsObject(5, size);
	jbyte *d = java_array(data, 'B', &dlen);
	jint *sz = java_array(size, 'I', &slen);
	if (d && sz && slen >= 2 && off >= 0 && len > 0 && off <= dlen - len) {
		int w = sz[0], h = sz[1];
		if (KNI_IsNullHandle(pixels)) {
			ret = java_jpeg_decode((const uint8_t *)d + off, (size_t)len, NULL, &w, &h, NULL);
			sz[0] = w;
			sz[1] = h;
		} else {
			jint *px = java_array(pixels, 'I', &plen);
			if (px && w > 0 && h > 0 && (int64_t)w * h <= plen)
				ret = java_jpeg_decode((const uint8_t *)d + off, (size_t)len, (uint32_t *)px, &w,
				        &h, java_native_sample);
		}
	}
	KNI_EndHandles();
	KNI_ReturnInt(ret);
}

/* A Java thread's wake-up: ends the waits of the other threads, for a repaint, a runnable
   or a screen change one of them queued. */
void Java_fw89_midp_Native_wake(void) {
	pthread_mutex_lock(&ev_lock);
	ev_wakes++;
	pthread_mutex_unlock(&ev_lock);
	sem_post(&ev_sem);
}

/* --- The phone's other devices (doc/java-siemens-api.md) ------------------------------------ */

static bool vibrate(int ms, int strength) {
	struct powerd_req req = {.id = strength | POWERD_VIBRATE_JAVA, .value = ms};
	struct bus_msg reply;
	int n = bus_call(javad_bus(), BUS_EP_POWERD, POWERD_REQ_VIBRATE, &req, sizeof(req),
	        &reply, 1000);
	return n >= 0 && reply.h.status == 0;
}

jboolean Java_fw89_midp_Native_vibrate(void) {
	KNI_ReturnBoolean(vibrate(KNI_GetParameterAsInt(1), KNI_GetParameterAsInt(2)));
}

void midp_vibra_stop(void) {
	vibrate(0, 0);
}

/* Lights the screen as a key would: powerd's backlight timeout starts again. Games ask with every
   frame; powerd hears it twice a second. */
void Java_fw89_midp_Native_backlight(void) {
	static long long next;
	struct powerd_req req = {0};
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	long long now = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	if (now < next)
		return;
	next = now + 500;
	bus_send(javad_bus(), BUS_EP_POWERD, POWERD_REQ_ACTIVITY, &req, sizeof(req));
}

/* Hz * 64 of MIDI notes 0-11 (C-1 to B-1, A4 = 440 Hz); each octave doubles. */
static const uint16_t NOTE_HZ64[12] = {523, 554, 587, 622, 659, 698, 740, 784, 831, 880, 932, 988};

/* playTone(note, ms, volume): a MIDI note 0-127 for ms at a volume 0-100, through audiod's tone
   (mixed over the music as a key beep, at the media volume). Volume 0 plays nothing. */
void Java_fw89_midp_Native_playTone(void) {
	jint note = KNI_GetParameterAsInt(1), ms = KNI_GetParameterAsInt(2);
	jint volume = KNI_GetParameterAsInt(3);
	if (note < 0 || note > 127 || ms <= 0 || volume == 0)
		KNI_ReturnVoid();
	if (volume < 0 || volume > 100)
		volume = 100;
	unsigned int hz = ((unsigned int)NOTE_HZ64[note % 12] << (note / 12)) / 64;
	if (hz < 1)
		hz = 1;
	struct audiod_msg m = {0};
	m.u.value = AUDIOD_TONE(hz > 16000 ? 16000 : hz, ms > 4095 ? 4095 : ms,
	                        1 + (unsigned int)volume * (AUDIOD_BEEP_LEVELS - 1) / 100);
	bus_send(javad_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_TONE, &m, sizeof(m.u.value));
	KNI_ReturnVoid();
}

/* --- MIDI (doc/java.md "Sound") -------------------------------------------------------------- */

#define MIDI_KIND_TONE 1
#define MIDI_CALL_MS   2000

/* The track this run's MIDlet opened last; stopped when the run ends. */
static uint32_t midi_track;
/* The run's first MIDI play and first refusal are logged (test/emu/java_corpus.py counts them). */
static bool midi_played, midi_refused;

/* SMF bytes of a Java array's range: the array's own (kind SMF) or a converted tone sequence
   (*owned set, to free). */
static int midi_bytes(jobject arr, jint off, jint len, jint kind, const uint8_t **out, size_t *n,
        uint8_t **owned) {
	jint alen;
	jbyte *buf = java_array(arr, 'B', &alen);

	*owned = NULL;
	if (!buf || off < 0 || len <= 0 || off > alen - len)
		return -EINVAL;
	if (kind == MIDI_KIND_TONE) {
		int err = midi_from_tones((const uint8_t *)buf + off, (size_t)len, owned, n);

		*out = *owned;
		return err;
	}
	*out = (const uint8_t *)buf + off;
	*n = (size_t)len;
	return midi_is_smf(*out, *n) ? 0 : -EINVAL;
}

static int midi_status(struct audiod_status *st) {
	struct bus_msg reply;
	int n = bus_call(javad_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_STATUS, NULL, 0, &reply, MIDI_CALL_MS);

	if (n < 0)
		return n;
	if (reply.h.status)
		return reply.h.status;
	if ((size_t)n < sizeof(*st))
		return -EIO;
	memcpy(st, reply.data, sizeof(*st));
	return 0;
}

/* midiPlay(data, off, len, kind, loops, level, startMs): audiod's current track; its id. */
jint Java_fw89_midp_Native_midiPlay(void) {
	jint off = KNI_GetParameterAsInt(2), len = KNI_GetParameterAsInt(3);
	jint kind = KNI_GetParameterAsInt(4), loops = KNI_GetParameterAsInt(5);
	jint level = KNI_GetParameterAsInt(6), start = KNI_GetParameterAsInt(7);
	const uint8_t *data = NULL;
	uint8_t *owned = NULL, *copy = NULL;
	size_t n = 0;
	int err;

	KNI_StartHandles(1);
	KNI_DeclareHandle(arr);
	KNI_GetParameterAsObject(1, arr);
	err = midi_bytes(arr, off, len, kind, &data, &n, &owned);
	/* audiod copies the bytes before it replies; a call that times out leaves this copy to it. */
	if (!err && !owned) {
		copy = malloc(n);
		if (copy) {
			memcpy(copy, data, n);
			java_native_sample();
		}
		else
			err = -ENOMEM;
		owned = copy;
	}
	KNI_EndHandles();
	if (!err) {
		struct audiod_msg m = {0};
		struct bus_msg reply;

		m.u.midi.data = (uint64_t)(uintptr_t)owned;
		m.u.midi.len = (uint32_t)n;
		m.u.midi.start_ms = start > 0 ? (uint32_t)start : 0;
		m.u.midi.loops = (int16_t)(loops < -1 ? -1 : loops > 0x7FFF ? 0x7FFF : loops);
		m.u.midi.play = 1;
		m.u.midi.level = (uint8_t)(level < 0 ? 0 : level > 100 ? 100 : level);
		err = bus_call(javad_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_MIDI, &m, sizeof(m.u.midi), &reply,
		        MIDI_CALL_MS);
		if (err == -ETIMEDOUT)
			owned = NULL;
		else if (err >= 0)
			err = reply.h.status;
	}
	free(owned);
	if (!err) {
		struct audiod_status st;

		err = midi_status(&st);
		if (!err) {
			midi_track = st.track;
			err = (jint)(st.track & 0x7FFFFFFF);
		}
	}
	if (err > 0 && !midi_played) {
		midi_played = true;
		printf("javad: MIDI played, %u bytes\n", (unsigned)n);
	} else if (err < 0 && !midi_refused) {
		midi_refused = true;
		printf("javad: MIDI refused (%d)\n", (int)err);
	}
	KNI_ReturnInt(err);
}

/* midiStatus(out): out[0] the state (enum audiod_state), out[1] the position and out[2] the
   duration in ms; the current track's id. */
jint Java_fw89_midp_Native_midiStatus(void) {
	struct audiod_status st;
	jint alen, ret = midi_status(&st);

	KNI_StartHandles(1);
	KNI_DeclareHandle(arr);
	KNI_GetParameterAsObject(1, arr);
	jint *out = java_array(arr, 'I', &alen);
	if (!ret && out && alen >= 3) {
		out[0] = st.format == TAGS_FMT_MIDI ? st.state : AUDIOD_STOPPED;
		out[1] = (jint)st.position_ms;
		out[2] = (jint)st.duration_ms;
	}
	KNI_EndHandles();
	KNI_ReturnInt(ret ? ret : (jint)(st.track & 0x7FFFFFFF));
}

static int midi_stop_track(uint32_t track) {
	struct audiod_status st;
	int err = midi_status(&st);

	if (err || (st.track & 0x7FFFFFFF) != track || st.format != TAGS_FMT_MIDI)
		return err;
	return bus_send(javad_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_STOP, NULL, 0);
}

/* midiStop(track): stops the track if it is still the current one. */
jint Java_fw89_midp_Native_midiStop(void) {
	KNI_ReturnInt(midi_stop_track((uint32_t)KNI_GetParameterAsInt(1)));
}

/* midiLevel(track, level): the track's level 0-100, if it is still the current one. */
jint Java_fw89_midp_Native_midiLevel(void) {
	jint track = KNI_GetParameterAsInt(1), level = KNI_GetParameterAsInt(2);
	struct audiod_status st;
	int err = midi_status(&st);

	if (!err && (st.track & 0x7FFFFFFF) == (uint32_t)track && st.format == TAGS_FMT_MIDI) {
		struct audiod_msg m = {0};

		m.u.value = (uint32_t)(level < 0 ? 0 : level > 100 ? 100 : level);
		err = bus_send(javad_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_MIDI_LEVEL, &m, sizeof(m.u.value));
	}
	KNI_ReturnInt(err);
}

/* midiDuration(data, off, len, kind): ms, or -errno for data that doesn't play. */
jint Java_fw89_midp_Native_midiDuration(void) {
	jint off = KNI_GetParameterAsInt(2), len = KNI_GetParameterAsInt(3);
	jint kind = KNI_GetParameterAsInt(4);
	const uint8_t *data = NULL;
	uint8_t *owned = NULL;
	size_t n = 0;
	struct midi_info info;
	int err;

	KNI_StartHandles(1);
	KNI_DeclareHandle(arr);
	KNI_GetParameterAsObject(1, arr);
	err = midi_bytes(arr, off, len, kind, &data, &n, &owned);
	if (!err)
		err = midi_info(data, n, &info);
	KNI_EndHandles();
	free(owned);
	KNI_ReturnInt(err ? err : (jint)(info.duration_ms & 0x7FFFFFFF));
}

static bool midi_track_is(enum audiod_state state) {
	struct audiod_status st;

	return midi_track && midi_status(&st) == 0 && st.track == midi_track &&
	       st.format == TAGS_FMT_MIDI && st.state == state;
}

bool midp_midi_pause(void) {
	return midi_track_is(AUDIOD_PLAYING) &&
	       bus_send(javad_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_PAUSE, NULL, 0) == 0;
}

void midp_midi_resume(void) {
	struct bus_msg reply;

	/* Waits for the answer: MidiSound takes a track it finds paused for an ended one. */
	if (midi_track_is(AUDIOD_PAUSED))
		bus_call(javad_bus(), BUS_EP_AUDIOD, AUDIOD_REQ_PLAY, NULL, 0, &reply, MIDI_CALL_MS);
}

void midp_midi_stop(void) {
	if (midi_track)
		midi_stop_track(midi_track & 0x7FFFFFFF);
	midi_track = 0;
	midi_played = midi_refused = false;
}
