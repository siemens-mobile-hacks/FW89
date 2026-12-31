/* SPDX-License-Identifier: MIT */
/*
 * The speed dial keys, a file each (doc/ui/README.md, "Speed dial"). A number is in the first
 * format, struct entry, so that older firmware still reads it; anything else is a target file.
 */
#include <fw89/system/fs.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <fw89/fs.h>
#include <fw89/system/speed.h>

#include "target_file.h"

struct entry {
	char number[FW89_PHONE_NUMBER_MAX + 1];
	uint8_t check;
};

static uint8_t check(const struct entry *e) {
	uint8_t v = 1;
	for (unsigned i = 0; i < sizeof(e->number); i++)
		v = (uint8_t)(v * 31u + (unsigned char)e->number[i]);
	return v;
}

static bool valid(const char *number) {
	if (*number == '+')
		number++;
	size_t n = strspn(number, "0123456789");
	return n && n == fw89_phone_number_dialed_length(number) && !number[n + strspn(number + n, "0123456789*#pw")];
}

static bool read_entry(int fd, struct entry *e) {
	char extra;
	bool ok = read(fd, e, sizeof(*e)) == sizeof(*e) && read(fd, &extra, 1) == 0;
	return ok && !e->number[FW89_PHONE_NUMBER_MAX] && e->check == check(e) &&
	       (!e->number[0] || valid(e->number));
}

static int path(unsigned key, char file[128]) {
	if (!key || key > 9)
		return -EINVAL;
	char name[] = {(char)('0' + key), 0};
	return fw89_app_get_file_path("speeddial", name, file, 128);
}

static bool is_target_file(int fd) {
	char head[4];
	bool yes = read(fd, head, sizeof(head)) == sizeof(head) && !memcmp(head, "FWT1", 4);
	lseek(fd, 0, SEEK_SET);
	return yes;
}

static bool complete(const char *file, void *ctx) {
	int fd = open(file, O_RDONLY);
	if (fd < 0)
		return false;
	bool ok = is_target_file(fd) ? target_file_complete(file, NULL) : read_entry(fd, ctx);
	close(fd);
	return ok;
}

static void first(const struct target_record *r, void *ctx) {
	*(struct fw89_target *)ctx = r->target;
}

int speed_read(unsigned key, struct fw89_target *t) {
	memset(t, 0, sizeof(*t));
	char file[128];
	int rc = path(key, file);
	if (rc)
		return rc;
	struct entry e;
	int fd = fw89_file_open_legacy(file, complete, &e);
	if (fd < 0)
		return fd == -ENOENT ? 0 : fd;
	bool target = is_target_file(fd);
	bool ok = !target && read_entry(fd, &e);
	close(fd);
	if (target)
		return target_file_read(file, first, t);
	if (!ok)
		return -EIO;
	if (e.number[0]) {
		strcpy(t->id, FW89_TARGET_NUMBER);
		strcat(t->id, e.number);
	}
	return 0;
}

int speed_write(unsigned key, const struct fw89_target *t) {
	char file[128];
	int rc = path(key, file);
	if (rc)
		return rc;
	const char *id = t ? t->id : "", *number = fw89_target_is(id, FW89_TARGET_NUMBER);
	if (id[0] && !number) {
		struct target_writer w = {0};
		target_file_add(&w, (uint8_t)key, id, t->name);
		return target_file_commit(&w, file);
	}
	struct entry e = {0};
	if (number) {
		if (strlen(number) > FW89_PHONE_NUMBER_MAX || !valid(number))
			return -EINVAL;
		strcpy(e.number, number);
	}
	e.check = check(&e);
	return fw89_file_replace(file, &e, sizeof(e));
}

int speed_reset(void) {
	char file[128];
	int err = 0;
	if (path(1, file))
		return 0; /* without the folder nothing was ever saved */
	for (unsigned key = 1; key <= 9; key++) {
		static struct fw89_target t;
		int rc = speed_read(key, &t);
		if (!rc && t.id[0] && !fw89_target_is(t.id, FW89_TARGET_NUMBER))
			rc = speed_write(key, NULL);
		if (rc && !err)
			err = rc;
	}
	return err;
}
