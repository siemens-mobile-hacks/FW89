/* SPDX-License-Identifier: MIT */
/*
 * /dev/keys: platform/input's events as a NuttX character device (doc/architecture.md section 6,
 * "Input"). A kernel thread runs input_wait() and copies every event to each open file's own
 * queue, so several readers (the UI, `fw89 key-log`) each see all events. read() returns whole
 * struct input_event records (<platform/input.h>) and blocks unless O_NONBLOCK; poll() reports
 * POLLIN. A full queue drops its oldest event.
 */
#include <nuttx/config.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/fs/fs.h>
#include <nuttx/fs/ioctl.h>
#include <nuttx/kthread.h>
#include <nuttx/mutex.h>
#include <nuttx/semaphore.h>

#if defined(CONFIG_PMB887X_SGOLD_DIAG) && !defined(CONFIG_NSH_CONSOLE)
#define S66_INPUT_TRACE
#include <hal/keypad.h>
#include <hal/os.h>
#endif
#ifdef FW89_S66_RAM_LIGHT
#include <board.h>
#include <hal/os.h>
#include <hal/sgold.h>
#endif
#include <platform/input.h>
#include <platform/logs.h>

#include "board_init.h"
#ifdef CONFIG_FS_SIEFFS
#include "fw89_logs.h"
#endif

#define READERS      4
#define QUEUE        32
#define THREAD_PRIO  200
#ifdef FW89_S66_RAM_LIGHT
#define THREAD_STACK 4096
#else
#define THREAD_STACK 2048
#endif
#define WAIT_FOREVER INPUT_WAIT_FOREVER

struct keys_reader {
	bool used;
	unsigned int head, count;
	unsigned int waiting;
	sem_t ready;
	struct pollfd *fds;
	struct input_event queue[QUEUE];
};

static struct keys_reader g_readers[READERS];
static mutex_t g_lock = NXMUTEX_INITIALIZER;

#ifdef S66_INPUT_TRACE
static unsigned int g_polls;

/* Compare UI progress and delivered events with the keypad's last scan. Never
 * synthesize a key or acknowledge an interrupt from the diagnostic. */
static void trace_input(unsigned int events, const struct hal_keypad_scan *scan) {
	int polls = -1;
	if (nxmutex_trylock(&g_lock) == OK) {
		polls = (int)g_polls;
		nxmutex_unlock(&g_lock);
	}
	syslog(LOG_INFO, "sgold: input p=%d e=%u raw=%08lx/%08lx/%08lx\n", polls, events,
	        (unsigned long)scan->port[0], (unsigned long)scan->port[1], (unsigned long)scan->port[2]);
}
#endif

static int keys_open(struct file *filep) {
	int ret = -EMFILE;

	nxmutex_lock(&g_lock);
	for (int i = 0; i < READERS; i++) {
		struct keys_reader *r = &g_readers[i];
		if (!r->used) {
			memset(r, 0, sizeof(*r));
			r->used = true;
			nxsem_init(&r->ready, 0, 0);
			filep->f_priv = r;
			ret = OK;
			break;
		}
	}
	nxmutex_unlock(&g_lock);
	return ret;
}

static int keys_close(struct file *filep) {
	struct keys_reader *r = filep->f_priv;

	nxmutex_lock(&g_lock);
	nxsem_destroy(&r->ready);
	r->used = false;
	nxmutex_unlock(&g_lock);
	return OK;
}

static ssize_t keys_read(struct file *filep, char *buffer, size_t buflen) {
	struct keys_reader *r = filep->f_priv;
	size_t n = 0;

	if (buflen < sizeof(struct input_event))
		return -EINVAL;

	nxmutex_lock(&g_lock);
	while (r->count == 0) {
		if (filep->f_oflags & O_NONBLOCK) {
			nxmutex_unlock(&g_lock);
			return -EAGAIN;
		}
		r->waiting++;
		nxmutex_unlock(&g_lock);
		int ret = nxsem_wait(&r->ready);
		nxmutex_lock(&g_lock);
		if (ret < 0) {
			if (r->waiting)
				r->waiting--;
			nxmutex_unlock(&g_lock);
			return ret;
		}
	}
	while (r->count && buflen - n >= sizeof(struct input_event)) {
		memcpy(buffer + n, &r->queue[r->head], sizeof(struct input_event));
		r->head = (r->head + 1) % QUEUE;
		r->count--;
		n += sizeof(struct input_event);
	}
	nxmutex_unlock(&g_lock);
	return (ssize_t)n;
}

static int keys_poll(struct file *filep, struct pollfd *fds, bool setup) {
	struct keys_reader *r = filep->f_priv;

	nxmutex_lock(&g_lock);
	if (setup) {
		if (r->fds) {
			nxmutex_unlock(&g_lock);
			return -EBUSY;
		}
#ifdef S66_INPUT_TRACE
		g_polls++;
#endif
		r->fds = fds;
		fds->priv = &r->fds;
		if (r->count)
			poll_notify(&r->fds, 1, POLLIN);
	} else {
		r->fds = NULL;
		fds->priv = NULL;
	}
	nxmutex_unlock(&g_lock);
	return OK;
}

/* FIONREAD: the bytes queued, without taking the reader's one poll slot (the watchdog asks while
   the UI waits, platform/watchdog.h). */
static int keys_ioctl(struct file *filep, int cmd, unsigned long arg) {
	struct keys_reader *r = filep->f_priv;

	if (cmd != FIONREAD || !arg)
		return -ENOTTY;
	nxmutex_lock(&g_lock);
	*(int *)arg = (int)(r->count * sizeof(struct input_event));
	nxmutex_unlock(&g_lock);
	return OK;
}

static const struct file_operations g_keys_fops = {
        .open = keys_open,
        .close = keys_close,
        .read = keys_read,
        .ioctl = keys_ioctl,
        .poll = keys_poll,
};

static void deliver(const struct input_event *ev) {
#ifdef CONFIG_FS_SIEFFS
	fw89_logs_key();
#endif
#ifdef CONFIG_PMB887X_SGOLD_FULL
	/* Synchronize the release-only test interface without recording typed digits. */
	static const char line[] = "sgold: key release\n";
	if (ev->type == INPUT_RELEASE)
		platform_log_console(line, sizeof(line) - 1);
#elif defined(CONFIG_PMB887X_SGOLD_DIAG)
	syslog(LOG_INFO, "sgold: %s %s\n", input_key_name(ev->key), input_type_name(ev->type));
#endif
	nxmutex_lock(&g_lock);
	for (int i = 0; i < READERS; i++) {
		struct keys_reader *r = &g_readers[i];
		if (!r->used)
			continue;
		if (r->count == QUEUE) {
			r->head = (r->head + 1) % QUEUE;
			r->count--;
		}
		r->queue[(r->head + r->count) % QUEUE] = *ev;
		r->count++;
		if (r->waiting) {
			r->waiting--;
			nxsem_post(&r->ready);
		}
		poll_notify(&r->fds, 1, POLLIN);
	}
	nxmutex_unlock(&g_lock);
}

static int input_thread(int argc, char *argv[]) {
	struct input_event ev;
	unsigned int timeout = WAIT_FOREVER;
#ifdef S66_INPUT_TRACE
	unsigned int reports = fw89_board_is(FW89_PHONE_S66) ? 10 : 0;
	unsigned int changes = 12, events = 0;
	uint64_t due = hal_time_us() + 3000000;
	struct hal_keypad_scan last = {0};
	if (reports) {
		hal_keypad_read(&last);
		timeout = 100;
	}
#endif

#ifdef FW89_S66_RAM_LIGHT
	uint64_t light_deadline = 0;
	bool asleep = false;
#endif
	UNUSED(argc);
	UNUSED(argv);
	for (;;) {
#ifdef FW89_S66_RAM_LIGHT
		/* Before the light is on too: nothing wakes this thread when it comes on. */
		if (timeout > 250 && !asleep)
			timeout = 250;
#endif
		bool ready = input_wait(&ev, timeout);
		if (ready)
			deliver(&ev);
#ifdef FW89_S66_RAM_LIGHT
		if (hal_s66_light_armed()) {
			uint64_t now = hal_time_us();
			if (ready || !light_deadline) {
				if (asleep && ready)
					hal_sgold_light(true);
				asleep = false;
				light_deadline = now + 15000000;
			} else if (!asleep && now >= light_deadline) {
				hal_sgold_light(false);
				asleep = true;
			}
		}
#endif
#ifdef S66_INPUT_TRACE
		if (reports) {
			events += ready;
			struct hal_keypad_scan scan;
			hal_keypad_read(&scan);
			uint64_t now = hal_time_us();
			if (now >= due) {
				trace_input(events, &scan);
#ifdef FW89_S66_RAM_104
				hal_s66_keypad_trace("poll");
#endif
				due = now + 3000000;
				if (--reports == 0)
					timeout = WAIT_FOREVER;
			} else if (changes && memcmp(&scan, &last, sizeof(scan))) {
				trace_input(events, &scan);
				changes--;
			}
			last = scan;
		}
#endif
	}
	return 0;
}

int pmb887x_input_initialize(void) {
	int ret = input_init(NULL);

	if (ret < 0) {
		syslog(LOG_ERR, "input: init failed\n");
		return ret;
	}
	ret = kthread_create("input", THREAD_PRIO, THREAD_STACK, input_thread, NULL);
	if (ret < 0) {
		syslog(LOG_ERR, "input: thread failed: %d\n", ret);
		return ret;
	}
	ret = register_driver("/dev/keys", &g_keys_fops, 0444, NULL);
	if (ret < 0)
		syslog(LOG_ERR, "input: /dev/keys failed: %d\n", ret);
	return ret;
}
