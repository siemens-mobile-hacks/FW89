/* SPDX-License-Identifier: MIT */
/*
 * lib/appstore's test harness (test/host/tools/test_appstore.py). An apps area in a file, worked
 * on by commands:
 *
 *   storerun [--core-id N] [--core VERSION] [--cut N] [--late] [--no-blank] [--relink]
 *            [--readonly K] [--head N] [--fixed] [--app-abi N] [--files DIR] [--room N] [--fail N]
 *            IMAGE COMMAND [, COMMAND]... | @FILE
 *     install FILE.elf [BUNDLE] | res BUNDLE [NAME=FILE...] | uninstall NAME | list | relink
 *     | compact | replacing BUNDLE... | space | needs NAME | run NAME [ARGS...] | title NAME | users NAME[.pkg89]
 *     | uninstall-users NAME[.pkg89] | open NAME | call NAME [ARGS...] (its main, while open)
 *     | reset NAME | held NAME | close NAME | data NAME (its variables' checksum)
 *     | scribble NAME (over them) | ram COMMAND | managed (later installs are the factory's)
 *     | bundles (remembers those there) | gone (those of them that are) | fail N
 *     | over FILE.bin[@N] | over BUNDLE:FILE[@N]
 *     | plan SDK [-IMPORT] [FILE.bin | BUNDLE:FILE]... | apply
 *
 * "plan": a system update to firmware with SDK and without IMPORT, with these modules and packages'
 * files (of 4N bytes). With the core's own SDK the firmware stays. "apply" installs it, as
 * sdk/src/release.c does.
 *
 * "over": a single package's module or file while it arrives, over the old version; with @N the
 * connection breaks after N bytes.
 *
 * "fail N": the write after N more ones does nothing and returns an error, once; --fail N from the
 * mount on.
 *
 * "ram" does COMMAND in a store in memory, whose modules may use the area's libraries: it starts
 * empty and ends with the program. Its blocks are checked: none leaks, none is freed twice.
 *
 * The area is two spans (256 KiB and 128 KiB, 64 KiB blocks), mounted at each start. Built for
 * the phone's CPU and run under qemu-arm with newlib's semihosting, the area, the data window and
 * the hot window are executable arenas at their own addresses, and "run" opens a module and calls
 * its main(argc, argv): "exit N". The core is a few newlib functions and the test functions of
 * test/arm/elfload; --core-id 2 is a core update that moves core_value and core_add. With --fixed
 * the store isn't told of it, as on the phone (APPSTORE_CORE): it has to see what moved. --app-abi
 * N: the core takes struct fw89_app_definition's version N alone. --head N: the
 * first span starts N bytes later (whole blocks), as when a larger image takes the area's head on
 * the EL71 (image_into_apps); writes below it are an error.
 *
 * Built for the host (STORERUN_HOST) with ASan, imports resolve to made-up addresses and nothing
 * runs. --cut N is a power cut: the store's write after N complete ones is half done, the image
 * is saved as the flash would be, and the program exits 77. A cut erase leaves half a block of old
 * bytes, with --late none: it reads all FF. The image's file then ends with a byte per block, 1 for
 * a block whose last erase was cut: programming it is an error, and the chip's blank check (none
 * with --no-blank, as on the S75) finds it not erased. Programming that would set a bit is
 * an error (NOR clears bits only), and so is a program the EL71's chip refuses (program regions,
 * doc/hw/nor-flash.md fact 16), split as hal_cfi_program splits it: at its 1 KiB write buffer,
 * a range that already holds data in single words. A region's mode is read from its contents:
 * B-half data, object mode; A-half data only, control mode.
 *
 * --files DIR: the store has its files there for a relink without room for a second copy, of N bytes
 * together at most with --room. Writing or removing one counts as a write for --cut: half a
 * temporary file is left, or with --late the whole step done.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "appstore/release.h"

#define FLASH_SIZE 0x60000u
#define DATA_SIZE  0x20000u
#define HOT_SIZE   0x10000u
#define BLOCK      0x10000u
#define RAM_SIZE   0x60000u
#define PAGE       4096u

#ifdef STORERUN_HOST
static uint8_t flash_mem[FLASH_SIZE], data_mem[DATA_SIZE], hot_mem[HOT_SIZE], ram_mem[RAM_SIZE];
#define FLASH_BASE 0x08000000u
#define DATA_BASE  0x09000000u
#define HOT_BASE   0x09800000u
#define RAM_BASE   0x0A000000u
#else
__asm__(".section .store_arena, \"awx\", %nobits\n"
        ".align 16\n"
        "flash_mem: .space 0x60000\n"
        "data_mem: .space 0x20000\n"
        "hot_mem: .space 0x10000\n"
        "ram_mem: .space 0x60000\n"
        ".previous");
extern uint8_t flash_mem[], data_mem[], hot_mem[], ram_mem[];
#define FLASH_BASE ((uint32_t)(uintptr_t)flash_mem)
#define DATA_BASE  ((uint32_t)(uintptr_t)data_mem)
#define HOT_BASE   ((uint32_t)(uintptr_t)hot_mem)
#define RAM_BASE   ((uint32_t)(uintptr_t)ram_mem)
#endif

static const char *image;
static long cut = -1;
static bool late;                      /* --late */
static uint8_t weak[FLASH_SIZE / BLOCK]; /* blocks whose erase was cut */
static int readonly_span = -1; /* --readonly: writes there are an error */
static uint32_t head;          /* --head */
static long writes;
static long fail_in = -1; /* "fail" */
static const char *files; /* --files */
static size_t file_room = SIZE_MAX;
static uint32_t core_id = 1;
static const char *core_version = "0.44";
static struct elfload_abi abi[] = {{"fw89_app_definition", 1, 1}};

static void save(void) {
	FILE *f = fopen(image, "wb");
	if (!f || fwrite(flash_mem, 1, FLASH_SIZE, f) != FLASH_SIZE) {
		printf("error: cannot write %s\n", image);
		exit(2);
	}
	if (memchr(weak, 1, sizeof(weak)))
		fwrite(weak, 1, sizeof(weak), f);
	fclose(f);
}

static void power_cut(void) {
	save();
	printf("cut after %ld writes\n", writes);
	exit(77);
}

static uint8_t *ptr(uint32_t addr) {
	return flash_mem + (addr - FLASH_BASE);
}

static const uint8_t *map(void *ctx, uint32_t addr) {
	(void)ctx;
	return ptr(addr);
}

#define REGION 1024u

static bool b_half(uint32_t addr) {
	return addr & 16u;
}

/* The program region rules for one buffer of hal_cfi_program: [addr, addr + n) in one region. */
static void m18_check(uint32_t addr, const uint8_t *src, size_t n) {
	uint32_t region = addr & ~(REGION - 1u);
	const uint8_t *r = ptr(region);
	bool object = false, used = false, holds = false;
	for (uint32_t i = 0; i < REGION; i++) {
		used |= r[i] != 0xFF;
		object |= r[i] != 0xFF && b_half(region + i);
	}
	for (size_t i = 0; i < n; i++)
		holds |= ptr(addr)[i] != 0xFF;
	const char *why = NULL;
	if (object)
		why = "a program into an object-mode region";
	for (size_t i = 0; !why && i < n; i++) {
		if (src[i] == 0xFF || !b_half(addr + (uint32_t)i))
			continue;
		why = holds  ? "B-half data in a single-word program"
		    : used   ? "B-half data into a region already programmed"
		    : addr != region ? "an object-mode program not starting on its region"
		                     : NULL;
		break;
	}
	if (why) {
		printf("error: %s at %08lx+%lu (EL71 program regions)\n", why, (unsigned long)addr,
		        (unsigned long)n);
		exit(3);
	}
}

/* env.progress and env.step over one install: the work done never goes back or passes what is
 * expected, and the steps come in order. */
static struct progress {
	unsigned calls;
	struct appstore_work w;
	bool bad;
	int step;
	char steps[8];
} g_progress;

static void progress(void *ctx, const struct appstore_work *w) {
	(void)ctx;
	g_progress.bad |= w->erased < g_progress.w.erased || w->programmed < g_progress.w.programmed ||
	                  w->erased > w->erases || w->programmed > w->bytes;
	g_progress.calls++;
	g_progress.w = *w;
}

static void on_step(void *ctx, int st) {
	(void)ctx;
	g_progress.bad |= st <= g_progress.step;
	g_progress.step = st;
	size_t n = strlen(g_progress.steps);
	if (n + 1 < sizeof(g_progress.steps))
		g_progress.steps[n] = (char)('0' + st);
}

static int program(void *ctx, uint32_t addr, const void *src, size_t len) {
	(void)ctx;
	if (addr < FLASH_BASE || addr - FLASH_BASE + len > FLASH_SIZE || (addr | len) & 3) {
		printf("error: program %08lx+%lu outside the area\n", (unsigned long)addr, (unsigned long)len);
		exit(3);
	}
	if (fail_in >= 0 && !fail_in--)
		return -EIO;
	if (addr - FLASH_BASE < head) {
		printf("error: program %08lx under the area's start\n", (unsigned long)addr);
		exit(3);
	}
	if (readonly_span >= 0 && (addr - FLASH_BASE) / 0x40000u == (unsigned)readonly_span) {
		printf("error: program %08lx in the read-only span\n", (unsigned long)addr);
		exit(3);
	}
	if (weak[(addr - FLASH_BASE) / BLOCK]) {
		printf("error: program %08lx in a block whose erase was cut\n", (unsigned long)addr);
		exit(3);
	}
	for (size_t o = 0; o < len;) {
		size_t room = REGION - ((addr + o) & (REGION - 1u)), k = len - o < room ? len - o : room;
		m18_check(addr + (uint32_t)o, (const uint8_t *)src + o, k);
		o += k;
	}
	uint8_t *d = ptr(addr);
	const uint8_t *s = src;
	size_t n = len;
	if (writes == cut)
		n = (len / 2) & ~(size_t)3;
	for (size_t i = 0; i < n; i++) {
		if (s[i] & ~d[i]) {
			printf("error: programming sets bits at %08lx\n", (unsigned long)(addr + i));
			exit(3);
		}
		d[i] &= s[i];
	}
	if (writes++ == cut)
		power_cut();
	return 0;
}

static int erase(void *ctx, uint32_t addr) {
	(void)ctx;
	if (addr < FLASH_BASE || (addr - FLASH_BASE) % BLOCK || addr - FLASH_BASE >= FLASH_SIZE) {
		printf("error: erase at %08lx\n", (unsigned long)addr);
		exit(3);
	}
	if (addr - FLASH_BASE < head) {
		printf("error: erase %08lx under the area's start\n", (unsigned long)addr);
		exit(3);
	}
	if (readonly_span >= 0 && (addr - FLASH_BASE) / 0x40000u == (unsigned)readonly_span) {
		printf("error: erase %08lx in the read-only span\n", (unsigned long)addr);
		exit(3);
	}
	memset(ptr(addr), 0xFF, writes == cut && !late ? BLOCK / 2 : BLOCK);
	weak[(addr - FLASH_BASE) / BLOCK] = writes == cut;
	if (writes++ == cut)
		power_cut();
	return 0;
}

static int blank(void *ctx, uint32_t addr) {
	(void)ctx;
	for (uint32_t i = 0; i < BLOCK; i++)
		if (ptr(addr)[i] != 0xFF)
			return 0;
	return !weak[(addr - FLASH_BASE) / BLOCK];
}

#ifndef STORERUN_HOST
int core_value = 41, core_value_v2 = 42;

__attribute__((target("thumb"), noinline)) int core_add(int a, int b) {
	return a + b;
}

__attribute__((target("thumb"), noinline)) int core_add_v2(int a, int b) {
	return b + a;
}

__attribute__((target("arm"), noinline)) int core_mul(int a, int b) {
	return a * b;
}

int core_take_app(const void *app) {
	return app != NULL;
}

static const struct {
	const char *name;
	void *addr, *v2;
	uint64_t structs;
} core[] = {
        {"core_add", (void *)core_add, (void *)core_add_v2, 0},
        {"core_mul", (void *)core_mul, NULL, 0},
        {"core_take_app", (void *)core_take_app, NULL, 1},
        {"core_value", &core_value, &core_value_v2, 0},
        {"memcpy", (void *)memcpy, NULL, 0},
        {"printf", (void *)printf, NULL, 0},
        {"puts", (void *)puts, NULL, 0},
        {"snprintf", (void *)snprintf, NULL, 0},
        {"strlen", (void *)strlen, NULL, 0},
};
#endif

/* --- The store in memory --- */

static struct appstore ram;
static uint16_t ram_used[RAM_SIZE / PAGE]; /* a block's pages, at its first; the others' 1 */
static bool ram_sealed[RAM_SIZE / PAGE];
static uint32_t ram_limit = RAM_SIZE;

static const uint8_t *ram_map(void *ctx, uint32_t addr) {
	(void)ctx;
	return ram_mem + (addr - RAM_BASE);
}

static uint32_t grab(void *ctx, uint32_t size) {
	(void)ctx;
	unsigned n = size / PAGE, run = 0;
	if (!size || size % PAGE) {
		printf("error: grab %lu\n", (unsigned long)size);
		exit(3);
	}
	for (unsigned i = 0; i < ram_limit / PAGE; i++) {
		run = ram_used[i] ? 0 : run + 1;
		if (run < n)
			continue;
		unsigned at = i + 1 - n;
		for (unsigned k = at; k <= i; k++)
			ram_used[k] = 1, ram_sealed[k] = false;
		ram_used[at] = (uint16_t)(n + 1);
		memset(ram_mem + at * PAGE, 0x5A, size);
		return RAM_BASE + at * PAGE;
	}
	return 0;
}

static unsigned ram_block(uint32_t addr, uint32_t size) {
	unsigned at = (addr - RAM_BASE) / PAGE;
	if (addr < RAM_BASE || addr - RAM_BASE >= RAM_SIZE || ram_used[at] != size / PAGE + 1) {
		printf("error: no block %08lx+%lu\n", (unsigned long)addr, (unsigned long)size);
		exit(3);
	}
	return at;
}

static void seal(void *ctx, uint32_t addr, uint32_t size) {
	(void)ctx;
	ram_sealed[ram_block(addr, size)] = true;
}

static void drop(void *ctx, uint32_t addr, uint32_t size) {
	(void)ctx;
	unsigned at = ram_block(addr, size);
	memset(ram_mem + at * PAGE, 0xA5, size);
	memset(&ram_used[at], 0, size / PAGE * sizeof(ram_used[0]));
}

/* Every block is a finished live record's. */
static void ram_check(void) {
	unsigned blocks = 0;
	for (unsigned i = 0; i < RAM_SIZE / PAGE; i++) {
		blocks += ram_used[i] > 1;
		if (ram_used[i] > 1 && !ram_sealed[i])
			printf("error: an unfinished block is left\n"), exit(3);
	}
	if (blocks != appstore_count(&ram)) {
		printf("error: %u blocks for %u modules\n", blocks, appstore_count(&ram));
		exit(3);
	}
}

static int resolve_core(void *ctx, const char *name, int kind, struct elfload_symbol *out) {
	(void)ctx, (void)kind;
#ifdef STORERUN_HOST
	if (!strcmp(name, "gone_in_v2") && core_id == 2)
		return -ENOENT;
	out->addr = 0x00100000u + (uint32_t)strlen(name) * 4 + (core_id == 2 ? 0x100 : 0);
	out->structs = strcmp(name, "core_take_app") == 0;
	return 0;
#else
	for (size_t i = 0; i < sizeof(core) / sizeof(core[0]); i++)
		if (!strcmp(core[i].name, name)) {
			void *a = core_id == 2 && core[i].v2 ? core[i].v2 : core[i].addr;
			out->addr = (uint32_t)(uintptr_t)a;
			out->structs = core[i].structs;
			return 0;
		}
	return -ENOENT;
#endif
}

static uint8_t *window(uint32_t va) {
	if (va >= DATA_BASE && va - DATA_BASE < DATA_SIZE)
		return data_mem + (va - DATA_BASE);
	if (va >= HOT_BASE && va - HOT_BASE < HOT_SIZE)
		return hot_mem + (va - HOT_BASE);
	return NULL;
}

static int map_data(void *ctx, uint32_t va, uint32_t size, const void *init, uint32_t init_len) {
	(void)ctx;
	uint8_t *p = window(va);
	if (!p || !window(va + size - 1))
		return -ENOMEM;
	memset(p, 0, size);
	memcpy(p, init, init_len);
	printf("map data %08lx %lu\n", (unsigned long)(va - DATA_BASE), (unsigned long)size);
	return 0;
}

static void reset_data(void *ctx, uint32_t va, uint32_t size, const void *init, uint32_t init_len) {
	(void)ctx;
	uint8_t *p = window(va);
	memset(p, 0, size);
	memcpy(p, init, init_len);
	printf("reset data %08lx %lu\n", (unsigned long)(va - DATA_BASE), (unsigned long)size);
}

static void print_held(void *ctx, struct appstore *s, const struct appstore_module *m) {
	(void)ctx, (void)s;
	printf(" %s", m->name);
}

static int map_hot(void *ctx, uint32_t va, uint32_t flash, uint32_t size) {
	(void)ctx;
	uint8_t *p = window(va);
	if (!p || !window(va + size - 1))
		return -ENOMEM;
	memcpy(p, ptr(flash), size);
	return 0;
}

static void unmap(void *ctx, uint32_t va, uint32_t size) {
	(void)ctx;
	uint8_t *p = window(va);
	if (p)
		memset(p, 0xAA, size);
	printf("unmap %08lx %lu\n", (unsigned long)(va - (va >= HOT_BASE ? HOT_BASE : DATA_BASE)),
	        (unsigned long)size);
}

static bool in_use(void *ctx, const struct appstore_module *m) {
	(void)ctx;
	return m->opened > 0;
}

static const char *file_path(int file, const char *end) {
	static char path[512];
	snprintf(path, sizeof(path), "%s/%s%s", files, file == APPSTORE_FILE_WORDS ? "words" : "block", end);
	return path;
}

static void *read_file(const char *path, size_t *len) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	size_t cap = 4096, n = 0, got;
	uint8_t *buf = malloc(cap);
	while (buf && (got = fread(buf + n, 1, cap - n, f)) > 0) {
		n += got;
		if (n == cap)
			buf = realloc(buf, cap *= 2);
	}
	fclose(f);
	*len = n;
	return buf;
}

static int kept(void *ctx, int file, void **data, size_t *len) {
	(void)ctx;
	*data = read_file(file_path(file, ""), len);
	return *data ? 0 : -ENOENT;
}

static int keep(void *ctx, int file, const void *data, size_t len) {
	(void)ctx;
	size_t other = 0;
	void *there;
	kept(NULL, !file, &there, &other);
	free(there);
	if (fail_in >= 0 && !fail_in--)
		return -EIO;
	if (len && len + other > file_room)
		return -ENOSPC;
	bool done = writes != cut || late;
	if (done)
		remove(file_path(file, ""));
	if (len) {
		const char *path = file_path(file, done ? "" : ".tmp");
		size_t n = done ? len : len / 2;
		FILE *f = fopen(path, "wb");
		if (!f || fwrite(data, 1, n, f) != n || fclose(f)) {
			printf("error: cannot write %s\n", path);
			exit(2);
		}
	}
	if (writes++ == cut)
		power_cut();
	return 0;
}

static void list(const struct appstore *s) {
	for (unsigned i = 0; i < appstore_count(s); i++) {
		const struct appstore_module *m = appstore_at(s, i);
		uint32_t base = s == &ram ? RAM_BASE : FLASH_BASE;
		printf("module %s %s kind %u state %s%s%s bundle %s seq %lu at %05lx size %lu\n", m->name,
		        m->version, m->kind, appstore_state_name(m->state), m->missing[0] ? " " : "",
		        m->missing, m->bundle, (unsigned long)m->seq, (unsigned long)(m->addr - base),
		        (unsigned long)m->size);
		for (unsigned k = 0; k < m->res_count; k++) {
			const uint8_t *bytes;
			uint32_t len;
			const char *n = appstore_resource_at(s, m, k, &bytes, &len);
			printf("  file %s %lu %.*s\n", n ? n : "?", (unsigned long)len, (int)(len < 32 ? len : 32),
			        (const char *)bytes);
		}
	}
}

static unsigned sums; /* appstore_pkg_sum's calls with work to do */

static uint32_t emit_read(struct appstore *s, bool pkg, struct appstore_pkg *p,
        const struct appstore_elf *e, uint32_t off, uint8_t *buf, uint32_t len) {
	uint32_t done = 0, n = 1;
	while (pkg && n && done < len) {
		int more;
		while ((more = appstore_pkg_sum(s, p, off + done, 1000)) > 0)
			sums++;
		n = more < 0 ? 0 : appstore_pkg_read(s, p, off + done, buf + done, len - done);
		done += n;
	}
	return pkg ? done : appstore_elf_read(s, e, off, buf, len);
}

/* "emit NAME OUT": the file as /app gives it (module NAME's .elf, or package NAME's .pkg89 when
 * OUT ends in .pkg89), read in odd-sized pieces as a copy would; then again from its end
 * backwards and in pieces of random sizes at random places, which must read the same. Reading on
 * from the start never sums ahead (a copy's first byte would wait for the whole package). */
static int emit(struct appstore *s, const char *name, const char *out) {
	const struct appstore_module *m = appstore_find(s, name);
	static struct appstore_pkg p;
	struct appstore_elf e;
	sums = 0;
	size_t olen = strlen(out);
	bool pkg = olen > 6 && !strcmp(out + olen - 6, ".pkg89");
	int ret = pkg ? appstore_pkg_open(s, name, &p) : !m ? -ENOENT : appstore_elf_open(s, m, &e);
	FILE *f = ret ? NULL : fopen(out, "wb");
	uint32_t size = pkg ? p.size : e.size, off = 0;
	uint8_t *all = f ? malloc(size ? size : 1) : NULL;
	while (all && off < size) {
		uint32_t n = emit_read(s, pkg, &p, &e, off, all + off, size - off < 777 ? size - off : 777);
		if (!n || fwrite(all + off, 1, n, f) != n)
			break;
		off += n;
	}
	if (f)
		fclose(f);
	if (!ret && (off != size || sums))
		ret = -EIO;
	uint8_t buf[4096];
	/* From the end: the CRCs come before the bytes they are of. */
	if (!ret && pkg)
		ret = appstore_pkg_open(s, name, &p);
	for (uint32_t end = size; !ret && end > 0;) {
		uint32_t n = end < 333 ? end : 333;
		if (emit_read(s, pkg, &p, &e, end - n, buf, n) != n || memcmp(buf, all + end - n, n))
			ret = -EIO;
		end -= n;
	}
	uint32_t seed = 89;
	for (unsigned k = 0; !ret && size && k < 200; k++) {
		seed = seed * 1103515245u + 12345u;
		uint32_t at = (seed >> 8) % size, n = 1 + (seed >> 4) % sizeof(buf);
		if (n > size - at)
			n = size - at;
		if (emit_read(s, pkg, &p, &e, at, buf, n) != n || memcmp(buf, all + at, n))
			ret = -EIO;
	}
	free(all);
	printf("emit %d: %s %s %lu bytes\n", ret, name, pkg ? "pkg89" : "elf", (unsigned long)off);
	return ret;
}

/* --- An update --- */

static struct release update;
static struct input {
	uint8_t *data;
	size_t len, at;
} inputs[APPSTORE_MAX];

static int input_read(void *ctx, void *dst, uint32_t len) {
	struct input *in = ctx;
	if (!len)
		return in->at == in->len ? 0 : -EBADMSG;
	if (len > in->len - in->at)
		return -EBADMSG;
	memcpy(dst, in->data + in->at, len);
	in->at += len;
	return 0;
}

static int over(struct appstore *s, char *what) {
	static struct input in;
	char *cut = strchr(what, '@'), *file = strchr(what, ':');
	if (cut)
		*cut = 0;
	free(in.data);
	in.at = 0;
	in.data = read_file(file ? file + 1 : what, &in.len);
	if (!in.data)
		return -EIO;
	struct appstore_part part = {.kind = APPSTORE_RESOURCES};
	const size_t head = in.len < 32768 ? in.len : 32768;
	int ret = file ? 0 : appstore_bin_head(in.data, head, in.len, &part);
	if (ret)
		return ret;
	const uint32_t len = (uint32_t)in.len;
	if (cut)
		in.len = strtoul(cut + 1, NULL, 10);
	part.over = true;
	if (!file)
		ret = appstore_stream(s, &part, input_read, &in);
	else {
		*file = 0;
		snprintf(part.bundle, sizeof(part.bundle), "%s", what);
		ret = appstore_stream_files(
		        s, &part, 1, (const char *[]){"file"}, (uint32_t[]){len}, input_read, &in);
	}
	appstore_relink(s);
	return ret;
}

static int plan_update(struct appstore *s, int argc, char **argv) {
	static const char *const names[] = {"core_add", "core_mul", "core_take_app", "core_value",
	        "memcpy", "printf", "puts", "snprintf", "strlen", "gone_in_v2"};
	const char *without = argc > 2 && argv[2][0] == '-' ? argv[2] + 1 : "";
	memset(&update, 0, sizeof(update));
	update.sdk = argv[1];
	update.commit = "new";
	update.abi[0] = abi[0];
	update.nabi = 1;
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		struct elfload_symbol sym = {0};
		if (!strcmp(names[i], without) || resolve_core(NULL, names[i], 0, &sym))
			continue;
		update.exports[update.nexports].name = (char *)names[i];
		update.exports[update.nexports].addr = sym.addr;
		update.exports[update.nexports++].mask = sym.structs;
	}
	for (int i = *without ? 3 : 2; i < argc; i++) {
		struct release_item *item = &update.items[update.count];
		struct input *in = &inputs[update.count++];
		char *file = strchr(argv[i], ':');
		in->at = 0;
		free(in->data);
		in->data = read_file(file ? file + 1 : argv[i], &in->len);
		if (!in->data)
			return -EIO;
		if (file) {
			*file = 0;
			item->part = (struct appstore_part){
			        .kind = APPSTORE_RESOURCES, .version = "1", .meta = PAGE, .size = 2 * PAGE};
			snprintf(item->part.name, sizeof(item->part.name), "%s", argv[i]);
			snprintf(item->part.bundle, sizeof(item->part.bundle), "%s", argv[i]);
			item->part.receipt[0] = 1;
		} else if (appstore_bin_info(in->data, in->len, &item->part, NULL, NULL))
			return -ENOEXEC;
		item->part.managed = true;
		item->low = "0";
		item->high = item->deps = "-";
		item->root = item->part.bundle;
	}
	bool same = !strcmp(update.sdk, core_version) && !*without;
	return release_plan(&update, s, same ? "new" : "old", RELEASE_SYSTEM);
}

static int apply_update(struct appstore *s) {
	int ret = release_reclaim(&update, s);
	for (unsigned i = 0; !ret && i < update.count; i++) {
		struct appstore_part *p = &update.items[i].part;
		if (!update.items[i].install)
			continue;
		ret = p->kind == APPSTORE_RESOURCES
		              ? appstore_stream_files(s, p, 1, (const char *[]){"file"},
		                        (uint32_t[]){(uint32_t)inputs[i].len}, input_read, &inputs[i])
		              : appstore_stream(s, p, input_read, &inputs[i]);
	}
	return ret ? ret : release_finish(&update, s);
}

static int command(struct appstore *s, int argc, char **argv) {
	char why[160] = "";
	int ret = 0;
	const char *cmd = argc ? argv[0] : "";
	if (!strcmp(cmd, "ram") && s != &ram) {
		if (!ram.e.grab) {
			struct appstore_flash fl = {.map = ram_map};
			struct appstore_env env = s->e;
			env.data_window = DATA_BASE + DATA_SIZE / 2;
			env.data_window_size = DATA_SIZE / 2;
			env.grab = grab;
			env.seal = seal;
			env.drop = drop;
			env.outer = s;
			ret = appstore_mount(&ram, &fl, &env, false);
			printf("ram mount %d\n", ret);
		}
		ret = command(&ram, argc - 1, argv + 1);
		ram_check();
		return ret;
	}
	size_t clen = argc == 2 ? strlen(argv[1]) : 0;
	bool pkg = clen > 6 && !strcmp(argv[1] + clen - 6, ".pkg89");
	if (!strcmp(cmd, "install") && argc >= 2) {
		size_t len;
		void *elf = read_file(argv[1], &len);
		if (!elf) {
			printf("error: cannot read %s\n", argv[1]);
			return -1;
		}
		memset(&s->work, 0, sizeof(s->work));
		g_progress = (struct progress){.step = -1};
		bool binary = argc >= 3 && len >= 12 && !memcmp((uint8_t *)elf + 4, "FW89APP3", 8);
		ret = binary ? appstore_binary(s, elf, len, argv[2])
		             : appstore_install(s, elf, len, argc >= 3 ? argv[2] : NULL, why, sizeof(why));
		free(elf);
		printf("install %d: %s\n", ret, binary && ret ? s->error : why);
		printf("progress calls %u erased %lu of %lu programmed %lu of %lu steps %s%s\n",
		        g_progress.calls, (unsigned long)g_progress.w.erased,
		        (unsigned long)g_progress.w.erases, (unsigned long)g_progress.w.programmed,
		        (unsigned long)g_progress.w.bytes, g_progress.steps,
		        g_progress.bad ? " went back" : "");
	} else if (!strcmp(cmd, "res") && argc >= 2) {
		unsigned n = (unsigned)argc - 2;
		const char *names[8] = {0};
		const void *data[8] = {0};
		uint32_t lens[8] = {0};
		for (unsigned i = 0; i < n && i < 8; i++) {
			char *eq = strchr(argv[2 + i], '=');
			size_t len = 0;
			if (!eq)
				return -1;
			*eq = 0;
			names[i] = argv[2 + i];
			data[i] = read_file(eq + 1, &len);
			lens[i] = (uint32_t)len;
		}
		ret = appstore_install_resources(s, argv[1], n, names, data, lens, why, sizeof(why));
		for (unsigned i = 0; i < n && i < 8; i++)
			free((void *)data[i]);
		printf("res %d: %s\n", ret, why);
	} else if (!strcmp(cmd, "uninstall") && argc == 2) {
		ret = appstore_uninstall(s, argv[1], why, sizeof(why));
		printf("uninstall %d: %s\n", ret, why);
	} else if (!strcmp(cmd, "uninstall-package") && argc == 2) {
		ret = appstore_uninstall_package(s, argv[1], why, sizeof(why));
		printf("uninstall-package %d: %s\n", ret, why);
	} else if (!strcmp(cmd, "users") && argc == 2) {
		const struct appstore_module *m[16];
		if (pkg)
			argv[1][clen - 6] = 0;
		unsigned n = appstore_users(s, argv[1], pkg, m, 16);
		printf("users %u:", n);
		for (unsigned i = 0; i < n && i < 16; i++)
			printf(" %s", m[i]->name);
		printf("\n");
	} else if (!strcmp(cmd, "uninstall-users") && argc == 2) {
		if (pkg)
			argv[1][clen - 6] = 0;
		ret = appstore_uninstall_users(s, argv[1], pkg, why, sizeof(why));
		printf("uninstall-users %d: %s\n", ret, why);
	} else if (!strcmp(cmd, "managed")) {
		s->e.managed = true;
	} else if (!strcmp(cmd, "fail") && argc == 2) {
		fail_in = atol(argv[1]);
	} else if (!strcmp(cmd, "bundles") || !strcmp(cmd, "gone")) {
		static char names[APPSTORE_MAX][APPSTORE_NAME_MAX + 1];
		static unsigned n;
		n = *cmd == 'b' ? release_bundles(s, names) : release_gone(s, names, n);
		printf("%s:", cmd);
		for (unsigned i = 0; i < n; i++)
			printf(" %s", names[i]);
		printf("\n");
	} else if (!strcmp(cmd, "plan") && argc >= 2) {
		ret = plan_update(s, argc, argv);
		printf("plan %d:", ret);
		for (unsigned i = 0; !ret && i < update.count; i++)
			if (update.items[i].install)
				printf(" +%s%s", update.items[i].part.name,
				        update.items[i].part.kind == APPSTORE_RESOURCES ? "/" : "");
		for (unsigned i = 0; !ret && i < s->n; i++)
			if (update.remove[i])
				printf(" -%s%s", s->rec[i].name, s->rec[i].kind == APPSTORE_RESOURCES ? "/" : "");
		printf("%s%s%s\n", !ret && update.reclaim ? " first" : "",
		        *update.blocked ? " blocked by " : "", update.blocked);
	} else if (!strcmp(cmd, "over") && argc == 2) {
		ret = over(s, argv[1]);
		printf("over %d: %s\n", ret, ret ? s->error : "");
	} else if (!strcmp(cmd, "apply")) {
		ret = apply_update(s);
		printf("apply %d\n", ret);
	} else if (!strcmp(cmd, "limit") && argc == 2) {
		ram_limit = (uint32_t)strtoul(argv[1], NULL, 0);
	} else if (!strcmp(cmd, "open") && argc == 2) {
		const struct appstore_module *m = appstore_find(s, argv[1]);
		ret = m ? appstore_open(s, m) : -ENOENT;
		printf("open %d\n", ret);
	} else if (!strcmp(cmd, "close") && argc == 2) {
		const struct appstore_module *m = appstore_find(s, argv[1]);
		if (m)
			appstore_close(s, m);
	} else if ((!strcmp(cmd, "data") || !strcmp(cmd, "scribble")) && argc == 2) {
		const struct appstore_module *m = appstore_find(s, argv[1]);
		uint8_t *p = m && m->opened && m->data_size ? window(m->data_va) : NULL;
		uint32_t sum = 5381;
		for (uint32_t i = 0; p && i < m->data_size; i++) {
			if (*cmd == 's')
				p[i] = 0x5A;
			sum = sum * 33 + p[i];
		}
		printf("%s %s %08lx\n", cmd, argv[1], p ? (unsigned long)sum : 0ul);
	} else if (!strcmp(cmd, "reset") && argc == 2) {
		const struct appstore_module *m = appstore_find(s, argv[1]);
		if (m)
			appstore_reset(s, m);
	} else if (!strcmp(cmd, "held") && argc == 2) {
		const struct appstore_module *m = appstore_find(s, argv[1]);
		printf("held:");
		if (m)
			appstore_held(s, m, print_held, NULL);
		printf("\n");
	} else if (!strcmp(cmd, "call") && argc >= 2) {
		const struct appstore_module *m = appstore_find(s, argv[1]);
		if (!m || !m->opened) {
			printf("error: %s is not open\n", argv[1]);
			return -1;
		}
#ifndef STORERUN_HOST
		printf("exit %d\n", ((int (*)(int, char **))(uintptr_t)m->entry)(argc - 1, argv + 1));
#endif
	} else if (!strcmp(cmd, "running")) {
		const struct appstore_module *r[8];
		unsigned n = appstore_running(s, r, 8);
		printf("running %u:", n);
		for (unsigned i = 0; i < n && i < 8; i++)
			printf(" %s", r[i]->name);
		printf("\n");
	} else if (!strcmp(cmd, "list")) {
		list(s);
	} else if (!strcmp(cmd, "title") && argc == 2) {
		const struct appstore_module *m = appstore_find(s, argv[1]);
		const char *t = m ? appstore_title(m->manifest, m->manifest_len) : NULL;
		printf("title %s: %s\n", argv[1], t ? t : "(none)");
	} else if (!strcmp(cmd, "emit") && argc == 3) {
		ret = emit(s, argv[1], argv[2]);
	} else if (!strcmp(cmd, "relink")) {
		ret = appstore_relink(s);
		printf("relink %d %s\n", ret, ret ? s->error : "");
	} else if (!strcmp(cmd, "replacing")) {
		static char names[8][APPSTORE_NAME_MAX + 1];
		unsigned n = 0;
		for (int i = 1; i < argc && n < 8; i++)
			snprintf(names[n++], sizeof(names[0]), "%s", argv[i]);
		appstore_replacing(s, names, n);
	} else if (!strcmp(cmd, "stamp") && argc == 2) {
		s->stamp = (uint32_t)strtoul(argv[1], NULL, 0);
	} else if (!strcmp(cmd, "evacuate") && argc == 2) {
		uint32_t limit = FLASH_BASE + (uint32_t)strtoul(argv[1], NULL, 0);
		bool fits = appstore_fits_below(s, limit);
		ret = appstore_evacuate(s, limit);
		printf("evacuate %d fits %d: %s\n", ret, fits, ret ? s->error : "");
	} else if (!strcmp(cmd, "compact")) {
		ret = appstore_compact(s);
		printf("compact %d\n", ret);
	} else if (!strcmp(cmd, "needs") && argc == 2) {
		const struct appstore_module *m = appstore_find(s, argv[1]);
		printf("needs %lu\n", m ? (unsigned long)appstore_relink_needs(s, m) : 0);
	} else if (!strcmp(cmd, "space")) {
		uint32_t free_bytes, total;
		appstore_space(s, &free_bytes, &total);
		printf("space %lu of %lu\n", (unsigned long)free_bytes, (unsigned long)total);
	} else if (!strcmp(cmd, "room") && argc >= 2) {
		printf("room %lu\n", (unsigned long)appstore_room(s, argv[1]));
	} else if (!strcmp(cmd, "run") && argc >= 2) {
		const struct appstore_module *m = appstore_find(s, argv[1]);
		if (!m) {
			printf("error: %s is not installed\n", argv[1]);
			return -1;
		}
		ret = appstore_open(s, m);
		if (ret) {
			printf("open %d: %s\n", ret, s->error);
			return ret;
		}
#ifndef STORERUN_HOST
		int (*fn)(int, char **) = (int (*)(int, char **))(uintptr_t)m->entry;
		printf("exit %d\n", fn(argc - 1, argv + 1));
#endif
		appstore_close(s, m);
	} else {
		printf("error: usage\n");
		return -1;
	}
	return 0;
}

/* --known FILE: the records the last run left whole, as sdk/src/store.c keeps them. */
static const char *known_file;
static uint32_t known_rec[APPSTORE_MAX][3];
static size_t nknown;

static bool known(void *ctx, uint32_t addr, uint32_t seq, uint32_t crc) {
	(void)ctx;
	for (size_t i = 0; i < nknown; i++)
		if (known_rec[i][0] == addr)
			return known_rec[i][1] == seq && known_rec[i][2] == crc;
	return false;
}

static void erasing(void *ctx) {
	(void)ctx;
	remove(known_file);
}

int main(int argc, char **argv) {
	int i = 1;
	bool relink = false, has_blank = true, fixed = false;
	uint32_t area = FLASH_SIZE, flashed_to = 0;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "--core-id") && i + 1 < argc)
			core_id = (uint32_t)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--core") && i + 1 < argc)
			core_version = argv[++i];
		else if (!strcmp(argv[i], "--cut") && i + 1 < argc)
			cut = atol(argv[++i]);
		else if (!strcmp(argv[i], "--fixed"))
			fixed = true;
		else if (!strcmp(argv[i], "--app-abi") && i + 1 < argc)
			abi[0].version = abi[0].min = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--late"))
			late = true;
		else if (!strcmp(argv[i], "--no-blank"))
			has_blank = false;
		else if (!strcmp(argv[i], "--known") && i + 1 < argc)
			known_file = argv[++i];
		else if (!strcmp(argv[i], "--files") && i + 1 < argc)
			files = argv[++i];
		else if (!strcmp(argv[i], "--fail") && i + 1 < argc)
			fail_in = atol(argv[++i]);
		else if (!strcmp(argv[i], "--room") && i + 1 < argc)
			file_room = strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--relink"))
			relink = true;
		else if (!strcmp(argv[i], "--readonly") && i + 1 < argc)
			readonly_span = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--head") && i + 1 < argc)
			head = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--area") && i + 1 < argc)
			area = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--flashed-to") && i + 1 < argc)
			flashed_to = FLASH_BASE + (uint32_t)strtoul(argv[++i], NULL, 0);
		else {
			printf("error: usage\n");
			return 2;
		}
	}
	if (i + 1 >= argc) {
		printf("error: usage\n");
		return 2;
	}
	image = argv[i++];
	/* "@FILE": the commands from FILE, words separated by blanks (qemu's semihosting cuts long
	 * command lines). */
	if (i < argc && argv[i][0] == '@') {
		size_t len;
		char *text = read_file(argv[i] + 1, &len);
		if (!text) {
			printf("error: cannot read %s\n", argv[i] + 1);
			return 2;
		}
		text = realloc(text, len + 1);
		text[len] = 0;
		static char *words[256];
		int n = 0;
		for (char *w = strtok(text, " \t\n"); w && n < 255; w = strtok(NULL, " \t\n"))
			words[n++] = w;
		argv = words;
		argc = n;
		i = 0;
	}
	FILE *f = fopen(image, "rb");
	if (f) {
		if (fread(flash_mem, 1, FLASH_SIZE, f) != FLASH_SIZE)
			memset(flash_mem, 0xFF, FLASH_SIZE);
		else if (fread(weak, 1, sizeof(weak), f) != sizeof(weak))
			memset(weak, 0, sizeof(weak));
		fclose(f);
	} else {
		memset(flash_mem, 0xFF, FLASH_SIZE);
	}
	struct appstore_flash fl = {.nspans = 2,
	        .span = {{FLASH_BASE + head, 0x40000 - head, BLOCK, readonly_span == 0},
	                {FLASH_BASE + 0x40000, 0x20000, BLOCK, readonly_span == 1}},
	        .map = map,
	        .program = program,
	        .erase = erase,
	        .blank = has_blank ? blank : NULL};
	/* A shorter area, as after Erase drives with less room for apps. */
	fl.flashed_to = flashed_to;
	if (area <= 0x40000) {
		fl.nspans = 1;
		fl.span[0].size = area - head;
	} else {
		fl.span[1].size = area - 0x40000;
	}
	struct appstore_env env = {.core_version = core_version,
	        .core_id = fixed ? APPSTORE_CORE : core_id,
	        .resolve_core = resolve_core,
	        .abi = abi,
	        .abi_count = 1,
	        .data_window = DATA_BASE,
	        .data_window_size = DATA_SIZE,
	        .hot_window = HOT_BASE,
	        .hot_window_size = HOT_SIZE,
	        .in_use = in_use,
	        .map_data = map_data,
	        .reset_data = reset_data,
	        .map_hot = map_hot,
	        .unmap = unmap,
	        .progress = progress,
	        .step = on_step,
	        .keep = files ? keep : NULL,
	        .kept = files ? kept : NULL,
	        .known = known_file ? known : NULL,
	        .erasing = known_file ? erasing : NULL};
	if (known_file && (f = fopen(known_file, "rb")) != NULL) {
		nknown = fread(known_rec, sizeof(known_rec[0]), APPSTORE_MAX, f);
		fclose(f);
	}
	static struct appstore s;
	int ret = appstore_mount(&s, &fl, &env, relink);
	printf("mount %d%s%s\n", ret, ret ? " " : "", ret ? s.error : "");
	if (known_file)
		printf("summed %u\n", s.summed);
	int status = ret ? 1 : 0;
	while (!ret && i < argc) {
		int start = i;
		while (i < argc && strcmp(argv[i], ","))
			i++;
		if (command(&s, i - start, argv + start) < 0)
			status = 1;
		i++;
	}
	const struct appstore_module *m;
	if (known_file && !ret && (f = fopen(known_file, "wb")) != NULL) {
		for (unsigned k = 0; (m = appstore_at(&s, k)) != NULL; k++)
			if (!m->unfinished)
				fwrite((uint32_t[]){m->addr, m->seq, m->body_crc}, 12, 1, f);
		fclose(f);
	}
	save();
	printf("writes %ld\n", writes);
	return status;
}
