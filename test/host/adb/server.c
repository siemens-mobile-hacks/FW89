// SPDX-License-Identifier: MIT
#include "adb.h"
#include <storaged/storaged.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

const char *adb_model(void) {
	return "EL71";
}
void storaged_get(struct storaged_card *card) {
	*card = (struct storaged_card){.state = getenv("FW89_TEST_USB_CARD") ? STORAGED_USB : STORAGED_NONE};
}
void adb_files_changed(void) {}

/* Emulate sieffs and a failing second rename without changing the host filesystem. */
int adb_test_rename(const char *from, const char *to) {
	const char *fault = getenv("FW89_TEST_RENAME");
	if (fault && !strcmp(fault, "lost"))
		return 0; /* No directory entry despite a successful return. */
	if (fault && access(to, F_OK) == 0) {
		errno = EEXIST;
		return -1;
	}
	if (fault && strstr(from, "/.adb-") &&
	        (!strcmp(fault, "restore") || (!strcmp(fault, "rollback") && !strstr(from, ".old")))) {
		errno = EIO;
		return -1;
	}
	return renameat(AT_FDCWD, from, AT_FDCWD, to);
}

static uint8_t key[256];
bool adb_verify(uint8_t token[20], const uint8_t sig[256]) {
	return adb_signature(key, token, sig);
}
bool adb_token(uint8_t token[20]) {
	return getentropy(token, 20) == 0;
}
int adb_command(char *line) {
	if (!strcmp(line, "ps")) {
		puts("task list");
		return 0;
	}
	fprintf(stderr, "bad command %s\n", line);
	return 7;
}
int adb_logs(bool follow) {
	do {
		puts("FW89 test log");
		fflush(stdout);
		usleep(20000);
	} while (follow);
	return 0;
}
bool adb_spawn(struct adb_job *j, const char *name) {
	int p[3][2];
	for (int i = 0; i < 3; i++)
		if (pipe(p[i]))
			abort();
	j->pid = fork();
	if (!j->pid) {
		signal(SIGPIPE, SIG_DFL);
		for (int i = 0; i < 3; i++)
			dup2(p[i][!!i], i);
		close_range(3, ~0u, 0);
		exit(adb_service(name));
	}
	for (int i = 0; i < 3; i++) {
		close(p[i][!!i]);
		fcntl(p[i][!i], F_SETFL, O_NONBLOCK);
	}
	j->input = p[0][1];
	j->output = p[1][0];
	j->error = p[2][0];
	return true;
}
int adb_exit_code(struct adb_job *j) {
	int status = 0;
	if (j->pid > 0)
		waitpid(j->pid, &status, 0);
	j->pid = -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}
void adb_stop(struct adb_job *j) {
	if (j->input >= 0 && j->input != j->output)
		close(j->input);
	if (j->output >= 0)
		close(j->output);
	if (j->error >= 0)
		close(j->error);
	if (j->pid > 0) {
		kill(j->pid, SIGTERM);
		adb_exit_code(j);
	}
}
static int get(void *ctx, void *p, size_t n, int ms) {
	struct pollfd f = {.fd = *(int *)ctx, .events = POLLIN};
	if (poll(&f, 1, ms) <= 0)
		return 0;
	int r = read(f.fd, p, n > 57 ? 57 : n);
	return r ? r : -1;
}
static bool put(void *ctx, const void *p, size_t n) {
	return write(*(int *)ctx, p, n) == (ssize_t)n;
}
int main(int argc, char **argv) {
	if (argc == 2 && !strcmp(argv[1], "--sync"))
		return adb_sync();
	if (argc == 3 && !strcmp(argv[1], "serial")) {
		int fd = atoi(argv[2]);
		char line[128] = {0};
		unsigned n = 0;
		while (n < sizeof line - 1 && read(fd, line + n, 1) == 1 && line[n] != '\r')
			n++;
		if (!strstr(line, "fw89 adb serial"))
			return 2;
		const uint32_t rates[] = {115200};
		adb_serial(fd, strstr(line, " auto") ? rates : NULL, 1);
		return 0;
	}
	if (argc == 2) {
		FILE *f = fopen(argv[1], "rb");
		if (!f || fread(key, 1, 256, f) != 256)
			return 2;
		fclose(f);
	}

	signal(SIGPIPE, SIG_IGN);
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t len = sizeof a;
	if (bind(fd, (void *)&a, len) || listen(fd, 1) || getsockname(fd, (void *)&a, &len))
		return 1;
	printf("%d\n", ntohs(a.sin_port));
	fflush(stdout);
	int conn = accept(fd, NULL, NULL);
	close(fd);
	return adb_run((struct adb_io){&conn, get, put, argc == 2, "EL71"});
}

#include <psa/crypto.h>
psa_status_t mbedtls_psa_external_get_random(
        mbedtls_psa_external_random_context_t *ctx, uint8_t *out, size_t n, size_t *used) {
	(void)ctx;
	*used = 0;
	while (*used < n) {
		size_t part = n - *used > 256 ? 256 : n - *used;
		if (getentropy(out + *used, part))
			return PSA_ERROR_INSUFFICIENT_ENTROPY;
		*used += part;
	}
	return PSA_SUCCESS;
}
