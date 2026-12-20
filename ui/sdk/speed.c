/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <fw89/fs.h>
#include <fw89/system/speed.h>

struct entry {
	char number[FW89_NUMBER_MAX + 1];
	uint8_t check;
};

static uint8_t check(const struct entry *e) {
	uint8_t v = 1;
	for (unsigned i = 0; i < sizeof(e->number); i++)
		v = (uint8_t)(v * 31u + (unsigned char)e->number[i]);
	return v;
}

static bool valid(const char *number) {
	if (!*number)
		return true;
	if (*number == '+')
		number++;
	return *number && !number[strspn(number, "0123456789")];
}

static bool read_entry(int fd, struct entry *e) {
	char extra;
	bool ok = read(fd, e, sizeof(*e)) == sizeof(*e) && read(fd, &extra, 1) == 0;
	close(fd);
	return ok && !e->number[FW89_NUMBER_MAX] && e->check == check(e) && valid(e->number);
}

static bool complete(const char *file, void *ctx) {
	int fd = open(file, O_RDONLY);
	return fd >= 0 && read_entry(fd, ctx);
}

static int path(unsigned key, char file[128]) {
	if (!key || key > 9)
		return -EINVAL;
	char name[] = {(char)('0' + key), 0};
	return fw89_fs_app_path("speeddial", name, file, 128);
}

int speed_read(unsigned key, char number[FW89_NUMBER_MAX + 1]) {
	number[0] = 0;
	char file[128];
	int rc = path(key, file);
	if (rc)
		return rc;
	struct entry e;
	int fd = fw89_fs_open(file, complete, &e);
	if (fd < 0)
		return fd == -ENOENT ? 0 : fd;
	if (!read_entry(fd, &e))
		return -EIO;
	strcpy(number, e.number);
	return 0;
}

int speed_write(unsigned key, const char *number) {
	if (strlen(number) > FW89_NUMBER_MAX || !valid(number))
		return -EINVAL;
	char file[128];
	int rc = path(key, file);
	if (rc)
		return rc;
	struct entry e = {0};
	strcpy(e.number, number);
	e.check = check(&e);
	return fw89_fs_replace(file, &e, sizeof(e));
}
