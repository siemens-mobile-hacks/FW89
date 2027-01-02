/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FW89_STRUCT_V_ARCHIVE_ENTRY 1
struct fw89_archive_entry {
	const char *path; /* inside the archive */
	uint64_t size;    /* bytes */
	bool size_known;
	bool is_folder;
};
/* 0 to go on, a negative errno to stop with it. */
typedef int (*fw89_archive_entry_callback)(const struct fw89_archive_entry *entry, void *context);
/* true to stop. */
typedef bool (*fw89_archive_cancel_callback)(void *context);
#define FW89_STRUCT_V_ARCHIVE_EXTRACT_OPTIONS 1
struct fw89_archive_extract_options {
	/* Which entries; a folder brings all that is in it. NULL: every entry. */
	bool (*wanted)(const struct fw89_archive_entry *entry, void *context);
	/* How much of an entry is written. NULL: not told. */
	void (*progress)(const struct fw89_archive_entry *entry, uint64_t bytes_written, void *context);
	fw89_archive_cancel_callback canceled; /* NULL: can't be canceled */
	void *context;
};

/* Worker only. Adds count sources at compression level 0–9. Refuses an existing destination. Remove
 * partial output on error or cancellation. */
int fw89_archive_create_zip(const char *zip_path, const char *const *sources, unsigned count,
        unsigned compression_level, fw89_archive_cancel_callback canceled, void *context);

/* Worker only. Creates a fresh folder. Rejects absolute paths, parent traversal and links escaping
 * it. A canceled extraction returns -ECANCELED and may leave partial output. -EBADMSG: what is damaged
 * is left out, the rest of a ZIP or RAR is there. */
int fw89_archive_extract(const char *archive_path, const char *new_folder,
        const struct fw89_archive_extract_options *options);

/* Decodes raw DEFLATE. Returns bytes written, -ENOSPC for insufficient capacity or -EINVAL for
 * invalid input. Buffers must not overlap. */
int fw89_archive_inflate(const void *input, size_t input_size, void *output, size_t capacity);

/* Worker only. Calls entry synchronously for each item. Entry and path expire on return. Propagates
 * callback errors and -ECANCELED. */
int fw89_archive_list(const char *archive_path, fw89_archive_entry_callback entry,
        fw89_archive_cancel_callback canceled, void *context);

#ifdef __cplusplus
}
#endif
