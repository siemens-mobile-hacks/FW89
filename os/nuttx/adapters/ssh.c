/* SPDX-License-Identifier: MIT */
/*
 * The SSH server as the "ssh" library package (doc/pan-ssh.md): Dropbear and NSH from the NuttX
 * tree's libapps.a, and this adapter, whose functions services/bluetooth/src/ssh_library.c calls.
 */
#include <nuttx/config.h>
#include <fw89/package.h>
#include <platform/paths.h>
#include <platform/ssh.h>
#include <errno.h>
#include <fcntl.h>
#include <pty.h>
#include <string.h>
#include <stdlib.h>
#include <sched.h>
#include <signal.h>
#include <nuttx/sched.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

FW89_LIBRARY("ssh", "1.0");
FW89_EXPORT(platform_ssh_start);
FW89_EXPORT(platform_ssh_stop);
FW89_EXPORT(platform_ssh_running);

extern int dropbear_main(int argc, char **argv);

/* A worker of Settings waits in platform_ssh_stop, as does Bluetooth's thread. */
#define STOP_MS 2000

/* Serialized by the Bluetooth service. Only the controller worker or Settings
 * changes the server state. Never put the password in the task arguments. */
static pid_t server = -1;
static char *keys;
static size_t key_bytes;
static char password[32];

/* Only the server reads the snapshot. No path is reopened during login. */
FILE *fw89_ssh_authorized_keys(void) {
	return keys ? fmemopen(keys, key_bytes, "r") : NULL;
}

/* What a login's password must be, NULL without password login. */
const char *fw89_ssh_password(void) {
	return password[0] ? password : NULL;
}

static void clear_access(void) {
	free(keys);
	keys = NULL;
	key_bytes = 0;
	explicit_bzero(password, sizeof(password));
}

/* Dropbear's: not one of the core's exports, as images without a network have no pseudo-terminals. */
int openpty(int *master, int *slave, char *name, const struct termios *term, const struct winsize *win) {
	int number;
	char path[24];
	/* A second shell would inherit it and keep the first one's terminal open. */
	*master = open("/dev/ptmx", O_RDWR | O_CLOEXEC);
	if (*master < 0)
		return -1;
	if (ioctl(*master, TIOCSPTLCK, 0) >= 0 && ioctl(*master, TIOCGPTN, &number) >= 0) {
		snprintf(path, sizeof(path), "/dev/pts/%d", number);
		*slave = open(path, O_RDWR | O_NOCTTY);
		if (*slave >= 0) {
			if (win)
				ioctl(*slave, TIOCSWINSZ, win);
			(void)name;
			(void)term;
			return 0;
		}
	}
	int err = errno;
	close(*master);
	errno = err;
	return -1;
}

static int load_keys(void) {
	FILE *f = fopen(FW89_VAR_SETTINGS "/authorized_keys", "r");
	if (!f)
		return errno == ENOENT ? 0 : -errno;
	struct stat st;
	if (fstat(fileno(f), &st) || !S_ISREG(st.st_mode) || st.st_size > 16384 || st.st_size <= 0) {
		fclose(f);
		return -EINVAL;
	}
	key_bytes = st.st_size;
	keys = malloc(key_bytes + 1);
	int rc = 0;
	if (!keys)
		rc = -ENOMEM;
	else if (fread(keys, 1, key_bytes, f) != key_bytes)
		rc = -EIO;
	else {
		keys[key_bytes] = 0;
		if (strncmp(keys, "ecdsa-sha2-nistp256 ", 20) && !strstr(keys, "\necdsa-sha2-nistp256 "))
			rc = -EINVAL;
	}
	fclose(f);
	if (rc)
		clear_access();
	return rc;
}

/* The server's threads, and the shells it spawned: tasks of their own, whose parent it stays after
 * its end. All of them run this package's code. */
static void find_task(struct tcb_s *tcb, void *arg) {
	if (tcb->group && (tcb->group->tg_pid == server || tcb->group->tg_ppid == server))
		*(bool *)arg = true;
}

bool platform_ssh_running(void) {
	if (server <= 0)
		return false;
	bool running = false;
	nxsched_foreach(find_task, &running);
	if (!running) {
		waitpid(server, NULL, WNOHANG);
		server = -1;
		clear_access();
	}
	return running;
}

void platform_ssh_stop(void) {
	/* Let select unwind before freeing its stack. A forced task_delete
	 * leaves TCP poll callbacks pointing into the old listener task.
	 * The server closes the shells' terminals, which ends them. A shell isn't deleted
	 * either: the lock of a drive it writes to would stay taken. Its command may go on
	 * past STOP_MS (cp doesn't look at the terminal), and platform_ssh_running says so. */
	for (unsigned ms = 0; ms < STOP_MS && platform_ssh_running(); ms += 20) {
		/* Retry if the server was between its stop check and accept,
		 * or still starting up, when the signal arrived. */
		kill(server, SIGTERM);
		usleep(20000);
	}
}

int platform_ssh_start(const char *ip, const char *login_password) {
	if (platform_ssh_running())
		return -EBUSY;
	mkdir(FW89_VAR, 0755);
	mkdir(FW89_VAR_SETTINGS, 0755);
	int rc = load_keys();
	if (!login_password && !keys)
		return rc ? rc : -ENOENT;
	if (login_password && (!login_password[0] || strlen(login_password) >= sizeof(password))) {
		clear_access();
		return -EINVAL;
	}
	if (login_password)
		strcpy(password, login_password);
	char endpoint[24];
	snprintf(endpoint, sizeof(endpoint), "%s:2222", ip);
	char *args[] = {endpoint, login_password ? NULL : "-s", NULL};
	server = task_create("dropbear", CONFIG_NETUTILS_DROPBEAR_PRIORITY,
	        CONFIG_NETUTILS_DROPBEAR_STACKSIZE, dropbear_main, args);
	if (server < 0) {
		rc = -errno;
		clear_access();
		return rc;
	}
	return 0;
}
