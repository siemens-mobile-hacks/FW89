/* SPDX-License-Identifier: MIT */
#include <nuttx/config.h>
#include <platform/paths.h>
#include <platform/ssh.h>
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fsutils/passwd.h>

extern int dropbear_main(int argc, char **argv);

/* Serialized by the Bluetooth service. Only the controller worker or Settings
 * changes the server state. Never put the password in the task arguments. */
static pid_t server = -1;

bool platform_ssh_running(void) {
	if (server > 0 && waitpid(server, NULL, WNOHANG) == server) {
		server = -1;
		unlink(CONFIG_FSUTILS_PASSWD_PATH);
	}
	return server > 0;
}

void platform_ssh_stop(void) {
	if (platform_ssh_running()) {
		task_delete(server);
		waitpid(server, NULL, WNOHANG);
		server = -1;
	}
	unlink(CONFIG_FSUTILS_PASSWD_PATH);
}

int platform_ssh_start(const char *ip, const char *password) {
	if (platform_ssh_running())
		return -EBUSY;
	mkdir(FW89_VAR, 0755);
	mkdir(FW89_VAR_SETTINGS, 0755);
	if (unlink(CONFIG_FSUTILS_PASSWD_PATH) && errno != ENOENT)
		return -errno;
	int rc = passwd_adduser("fw89", password);
	if (rc < 0)
		return rc;
	char endpoint[24];
	snprintf(endpoint, sizeof(endpoint), "%s:2222", ip);
	char *args[] = {endpoint, NULL};
	server = task_create("dropbear", CONFIG_NETUTILS_DROPBEAR_PRIORITY,
	        CONFIG_NETUTILS_DROPBEAR_STACKSIZE, dropbear_main, args);
	if (server < 0) {
		rc = -errno;
		unlink(CONFIG_FSUTILS_PASSWD_PATH);
	}
	return rc;
}
