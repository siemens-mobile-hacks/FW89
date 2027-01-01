/* SPDX-License-Identifier: MIT */
/* Round-trip each supported frame header, keeping unknown data byte for byte. A power cut in a save,
 * and what one left of earlier firmware's. */
#include <assert.h>
#include <sys/wait.h>
#include "sdk_port.h"
#include "../../../apps/files/id3.c"

const char *sdk_port_apps_dir(void) {
	return "/none";
}
const char *sdk_port_card_apps_dir(void) {
	return NULL;
}
bool sdk_port_card_is_mounted(void) {
	return false;
}
/* A process that ends after a number of steps on the disk, as at a power cut. */
static int steps = -1;
static void step(void) {
	if (steps >= 0 && !steps--)
		_exit(0);
}
int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to) {
	step();
	return __real_rename(from, to);
}
int __real_unlink(const char *path);
int __wrap_unlink(const char *path);
int __wrap_unlink(const char *path) {
	step();
	return __real_unlink(path);
}
int __real_fsync(int fd);
int __wrap_fsync(int fd);
int __wrap_fsync(int fd) {
	step();
	return __real_fsync(fd);
}

bool fop_stopped(const fop *op) {
	return op != NULL;
}
static void roundtrip(const char *path, unsigned version) {
	struct tags t = {0};
	strcpy(t.path, path);
	uint8_t audio[8200];
	memset(audio, 0x5a, sizeof(audio));
	audio[0] = 0xff;
	audio[1] = 0xfb;
	int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
	assert(fd >= 0);
	assert(write(fd, audio, sizeof(audio)) == (ssize_t)sizeof(audio));
	assert(inspect(fd, &t));
	close(fd);
	t.version = version;
	if (version == 1) {
		memcpy(t.legacy, "TAG", 3);
		t.legacy[127] = 255;
		t.v11 = true;
		t.field = TRACK;
		assert(encode(&t, "7"));
		t.field = TITLE;
		assert(!encode(&t, "A title too long for a thirty byte field"));
	}
	assert(encode(&t, version == 1 ? "Test" : "Тест"));
	assert(!save(NULL, &t));
	memset(&t, 0, sizeof(t));
	strcpy(t.path, path);
	fd = open(path, O_RDONLY);
	assert(fd >= 0 && inspect(fd, &t));
	if (version == 1)
		assert(t.v11 && t.legacy[126] == 7 && !memcmp(t.legacy + 3, "Test", 4));
	else
		assert(t.version == version && !strcmp(t.values[TITLE], "Тест"));
	close(fd);
	if (version > 1) {
		t.field = ARTIST;
		assert(encode(&t, "Artist"));
		assert(save((fop *)&t, &t) == -ECANCELED);
		assert(!save(NULL, &t));
		memset(&t, 0, sizeof(t));
		strcpy(t.path, path);
		fd = open(path, O_RDONLY);
		assert(fd >= 0 && inspect(fd, &t));
		close(fd);
		assert(!strcmp(t.values[TITLE], "Тест") && !strcmp(t.values[ARTIST], "Artist"));
	}
	fd = open(path, O_RDONLY);
	uint8_t check[sizeof(audio)];
	assert(pread(fd, check, sizeof(check), t.tag_end) == (ssize_t)sizeof(check));
	assert(!memcmp(check, audio, sizeof(check)));
	close(fd);
	unlink(path);
}
static void combined(const char *path) {
	struct tags t = {0};
	strcpy(t.path, path);
	uint8_t body[300] = {0xff, 0xfb};
	uint8_t *tail = body + sizeof(body) - 128;
	memcpy(tail, "TAGOriginal", 11);
	memcpy(tail + 97, "123456789012345678901234567890", 30);
	int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
	assert(fd >= 0 && write(fd, body, sizeof(body)) == sizeof(body));
	assert(inspect(fd, &t) && t.v1 && !t.v11);
	close(fd);
	t.version = 4;
	assert(encode(&t, "Updated"));
	assert(!prepare_sync(&t, "Тест"));
	assert(prepare_sync(&t, "Updated"));
	t.sync = true;
	assert(!save(NULL, &t));
	memset(&t, 0, sizeof(t));
	strcpy(t.path, path);
	fd = open(path, O_RDONLY);
	assert(fd >= 0 && inspect(fd, &t));
	assert(t.version == 4 && t.v1 && !t.v11 && !strcmp(t.values[TITLE], "Updated"));
	assert(!memcmp(t.legacy + 3, "Updated", 7) && !memcmp(t.legacy + 97, tail + 97, 30));
	uint8_t check[172];
	assert(pread(fd, check, sizeof(check), t.tag_end) == sizeof(check) &&
	        !memcmp(check, body, sizeof(check)));
	close(fd);
	unlink(path);
}
static char *with(const char *path, const char *end) {
	static char names[4][FOP_PATH_MAX];
	static unsigned next;
	char *name = names[next++ % 4];
	snprintf(name, FOP_PATH_MAX, "%s%s", path, end);
	return name;
}
static size_t read_file(const char *path, uint8_t *to, size_t cap) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	size_t n = fread(to, 1, cap, f);
	fclose(f);
	return n;
}
static void write_file(const char *path, const uint8_t *data, size_t n) {
	FILE *f = fopen(path, "wb");
	assert(f && fwrite(data, 1, n, f) == n && !fclose(f));
}
static bool same_file(const char *path, const uint8_t *data, size_t n) {
	uint8_t got[9000];
	return read_file(path, got, sizeof(got)) == n && !memcmp(got, data, n);
}
/* The title's change in a song, ready to save. */
static void change(struct tags *t, const char *path, const char *title) {
	memset(t, 0, sizeof(*t));
	strcpy(t->path, path);
	int fd = open(path, O_RDONLY);
	assert(fd >= 0 && inspect(fd, t));
	close(fd);
	t->version = 4;
	t->field = TITLE;
	assert(encode(t, title));
}
/* At each step the old or the new song is whole under its name, or is once it is opened again. */
static void cut(const char *path, const uint8_t *song, size_t n) {
	uint8_t new[9000];
	struct tags t;
	write_file(path, song, n);
	change(&t, path, "New");
	assert(!save(NULL, &t));
	size_t m = read_file(path, new, sizeof(new));
	assert(m > n);
	unsigned old_ones = 0, new_ones = 0;
	for (int at = 0; at < 8; at++) {
		write_file(path, song, n);
		pid_t child = fork();
		assert(child >= 0);
		if (!child) {
			change(&t, path, "New");
			steps = at;
			assert(!save(NULL, &t));
			_exit(0);
		}
		int status;
		assert(waitpid(child, &status, 0) == child && !status);
		int fd = fw89_file_open_read(path);
		assert(fd >= 0);
		close(fd);
		bool was = same_file(path, song, n);
		old_ones += was;
		new_ones += !was;
		assert(was || same_file(path, new, m));
		/* And the tag can be changed afterwards. */
		change(&t, path, "Next");
		assert(!save(NULL, &t) && access(with(path, ".~fw"), F_OK) && access(with(path, ".~fw.tmp"), F_OK));
	}
	assert(old_ones && new_ones);
	unlink(path);
}
/* "<song>.new" and "<song>.bak" of earlier firmware, and files of the user's with such names. */
static void leftovers(const char *path, const uint8_t *song, size_t n) {
	uint8_t new[9000];
	struct tags t;
	char *bak = with(path, ".bak"), *copy = with(path, ".new");
	write_file(path, song, n);
	change(&t, path, "New");
	assert(!save(NULL, &t));
	size_t m = read_file(path, new, sizeof(new));

	/* Cut in the copy: it goes with the next save. */
	const size_t cuts[] = {0, 10, 20, m / 2, m};
	for (unsigned i = 0; i < 5; i++) {
		write_file(path, song, n);
		write_file(copy, new, cuts[i]);
		change(&t, path, "New");
		assert(!save(NULL, &t) && access(copy, F_OK) && same_file(path, new, m));
	}
	/* Another file with that name, and a backup, are the user's. */
	uint8_t other[3000];
	memset(other, 'o', sizeof(other));
	write_file(path, song, n);
	write_file(copy, other, sizeof(other));
	write_file(bak, song, n);
	change(&t, path, "New");
	assert(!save(NULL, &t) && same_file(copy, other, sizeof(other)) && same_file(bak, song, n));
	assert(!files_tags_interrupted(bak));
	/* Longer than the song that is there: it may be the only whole one. */
	write_file(path, song, n / 2);
	write_file(copy, new, m);
	change(&t, path, "New");
	assert(!save(NULL, &t) && same_file(copy, new, m));

	/* Cut between the two renames: the song comes back, and the copy goes. */
	assert(!unlink(path));
	write_file(copy, new, m);
	char *found = files_tags_interrupted(bak);
	assert(found && !strcmp(found, path));
	free(found);
	assert(files_tags_put_back(path) && same_file(path, song, n) && access(copy, F_OK) && access(bak, F_OK));
	assert(!files_tags_put_back(path));
	/* A song that the user renamed stays so, alone or beside another file. */
	assert(!rename(path, bak));
	assert(!files_tags_interrupted(bak) && !files_tags_put_back(path) && access(path, F_OK));
	write_file(copy, other, sizeof(other));
	assert(!files_tags_interrupted(bak) && !files_tags_put_back(path) && access(path, F_OK));
	assert(same_file(copy, other, sizeof(other)) && same_file(bak, song, n));
	unlink(bak);
	unlink(copy);
}
int main(int argc, char **argv) {
	assert(argc == 2);
	uint8_t song[8200];
	for (size_t i = 0; i < sizeof(song); i++)
		song[i] = (uint8_t)(i * 7 + i / 256);
	song[0] = 0xff;
	song[1] = 0xfb;
	cut(argv[1], song, sizeof(song));
	leftovers(argv[1], song, sizeof(song));
	combined(argv[1]);
	for (unsigned v = 1; v <= 4; v++)
		roundtrip(argv[1], v);
	return 0;
}
