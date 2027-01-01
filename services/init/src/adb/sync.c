// SPDX-License-Identifier: MIT
#include "adb.h"
#include <platform/logring.h>
#include <platform/lz4_frame.h>
#include <storaged/storaged.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <syslog.h>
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
	struct dirent *e;
	bool ok = true;
	while (d && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		char sub[1026 + NAME_MAX];
		if (snprintf(sub, sizeof sub, "%s%s%s", path, path[strlen(path) - 1] == '/' ? "" : "/",
		            e->d_name) >= (int)sizeof sub || !info(sub, e->d_name)) {
			ok = false;
			break;
		}
	}
	if (d)
		closedir(d);
	uint32_t end[4] = {0};
	return ok && send_all(1, "DONE", 4) && send_all(1, end, 16);
}
struct request {
	char id[4];
	uint32_t n;
};
struct transfer {
	int fd;
	unsigned remaining;
	bool card;
	uint32_t generation, bytes, crc;
};
static int read_file(void *ctx, void *buf, size_t size) {
	struct transfer *t = ctx;
	int n;
	do {
		n = read(t->fd, buf, size);
	} while (n < 0 && errno == EINTR);
	return n;
}
static bool write_file(void *ctx, const void *buf, size_t size) {
	struct transfer *t = ctx;
	if (size > UINT32_MAX - t->bytes || !send_all(t->fd, buf, size))
		return false;
	t->bytes += size;
	if (t->card)
		t->crc = logring_crc32(t->crc, buf, size);
	return true;
}
static int read_data(void *ctx, void *buf, size_t size) {
	struct transfer *t = ctx;
	while (!t->remaining) {
		struct request r;
		if (!receive(&r, sizeof r))
			return -1;
		if (!memcmp(r.id, "DONE", 4))
			return 0;
		if (memcmp(r.id, "DATA", 4) || r.n > 65536)
			return -1;
		t->remaining = r.n;
	}
	if (size > t->remaining)
		size = t->remaining;
	if (!receive(buf, size))
		return -1;
	t->remaining -= size;
	return size;
}
static bool write_data(void *ctx, const void *buf, size_t size) {
	(void)ctx;
	return reply("DATA", size) && send_all(1, buf, size);
}
static bool copy_plain(struct lz4_io io) {
	uint8_t buf[2048];
	for (;;) {
		int n = io.read(io.ctx, buf, sizeof buf);
		if (n <= 0)
			return n == 0;
		if (!io.write(io.ctx, buf, n))
			return false;
	}
}
static bool pull(const char *path, bool compressed) {
	struct transfer t = {.fd = open(path, O_RDONLY)};
	if (t.fd < 0)
		return fail("open failed");
	struct lz4_io io = {&t, read_file, write_data};
	bool ok = compressed ? lz4_frame_encode(io) : copy_plain(io);
	close(t.fd);
	return ok ? reply("DONE", 0) : fail("download failed");
}
enum { UPLOAD_TEMP_SIZE = 1056 };

static bool same_card(const struct transfer *t) {
	if (!t->card)
		return true;
	struct storaged_card card;
	storaged_get(&card);
	return card.state == STORAGED_MOUNTED && card.generation == t->generation;
}

/* Check the name the host requested after close and rename. For removable
 * media also read it back through a new handle before acknowledging DONE. */
static bool installed(const struct transfer *t, const char *path) {
	struct stat st;
	if (stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size != (off_t)t->bytes)
		return false;
	if (!t->card)
		return true;
	struct transfer in = {.fd = open(path, O_RDONLY)};
	if (in.fd < 0)
		return false;
	uint8_t buf[2048];
	int n;
	while ((n = read_file(&in, buf, sizeof buf)) > 0) {
		in.bytes += n;
		in.crc = logring_crc32(in.crc, buf, n);
	}
	return !close(in.fd) && !n && in.bytes == t->bytes && in.crc == t->crc && same_card(t);
}

/* sieffs refuses rename over an existing file. Keep the original until the
 * complete upload is in place, as Files does when replacing a file. */
static const char *install_upload(const struct transfer *t, const char *temp, const char *path) {
	struct stat st;
	if (!stat(path, &st) && (!S_ISREG(st.st_mode) || !(st.st_mode & 0222)))
		return "destination is not a writable file";
	if (!rename(temp, path))
		return installed(t, path) ? NULL : "upload verification failed";
	if (errno != EEXIST || stat(path, &st) || !S_ISREG(st.st_mode) || !(st.st_mode & 0222))
		return "cannot install upload";
	char backup[UPLOAD_TEMP_SIZE + sizeof ".old" - 1];
	snprintf(backup, sizeof backup, "%s.old", temp);
	if (!stat(backup, &st) || errno != ENOENT || rename(path, backup))
		return "cannot save previous file";
	if (rename(temp, path))
		return rename(backup, path) ? "restore failed, previous file kept in .adb-*.old" :
		        "cannot replace file";
	if (!installed(t, path)) {
		if (!same_card(t) || rename(path, temp) || rename(backup, path))
			return "verification failed, previous file kept in .adb-*.old";
		return "upload verification failed";
	}
	if (unlink(backup))
		return "upload installed, previous file kept in .adb-*.old";
	return NULL;
}

/* The number in an upload's temporary name, 0 for any other file. */
static int upload_number(const char *name) {
	char same[20];
	int number = !strncmp(name, ".adb-", 5) ? atoi(name + 5) : 0;
	snprintf(same, sizeof same, ".adb-%d", number);
	return number > 0 && !strcmp(name, same) ? number : 0;
}

/* An upload cut by a restart leaves its temporary file. The number is the task's: one that still
 * runs keeps its file. temp is the folder with its slash, parent bytes long. */
static void remove_abandoned(char temp[UPLOAD_TEMP_SIZE], int parent) {
	int number;
	do {
		struct dirent *e;
		struct stat st;
		temp[parent > 1 ? parent - 1 : parent] = 0;
		DIR *d = opendir(temp);
		number = 0;
		while (d && !number && (e = readdir(d))) {
			number = upload_number(e->d_name);
			if (number && number != (int)getpid() && (!kill(number, 0) || errno != ESRCH))
				number = 0;
		}
		if (d)
			closedir(d);
		if (parent > 1)
			temp[parent - 1] = '/';
		snprintf(temp + parent, UPLOAD_TEMP_SIZE - parent, ".adb-%d", number);
		if (number && (stat(temp, &st) || !S_ISREG(st.st_mode) || unlink(temp)))
			number = 0;
	} while (number);
}

/* swept: the folder that the session's last upload cleaned, as a checksum of its name. */
static bool push(char *path, bool compressed, uint32_t *swept) {
	struct transfer t = {0};
	char *start = path + 1;
	if (!strcmp(path, STORAGED_MOUNTPOINT))
		return fail("specify a file on the card");
	if (!strncmp(path, STORAGED_MOUNTPOINT "/", sizeof STORAGED_MOUNTPOINT)) {
		struct storaged_card card;
		storaged_get(&card);
		if (card.state == STORAGED_USB)
			return fail("turn off Disk sharing before pushing to /card");
		if (card.state != STORAGED_MOUNTED)
			return fail("memory card is not mounted");
		t.card = true;
		t.generation = card.generation;
		start = path + sizeof STORAGED_MOUNTPOINT;
	}
	for (char *p = start; *p; p++)
		if (*p == '/') {
			*p = 0;
			int rc = mkdir(path, 0777);
			*p = '/';
			if (rc && errno != EEXIST)
				return fail("mkdir failed");
		}
	char temp[UPLOAD_TEMP_SIZE];
	int parent = (int)(strrchr(path, '/') - path + 1);
	uint32_t folder = logring_crc32(0, path, parent);
	if (folder != *swept) {
		snprintf(temp, sizeof temp, "%.*s", parent, path);
		remove_abandoned(temp, parent);
		*swept = folder;
	}
	snprintf(temp, sizeof temp, "%.*s.adb-%d", parent, path, (int)getpid());
	if (!strcmp(temp, path))
		return fail("upload name collision");
	t.fd = open(temp, O_WRONLY | O_CREAT | O_EXCL, 0666);
	if (t.fd < 0)
		return fail("create failed");
	struct lz4_io io = {&t, read_data, write_file};
	bool done = compressed ? lz4_frame_decode(io) : copy_plain(io);
	if (done && t.card)
		done = fsync(t.fd) == 0;
	if (close(t.fd))
		done = false;
	if (!same_card(&t))
		return fail("memory card changed during upload");
	const char *error = done ? install_upload(&t, temp, path) : "upload interrupted";
	if (t.card)
		syslog(error ? LOG_WARNING : LOG_INFO, "adb: card push %s %lu bytes CRC %08lx: %s\n",
		        path, (unsigned long)t.bytes, (unsigned long)t.crc, error ? error : "verified");
	if (!error) {
		adb_files_changed();
		return reply("OKAY", 0);
	}
	if (same_card(&t))
		unlink(temp);
	return fail(error);
}
/* Resolve a phone-root path before checking the device namespace. Keep
 * parent traversal out of both the temporary name and the final rename. */
static bool upload_path(char *path) {
	const char *last = strrchr(path, '/');
	if (!last || !last[1] || !strcmp(last, "/."))
		return false;
	char *out = path;
	for (const char *p = path; *p;) {
		if (*p == '/') {
			p++;
			continue;
		}
		size_t n = strcspn(p, "/");
		if (n == 2 && !memcmp(p, "..", 2))
			return false;
		if (n != 1 || *p != '.') {
			*out++ = '/';
			memmove(out, p, n);
			out += n;
		}
		p += n;
	}
	*out = 0;
	return out != path && strcmp(path, "/dev") && strncmp(path, "/dev/", 5);
}

// SND2 and RCV2 repeat the request ID after the path. Only SND2 includes mode.
static bool transfer(struct request r, char *path, bool upload, bool v2, uint32_t *swept) {
	uint32_t flags = 0;
	if (v2) {
		char id[4];
		uint32_t mode;
		if (!receive(id, 4) || memcmp(id, r.id, 4) || (upload && !receive(&mode, 4)) ||
		        !receive(&flags, 4))
			return fail("invalid SYNC setup");
		if (flags != 0 && flags != 2)
			return fail("unsupported SYNC flags");
	} else if (upload) {
		char *sep = strrchr(path, ',');
		if (!sep)
			return fail("missing mode");
		*sep = 0;
	}
	if (!upload)
		return pull(path, flags == 2);
	if (!upload_path(path))
		return fail("invalid upload path");
	return push(path, flags == 2, swept);
}
int adb_sync(void) {
	struct request r;
	uint32_t swept = 0;
	while (receive(&r, sizeof r)) {
		/* Reserve a leading slash for root-relative SYNC paths of up to 1024 bytes. */
		char storage[1026];
		char *path = storage + 1;
		if (!memcmp(r.id, "QUIT", 4))
			return 0;
		if (r.n > sizeof storage - 2 || !receive(path, r.n) || memchr(path, 0, r.n)) {
			fail("invalid path");
			return 1;
		}
		path[r.n] = 0;
		bool upload = !memcmp(r.id, "SEND", 4) || !memcmp(r.id, "SND2", 4);
		if (path[0] != '/')
			*--path = '/';
		bool ok;
		if (!memcmp(r.id, "STAT", 4))
			ok = info(path, NULL);
		else if (!memcmp(r.id, "LIST", 4))
			ok = list(path);
		else if (!memcmp(r.id, "RECV", 4) || !memcmp(r.id, "RCV2", 4))
			ok = transfer(r, path, false, r.id[3] == '2', NULL);
		else if (upload)
			ok = transfer(r, path, true, r.id[3] == '2', &swept);
		else
			ok = fail("unsupported SYNC request");
		if (!ok)
			return 1;
	}
	return 0;
}
