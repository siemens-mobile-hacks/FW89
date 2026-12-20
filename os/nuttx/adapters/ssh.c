/* SPDX-License-Identifier: MIT */
#include <nuttx/config.h>
#include <platform/paths.h>
#include <platform/ssh.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <sched.h>
#include <signal.h>
#include <nuttx/sched.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fsutils/passwd.h>

extern int dropbear_main(int argc, char **argv);

/* Serialized by the Bluetooth service. Only the controller worker or Settings
 * changes the server state. Never put the password in the task arguments. */
static pid_t server = -1;
static char *keys;
static size_t key_bytes;

/* Only the server reads the snapshot. No path is reopened during login. */
FILE *fw89_ssh_authorized_keys(void) {
	return keys ? fmemopen(keys, key_bytes, "r") : NULL;
}

static void clear_keys(void) {
	free(keys);
	keys = NULL;
	key_bytes = 0;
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
		clear_keys();
	return rc;
}

bool platform_ssh_running(void) {
	if (server > 0 && waitpid(server, NULL, WNOHANG) == server) {
		server = -1;
		clear_keys();
		unlink(CONFIG_FSUTILS_PASSWD_PATH);
	}
	return server > 0;
}

/* The port spawns NSH as a child task with a separate task group. */
static void find_shell(struct tcb_s *tcb, void *arg) {
	if (tcb->group && tcb->group->tg_ppid == server && tcb->group->tg_pid == tcb->pid)
		*(pid_t *)arg = tcb->pid;
}

void platform_ssh_stop(void) {
	/* Let select unwind before freeing its stack. A forced task_delete
	 * leaves TCP poll callbacks pointing into the old listener task. */
	while (platform_ssh_running()) {
		pid_t child = -1;
		sched_lock();
		nxsched_foreach(find_shell, &child);
		if (child > 0)
			task_delete(child);
		sched_unlock();
		/* Retry if the server was between its stop check and accept,
		 * or still starting up, when the signal arrived. */
		if (kill(server, SIGTERM) < 0 && errno == ESRCH) {
			waitpid(server, NULL, WNOHANG);
			server = -1;
			break;
		}
		usleep(20000);
	}
	clear_keys();
	unlink(CONFIG_FSUTILS_PASSWD_PATH);
}

int platform_ssh_start(const char *ip, const char *password) {
	if (platform_ssh_running())
		return -EBUSY;
	mkdir(FW89_VAR, 0755);
	mkdir(FW89_VAR_SETTINGS, 0755);
	if (unlink(CONFIG_FSUTILS_PASSWD_PATH) && errno != ENOENT)
		return -errno;
	int rc = load_keys();
	if (!password && !keys)
		return rc ? rc : -ENOENT;
	if (password) {
		rc = passwd_adduser("fw89", password);
		if (rc < 0) {
			clear_keys();
			return rc;
		}
	}
	char endpoint[24];
	snprintf(endpoint, sizeof(endpoint), "%s:2222", ip);
	char *args[] = {endpoint, password ? NULL : "-s", NULL};
	server = task_create("dropbear", CONFIG_NETUTILS_DROPBEAR_PRIORITY,
	        CONFIG_NETUTILS_DROPBEAR_STACKSIZE, dropbear_main, args);
	if (server < 0) {
		clear_keys();
		rc = -errno;
		unlink(CONFIG_FSUTILS_PASSWD_PATH);
	}
	return rc;
}
