// SPDX-License-Identifier: MIT
#include "adb.h"
#include "httpd.h"
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <fcntl.h>
#include <platform/logs.h>
#include <platform/logring.h>
#include <platform/shell.h>
#include <storaged/storaged.h>
#include <ui/ui.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
#include <string.h>

// New groups isolate shell descriptors, but a listener started from one would die with it.
// Create the control thread from a transport (in init's group), never from a shell task.
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_mutex_t submit = PTHREAD_MUTEX_INITIALIZER;
static struct {
	pthread_mutex_t lock;
	pthread_cond_t changed;
	bool ready, pending, files_changed;
	int argc, status;
	char **argv;
	char reply[128];
} request = {.lock = PTHREAD_MUTEX_INITIALIZER, .changed = PTHREAD_COND_INITIALIZER};

static void *listener_control(void *arg) {
	(void)arg;
	pthread_mutex_lock(&request.lock);
	for (;;) {
		while (!request.pending && !request.files_changed)
			pthread_cond_wait(&request.changed, &request.lock);
		if (request.files_changed) {
			request.files_changed = false;
			storaged_files_changed();
			if (!request.pending)
				continue;
		}
		char **args = request.argv;
		if (!strcmp(args[0], "httpd")) {
			unsigned port = 0, served = 0;
			bool tls = false;
			bool query = request.argc == 2 && !strcmp(args[1], "status");
			request.status = query ? 0 : httpd_cmd(request.argc, args);
			if (request.status)
				snprintf(request.reply, sizeof request.reply, "httpd: %d\n", request.status);
			else if (httpd_status(&port, &tls, &served) == 0)
				snprintf(request.reply, sizeof request.reply,
				        "httpd: %s 127.0.0.1:%u %sserved %u\n", query ? "running" : "listening",
				        port, tls ? "tls " : "", served);
			else
				strcpy(request.reply, "httpd: stopped\n");
		} else {
			request.status = adb_control(request.argc, args);
			strcpy(request.reply,
			        request.status ? "adb: PAN start failed\n" : "adb: PAN started\n");
		}
		request.pending = false;
		pthread_cond_broadcast(&request.changed);
	}
	return NULL;
}

static void init_control(void) {
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 8192);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_t task;
	request.ready = pthread_create(&task, &attr, listener_control, NULL) == 0;
	pthread_attr_destroy(&attr);
}

/* The storage bus caches message queue descriptors in init's group.
 * Opening them in a sync task would leave stale descriptors on exit. */
void adb_files_changed(void) {
	pthread_mutex_lock(&request.lock);
	request.files_changed = true;
	pthread_cond_broadcast(&request.changed);
	pthread_mutex_unlock(&request.lock);
}

int adb_listener_command(int argc, char **argv) {
	if (!request.ready)
		return 1;
	pthread_mutex_lock(&submit);
	pthread_mutex_lock(&request.lock);
	request.argc = argc;
	request.argv = argv;
	request.pending = true;
	pthread_cond_broadcast(&request.changed);
	while (request.pending)
		pthread_cond_wait(&request.changed, &request.lock);
	int rc = request.status;
	char reply[sizeof request.reply];
	strcpy(reply, request.reply);
	pthread_mutex_unlock(&request.lock);
	pthread_mutex_unlock(&submit);
	fputs(reply, stdout);
	return rc;
}

static int worker(int argc, char **argv) {
	// Keep the UI wake writer at its inherited number. Without it a key
	// or a frame request would wait for the next unrelated UI event.
	int wake = ui_adb_wake_fd();
	for (int i = 3; i < sysconf(_SC_OPEN_MAX); i++)
		if (i != wake)
			close(i);
	if (argc != 2)
		return 1;
	setvbuf(stdout, NULL, _IOLBF, 0);
	int rc = adb_service(argv[1]);
	fflush(stdout);
	fflush(stderr);
	return rc < 0 ? 1 : rc;
}
// waitpid is shared by the task group. Reap detached workers without delaying a busy stream.
static pthread_mutex_t child_lock = PTHREAD_MUTEX_INITIALIZER;
static pid_t children[ADB_STREAMS * 3];
static unsigned active;

static bool reserve_worker(void) {
	unsigned used = 0;
	pthread_mutex_lock(&child_lock);
	for (unsigned i = 0; i < sizeof children / sizeof *children; i++) {
		if (!children[i])
			continue;
		int rc = waitpid(children[i], NULL, WNOHANG);
		if (rc > 0 || (rc < 0 && errno == ECHILD))
			children[i] = 0;
		else
			used++;
	}
	bool available = active + used < sizeof children / sizeof *children;
	if (available)
		active++;
	pthread_mutex_unlock(&child_lock);
	return available;
}

// Each active worker reserves space for its PID in case the client leaves early.
static void release_worker(pid_t detached) {
	pthread_mutex_lock(&child_lock);
	active--;
	if (detached > 0) {
		for (unsigned i = 0; i < sizeof children / sizeof *children; i++) {
			if (!children[i]) {
				children[i] = detached;
				break;
			}
		}
	}
	pthread_mutex_unlock(&child_lock);
}

bool adb_spawn(struct adb_job *j, const char *name) {
	pthread_once(&once, init_control);
	if (!reserve_worker())
		return false;
	int p[3][2], child[3];
	int count = 0;
	for (; count < 3; count++) {
		if (pipe(p[count]))
			break;
#ifdef F_SETPIPE_SZ
		/* Allow a whole WRTE on stdin/stdout. The default 1 KiB pipe
		 * otherwise forces four handoffs per message. Resizing is optional. */
		if (count < 2)
			(void)fcntl(p[count][0], F_SETPIPE_SZ, ADB_MAX);
#endif
		child[count] = p[count][!!count];
	}
	if (count == 3)
		j->pid = platform_shell_spawn(worker, name, child);
	for (int i = 0; i < count; i++) {
		close(child[i]);
		int fd = p[i][!i];
		if (j->pid <= 0)
			close(fd);
		else
			fcntl(fd, F_SETFL, O_NONBLOCK);
	}
	if (j->pid <= 0) {
		release_worker(0);
		return false;
	}
	j->input = p[0][1];
	j->output = p[1][0];
	j->error = p[2][0];
	return true;
}
int adb_exit_code(struct adb_job *j) {
	int status = 0;
	if (j->pid <= 0)
		return 1;
	int rc = waitpid(j->pid, &status, WNOHANG);
	if (rc == 0 || (rc < 0 && errno == EINTR))
		return -1;
	release_worker(0);
	j->pid = -1;
	return rc > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
void adb_stop(struct adb_job *j) {
	if (j->input >= 0 && j->input != j->output)
		close(j->input);
	if (j->output >= 0)
		close(j->output);
	if (j->error >= 0)
		close(j->error);
	// Closing the pipes lets a worker unwind without deleting a task holding a service lock.
	if (j->pid > 0 && adb_exit_code(j) < 0)
		release_worker(j->pid);
}
int adb_logs(bool follow) {
	uint32_t pos, lost;
	struct logfmt fmt = {0};
	platform_log_read(&pos, NULL, 0, &lost);
	logfmt_resync(&fmt);
	for (;;) {
		uint8_t raw[256];
		char text[1024];
		size_t n = platform_log_read(&pos, raw, sizeof raw, &lost);
		if (lost) {
			logfmt_resync(&fmt);
			if (printf("[lost %lu bytes]\n", (unsigned long)lost) < 0)
				return 1;
		}
		if (!n) {
			if (!follow)
				return 0;
			struct pollfd f = {.fd = 1, .events = POLLOUT};
			if (poll(&f, 1, 0) > 0 && (f.revents & (POLLERR | POLLHUP)))
				return 0;
			struct timespec delay = {0, 50000000};
			nanosleep(&delay, NULL);
			continue;
		}
		size_t used;
		for (size_t i = 0; i < n; i += used) {
			size_t size = logfmt_run(&fmt, raw + i, n - i, text, sizeof text, &used);
			if (fwrite(text, 1, size, stdout) != size || fflush(stdout))
				return 1;
		}
	}
}
