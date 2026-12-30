/* SPDX-License-Identifier: MIT */
/* Round-trip each supported frame header, keeping unknown data byte for byte. */
#include <assert.h>
#include "../../../apps/files/id3.c"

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
int main(int argc, char **argv) {
	assert(argc == 2);
	combined(argv[1]);
	for (unsigned v = 1; v <= 4; v++)
		roundtrip(argv[1], v);
	return 0;
}
