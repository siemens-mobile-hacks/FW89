/* SPDX-License-Identifier: MIT */
/*
 * lib/elfload's test harness (test/host/tools/test_elfload.py). Built for the phone's CPU and run
 * under qemu-arm with newlib's semihosting, it loads modules into the heap and runs them:
 *
 *   elfrun.elf [--lib LIB.elf]... [--abi VERSION MIN] [--core VERSION] MODULE.elf [ARGS...]
 *
 * Each library is loaded and linked first, then MODULE, whose main(argc, argv) runs; its return
 * value is printed as "exit N". A failure prints "error: <linker's message>" and exits 1. The
 * "core" here is a few newlib functions and the test functions below, Thumb and ARM; --abi sets
 * the version and minimum of the one versioned structure (fw89_app_definition) that core_take_app passes.
 *
 * Built for the host (ELFRUN_HOST) with ASan, it only links: every import resolves to a made-up
 * address, and nothing runs. The tests feed it damaged modules, which must fail cleanly.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "elfload/elfload.h"

#define MAX_LIBS 4

struct loaded {
	struct elfload m;
	uint8_t *mem[ELFLOAD_REGIONS];
	uint32_t base[ELFLOAD_REGIONS];
	void *file;
	const char *name, *version;
};

static struct loaded libs[MAX_LIBS];
static unsigned nlibs;
static const char *core_version = "0.44";
static struct elfload_abi abi[] = {{"fw89_app_definition", 1, 1}};
static unsigned patches;

#ifdef ELFRUN_HOST
static void *region_alloc(uint32_t align, uint32_t size) {
	return aligned_alloc(align < 8 ? 8 : align, ((size + 7) & ~7u) + 8);
}

static void region_free(void *p) {
	free(p);
}
#else
/* qemu-arm doesn't execute the heap: modules go into this writable and executable arena. */
__asm__(".section .elfrun_arena, \"awx\", %nobits\n"
        ".align 12\n"
        "elfrun_arena: .space 0x80000\n"
        ".previous");
extern uint8_t elfrun_arena[];
static uint32_t arena_used;

static void *region_alloc(uint32_t align, uint32_t size) {
	uint32_t at = (arena_used + align - 1) & ~(align - 1);
	if (at + size + 8 > 0x80000)
		return NULL;
	arena_used = at + size + 8;
	return elfrun_arena + at;
}

static void region_free(void *p) {
	(void)p;
}
#endif

#ifndef ELFRUN_HOST
int core_value = 41;

__attribute__((target("thumb"), noinline)) int core_add(int a, int b) {
	return a + b;
}

__attribute__((target("arm"), noinline)) int core_mul(int a, int b) {
	return a * b;
}

int core_take_app(const void *app) {
	return app != NULL;
}

struct export {
	const char *name;
	void *addr;
	uint64_t structs;
};

static const struct export core[] = {
        {"core_add", (void *)core_add, 0},
        {"core_mul", (void *)core_mul, 0},
        {"core_take_app", (void *)core_take_app, 1},
        {"core_value", &core_value, 0},
        {"memcpy", (void *)memcpy, 0},
        {"printf", (void *)printf, 0},
        {"puts", (void *)puts, 0},
        {"snprintf", (void *)snprintf, 0},
        {"strlen", (void *)strlen, 0},
};
#endif

static void *read_file(const char *path, size_t *len) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	size_t cap = 4096, n = 0;
	uint8_t *buf = malloc(cap);
	size_t got;
	while (buf && (got = fread(buf + n, 1, cap - n, f)) > 0) {
		n += got;
		if (n == cap)
			buf = realloc(buf, cap *= 2);
	}
	fclose(f);
	*len = n;
	return buf;
}

static int resolve(void *ctx, const char *name, const char *provider, struct elfload_symbol *out) {
	(void)ctx;
	if (strcmp(provider, "core") == 0) {
#ifdef ELFRUN_HOST
		out->addr = 0x00100000u + (uint32_t)strlen(name) * 4;
		out->structs = strcmp(name, "core_take_app") == 0;
		return 0;
#else
		for (size_t i = 0; i < sizeof(core) / sizeof(core[0]); i++)
			if (strcmp(core[i].name, name) == 0) {
				out->addr = (uint32_t)(uintptr_t)core[i].addr;
				out->structs = core[i].structs;
				return 0;
			}
		return -ENOENT;
#endif
	}
	for (unsigned i = 0; i < nlibs; i++)
		if (strcmp(libs[i].name, provider) == 0) {
			out->addr = elfload_lookup(&libs[i].m, libs[i].base, name);
			out->structs = 0;
			return out->addr ? 0 : -ENOENT;
		}
	return -ENOENT;
}

static void patch(void *ctx, unsigned import, unsigned region, uint32_t offset, unsigned kind,
        int32_t addend) {
	(void)ctx, (void)import, (void)region, (void)offset, (void)kind, (void)addend;
	patches++;
}

static const char *version_of(void *ctx, const char *provider) {
	(void)ctx;
	if (strcmp(provider, "core") == 0)
		return core_version;
	for (unsigned i = 0; i < nlibs; i++)
		if (strcmp(libs[i].name, provider) == 0)
			return libs[i].version;
	return NULL;
}

static int load(struct loaded *l, const char *path) {
	size_t len = 0;
	l->file = read_file(path, &len);
	if (!l->file) {
		printf("error: cannot read %s\n", path);
		return -1;
	}
	int ret = elfload_parse(&l->m, l->file, len);
	if (!ret) {
		l->name = elfload_manifest(&l->m, "name", 0);
		l->version = elfload_manifest(&l->m, "version", 0);
		if (!l->name || !l->version) {
			printf("error: no name or version\n");
			return -1;
		}
		ret = elfload_requires(&l->m, version_of, NULL);
	}
	if (!ret) {
		for (unsigned r = 0; r < ELFLOAD_REGIONS; r++) {
			uint32_t a = l->m.align[r];
			l->mem[r] = region_alloc(a < 8 ? 8 : a, l->m.size[r]);
			if (!l->mem[r]) {
				printf("error: out of memory\n");
				return -1;
			}
#ifdef ELFRUN_HOST
			l->base[r] = 0x20000000u + r * 0x01000000u;
#else
			l->base[r] = (uint32_t)(uintptr_t)l->mem[r];
#endif
		}
		struct elfload_link link = {.resolve = resolve, .patch = patch, .abi = abi,
		        .abi_count = sizeof(abi) / sizeof(abi[0])};
		for (unsigned r = 0; r < ELFLOAD_REGIONS; r++) {
			link.base[r] = l->base[r];
			link.dst[r] = l->mem[r];
		}
		ret = elfload_link(&l->m, &link);
	}
	if (ret) {
		printf("error: %s\n", l->m.error);
		if (ret == -ENOSYS)
			printf("needs a newer core\n");
		return -1;
	}
	return 0;
}

static void unload(struct loaded *l) {
	for (unsigned r = 0; r < ELFLOAD_REGIONS; r++)
		region_free(l->mem[r]);
	free(l->file);
}

int main(int argc, char **argv) {
	int i = 1, status = 0;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (strcmp(argv[i], "--lib") == 0 && i + 1 < argc && nlibs < MAX_LIBS) {
			if (load(&libs[nlibs], argv[++i]))
				return 1;
			nlibs++;
		} else if (strcmp(argv[i], "--abi") == 0 && i + 2 < argc) {
			abi[0].version = (uint16_t)atoi(argv[++i]);
			abi[0].min = (uint16_t)atoi(argv[++i]);
		} else if (strcmp(argv[i], "--core") == 0 && i + 1 < argc) {
			core_version = argv[++i];
		} else {
			printf("error: usage\n");
			return 2;
		}
	}
	if (i >= argc) {
		printf("error: usage\n");
		return 2;
	}
	struct loaded mod = {0};
	if (load(&mod, argv[i]))
		status = 1;
	else {
		const char *kind = elfload_manifest(&mod.m, "kind", 0);
		printf("linked %s: code %u hot %u data %u imports %u patches %u\n", mod.name,
		        (unsigned)mod.m.size[ELFLOAD_CODE], (unsigned)mod.m.size[ELFLOAD_HOT],
		        (unsigned)mod.m.size[ELFLOAD_DATA], mod.m.nimports, patches);
#ifndef ELFRUN_HOST
		if (kind && strcmp(kind, "console") == 0) {
			uint32_t entry = elfload_lookup(&mod.m, mod.base, "main");
			int (*fn)(int, char **) = (int (*)(int, char **))(uintptr_t)entry;
			printf("exit %d\n", fn(argc - i, argv + i));
		}
#else
		(void)kind;
#endif
	}
	unload(&mod);
	for (unsigned k = 0; k < nlibs; k++)
		unload(&libs[k]);
	return status;
}
