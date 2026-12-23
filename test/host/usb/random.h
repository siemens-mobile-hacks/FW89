/* SPDX-License-Identifier: MIT */
/* A host changes files at random. A model has what must be on the volume after each save. */
#define NAMES 24
#define LARGEST 150000

static struct model {
	uint8_t *bytes; /* NULL: no such file */
	unsigned size;
} model[NAMES];
static uint64_t seen[200000]; /* hashes of every state a file was in */
static unsigned seen_count;

static unsigned any(unsigned n) {
	static uint32_t x = 2463534242u;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return x % n;
}

static uint64_t hash(const uint8_t *p, unsigned n) {
	uint64_t h = 14695981039346656037u ^ n;
	while (n--)
		h = (h ^ *p++) * 1099511628211u;
	return h;
}

static void remember(const struct model *m) {
	assert(seen_count < 200000);
	seen[seen_count++] = hash(m->bytes, m->size);
}

static const char *name_of(unsigned i, bool volume) {
	static char out[80];
	static const char *const parents[] = {"", "Music/", "Music/a longer folder name/"};
	snprintf(out, sizeof(out), "%s%sfile number %u.bin", volume ? "data/" : "", parents[i % 3], i);
	return out;
}

/* False when the disk refused something. */
static bool change(void) {
	struct model *m = &model[any(NAMES)];
	unsigned i = m - model, kind = any(10);
	FIL f;
	UINT n;
	if (m->bytes && kind == 0) {
		free(m->bytes);
		*m = (struct model){0};
		return f_unlink(name_of(i, false)) == FR_OK;
	}
	if (m->bytes && kind == 1) {
		struct model *to = &model[any(NAMES)];
		if (to->bytes)
			return true;
		char from[80];
		strcpy(from, name_of(i, false));
		*to = *m;
		*m = (struct model){0};
		return f_rename(from, name_of(to - model, false)) == FR_OK;
	}
	if (!m->bytes)
		m->bytes = calloc(1, LARGEST);
	bool ok = f_open(&f, name_of(i, false), FA_OPEN_ALWAYS | FA_WRITE) == FR_OK;
	if (kind == 2)
		m->size = 0;
	else if (kind == 3)
		m->size = any(m->size + 1);
	ok = ok && f_lseek(&f, m->size) == FR_OK && f_truncate(&f) == FR_OK;
	unsigned at = kind < 6 ? m->size : any(m->size + 1), size = any(kind == 9 ? LARGEST : 5000);
	if (size > LARGEST - at)
		size = LARGEST - at;
	for (unsigned k = 0; k < size; k++)
		m->bytes[at + k] = any(256);
	if (at + size > m->size)
		m->size = at + size;
	/* As a PC, which writes the new size even if data is refused. */
	ok = ok && f_lseek(&f, m->size) == FR_OK && f_sync(&f) == FR_OK;
	ok = ok && f_lseek(&f, at) == FR_OK && f_write(&f, m->bytes + at, size, &n) == FR_OK && n == size;
	ok = f_close(&f) == FR_OK && ok;
	remember(m);
	return ok;
}

static void compare(void) {
	static uint8_t bytes[LARGEST + 1];
	for (unsigned i = 0; i < NAMES; i++) {
		FILE *f = fopen(name_of(i, true), "rb");
		assert(!f == !model[i].bytes);
		if (!f)
			continue;
		assert(fread(bytes, 1, sizeof(bytes), f) == model[i].size && !fclose(f));
		assert(!memcmp(bytes, model[i].bytes, model[i].size));
	}
}

static void compare_view(void) {
	static uint8_t bytes[LARGEST + 1];
	for (unsigned i = 0; i < NAMES; i++) {
		FIL f;
		UINT n;
		if (!model[i].bytes)
			continue;
		assert(f_open(&f, name_of(i, false), FA_READ) == FR_OK);
		assert(f_read(&f, bytes, sizeof(bytes), &n) == FR_OK && n == model[i].size && f_close(&f) == FR_OK);
		assert(!memcmp(bytes, model[i].bytes, n));
	}
}

/* The model takes what is on the volume, each file a state it once was in. */
static void survivors(void) {
	for (unsigned i = 0; i < NAMES; i++) {
		struct model *m = &model[i];
		FILE *f = fopen(name_of(i, true), "rb");
		if (!f) {
			free(m->bytes);
			*m = (struct model){0};
			continue;
		}
		if (!m->bytes)
			m->bytes = calloc(1, LARGEST);
		m->size = fread(m->bytes, 1, LARGEST, f);
		assert(!fclose(f));
		uint64_t h = hash(m->bytes, m->size);
		unsigned k = 0;
		while (k < seen_count && seen[k] != h)
			k++;
		assert(k < seen_count);
	}
}

static void random_files(unsigned sessions, unsigned refuse) {
	FATFS host;
	blocks = 27 * 1024;
	assert(!mkdir("data", 0700) && !mkdir("data/Music", 0700));
	assert(!mkdir("data/Music/a longer folder name", 0700));
	for (unsigned s = 0; s < sessions; s++) {
		struct usb_disk disk = {.label = "data"};
		usb_files_open(&disk, "data", poll, &disk);
		assert(disk.writable && f_mount(&host, "", 1) == FR_OK);
		refusals = refuse;
		bool ok = true;
		for (unsigned round = 0; ok && round < 6; round++) {
			for (unsigned i = any(25); ok && i; i--)
				ok = change();
			if (ok && !refuse)
				compare_view();
			ok = save(&disk) && ok;
			assert(ok || refuse);
			if (ok)
				compare();
			assert(f_mount(&host, "", 1) == FR_OK || !ok);
			if (ok && !refuse)
				compare_view();
		}
		f_mount(NULL, "", 0);
		refusals = 0;
		disk.release(disk.ctx);
		if (!ok)
			survivors();
		DIR *d = opendir("data");
		for (struct dirent *e; (e = readdir(d));)
			assert(strncmp(e->d_name, ".fw89-", 6));
		closedir(d);
	}
	for (unsigned i = 0; i < NAMES; i++) {
		if (model[i].bytes)
			assert(!unlink(name_of(i, true)));
		free(model[i].bytes);
		model[i] = (struct model){0};
	}
	assert(!rmdir("data/Music/a longer folder name") && !rmdir("data/Music") && !rmdir("data"));
}
