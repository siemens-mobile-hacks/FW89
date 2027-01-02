/* SPDX-License-Identifier: MIT */
/*
 * The apps store (D111): installed modules, linked in place in the apps area's flash.
 *
 * The area is a list of NOR spans (program clears bits, erase sets a block to 0xFF). A module is a
 * record starting on a 4 KiB page: a header page (magic, sequence number, size, CRCs, the commit
 * and dead words, a directory), then its code, hot code, data image, relocations, imports,
 * exports and names. Writing one is: header, body, read back and checked, then the commit word;
 * a record without it is garbage. Removing one is its dead word. Among live records of one name
 * the highest sequence number wins, so a power cut at any write leaves either the old module or
 * the new one for a separate allocation. An in-place replacement marks the old record dead
 * before its first erase and can require a retry after a power cut. A move or relink
 * writes a fresh copy from the installed bytes and their relocation list (each relocation
 * with its original addend), and the old copy is then marked dead. Without room for a fresh copy a
 * relink changes the record where it lies, with the help of two files (appstore_env.keep): a power
 * cut leaves it stale, and the next relink goes on.
 *
 * The apps file a PC writes may cover only the lower part of the area (appstore_flash.flashed_to):
 * records above it then stay, with higher sequence numbers than the file's. So the file has a stamp
 * of its contents in every record, and the phone writes its own records with the stamp it finds
 * there: of two copies the one with the present file's stamp wins, whatever their numbers.
 *
 * A span may be read-only at run time (its flash partition holds something else FW89 reads, so
 * programming it would stall that): the flasher fills it, the store runs what is there and never
 * writes it. Copies made of its modules go elsewhere and win by their sequence number; an
 * uninstall writes a tombstone (a record that only says "NAME is gone") instead of the dead word.
 *
 * Code and read-only data run where they lie in flash; calls to the core and to libraries are
 * direct where BL reaches. Variables have a fixed address in a data window and hot code one in a
 * hot window (both virtual, chosen at install): the platform maps RAM there while the module is
 * in use (appstore_open).
 *
 * A store may also be in memory (appstore_env.grab), for packages run without installing them:
 * the same records, each in a block of its own, gone with the block. Its hot code runs in the
 * record. It has outer stores (the installed packages) whose libraries its modules may use.
 *
 * POSIX only (malloc); the platform gives the flash, the core's exports and the mappings.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "elfload/elfload.h"

#define APPSTORE_PAGE      4096u
#define APPSTORE_MAX_SPANS 8
#define APPSTORE_MAX_BLOCKS 512 /* whose erase it remembers; past them it erases more often */
#define APPSTORE_MAX       96 /* records the store keeps track of, live or not */
#define APPSTORE_NAME_MAX  31

enum appstore_kind {
	APPSTORE_CONSOLE = 1, /* the values of FW89_MODULE_* (fw89/program.h) */
	APPSTORE_UI = 2,
	APPSTORE_LIBRARY = 3,
	APPSTORE_RESOURCES = 4, /* a bundle's share/ files */
	APPSTORE_TOMBSTONE = 5, /* inside the store only: a read-only span's module is gone */
};

enum appstore_state {
	APPSTORE_READY,   /* linked against what is installed now */
	APPSTORE_WAITING, /* a provider is missing or too old: missing[] */
	APPSTORE_REBUILD, /* an import is gone or a structure changed: missing[] */
	APPSTORE_STALE,   /* linked against an older core or library: relinked at the next chance */
};

struct appstore_span {
	uint32_t start, size, block; /* flash addresses; start and size multiples of block */
	bool readonly;               /* never programmed or erased: the flasher writes it */
};

struct appstore_flash {
	void *ctx;
	unsigned nspans;
	struct appstore_span span[APPSTORE_MAX_SPANS];
	uint32_t flashed_to; /* a PC's apps file reaches at least here; 0: it covers the whole area */
	/* The bytes at a flash address of a span (memory-mapped on the phone). */
	const uint8_t *(*map)(void *ctx, uint32_t addr);
	/* Clears bits only; 0 or a negative errno. LEN and ADDR are multiples of 4. */
	int (*program)(void *ctx, uint32_t addr, const void *src, size_t len);
	/* One erase block. */
	int (*erase)(void *ctx, uint32_t addr);
	/* Whether the chip itself finds the erase block at ADDR, which reads all FF, completely
	 * erased: 1, else 0 or a negative errno (also when it can't tell). May be NULL. */
	int (*blank)(void *ctx, uint32_t addr);
};

/* An installed module (live record). Strings point into flash. */
struct appstore_module {
	uint32_t addr, size; /* the record */
	uint32_t seq, stamp;
	uint8_t kind, state;
	bool thumb_entry, managed;
	uint8_t receipt[16];
	const char *name, *version, *bundle;
	const char *manifest; /* NUL-separated key=value, manifest_len bytes */
	uint32_t manifest_len;
	uint32_t code, code_size;          /* run address (flash) and size, veneers included */
	uint32_t hot, hot_va, hot_size;    /* hot bytes in flash, their run address, size */
	uint32_t data, data_init;          /* the data image in flash and its length */
	uint32_t data_va, data_size;       /* run address and size, .bss included */
	uint32_t entry;                    /* run address of the manifest's entry, or 0 */
	uint32_t stack;                    /* console programs: the manifest's stack, or 0 */
	char missing[APPSTORE_NAME_MAX + 1]; /* WAITING: the provider; REBUILD: the import */
	/* Resources (APPSTORE_RESOURCES): a directory of name, offset, size. */
	uint32_t res, res_count;
	int opened;  /* appstore_open count */
	bool broken; /* a relink found an import gone or a structure changed: REBUILD */
	uint8_t buried; /* inside the store: a tombstone's kind of module */
	bool unfinished; /* a relink where it lies was cut short: STALE until the next one ends it */
	bool core_moved; /* the core has a function it calls elsewhere, no longer, or with a structure
	                  * it wasn't built for */
	uint32_t relocs; /* bytes of its record that list the relocations */
	uint32_t body_crc; /* its record's */
	uint32_t stayed;   /* inside the store: the sequence number of a library it links to that was
	                    * installed again with all it uses at the same addresses, or 0 */
};

/* What the store needs from the firmware it links against. */
/* An install's steps, in order (appstore_env.step). */
enum appstore_step {
	APPSTORE_STEP_CHECK,  /* the module parsed and linked a first time */
	APPSTORE_STEP_ROOM,   /* room found: the area scanned, erases, and moves when compacting */
	APPSTORE_STEP_LINK,   /* linked at its place */
	APPSTORE_STEP_WRITE,  /* programmed */
	APPSTORE_STEP_FINISH, /* read back, committed, what it replaces retired, dependents relinked */
};

/* Flash work since the caller zeroed appstore.work: done, and expected by the allocations. */
struct appstore_work {
	uint32_t erased, erases;
	uint32_t programmed, bytes;
};

enum appstore_file {
	APPSTORE_FILE_WORDS, /* the words of a record that change */
	APPSTORE_FILE_BLOCK, /* the erase block being written */
	APPSTORE_FILES
};

/* appstore_env.core_id of every image: a module is stale only when something it calls has moved,
 * which its record shows. Records linked by older cores have a hash of all their exports here. */
#define APPSTORE_CORE 1u

#define APPSTORE_FIRMWARE 0x100 /* or-ed into resolve_core's kind */

#define APPSTORE_EMIT_STREAMS 160
/* emit.c: where the last read of a made .elf stopped in its record's relocation streams, so that
 * reading on from there goes on instead of decoding them from their starts again. */
struct appstore_emit_cache {
	bool valid;
	uint32_t addr, seq;
	uint32_t pos; /* each stream's saved item: no site of it before that item is at POS or after */
	uint32_t item[APPSTORE_EMIT_STREAMS], prev[APPSTORE_EMIT_STREAMS];
	/* A .rel section's next entry, NEXT of region REGION: in the stream whose header is at
	 * STREAM, its cursor at P (an offset in the stream) with POS, BITS and BASE. */
	bool rel_valid;
	uint32_t rel_region, rel_next, rel_stream, rel_cross, rel_p, rel_pos, rel_bits, rel_base;
	uint8_t rel_type, rel_blx;
};

struct appstore_env {
	uint8_t receipt[16];
	bool managed; /* Factory image builder only. */
	void *ctx;
	const char *core_version; /* "0.44" */
	uint32_t core_id;         /* APPSTORE_CORE; with another, every module is linked again */
	/* Resolves a core export for a module of KIND (a console program's malloc is not a UI
	 * app's), with APPSTORE_FIRMWARE set for FW89's own packages (manifest "firmware"), which
	 * may also import the firmware-only names: 0 or -ENOENT. */
	int (*resolve_core)(void *ctx, const char *name, int kind, struct elfload_symbol *out);
	const struct elfload_abi *abi;
	unsigned abi_count;
	uint32_t data_window, data_window_size; /* virtual windows for variables and hot code */
	uint32_t hot_window, hot_window_size;
	/* The module runs (or its code is otherwise in use): it is not moved, relinked or
	 * uninstalled now. May be NULL. */
	bool (*in_use)(void *ctx, const struct appstore_module *m);
	/* Maps SIZE bytes of RAM at VA for a module's variables: the first INIT_LEN from INIT, the
	 * rest zero. 0 or a negative errno. */
	int (*map_data)(void *ctx, uint32_t va, uint32_t size, const void *init, uint32_t init_len);
	/* The same contents again in what map_data mapped there, which stays mapped. */
	void (*reset_data)(void *ctx, uint32_t va, uint32_t size, const void *init, uint32_t init_len);
	/* Maps hot code at VA: a RAM copy of SIZE bytes at FLASH if memory allows, the flash pages
	 * themselves otherwise. Read-only and executable either way. */
	int (*map_hot)(void *ctx, uint32_t va, uint32_t flash, uint32_t size);
	void (*unmap)(void *ctx, uint32_t va, uint32_t size);
	/* After each program and erase: appstore.work. May be NULL. */
	void (*progress)(void *ctx, const struct appstore_work *w);
	/* At the start of each of an install's steps (enum appstore_step). May be NULL. */
	void (*step)(void *ctx, int step);
	/* appstore_mount: whether the record at ADDR was found whole before (appstore_module's addr,
	 * seq and body_crc of a mounted store) and nothing was erased since: its body isn't summed
	 * again. A power cut in an erase can bring a removed record back, damaged. May be NULL: all are
	 * summed. */
	bool (*known)(void *ctx, uint32_t addr, uint32_t seq, uint32_t body_crc);
	/* Before each erase: what KNOWN goes by is no longer true. May be NULL. */
	void (*erasing)(void *ctx);
	/* A relink without room for a second copy keeps what it is about to write in files (enum
	 * appstore_file). KEEP writes one whole or not at all, on storage by the time it returns (LEN 0:
	 * removes it): 0 or a negative errno. KEPT reads one into a malloc'd block *DATA of *LEN bytes:
	 * 0, -ENOMEM, or another error when there is none. Both NULL: such a relink fails with
	 * -ENOSPC. */
	int (*keep)(void *ctx, int file, const void *data, size_t len);
	int (*kept)(void *ctx, int file, void **data, size_t *len);
	/* appstore_relink: before each module it links again, DONE of TOTAL (the stale ones at its
	 * start), and DONE == TOTAL at its end. May be NULL. */
	void (*relinking)(void *ctx, unsigned done, unsigned total);
	/* A store in memory (no spans, no flash calls but map): GRAB gives SIZE bytes on an
	 * APPSTORE_PAGE boundary, or 0; SEAL makes a finished record's block read-only and its code
	 * fetchable; DROP frees one, sealed or not. */
	uint32_t (*grab)(void *ctx, uint32_t size);
	void (*seal)(void *ctx, uint32_t addr, uint32_t size);
	void (*drop)(void *ctx, uint32_t addr, uint32_t size);
	/* Where modules look for the libraries this store doesn't have, or NULL. It must have a data
	 * window of its own and outlive this store; after a change to it, appstore_relink this one. */
	struct appstore *outer;
};

struct appstore_order { /* appstore_at()'s */
	uint32_t sum;
	unsigned records, n;
	uint8_t at[APPSTORE_MAX];
};

struct appstore {
	struct appstore_flash f;
	struct appstore_env e;
	unsigned n; /* every record found, live, dead or uncommitted */
	struct appstore_module rec[APPSTORE_MAX];
	uint8_t live[APPSTORE_MAX]; /* rec[i] is the live copy of its name */
	uint8_t tomb[APPSTORE_MAX]; /* rec[i] is a tombstone still hiding a read-only copy */
	uint32_t next_seq;
	uint32_t stamp; /* of the apps file on the phone: what new records get */
	uint32_t limit; /* appstore_evacuate(): nothing is written from here on; 0: no limit */
	uint32_t writes; /* program and erase calls made, for the tests */
	unsigned summed; /* records whose body the mount summed */
	uint8_t whole[APPSTORE_MAX_BLOCKS / 8]; /* by block_index: its last erase completed */
	struct appstore_work work; /* env.progress: the caller zeroes it before a call */
	uint32_t unfinished;       /* the record that APPSTORE_FILE_WORDS is for, or 0 */
	bool torn;                 /* APPSTORE_FILE_BLOCK couldn't be written or removed: no writes until
	                            * the next mount, which does it again */
	bool moved;                /* a module moved to make room: its users are stale */
	uint32_t grabbed, grabbed_size; /* in memory: the block of the record being built */
	const char (*replacing)[APPSTORE_NAME_MAX + 1]; /* appstore_replacing() */
	unsigned nreplacing;
	uint32_t replace_before;
	uint8_t kept[APPSTORE_MAX]; /* rec[i] was installed again as it is: replacing[] spares it */
	bool finish_step;          /* write_record: report APPSTORE_STEP_FINISH after programming */
	char error[128];
	char installed[APPSTORE_NAME_MAX + 1]; /* the last appstore_install's module */
	struct appstore_emit_cache emit;
	struct appstore_order order;
};

/* Reads the area: finishes what a power cut interrupted (marks superseded copies dead), works
 * out every module's state, and relinks stale modules if RELINK (the first start after a core
 * update). 0 or a negative errno; error[] says why. */
int appstore_mount(struct appstore *s, const struct appstore_flash *f,
        const struct appstore_env *e, bool relink);

/* Installs a module (a relocatable ELF file from fw89pkg.py) as part of BUNDLE (its own name if
 * NULL). The latest install of a name wins; a module whose provider is missing is installed
 * WAITING and linked when the provider arrives. Waiting dependents of a new library are linked.
 * A module that is installed already, the same to the byte, stays where it is: nothing is written.
 * 0 or a negative errno (-ENOSPC: it doesn't fit even after compaction; -ELOOP: a circular
 * dependency; -EBUSY: something it would replace is in use; -ENOSYS: it needs a newer firmware);
 * why[] says it for the user. */
int appstore_install(struct appstore *s, const void *elf, size_t len, const char *bundle,
        char *why, size_t why_len);

/* The N packages in BUNDLES are about to be installed again, the first one next: an install that
 * finds no free run of pages may remove the copies they have now, all at once, instead of keeping
 * each until its new one is written. BUNDLES stays the caller's; N 0 ends it. */
void appstore_replacing(
        struct appstore *s, const char (*bundles)[APPSTORE_NAME_MAX + 1], unsigned n);

/* A bundle's resources: COUNT files, NAMES[i] with LENS[i] bytes at DATA[i]. COUNT 0 removes
 * its resources. The same files again write nothing. */
int appstore_install_resources(struct appstore *s, const char *bundle, unsigned count,
        const char *const names[], const void *const data[], const uint32_t lens[], char *why,
        size_t why_len);

/* Uninstalls a module: a library others use is refused (-EBUSY), so is a running module. With an
 * app or a program go its bundle's libraries nothing else uses, and the bundle's resources once
 * nothing of it is left. */
int appstore_uninstall(struct appstore *s, const char *name, char *why, size_t why_len);
/* The modules an uninstall of library WHAT (PACKAGE: of package WHAT, if it is only libraries)
 * would leave without it, up to MAX in OUT: how many. Every module of a package with one that links
 * to it ("requires") or opens it while running ("uses"), and in turn their libraries' users. */
unsigned appstore_users(const struct appstore *s, const char *what, bool package,
        const struct appstore_module **out, unsigned max);
/* Uninstalls those users' packages, then WHAT. -EBUSY, nothing changed, while one of them runs. */
int appstore_uninstall_users(struct appstore *s, const char *what, bool package, char *why,
        size_t why_len);
bool appstore_has_package(const struct appstore *s, const char *bundle);
/* Whether a system update may replace M: a managed module, or a package installed by hand of which
 * nothing runs, with neither this core's SDK nor SDK. */
bool appstore_replaceable(
        const struct appstore *s, const struct appstore_module *m, const char *sdk);

/* Uninstalls package BUNDLE: its programs and apps, its libraries no other package uses, and its
 * resources once nothing of it is left (a library another package uses stays, and the package
 * with it: WHY names it). -EBUSY while one of its modules runs or when all of it is libraries that
 * others use, -ENOENT for no such package. */
int appstore_uninstall_package(struct appstore *s, const char *bundle, char *why, size_t why_len);

/* Relinks every stale module now: a fresh copy each, or the record where it lies when there is no
 * room for one. 0 or the first error. */
int appstore_relink(struct appstore *s);
int appstore_relink_except(struct appstore *s, const bool *skip);
/* About how many bytes stale module M needs for that: in files, or in the area when its span is
 * read-only or there are no files. */
uint32_t appstore_relink_needs(const struct appstore *s, const struct appstore_module *m);
/* Stale modules, which appstore_relink would link again, and their records' bytes in BYTES. */
unsigned appstore_stale(const struct appstore *s, uint32_t *bytes);

/* Reclaims dirty erase blocks that hold no live modules. Live records stay in place. */
int appstore_compact(struct appstore *s);

/* Whether everything installed has room below LIMIT, a block boundary: an estimate from the sizes. */
bool appstore_fits_below(const struct appstore *s, uint32_t limit);
/* Moves every record that reaches past LIMIT below it, for an area that will end there. What was
 * installed is as before after it, also when it fails (-ENOSPC: no room, -EBUSY: one is in use) or
 * is cut; some may then lie elsewhere. Until a mount with shorter spans the store may still write
 * past LIMIT. */
int appstore_evacuate(struct appstore *s, uint32_t limit);

/* Live modules, in install order. */
unsigned appstore_count(const struct appstore *s);
const struct appstore_module *appstore_at(const struct appstore *s, unsigned index);
const struct appstore_module *appstore_find(const struct appstore *s, const char *name);
/* The programs and apps open now (appstore_open; a library open for one of them is not), up to MAX
 * in OUT: how many there are. Every store write closes them first (D111). */
unsigned appstore_running(
        const struct appstore *s, const struct appstore_module **out, unsigned max);
const char *appstore_manifest(const struct appstore_module *m, const char *key, unsigned index);
/* The friendly name of manifest MF (LEN bytes of NUL-terminated records, fw89/package.h
 * FW89_TITLE), English in every language: its "title", else NULL. */
const char *appstore_title(const char *mf, size_t len);
/* A library's export, as its users are linked to it: 0 or -ENOENT. */
int appstore_export(const struct appstore *s, const struct appstore_module *m, const char *name,
        uint32_t *addr);
/* A resource of a bundle: its bytes in flash and length, or NULL. */
const uint8_t *appstore_resource(const struct appstore *s, const char *bundle, const char *name,
        uint32_t *len);
/* Resource I of a resources record (0 <= I < res_count): its name, bytes and length. */
const char *appstore_resource_at(const struct appstore *s, const struct appstore_module *m,
        unsigned i, const uint8_t **bytes, uint32_t *len);

/* Bytes the area could still take after compaction, and in all. */
void appstore_space(const struct appstore *s, uint32_t *free, uint32_t *total);
/* The most that package BUNDLE can take up: the free bytes and what is installed of it. */
uint32_t appstore_room(const struct appstore *s, const char *bundle);

/* Maps a module's variables and hot code, and those of the libraries it uses, for running it
 * (counted). 0 or a negative errno (not READY, or out of memory). */
int appstore_open(struct appstore *s, const struct appstore_module *m);
void appstore_close(struct appstore *s, const struct appstore_module *m);
/* FN for each module that appstore_close(M) would unmap: M and the libraries that nothing else has
 * open, each in its store. FN opens and closes nothing. */
typedef void appstore_fn(void *ctx, struct appstore *s, const struct appstore_module *m);
void appstore_held(struct appstore *s, const struct appstore_module *m, appstore_fn *fn, void *ctx);
/* The variables of open M, and of those libraries, as if M were closed and opened again; all stays
 * mapped, and hot code is left alone. */
void appstore_reset(struct appstore *s, const struct appstore_module *m);

const char *appstore_state_name(int state);

/* --- The packages again (D111): what /app gives to read ----------------------------------------
 *
 * A module's record rebuilt into a relocatable ELF file that installs as the one it was installed
 * from: its code, hot code and data, one section per region, a relocation for every word the
 * record keeps (against the region's section, a local symbol for a branch between regions, or
 * the import) with the addend back in the word, its imports, exports, entry and manifest. A
 * package (a bundle: its modules and share/ files, one record or more) comes out as a .pkg89 of
 * all of them.
 * Nothing is built in memory: any range of the file is made from the records when it is read,
 * under the store's lock, so the records must not change in between (*_check says whether they
 * did). */
/* The extension of a module's file: ".so" for a library, else ".elf". */
const char *appstore_extension(int kind);
struct appstore_elf {
	uint32_t addr, seq, size;
	uint32_t nrel[ELFLOAD_REGIONS], ncross; /* each region's relocations; the locals for branches */
	uint32_t entry_name, entry_len;  /* the entry's name in the manifest, when not an export */
	uint32_t imports_len, nsyms, strtab_len;
	uint32_t off[16], len[16]; /* each section's place in the file (emit.c's SEC_*) */
	uint32_t shoff;
};

#define APPSTORE_PKG_MODULES 8
#define APPSTORE_PKG_FILES   32

struct appstore_pkg {
	char bundle[APPSTORE_NAME_MAX + 1], version[16];
	unsigned nmod, nfile;
	char mod[APPSTORE_PKG_MODULES][APPSTORE_NAME_MAX + 1];
	struct appstore_bin {
		uint32_t addr, seq, size;
	} bin[APPSTORE_PKG_MODULES];
	uint32_t res_addr, res_seq;
	/* Per member (the manifest, the modules, the files): its CRC, the bytes it sums, its header. */
	uint32_t crc[APPSTORE_PKG_MODULES + APPSTORE_PKG_FILES + 1];
	uint32_t crc_done[APPSTORE_PKG_MODULES + APPSTORE_PKG_FILES + 1];
	uint32_t local[APPSTORE_PKG_MODULES + APPSTORE_PKG_FILES + 1];
	uint32_t manifest_len, cd, cd_len, size;
};

/* M's .elf: 0 or -EIO. */
int appstore_elf_open(const struct appstore *s, const struct appstore_module *m,
        struct appstore_elf *e);
/* LEN bytes of the .elf from OFF (fewer at its end): the count. */
uint32_t appstore_elf_read(struct appstore *s, const struct appstore_elf *e, uint32_t off,
        void *buf, uint32_t len);

/* The bundle name of installed package INDEX (in the order its first record was installed), NULL
 * past the last. */
const char *appstore_package_at(const struct appstore *s, unsigned index);
/* The .pkg89 of package BUNDLE: its layout and size (-ENOENT: no such package). */
int appstore_pkg_open(const struct appstore *s, const char *bundle, struct appstore_pkg *p);
/* Before a read at OFF, which may be in a member's CRC: sums up to LEN more bytes of a member whose
 * CRC is needed there and isn't done. 1 when more is left, 0 when OFF can be read, -EIO. Reading a
 * file from its start to its end sums as it goes and leaves nothing to do here. */
int appstore_pkg_sum(struct appstore *s, struct appstore_pkg *p, uint32_t off, uint32_t len);
/* Up to LEN bytes from OFF, after appstore_pkg_sum gave 0 for it: the count, less than LEN at the
 * end and where a CRC that isn't done begins. */
uint32_t appstore_pkg_read(struct appstore *s, struct appstore_pkg *p, uint32_t off,
        void *buf, uint32_t len);
/* Whether the records P (or E) was made from are still where they were. If not, a file that was
 * read in part can't be finished: a package holds its modules as they are linked at their place. */
bool appstore_elf_check(const struct appstore *s, const struct appstore_elf *e, const char *name);
bool appstore_pkg_check(const struct appstore *s, const struct appstore_pkg *p);

/* Prelinked package input. read supplies exactly len checked bytes, or a
 * negative errno. A final zero-length read checks the end of the stream. */
typedef int appstore_read(void *ctx, void *dst, uint32_t len);
struct appstore_part {
	bool managed;
	bool over; /* a single package: the new version goes over the old one unless larger neighbours
	            * share its erase blocks. Files need no size and meta. */
	char name[32], bundle[32], version[16];
	uint32_t kind, size, hot, data, meta;
	uint32_t replace_at; /* physical address chosen by release_space, zero for fresh allocation */
	uint8_t receipt[16];
};
int appstore_stream(
        struct appstore *s, const struct appstore_part *part, appstore_read *read, void *ctx);

int appstore_binary(struct appstore *s, const void *bin, size_t len, const char *bundle);
int appstore_bin_info(const void *bin, size_t len, struct appstore_part *p, const char **manifest,
        uint32_t *mlen);
/* The same of a module of LEN bytes whose first GOT are at BIN, without its manifest. */
int appstore_bin_head(const void *bin, size_t got, size_t len, struct appstore_part *p);
int appstore_stream_files(struct appstore *s, const struct appstore_part *part, unsigned count,
        const char *const names[], const uint32_t lens[], appstore_read *read, void *ctx);
