/* SPDX-License-Identifier: MIT */
/* The PC and the phone change the same volume at the same time, at random. The PC must see its own
 * files throughout, and no change of either side may be lost by a save. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "volume.h"
#include "usb_disk.h"
#define DIR FAT_DIR
#include <ff.h>
#undef DIR

#define NAMES   18
#define LARGEST 80000 /* more than the phone copies */

void volume_mount(bool fresh);

struct content {
	uint8_t *bytes; /* NULL: no such file */
	unsigned size;
};
static struct content base[NAMES], pc[NAMES], own[NAMES];
static bool touched[NAMES]; /* by the phone, since the PC's version */
static struct usb_disk disk;
static FATFS host;
static int log_fd = -1; /* the phone's, of the last name */
static bool saving, fuzz;
static unsigned kept, busy_ops, phone_ops, saves;
static uint32_t seed = 2463534242u;

static unsigned any(unsigned n) {
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed % n;
}

static void set(struct content *c, const void *p, unsigned n) {
	uint8_t *bytes = p ? malloc(n + 1) : NULL;
	if (n)
		memcpy(bytes, p, n);
	free(c->bytes);
	*c = (struct content){bytes, n};
}

static bool equal(const struct content *a, const struct content *b) {
	return !a->bytes == !b->bytes && a->size == b->size && (!a->size || !memcmp(a->bytes, b->bytes, a->size));
}

#define LOG (NAMES - 1)
static const char *name_of(unsigned i) {
	static char out[4][80];
	static unsigned turn;
	static const char *const parents[] = {"", "Music/", "Music/a longer folder/", "fw89var/"};
	char *p = out[turn++ % 4];
	snprintf(p, 80, "/data/%sfile number %u.bin", parents[i % 4], i);
	return p;
}

static bool phones(unsigned i) {
	return i % 4 == 3;
}

static struct content load(const char *name) {
	static uint8_t buf[LARGEST * 3];
	struct content c = {0};
	bool was = phone;
	phone = true;
	int fd = open(name, O_RDONLY);
	if (fd >= 0) {
		ssize_t n = read(fd, buf, sizeof(buf));
		assert(n >= 0 && n < (ssize_t)sizeof(buf) && !close(fd));
		set(&c, buf, (unsigned)n);
	} else {
		assert(errno == ENOENT || errno == ENOTDIR);
	}
	phone = was;
	return c;
}

static void parents(void) {
	mkdir("/data/Music", 0777);
	mkdir("/data/Music/a longer folder", 0777);
	mkdir("/data/fw89var", 0777);
}

/* One change by the phone, as its programs make them. */
static void phone_change(void) {
	static uint8_t bytes[LARGEST];
	unsigned i = any(NAMES), kind = any(12), size = any(any(4) ? 3000 : LARGEST / 2);
	struct content *m = &own[i];
	const char *name = name_of(i);
	int fd;
	/* During a save the outcome for a file both change depends on whose turn it was first. */
	if (saving && !equal(&base[i], &pc[i]))
		return;
	phone = true;
	phone_ops++;
	for (unsigned k = 0; k < size; k++)
		bytes[k] = (uint8_t)any(256);
	parents();
	if (i == LOG) {
		/* Stays open over several changes and saves. Only additions. */
		if (log_fd < 0) {
			log_fd = open(name, O_WRONLY | O_CREAT | O_APPEND, 0666);
			assert(log_fd >= 0 && !fsync(log_fd));
			if (!m->bytes) {
				set(m, "", 0);
				touched[i] = true;
			}
		} else if (any(4) && m->size + 200 < LARGEST) {
			assert(write(log_fd, bytes, 200) == 200 && !fsync(log_fd));
			m->bytes = realloc(m->bytes, m->size + 200);
			memcpy(m->bytes + m->size, bytes, 200);
			m->size += 200;
			touched[i] = true;
		} else {
			assert(!close(log_fd));
			log_fd = -1;
		}
	} else if (kind < 3) {
		/* lib/safefile */
		fd = open("/data/fw89var/new.tmp", O_WRONLY | O_CREAT | O_TRUNC, 0666);
		assert(fd >= 0 && write(fd, bytes, size) == (ssize_t)size && !fsync(fd) && !close(fd));
		assert(!unlink(name) || (errno == ENOENT && !m->bytes));
		assert(!rename("/data/fw89var/new.tmp", name));
		set(m, bytes, size);
		touched[i] = true;
	} else if (kind < 5) {
		fd = open(name, O_WRONLY | O_CREAT | O_TRUNC, 0666);
		assert(fd >= 0 && write(fd, bytes, size) == (ssize_t)size && !close(fd));
		set(m, bytes, size);
		touched[i] = true;
	} else if (kind < 6) {
		assert(!unlink(name) == !!m->bytes);
		touched[i] |= m->bytes != NULL;
		set(m, NULL, 0);
	} else if (kind < 8) {
		unsigned to = any(NAMES - 1);
		if (saving && !equal(&base[to], &pc[to]))
			to = i;
		int r = rename(name, name_of(to));
		assert(!r == (m->bytes && (to == i || !own[to].bytes)));
		if (!r && to != i) {
			own[to] = *m;
			*m = (struct content){0};
			touched[i] = touched[to] = true;
		}
	} else if (kind == 8) {
		int r = rmdir("/data/Music/a longer folder");
		(void)r;
		assert(rename("/data/Music", "/data/Moved") < 0 || !rename("/data/Moved", "/data/Music"));
		parents();
	} else if (m->bytes) {
		/* In place, or at the end. */
		unsigned at = kind == 9 ? m->size : any(m->size + 1);
		size = size > LARGEST - at ? LARGEST - at : size;
		fd = open(name, O_RDWR);
		assert(fd >= 0 && lseek(fd, at, SEEK_SET) == (off_t)at);
		ssize_t n = write(fd, bytes, size);
		if (n < 0) {
			assert(errno == EBUSY);
			busy_ops++;
		} else if (n) {
			assert(n == (ssize_t)size);
			m->bytes = realloc(m->bytes, LARGEST);
			memcpy(m->bytes + at, bytes, size);
			m->size = at + size > m->size ? at + size : m->size;
			touched[i] = true;
		}
		if (n >= 0 && kind == 11) {
			unsigned cut = any(m->size + 1);
			if (ftruncate(fd, cut) < 0) {
				assert(errno == EBUSY && ++busy_ops);
			} else {
				m->size = cut;
				touched[i] = true;
			}
		}
		assert(!close(fd));
	}
	phone = false;
}

static void phone_checks(void) {
	for (unsigned i = 0; i < NAMES; i++) {
		struct content c = load(name_of(i));
		assert(equal(&c, &own[i]));
		free(c.bytes);
	}
}

static bool poll(void *arg) {
	(void)arg;
	if (fuzz && !any(8))
		phone_change();
	return true;
}

static void step(void) {
	if (fuzz && !any(60))
		phone_change();
}

static struct content view(unsigned i) {
	static uint8_t buf[LARGEST * 2];
	struct content c = {0};
	FIL f;
	UINT n;
	FRESULT r = f_open(&f, name_of(i) + 6, FA_READ);
	if (r != FR_OK) {
		assert(r == FR_NO_FILE || r == FR_NO_PATH);
		return c;
	}
	assert(f_read(&f, buf, sizeof(buf), &n) == FR_OK && n < sizeof(buf) && f_close(&f) == FR_OK);
	set(&c, buf, n);
	return c;
}

static void view_checks(void) {
	for (unsigned i = 0; i < NAMES; i++) {
		struct content c = view(i);
		assert(equal(&c, &pc[i]));
		free(c.bytes);
	}
}

static void pc_change(void) {
	static uint8_t bytes[LARGEST];
	unsigned i = any(NAMES), kind = any(8);
	struct content *m = &pc[i];
	FIL f;
	UINT n;
	f_mkdir("Music");
	f_mkdir("Music/a longer folder");
	f_mkdir("fw89var");
	if (kind == 0 && m->bytes) {
		assert(f_unlink(name_of(i) + 6) == FR_OK);
		set(m, NULL, 0);
		return;
	}
	if (kind == 1 && m->bytes) {
		unsigned to = any(NAMES);
		if (pc[to].bytes)
			return;
		assert(f_rename(name_of(i) + 6, name_of(to) + 6) == FR_OK);
		pc[to] = *m;
		*m = (struct content){0};
		return;
	}
	unsigned size = any(any(3) ? 4000 : LARGEST), at = kind < 5 || !m->bytes ? 0 : any(m->size + 1);
	size = size > LARGEST - at ? LARGEST - at : size;
	for (unsigned k = 0; k < size; k++)
		bytes[k] = (uint8_t)any(256);
	assert(f_open(&f, name_of(i) + 6, (at ? FA_OPEN_EXISTING : FA_CREATE_ALWAYS) | FA_WRITE) == FR_OK);
	assert(f_lseek(&f, at) == FR_OK && f_write(&f, bytes, size, &n) == FR_OK && n == size);
	assert(f_close(&f) == FR_OK);
	if (!at)
		set(m, bytes, size);
	else {
		m->bytes = realloc(m->bytes, LARGEST);
		memcpy(m->bytes + at, bytes, size);
		m->size = at + size > m->size ? at + size : m->size;
	}
}

static bool aside(unsigned i, const struct content *want, bool remove) {
	bool found = false;
	for (unsigned n = 1; n < 30; n++) {
		char name[100], number[8] = "";
		if (n > 1)
			snprintf(number, sizeof(number), " %u", n);
		snprintf(name, sizeof(name), "%.*s (phone%s).bin", (int)strlen(name_of(i)) - 4, name_of(i), number);
		struct content c = load(name);
		if (c.bytes && equal(&c, want))
			found = true;
		if (c.bytes && remove && !(i == LOG && log_fd >= 0)) {
			phone = true;
			assert(!unlink(name));
			phone = false;
		}
		free(c.bytes);
	}
	return found;
}

/* FatFs writes below the SCSI commands, which note that there is something to save. */
static void dirty(void) {
	uint8_t sector[512];
	assert(f_mount(NULL, "", 0) == FR_OK);
	assert(disk.transfer(disk.ctx, false, 0, 1, sector) && disk.transfer(disk.ctx, true, 0, 1, sector));
}

static void save(void) {
	bool moved_log = false;
	dirty();
	saving = true;
	/* A file the phone has open for writing stays, written to or not. */
	bool in_use = log_fd >= 0;
	usb_work.step = step;
	assert(disk.sync(disk.ctx) && !disk.dirty(disk.ctx));
	usb_work.step = NULL;
	saving = false;
	saves++;
	for (unsigned i = 0; i < NAMES; i++) {
		struct content now = load(name_of(i));
		bool changed = !equal(&base[i], &pc[i]);
		touched[i] |= changed && i == LOG && in_use;
		if (!changed && !equal(&now, &own[i]) && equal(&now, &pc[i]))
			changed = true; /* rewritten as it was */
		if (!changed) {
			assert(equal(&now, &own[i]));
		} else if (!pc[i].bytes) {
			if (touched[i])
				assert(equal(&now, &own[i]));
			else
				assert(!now.bytes);
		} else if (!touched[i] || !own[i].bytes) {
			assert(equal(&now, &pc[i]));
			touched[i] = false;
		} else if (phones(i)) {
			assert(equal(&now, &own[i]));
		} else {
			assert(equal(&now, &pc[i]) && aside(i, &own[i], false));
			kept++;
			touched[i] = false;
			moved_log |= i == LOG;
		}
		if (!equal(&now, &own[i]))
			set(&own[i], now.bytes, now.size);
		set(&base[i], pc[i].bytes, pc[i].size);
		free(now.bytes);
	}
	if (moved_log && log_fd >= 0) {
		phone = true;
		assert(write(log_fd, "moved", 5) == 5 && !close(log_fd));
		phone = false;
		log_fd = -1;
	}
	for (unsigned i = 0; i < NAMES; i++)
		aside(i, &own[i], true);
}

static void connect(void) {
	disk = (struct usb_disk){.label = "data"};
	memset(touched, 0, sizeof(touched));
	usb_files_open(&disk, "/data", poll, NULL);
	assert(disk.sectors && f_mount(&host, "", 1) == FR_OK);
	/* What changed while the files were listed is in the view in either state, but whole. */
	for (unsigned i = 0; i < NAMES; i++) {
		struct content c = view(i);
		set(&pc[i], c.bytes, c.size);
		set(&base[i], c.bytes, c.size);
		free(c.bytes);
	}
}

static void disconnect(void) {
	f_mount(NULL, "", 0);
	disk.release(disk.ctx);
	DIR *d = opendir("/data");
	for (struct dirent *e; (e = readdir(d));)
		assert(strncmp(e->d_name, ".fw89-", 6));
	closedir(d);
}

static void write_phone(const char *name, const char *text) {
	phone = true;
	int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	assert(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text) && !close(fd));
	phone = false;
}

static void write_pc(const char *name, const char *text) {
	FIL f;
	UINT n;
	assert(f_open(&f, name, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK);
	assert(f_write(&f, text, strlen(text), &n) == FR_OK && f_close(&f) == FR_OK);
}

static void is(const char *name, const char *text) {
	struct content c = load(name);
	assert(!c.bytes == !text && (!text || (c.size == strlen(text) && !memcmp(c.bytes, text, c.size))));
	free(c.bytes);
}

static void do_save(void) {
	dirty();
	assert(disk.sync(disk.ctx) && f_mount(&host, "", 1) == FR_OK);
}

static void cases(void) {
	volume_mount(true);
	write_phone("/data/a.txt", "a");
	static char letters[3001];
	write_phone("/data/long.txt", memset(letters, 'a', 3000));
	write_phone("/data/b.txt", "b");
	write_phone("/data/c.txt", "c");
	assert(!mkdir("/data/Old", 0777));
	write_phone("/data/Old/inside.txt", "inside");
	disk = (struct usb_disk){.label = "data"};
	usb_files_open(&disk, "/data", poll, NULL);
	assert(disk.writable && f_mount(&host, "", 1) == FR_OK);
	phone = true;
	/* A folder of the PC's keeps its name; an empty one can go. */
	assert(rename("/data/Old", "/data/New") < 0 && errno == EBUSY);
	assert(!unlink("/data/Old/inside.txt") && !rmdir("/data/Old"));
	/* The same name for a folder on one side and a file on the other. */
	assert(!mkdir("/data/both", 0777) && !mkdir("/data/both/sub", 0777));
	phone = false;
	write_phone("/data/both/sub/deep.txt", "deep");
	write_phone("/data/dir", "a file");
	write_pc("both", "PC");
	assert(f_mkdir("dir") == FR_OK);
	write_pc("dir/x.txt", "x");
	write_pc("Old/again.txt", "again");
	/* Renamed by the phone, changed by the PC, and the other way round. */
	phone = true;
	assert(!rename("/data/a.txt", "/data/moved.txt"));
	assert(!rename("/data/B.TXT", "/data/b.TxT"));
	phone = false;
	write_pc("a.txt", "from the PC");
	write_phone("/data/c.txt", "phone's c");
	assert(f_rename("c.txt", "d.txt") == FR_OK && f_rename("b.txt", "B.txt") == FR_OK);
	/* A new file the phone still writes to. */
	phone = true;
	int fd = open("/data/open.txt", O_WRONLY | O_CREAT, 0666);
	assert(fd >= 0 && write(fd, "one", 3) == 3);
	phone = false;
	write_pc("open.txt", "PC's");
	/* The PC is reading a file as the phone changes it. */
	char part[8];
	FIL f;
	UINT n;
	static char text[3001];
	assert(f_open(&f, "long.txt", FA_READ) == FR_OK && f_read(&f, part, 4, &n) == FR_OK);
	phone = true;
	int in_place = open("/data/long.txt", O_RDWR);
	assert(lseek(in_place, 2000, SEEK_SET) == 2000 && write(in_place, "XXXX", 4) == 4 && !close(in_place));
	phone = false;
	assert(f_lseek(&f, 2000) == FR_OK && f_read(&f, part, 4, &n) == FR_OK && f_close(&f) == FR_OK);
	assert(!memcmp(part, "aaaa", 4));
	memset(text, 'a', 3000);
	memcpy(text + 2000, "XXXX", 4);
	is("/data/long.txt", text);
	unsigned conflicts = usb_work.conflicts;
	do_save();
	assert(usb_work.conflicts == conflicts + 3);
	phone = true;
	assert(write(fd, "two", 3) == 3 && !close(fd));
	phone = false;
	is("/data/open.txt", "PC's");
	is("/data/open (phone).txt", "onetwo");
	is("/data/both", "PC");
	is("/data/both (phone)/sub/deep.txt", "deep");
	is("/data/dir (phone)", "a file");
	is("/data/dir/x.txt", "x");
	is("/data/Old/again.txt", "again");
	is("/data/Old/inside.txt", NULL);
	is("/data/a.txt", "from the PC");
	is("/data/moved.txt", "a");
	is("/data/b.txt", "b");
	is("/data/c.txt", "phone's c");
	is("/data/d.txt", "c");
	/* A folder the PC deletes stays for what the phone has put into it. */
	write_phone("/data/Old/phone.txt", "phone");
	assert(f_unlink("Old/again.txt") == FR_OK);
	FRESULT r = f_unlink("Old/inside.txt");
	assert(r == FR_OK && f_unlink("Old") == FR_OK);
	do_save();
	is("/data/Old/phone.txt", "phone");
	is("/data/Old/again.txt", NULL);
	/* Then its name for a file. */
	write_pc("Old", "file");
	do_save();
	is("/data/Old", "file");
	is("/data/Old (phone)/phone.txt", "phone");
	/* An open file the phone hasn't changed yet. */
	phone = true;
	fd = open("/data/d.txt", O_RDWR);
	assert(fd >= 0);
	assert(unlink("/data/d.txt") < 0 && errno == EBUSY);
	phone = false;
	write_pc("d.txt", "PC's d");
	do_save();
	phone = true;
	assert(write(fd, "C", 1) == 1 && !close(fd));
	phone = false;
	is("/data/d.txt", "PC's d");
	is("/data/d (phone).txt", "C");
	disconnect();
	volume_mount(false);
}

int main(int argc, char *argv[]) {
	unsigned sessions = argc > 1 ? (unsigned)atoi(argv[1]) : 100;
	if (argc > 2)
		seed = (uint32_t)strtoul(argv[2], NULL, 0);
	cases();
	volume_mount(true);
	fuzz = true;
	for (unsigned s = 0; s < sessions; s++) {
		for (unsigned k = any(6); k; k--)
			phone_change();
		if (log_fd >= 0) {
			phone = true;
			assert(!close(log_fd));
			phone = false;
			log_fd = -1;
		}
		connect();
		for (unsigned round = any(4); round; round--) {
			for (unsigned k = any(25); k; k--) {
				if (any(2))
					phone_change();
				else
					pc_change();
			}
			view_checks();
			phone_checks();
			save();
			assert(f_mount(&host, "", 1) == FR_OK);
			view_checks();
			phone_checks();
		}
		disconnect();
		phone_checks();
		if (log_fd >= 0) {
			phone = true;
			assert(!close(log_fd));
			phone = false;
			log_fd = -1;
		}
		volume_mount(false);
		phone_checks();
	}
	printf("%u saves, %u changes by the phone, %u refused, %u files kept twice\n", saves, phone_ops,
	       busy_ops, kept);
	assert(sessions < 100 || (kept > 20 && saves > 100 && busy_ops * 20 < phone_ops));
	return 0;
}
