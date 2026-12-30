/* SPDX-License-Identifier: MIT */
/*
 * The apps store on the host (D111, tools/appstore/appstore.py): lib/appstore installing modules
 * into an apps-area image as the phone would, linked against a core described in a file. For the
 * kit's apps .bin (packages preinstalled) and the tests.
 *
 *   storetool --core FILE --image FILE --base ADDR --span START:SIZE:BLOCK[:ro]...
 *             [--shift N] [--stamp N] [--first N] COMMAND [ARGS] [, COMMAND [ARGS]]...
 *     install FILE.elf [BUNDLE] | res BUNDLE NAME=FILE... | uninstall NAME | list
 *
 * The core file has lines "core-version V", "core-id N", "data-window VA SIZE", "hot-window VA
 * SIZE", "abi NAME VERSION MIN" and "export NAME ADDR STRUCTS [CONSOLE_ADDR]" (CONSOLE_ADDR: what
 * a console program links instead, the tracked malloc and the like), and "fwexport NAME ADDR" for
 * the firmware-only names (FW89's own packages alone link to them). The image holds the flash
 * from ADDR; spans must lie in it. --shift N adds N to every export address and makes the core id
 * another: modules linked so must be relinked by the phone (a core update, for the tests).
 * --stamp N: the apps file's stamp in its records (appstore.h).
 * --first N: the number of its first record, for a file that covers only a part of the area.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "appstore/appstore.h"
#include "appstore/release.h"

#define EXPORTS_MAX 4096
#define ABI_MAX     64

static uint8_t *flash;
static uint32_t flash_base, flash_len;

static struct {
	char *name;
	uint32_t addr, console, structs_lo, structs_hi;
	bool firmware;
} exports[EXPORTS_MAX];
static unsigned nexports;
static struct elfload_abi abi[ABI_MAX];
static unsigned nabi;

static void die(const char *what) {
	fprintf(stderr, "storetool: %s\n", what);
	exit(2);
}

static const uint8_t *map(void *ctx, uint32_t addr) {
	(void)ctx;
	return flash + (addr - flash_base);
}

static int program(void *ctx, uint32_t addr, const void *src, size_t len) {
	(void)ctx;
	if (addr < flash_base || addr - flash_base + len > flash_len)
		return -EINVAL;
	uint8_t *d = flash + (addr - flash_base);
	const uint8_t *s = src;
	for (size_t i = 0; i < len; i++)
		d[i] &= s[i];
	return 0;
}

/* The kit starts from an erased area and never comes here; the tests do. */
static int erase(void *ctx, uint32_t addr) {
	const struct appstore_flash *f = ctx;
	for (unsigned k = 0; k < f->nspans; k++)
		if (addr >= f->span[k].start && addr - f->span[k].start < f->span[k].size) {
			memset(flash + (addr - flash_base), 0xFF, f->span[k].block);
			return 0;
		}
	return -EINVAL;
}

/* The image is the area's exact bytes: what reads all FF is erased. */
static int blank(void *ctx, uint32_t addr) {
	(void)ctx;
	(void)addr;
	return 1;
}

static int resolve_core(void *ctx, const char *name, int kind, struct elfload_symbol *out) {
	(void)ctx;
	bool firmware = kind & APPSTORE_FIRMWARE;
	kind &= ~APPSTORE_FIRMWARE;
	for (unsigned i = 0; i < nexports; i++)
		if (!strcmp(exports[i].name, name) && (firmware || !exports[i].firmware)) {
			out->addr = kind == APPSTORE_CONSOLE && exports[i].console ? exports[i].console
			                                                           : exports[i].addr;
			out->structs = (uint64_t)exports[i].structs_hi << 32 | exports[i].structs_lo;
			return 0;
		}
	return -ENOENT;
}

static int map_data(void *ctx, uint32_t va, uint32_t size, const void *init, uint32_t len) {
	(void)ctx, (void)va, (void)size, (void)init, (void)len;
	return -ENOSYS;
}

static int map_hot(void *ctx, uint32_t va, uint32_t fl, uint32_t size) {
	(void)ctx, (void)va, (void)fl, (void)size;
	return -ENOSYS;
}

static void unmap(void *ctx, uint32_t va, uint32_t size) {
	(void)ctx, (void)va, (void)size;
}

static void *read_file(const char *path, size_t *len) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	void *buf = malloc(n > 0 ? (size_t)n : 1);
	if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
		fclose(f);
		free(buf);
		return NULL;
	}
	fclose(f);
	*len = (size_t)n;
	return buf;
}

/* "emit NAME OUT": the file as /app gives it (module NAME's .elf, or package NAME's .pkg89 when
 * OUT ends in .pkg89), read in odd-sized pieces as a copy would. */
static int emit(struct appstore *s, const char *name, const char *out) {
	const struct appstore_module *m = appstore_find(s, name);
	static struct appstore_pkg p;
	struct appstore_elf e;
	size_t olen = strlen(out);
	bool pkg = olen > 6 && !strcmp(out + olen - 6, ".pkg89");
	int ret = pkg ? appstore_pkg_open(s, name, &p) : !m ? -ENOENT : appstore_elf_open(s, m, &e);
	FILE *f = ret ? NULL : fopen(out, "wb");
	uint32_t size = pkg ? p.size : e.size, off = 0;
	while (f && off < size) {
		uint8_t buf[777];
		uint32_t n = pkg ? appstore_pkg_read(s, &p, off, buf, sizeof(buf))
		                 : appstore_elf_read(s, &e, off, buf, sizeof(buf));
		if (!n || fwrite(buf, 1, n, f) != n)
			break;
		off += n;
	}
	if (f)
		fclose(f);
	if (!ret && off != size)
		ret = -EIO;
	printf("emit %d: %s %s %lu bytes\n", ret, name, pkg ? "pkg89" : "elf", (unsigned long)off);
	return ret;
}

int main(int argc, char **argv) {
	const char *core = NULL, *image = NULL;
	struct appstore_flash fl = {.map = map, .program = program, .erase = erase,
	        .blank = blank};
	fl.ctx = &fl;
	struct appstore_env env = {.resolve_core = resolve_core,
	        .abi = abi,
	        .map_data = map_data,
	        .map_hot = map_hot,
	        .unmap = unmap};
	static char version[16];
	uint32_t shift = 0, stamp = 0, first = 0;
	int i = 1;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "--core") && i + 1 < argc)
			core = argv[++i];
		else if (!strcmp(argv[i], "--image") && i + 1 < argc)
			image = argv[++i];
		else if (!strcmp(argv[i], "--base") && i + 1 < argc)
			flash_base = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--shift") && i + 1 < argc)
			shift = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--stamp") && i + 1 < argc)
			stamp = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--managed"))
			env.managed = true;
		else if (!strcmp(argv[i], "--first") && i + 1 < argc)
			first = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--span") && i + 1 < argc && fl.nspans < APPSTORE_MAX_SPANS) {
			struct appstore_span *s = &fl.span[fl.nspans++];
			char ro[4] = "";
			unsigned long a, b, c;
			if (sscanf(argv[++i], "%li:%li:%li:%3s", (long *)&a, (long *)&b, (long *)&c, ro) < 3)
				die("--span START:SIZE:BLOCK[:ro]");
			*s = (struct appstore_span){(uint32_t)a, (uint32_t)b, (uint32_t)c, !strcmp(ro, "ro")};
		} else {
			die("usage: see the source");
		}
	}
	if (!core || !image || !fl.nspans)
		die("--core, --image and --span are needed");
	FILE *f = fopen(core, "r");
	if (!f)
		die("cannot read the core file");
	char line[512], name[256];
	while (fgets(line, sizeof(line), f)) {
		unsigned long a, b, c, d = 0;
		unsigned long long st = 0;
		if (sscanf(line, "core-version %15s", version) == 1)
			env.core_version = version;
		else if (sscanf(line, "core-id %li", (long *)&a) == 1)
			env.core_id = (uint32_t)a;
		else if (sscanf(line, "data-window %li %li", (long *)&a, (long *)&b) == 2)
			env.data_window = (uint32_t)a, env.data_window_size = (uint32_t)b;
		else if (sscanf(line, "hot-window %li %li", (long *)&a, (long *)&b) == 2)
			env.hot_window = (uint32_t)a, env.hot_window_size = (uint32_t)b;
		else if (sscanf(line, "abi %255s %lu %lu", name, &a, &b) == 3 && nabi < ABI_MAX)
			abi[nabi++] = (struct elfload_abi){strdup(name), (unsigned)a, (unsigned)b};
		else if (sscanf(line, "fwexport %255s %li %lli", name, (long *)&a, &st) >= 2 &&
		         nexports < EXPORTS_MAX) {
			exports[nexports].name = strdup(name);
			exports[nexports].addr = (uint32_t)a + shift;
			exports[nexports].firmware = true;
			exports[nexports].structs_lo = (uint32_t)st;
			exports[nexports].structs_hi = (uint32_t)(st >> 32);
			nexports++;
		} else if (sscanf(line, "export %255s %li %lli %li", name, (long *)&a, &st, (long *)&d) >= 3 &&
		         nexports < EXPORTS_MAX) {
			(void)c;
			exports[nexports].name = strdup(name);
			exports[nexports].addr = (uint32_t)a + shift;
			exports[nexports].console = d ? (uint32_t)d + shift : 0;
			exports[nexports].structs_lo = (uint32_t)st;
			exports[nexports].structs_hi = (uint32_t)(st >> 32);
			nexports++;
		}
	}
	fclose(f);
	if (shift)
		env.core_id ^= 0x5A5A5A5Au;
	env.abi_count = nabi;
	size_t len;
	flash = read_file(image, &len);
	if (!flash)
		die("cannot read the image");
	flash_len = (uint32_t)len;
	for (unsigned k = 0; k < fl.nspans; k++)
		if (fl.span[k].start < flash_base ||
		        fl.span[k].start - flash_base + fl.span[k].size > flash_len)
			die("a span lies outside the image");
	static struct appstore s;
	if (appstore_mount(&s, &fl, &env, false)) {
		fprintf(stderr, "storetool: mount: %s\n", s.error);
		return 1;
	}
	if (stamp)
		s.stamp = stamp;
	if (first > s.next_seq)
		s.next_seq = first;
	int status = 0;
	while (i < argc) {
		int start = i;
		while (i < argc && strcmp(argv[i], ","))
			i++;
		int n = i - start;
		char **a = argv + start, why[160] = "";
		int ret = 0;
		i++;
		if (!strcmp(a[0], "receipt") && n == 2 && strlen(a[1]) == 32) {
			for (unsigned j = 0; j < 16; j++) {
				unsigned byte;
				if (sscanf(a[1] + 2 * j, "%2x", &byte) != 1)
					die("bad receipt");
				s.e.receipt[j] = (uint8_t)byte;
			}
		} else if (!strcmp(a[0], "install") && n >= 2) {
			void *elf = read_file(a[1], &len);
			if (!elf)
				die("cannot read a module");
			ret = appstore_install(&s, elf, len, n >= 3 ? a[2] : NULL, why, sizeof(why));
			free(elf);
		} else if (!strcmp(a[0], "res") && n >= 3) {
			unsigned m = (unsigned)n - 2;
			const char **names = calloc(m, sizeof(*names));
			const void **data = calloc(m, sizeof(*data));
			uint32_t *lens = calloc(m, sizeof(*lens));
			for (unsigned k = 0; k < m; k++) {
				char *eq = strchr(a[2 + k], '=');
				if (!eq)
					die("res BUNDLE NAME=FILE...");
				*eq = 0;
				names[k] = a[2 + k];
				data[k] = read_file(eq + 1, &len);
				if (!data[k])
					die("cannot read a file");
				lens[k] = (uint32_t)len;
			}
			ret = appstore_install_resources(&s, a[1], m, names, data, lens, why, sizeof(why));
		} else if (!strcmp(a[0], "bin") && n == 3) {
			void *bin = read_file(a[1], &len);
			if (!bin)
				die("cannot read binary");
			ret = appstore_binary(&s, bin, len, a[2]);
			free(bin);
		} else if (!strcmp(a[0], "emit") && n == 3) {
			ret = emit(&s, a[1], a[2]);
		} else if (!strcmp(a[0], "uninstall") && n == 2) {
			ret = appstore_uninstall(&s, a[1], why, sizeof(why));
		} else if (!strcmp(a[0], "uninstall-package") && n == 2) {
			ret = appstore_uninstall_package(&s, a[1], why, sizeof(why));
		} else if (!strcmp(a[0], "list")) {
			for (unsigned k = 0; k < appstore_count(&s); k++) {
				const struct appstore_module *m = appstore_at(&s, k);
				printf("module %s %s kind %u state %s at %08lx size %lu relocs %lu\n", m->name,
				        m->version, m->kind, appstore_state_name(m->state), (unsigned long)m->addr,
				        (unsigned long)m->size, (unsigned long)m->relocs);
			}
		} else {
			die("unknown command");
		}
		if (why[0])
			printf("%s: %s\n", ret ? "error" : "ok", why);
		if (ret)
			status = 1;
	}
	f = fopen(image, "wb");
	if (!f || fwrite(flash, 1, flash_len, f) != flash_len)
		die("cannot write the image");
	fclose(f);
	return status;
}
