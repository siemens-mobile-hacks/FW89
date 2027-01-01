/* SPDX-License-Identifier: MIT */
/*
 * Programs and apps from .elf files (fw89/program.h, D111): a module is read whole, linked by
 * lib/elfload against the firmware's exports (exports.h) into a page-aligned code block and a
 * data block, and its code made read-only (platform/memprot.h). A console program runs as a task
 * (platform/program.h) with pipes for stdin and stdout; its malloc, calloc, realloc, free, strdup
 * and strndup are tracked, so that what it leaves is freed when it ends, however it ends.
 */
#include <fw89/system/app.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

#include <fw89/app.h>
#include <fw89/system/program.h>
#include <fw89/system/store.h>
#include <fw89/version.h>

#include "module.h"

#ifdef __NuttX__
#include <platform/memprot.h>
#include <platform/program.h>

#include "elfload/elfload.h"
#include "exports.h"
#endif

#define STACK_DEFAULT 16384
#define FILE_MAX      (4u << 20)
#define PAGE          4096u
#define APP_BIN       "/app/bin/"

void module_say(char *why, size_t len, const char *key, const char *name, long n,
        const char *detail) {
	char tmpl[160];
	snprintf(tmpl, sizeof(tmpl), "%s", fw89_tr(key));
	size_t o = 0;
	for (const char *p = tmpl; *p && o + 1 < len;) {
		const char *value = NULL;
		char num[16];
		if (!strncmp(p, "{name}", 6))
			value = name, p += 6;
		else if (!strncmp(p, "{n}", 3))
			snprintf(num, sizeof(num), "%ld", n), value = num, p += 3;
		else if (!strncmp(p, "{detail}", 8))
			value = detail ? detail : "", p += 8;
		if (value) {
			int w = snprintf(why + o, len - o, "%s", value);
			o += w > 0 ? (size_t)w : 0;
			if (o >= len)
				o = len - 1;
		} else
			why[o++] = *p++;
	}
	if (len)
		why[o] = 0;
}

static const char *base_name(const char *path) {
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

#ifdef __NuttX__

struct block {
	struct block *next, *prev;
	uint32_t magic, size;
};

#define BLOCK_MAGIC 0x46383962u

struct module {
	struct elfload m;
	char name[32];
	uint8_t *code, *data;
	uint32_t code_size;
	uint32_t base[ELFLOAD_REGIONS];
	uintptr_t entry;
	uint32_t stack;
	bool console;
	const void *installed; /* from the apps area (store.c): code in flash, not ours to free */
	/* A console program's task and its tracked blocks. */
	int pid;
	pthread_mutex_t lock;
	struct block blocks;
	struct module *next;
	struct module *next_loaded;
};

/* The UI thread adds and frees entries while programs search it (self): sched_lock around both. */
static struct module *programs;
/* Closed modules in RAM that a thread still runs in (UI thread). */
static struct module *closing;

/* Every module in RAM that isn't the store's, under sched_lock as programs. */
static struct module *loaded;

static char core_version[16];

static const char *version_of(void *ctx, const char *provider) {
	(void)ctx;
	if (strcmp(provider, "core") != 0)
		return NULL; /* libraries come with the store (step 4) */
	if (!core_version[0])
		snprintf(core_version, sizeof(core_version), "%d.%d", FW89_SDK_VERSION_MAJOR,
		        FW89_SDK_VERSION_MINOR);
	return core_version;
}

/* --- Tracked memory of console programs --------------------------------------------------- */

static struct module *self(void) {
	int pid = program_self();
	if (!pid)
		return NULL;
	sched_lock();
	struct module *m = programs;
	while (m && m->pid != pid)
		m = m->next;
	sched_unlock();
	return m; /* it lives as long as the program that asks */
}

static void *track(struct module *m, struct block *b, size_t n) {
	if (!b)
		return NULL;
	b->magic = BLOCK_MAGIC;
	b->size = (uint32_t)n;
	pthread_mutex_lock(&m->lock);
	b->next = m->blocks.next;
	b->prev = &m->blocks;
	b->next->prev = b;
	m->blocks.next = b;
	pthread_mutex_unlock(&m->lock);
	return b + 1;
}

static struct block *untrack(struct module *m, void *p) {
	struct block *b = (struct block *)p - 1;
	if (b->magic != BLOCK_MAGIC)
		return NULL;
	pthread_mutex_lock(&m->lock);
	b->prev->next = b->next;
	b->next->prev = b->prev;
	b->magic = 0;
	pthread_mutex_unlock(&m->lock);
	return b;
}

/* Not static: tools/sdk/slots.py places them. */
void *program_calloc(size_t n, size_t size);
void program_free(void *p);
void *program_malloc(size_t n);
void *program_realloc(void *p, size_t n);
char *program_strdup(const char *s);
char *program_strndup(const char *s, size_t max);
SLOT_OF(program_calloc)
SLOT_OF(program_free)
SLOT_OF(program_malloc)
SLOT_OF(program_realloc)
SLOT_OF(program_strdup)
SLOT_OF(program_strndup)
SLOT_OF(module_thread_create)
SLOT_OF(module_thread_exit)

void *program_malloc(size_t n) {
	struct module *m = self();
	if (!m)
		return malloc(n);
	if (n > SIZE_MAX - sizeof(struct block))
		return NULL;
	return track(m, malloc(sizeof(struct block) + n), n);
}

void program_free(void *p) {
	struct module *m = self();
	if (!p)
		return;
	struct block *b = m ? untrack(m, p) : NULL;
	free(b ? (void *)b : p);
}

void *program_calloc(size_t n, size_t size) {
	if (size && n > SIZE_MAX / size)
		return NULL;
	void *p = program_malloc(n * size);
	if (p)
		memset(p, 0, n * size);
	return p;
}

void *program_realloc(void *p, size_t n) {
	struct module *m = self();
	if (!m)
		return realloc(p, n);
	if (!p)
		return program_malloc(n);
	if (!n) {
		program_free(p);
		return NULL;
	}
	if (n > SIZE_MAX - sizeof(struct block))
		return NULL;
	struct block *b = untrack(m, p);
	if (!b)
		return realloc(p, n);
	struct block *nb = realloc(b, sizeof(struct block) + n);
	if (!nb) {
		track(m, b, b->size);
		return NULL;
	}
	return track(m, nb, n);
}

char *program_strndup(const char *s, size_t max) {
	size_t n = strnlen(s, max);
	char *d = program_malloc(n + 1);
	if (d) {
		memcpy(d, s, n);
		d[n] = 0;
	}
	return d;
}

char *program_strdup(const char *s) {
	return program_strndup(s, SIZE_MAX);
}

static const struct {
	const char *name;
	void *fn;
} tracked[] = {
        {"calloc", SLOT(program_calloc)},
        {"free", SLOT(program_free)},
        {"malloc", SLOT(program_malloc)},
        {"realloc", SLOT(program_realloc)},
        {"strdup", SLOT(program_strdup)},
        {"strndup", SLOT(program_strndup)},
};

/* --- Loading ---------------------------------------------------------------------------------- */

static int find_export(const struct fw89_export *t, unsigned n, const char *name) {
	unsigned lo = 0, hi = n;
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		int c = strcmp(name, t[mid].name);
		if (c == 0)
			return (int)mid;
		if (c < 0)
			hi = mid;
		else
			lo = mid + 1;
	}
	return -1;
}

int module_resolve_core(const char *name, bool console, bool firmware, struct elfload_symbol *out) {
	int k = firmware ? find_export(fw89_fw_exports, fw89_fw_exports_count, name) : -1;
	if (k >= 0) {
		out->addr = strcmp(name, "pthread_exit")
		                    ? (uint32_t)(uintptr_t)fw89_fw_exports[k].addr
		                    : (uint32_t)(uintptr_t)SLOT(module_thread_exit);
		out->structs = fw89_fw_exports[k].structs;
		return 0;
	}
	unsigned lo = 0, hi = fw89_exports_count;
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		int c = strcmp(name, fw89_exports[mid].name);
		if (c == 0) {
			out->addr = (uint32_t)(uintptr_t)fw89_exports[mid].addr;
			out->structs = fw89_exports[mid].structs;
			if (!strcmp(name, "pthread_create"))
				out->addr = (uint32_t)(uintptr_t)SLOT(module_thread_create);
			for (unsigned i = 0; console && i < sizeof(tracked) / sizeof(tracked[0]); i++)
				if (!strcmp(name, tracked[i].name))
					out->addr = (uint32_t)(uintptr_t)tracked[i].fn;
			return 0;
		}
		if (c < 0)
			hi = mid;
		else
			lo = mid + 1;
	}
	return -ENOENT;
}

static int resolve(void *ctx, const char *name, const char *provider, struct elfload_symbol *out) {
	const struct module *mod = ctx;
	if (strcmp(provider, "core") != 0)
		return -ENOENT;
	return module_resolve_core(name, mod->console, false, out);
}

unsigned module_abi(struct elfload_abi *out, unsigned max) {
	unsigned n = 0;
	for (; n < fw89_abi_structs_count && n < max; n++)
		out[n] = (struct elfload_abi){fw89_abi_structs[n].name, fw89_abi_structs[n].version,
		        fw89_abi_structs[n].min};
	return n;
}

uint8_t *module_read_file(const char *path, size_t max, size_t *len, int *err) {
	int fd = open(path, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) < 0) {
		*err = -errno;
		if (fd >= 0)
			close(fd);
		return NULL;
	}
	if (st.st_size <= 0 || (uint64_t)st.st_size > max) {
		close(fd);
		*err = -ENOEXEC;
		return NULL;
	}
	uint8_t *buf = malloc((size_t)st.st_size);
	size_t got = 0;
	while (buf && got < (size_t)st.st_size) {
		ssize_t n = read(fd, buf + got, (size_t)st.st_size - got);
		if (n <= 0) {
			*err = n < 0 ? -errno : -EIO;
			free(buf);
			buf = NULL;
			break;
		}
		got += (size_t)n;
	}
	if (!buf && !*err)
		*err = -ENOMEM;
	close(fd);
	*len = got;
	return buf;
}

static int kind_of(const struct elfload *m) {
	const char *kind = elfload_manifest(m, "kind", 0);
	if (!kind)
		return -ENOEXEC;
	return !strcmp(kind, "console") ? FW89_MODULE_CONSOLE
	     : !strcmp(kind, "ui")      ? FW89_MODULE_UI
	     : !strcmp(kind, "library") ? FW89_MODULE_LIBRARY
	                                : -ENOEXEC;
}

int fw89_program_get_kind(const char *path) {
	size_t len;
	int err = 0;
	if (!strncmp(path, APP_BIN, strlen(APP_BIN))) {
		struct fw89_store_item item;
		int i = fw89_store_find(path + strlen(APP_BIN));
		return i < 0 ? i : fw89_store_item(i, &item) ? -ENOENT : item.kind;
	}
	uint8_t *file = module_read_file(path, FILE_MAX, &len, &err);
	if (!file)
		return err;
	struct elfload *m = malloc(sizeof(*m));
	int ret = !m ? -ENOMEM : elfload_parse(m, file, len) < 0 ? -ENOEXEC : kind_of(m);
	free(m);
	free(file);
	return ret;
}

static uint32_t up(uint32_t v, uint32_t a) {
	return (v + a - 1) & ~(a - 1);
}

static struct module *open_installed(const char *file, int kind, char *why, size_t len, int *err) {
	char name[sizeof(((struct module *)0)->name)];
	snprintf(name, sizeof(name), "%s", file);
	char *dot = strrchr(name, '.');
	if (dot && !strcmp(dot, ".elf"))
		*dot = 0; /* /app's file name: the module's */
	struct module *mod = calloc(1, sizeof(*mod));
	struct store_run run;
	if (!mod) {
		*err = -ENOMEM;
		module_say(why, len, "program.no_memory", name, 1, NULL);
		return NULL;
	}
	*err = store_open(name, kind, &run, why, len);
	if (*err) {
		free(mod);
		return NULL;
	}
	snprintf(mod->name, sizeof(mod->name), "%s", name);
	mod->installed = run.handle;
	mod->console = kind == FW89_MODULE_CONSOLE;
	mod->entry = run.entry;
	mod->stack = run.stack ? run.stack : STACK_DEFAULT;
	mod->code = (uint8_t *)run.code;
	mod->code_size = (uint32_t)(run.code_end - run.code);
	mod->blocks.next = mod->blocks.prev = &mod->blocks;
	pthread_mutex_init(&mod->lock, NULL);
	return mod;
}

static void release(struct module *m);

static void release_closed(void) {
	for (struct module **p = &closing; *p;) {
		struct module *m = *p;
		if (module_thread_in((uintptr_t)m->code, (uintptr_t)m->code + m->code_size)) {
			p = &m->next;
			continue;
		}
		*p = m->next;
		release(m);
	}
}

static const char *cant_link(int ret) {
	return ret == -ENOSYS ? "program.needs_newer" : "program.cant_link";
}

struct module *module_load(const char *path, int kind, char *why, size_t len, int *err) {
	size_t flen = 0;
	*err = 0;
	release_closed();
	if (!strncmp(path, APP_BIN, strlen(APP_BIN)) && !strchr(path + strlen(APP_BIN), '/'))
		return open_installed(path + strlen(APP_BIN), kind, why, len, err);
	uint8_t *file = module_read_file(path, FILE_MAX, &flen, err);
	const char *fname = base_name(path);
	if (!file) {
		module_say(why, len, *err == -ENOMEM ? "program.no_memory" : "program.cant_read", fname,
		        (long)(flen / 1024 + 1), NULL);
		return NULL;
	}
	struct module *mod = calloc(1, sizeof(*mod));
	if (!mod) {
		free(file);
		*err = -ENOMEM;
		module_say(why, len, "program.no_memory", fname, (long)(flen / 1024 + 1), NULL);
		return NULL;
	}
	struct elfload *m = &mod->m;
	int ret = elfload_parse(m, file, flen);
	const char *name = ret ? NULL : elfload_manifest(m, "name", 0);
	snprintf(mod->name, sizeof(mod->name), "%s", name ? name : fname);
	int k = ret ? -ENOEXEC : kind_of(m);
	if (ret || k < 0) {
		*err = -ENOEXEC;
		module_say(why, len, "program.not_module", mod->name, 0, NULL);
		goto fail;
	}
	if (k != kind) {
		*err = -ENOEXEC;
		module_say(why, len,
		        k == FW89_MODULE_LIBRARY ? "program.library"
		        : kind == FW89_MODULE_UI ? "program.not_app"
		                                 : "program.not_console",
		        mod->name, 0, NULL);
		goto fail;
	}
	ret = elfload_requires(m, version_of, NULL);
	if (ret) {
		*err = ret;
		module_say(why, len, cant_link(ret), mod->name, 0, m->error);
		goto fail;
	}
	mod->console = kind == FW89_MODULE_CONSOLE;
	uint32_t hot_at = up(m->size[ELFLOAD_CODE], m->align[ELFLOAD_HOT] > 4 ? m->align[ELFLOAD_HOT] : 4);
	mod->code_size = up(hot_at + m->size[ELFLOAD_HOT], PAGE);
	uint32_t data_align = m->align[ELFLOAD_DATA] > 8 ? m->align[ELFLOAD_DATA] : 8;
	mod->code = memalign(PAGE, mod->code_size);
	mod->data = memalign(data_align, up(m->size[ELFLOAD_DATA] ? m->size[ELFLOAD_DATA] : 1, 8));
	if (!mod->code || !mod->data) {
		*err = -ENOMEM;
		module_say(why, len, "program.no_memory", mod->name,
		        (long)((mod->code_size + m->size[ELFLOAD_DATA]) / 1024 + 1), NULL);
		goto fail;
	}
	mod->base[ELFLOAD_CODE] = (uint32_t)(uintptr_t)mod->code;
	mod->base[ELFLOAD_HOT] = mod->base[ELFLOAD_CODE] + hot_at;
	mod->base[ELFLOAD_DATA] = (uint32_t)(uintptr_t)mod->data;
	struct elfload_link link = {.resolve = resolve, .ctx = mod};
	struct elfload_abi abi[64];
	link.abi = abi;
	link.abi_count = module_abi(abi, 64);
	for (unsigned r = 0; r < ELFLOAD_REGIONS; r++)
		link.base[r] = mod->base[r];
	link.dst[ELFLOAD_CODE] = mod->code;
	link.dst[ELFLOAD_HOT] = mod->code + hot_at;
	link.dst[ELFLOAD_DATA] = mod->data;
	ret = elfload_link(m, &link);
	if (ret) {
		*err = ret;
		module_say(why, len, ret == -ENOMEM ? "program.no_memory" : cant_link(ret), mod->name,
		        (long)(flen / 1024 + 1), m->error);
		goto fail;
	}
	const char *entry = elfload_manifest(m, "entry", 0);
	mod->entry = entry && *entry ? elfload_lookup(m, mod->base, entry) : 0;
	const char *stack = elfload_manifest(m, "stack", 0);
	mod->stack = stack ? (uint32_t)strtoul(stack, NULL, 10) : STACK_DEFAULT;
	if (!mod->entry) {
		*err = -ENOEXEC;
		module_say(why, len, "program.not_module", mod->name, 0, NULL);
		goto fail;
	}
	memprot_sync_code(mod->code, mod->code_size);
	ret = memprot_set(mod->code, mod->code_size, MEMPROT_RO);
	if (ret) {
		*err = ret;
		module_say(why, len, "program.no_memory", mod->name, (long)(mod->code_size / 1024), NULL);
		goto fail;
	}
	/* The file goes: entry, stack and name are kept above. */
	memset(&mod->m, 0, sizeof(mod->m));
	free(file);
	mod->blocks.next = mod->blocks.prev = &mod->blocks;
	pthread_mutex_init(&mod->lock, NULL);
	sched_lock();
	mod->next_loaded = loaded;
	loaded = mod;
	sched_unlock();
	syslog(LOG_INFO, "program: %s loaded at %08lx, code %u bytes\n", mod->name,
	        (unsigned long)mod->base[ELFLOAD_CODE], (unsigned)mod->code_size);
	return mod;
fail:
	free(mod->code);
	free(mod->data);
	free(mod);
	free(file);
	return NULL;
}

void module_unload(struct module *m) {
	if (!m)
		return;
	release_closed();
	if (!m->installed &&
	        module_thread_in((uintptr_t)m->code, (uintptr_t)m->code + m->code_size)) {
		syslog(LOG_INFO, "program: %s closed, a thread of it still runs\n", m->name);
		m->next = closing;
		closing = m;
		return;
	}
	release(m);
}

static void release(struct module *m) {
	if (m->installed) {
		store_close(m->installed);
	} else {
		sched_lock();
		for (struct module **p = &loaded; *p; p = &(*p)->next_loaded)
			if (*p == m) {
				*p = m->next_loaded;
				break;
			}
		sched_unlock();
		memprot_set(m->code, m->code_size, MEMPROT_RW);
		free(m->code);
		free(m->data);
	}
	for (struct block *b = m->blocks.next; b && b != &m->blocks;) {
		struct block *next = b->next;
		free(b);
		b = next;
	}
	pthread_mutex_destroy(&m->lock);
	syslog(LOG_INFO, "program: %s unloaded\n", m->name);
	free(m);
}

bool module_id_at(uintptr_t addr, char id[MODULE_ID_SIZE]) {
	struct module *m = self();
	if (!m) {
		sched_lock();
		for (m = loaded; m; m = m->next_loaded)
			if (addr - (uintptr_t)m->code < m->code_size)
				break;
		sched_unlock();
	}
	if (!m)
		return store_id_at(addr, id);
	snprintf(id, MODULE_ID_SIZE, "%s", m->name);
	return true;
}

uintptr_t module_entry(const struct module *m) {
	return m->entry;
}

const char *module_name(const struct module *m) {
	return m->name;
}

void module_code(const struct module *m, uintptr_t *start, uintptr_t *end) {
	*start = (uintptr_t)m->code;
	*end = (uintptr_t)m->code + m->code_size;
}

/* --- Console programs ------------------------------------------------------------------------ */

int fw89_program_start(const char *path, int argc, char *const argv[], int *in, int *out,
        char *why, size_t len) {
	int err;
	struct module *m = module_load(path, FW89_MODULE_CONSOLE, why, len, &err);
	if (!m)
		return err;
	int pin[2] = {-1, -1}, pout[2] = {-1, -1};
	if (pipe2(pin, O_CLOEXEC) < 0 || pipe2(pout, O_CLOEXEC) < 0) {
		err = -errno;
		module_say(why, len, "program.no_memory", m->name, 1, NULL);
		goto fail;
	}
	fcntl(pin[1], F_SETFL, O_NONBLOCK);
	fcntl(pout[0], F_SETFL, O_NONBLOCK);
	char **args = calloc((size_t)argc + 2, sizeof(*args));
	if (!args) {
		err = -ENOMEM;
		module_say(why, len, "program.no_memory", m->name, 1, NULL);
		goto fail;
	}
	args[0] = m->name;
	for (int i = 1; i < argc; i++)
		args[i] = argv[i];
	uintptr_t code_start, code_end;
	module_code(m, &code_start, &code_end);
	struct program_spawn sp = {.name = m->name,
	        .entry = (int (*)(int, char **))m->entry,
	        .argv = args,
	        .stack = m->stack,
	        .fd_in = pin[0],
	        .fd_out = pout[1],
	        .code_start = code_start,
	        .code_end = code_end};
	sched_lock();
	m->next = programs;
	programs = m;
	sched_unlock();
	int pid = program_spawn(&sp);
	free(args);
	if (pid < 0) {
		sched_lock();
		programs = m->next;
		sched_unlock();
		err = pid;
		module_say(why, len, pid == -ENOMEM ? "program.no_memory" : "program.cant_start", m->name,
		        (long)(m->stack / 1024 + 4), NULL);
		goto fail;
	}
	m->pid = pid;
	close(pin[0]);
	close(pout[1]);
	*in = pin[1];
	*out = pout[0];
	return pid;
fail:
	for (int i = 0; i < 2; i++) {
		if (pin[i] >= 0)
			close(pin[i]);
		if (pout[i] >= 0)
			close(pout[i]);
	}
	module_unload(m);
	return err;
}

int fw89_program_poll(int pid, int *status) {
	int ret = program_poll(pid, status);
	if (ret != 1)
		return ret;
	for (struct module **p = &programs; *p; p = &(*p)->next)
		if ((*p)->pid == pid) {
			struct module *m = *p;
			sched_lock();
			*p = m->next;
			sched_unlock();
			syslog(LOG_INFO, "program: %s ended, status %d\n", m->name, *status);
			module_unload(m);
			break;
		}
	return 1;
}

int fw89_program_stop(int pid) {
	return program_stop(pid);
}

unsigned module_stop_named(const char *name) {
	unsigned n = 0;
	for (struct module *m = programs; m; m = m->next)
		n += m->pid > 0 && !strcmp(m->name, name) && program_stop(m->pid) == 0;
	return n;
}

#else /* host builds: nothing runs */

int fw89_program_get_kind(const char *path) {
	(void)path;
	return -ENOSYS;
}

struct module *module_load(const char *path, int kind, char *why, size_t len, int *err) {
	(void)kind;
	*err = -ENOSYS;
	module_say(why, len, "program.cant_start", base_name(path), 0, NULL);
	return NULL;
}

void module_unload(struct module *m) {
	(void)m;
}

bool module_id_at(uintptr_t addr, char id[MODULE_ID_SIZE]) {
	(void)addr;
	(void)id;
	return false;
}

uintptr_t module_entry(const struct module *m) {
	(void)m;
	return 0;
}

const char *module_name(const struct module *m) {
	(void)m;
	return "";
}

void module_code(const struct module *m, uintptr_t *start, uintptr_t *end) {
	(void)m;
	*start = *end = 0;
}

int fw89_program_start(const char *path, int argc, char *const argv[], int *in, int *out,
        char *why, size_t len) {
	(void)argc, (void)argv, (void)in, (void)out;
	module_say(why, len, "program.cant_start", base_name(path), 0, NULL);
	return -ENOSYS;
}

int fw89_program_poll(int pid, int *status) {
	(void)pid, (void)status;
	return -ESRCH;
}

int fw89_program_stop(int pid) {
	(void)pid;
	return -ESRCH;
}

#endif /* __NuttX__ */
