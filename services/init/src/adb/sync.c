// SPDX-License-Identifier: MIT
#include "adb.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool receive(void *data, size_t n) {
	char *p = data;
	while (n) {
		ssize_t r = read(0, p, n);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return false;
		p += r;
		n -= r;
	}
	return true;
}
static bool send_all(int fd, const void *data, size_t n) {
	const char *p = data;
	while (n) {
		ssize_t r = write(fd, p, n);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return false;
		p += r;
		n -= r;
	}
	return true;
}
static bool reply(const char *id, uint32_t size) {
	return send_all(1, id, 4) && send_all(1, &size, 4);
}
static bool fail(const char *why) {
	reply("FAIL", strlen(why));
	send_all(1, why, strlen(why));
	return false;
}
static bool info(const char *path, const char *entry) {
	struct stat st;
	uint32_t data[4] = {0};
	if (!stat(path, &st)) {
		data[0] = st.st_mode;
		data[1] = st.st_size;
		data[2] = st.st_mtime;
	}
	if (!entry)
		return send_all(1, "STAT", 4) && send_all(1, data, 12);
	data[3] = strlen(entry);
	return send_all(1, "DENT", 4) && send_all(1, data, 16) && send_all(1, entry, data[3]);
}
static bool list(const char *path) {
	DIR *d = opendir(path);
	if (!d)
		return fail("directory unavailable");
	struct dirent *e;
	bool ok = true;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		char sub[1024];
		if (snprintf(sub, sizeof sub, "%s/%s", path, e->d_name) >= (int)sizeof sub ||
		        !info(sub, e->d_name)) {
			ok = false;
			break;
		}
	}
	closedir(d);
	uint32_t end[4] = {0};
	return ok && send_all(1, "DONE", 4) && send_all(1, end, 16);
}
static bool pull(const char *path) {
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return fail("open failed");
	char buf[2048];
	int n;
	bool ok = true;
	while ((n = read(fd, buf, sizeof buf)) > 0)
		if (!reply("DATA", n) || !send_all(1, buf, n)) {
			ok = false;
			break;
		}
	close(fd);
	if (n < 0)
		return fail("read failed");
	return ok && reply("DONE", 0);
}
struct request {
	char id[4];
	uint32_t n;
};
static bool push(char *path) {
	char *sep = strrchr(path, ',');
	if (!sep)
		return fail("missing mode");
	*sep = 0;
	for (char *p = path + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			int rc = mkdir(path, 0777);
			*p = '/';
			if (rc && errno != EEXIST)
				return fail("mkdir failed");
		}
	char temp[544];
	snprintf(temp, sizeof temp, "%s.adb-%d", path, (int)getpid());
	int fd = open(temp, O_WRONLY | O_CREAT | O_EXCL, 0666);
	if (fd < 0)
		return fail("create failed");
	struct request r;
	bool done = false;
	while (receive(&r, sizeof r)) {
		if (!memcmp(r.id, "DONE", 4)) {
			done = true;
			break;
		}
		if (memcmp(r.id, "DATA", 4) || r.n > 65536)
			break;
		while (r.n) {
			char buf[2048];
			unsigned n = r.n > sizeof buf ? sizeof buf : r.n;
			if (!receive(buf, n) || !send_all(fd, buf, n))
				goto finish;
			r.n -= n;
		}
	}
finish:
	if (close(fd) == 0 && done && !rename(temp, path))
		return reply("OKAY", 0);
	unlink(temp);
	return fail("upload interrupted or rename failed");
}
int adb_sync(void) {
	struct request r;
	while (receive(&r, sizeof r)) {
		char path[513];
		if (!memcmp(r.id, "QUIT", 4))
			return 0;
		if (!r.n || r.n >= sizeof path || !receive(path, r.n) || memchr(path, 0, r.n)) {
			fail("invalid path");
			return 1;
		}
		path[r.n] = 0;
		if (path[0] != '/' || strstr(path, "/../") || !strcmp(path, "/..") ||
		        !strncmp(path, "/dev/", 5)) {
			fail("use an absolute file path");
			return 1;
		}
		bool ok;
		if (!memcmp(r.id, "STAT", 4))
			ok = info(path, NULL);
		else if (!memcmp(r.id, "LIST", 4))
			ok = list(path);
		else if (!memcmp(r.id, "RECV", 4))
			ok = pull(path);
		else if (!memcmp(r.id, "SEND", 4))
			ok = push(path);
		else
			ok = fail("unsupported SYNC request");
		if (!ok)
			return 1;
	}
	return 0;
}
