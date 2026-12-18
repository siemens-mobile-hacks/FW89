/* SPDX-License-Identifier: MIT */
/*
 * lib/safefile: replacing a file so that a power cut leaves the old version or the new one, and
 * reading it back with recovery (D28).
 *
 * - An update writes <path>.tmp, fsyncs and closes it, removes <path> and renames the .tmp to it.
 *   Never rewrite a file on /data in place: NuttX commits an O_TRUNC at once.
 * - FW89's rename() never replaces a taken name (NuttX patch 0007, D28), so <path> is removed in a
 *   step of its own first, and a cut can leave only the complete <path>.tmp. Every reader
 *   therefore calls safefile_recover() (or safefile_open()) first: when <path> is missing and
 *   <path>.tmp passes the caller's check, the rename is finished; any other <path>.tmp is stale
 *   and removed.
 * - The check must reject a .tmp whose writing was cut (a header with the size, a checksum, an end
 *   marker): a .tmp without its <path> can also be a first write that never completed.
 * - Updates and recovery of one file must not run at the same time; the caller serialises them.
 *   Errors are negative errno values.
 */
#ifndef FW89_SAFEFILE_SAFEFILE_H
#define FW89_SAFEFILE_SAFEFILE_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SAFEFILE_PATH_MAX 516 /* a path of up to 511 bytes, ".tmp" and the NUL */

struct safefile {
	int fd;           /* <path>.tmp, open for writing (directly or with safefile_write()) */
	int err;          /* the first error of safefile_write(), or 0 */
	const char *path; /* the caller's string, used until safefile_commit() or safefile_abort() */
	char tmp[SAFEFILE_PATH_MAX];
};

/* True if the file tmp holds a complete version. */
typedef bool (*safefile_check)(const char *tmp, void *ctx);

enum {
	SAFEFILE_PRESENT = 0,   /* <path> is there (a stale .tmp was removed) */
	SAFEFILE_RECOVERED = 1, /* <path> was missing; its valid .tmp was renamed into place */
};

/*
 * Starts an update of path: creates <path>.tmp, or truncates a stale one. On an error f->fd is -1
 * and there is nothing to clean up. safefile_commit() always closes f->fd and sets it to -1, so
 * "if (f.fd >= 0) safefile_abort(&f)" cleans up after any path.
 */
int safefile_begin(struct safefile *f, const char *path);

/* Writes all n bytes. After an error nothing more is written and safefile_commit() fails. */
int safefile_write(struct safefile *f, const void *data, size_t n);

/*
 * Fsyncs and closes <path>.tmp, removes path and renames the .tmp to it. On an error before path
 * is removed the .tmp is removed and path keeps the old version. When the rename failed after
 * that, it is tried once more; if that fails too, the error is returned and the complete .tmp
 * stays for safefile_recover().
 */
int safefile_commit(struct safefile *f);

/* Gives up an update: closes and removes <path>.tmp. path keeps the old version. */
void safefile_abort(struct safefile *f);

/* safefile_begin(), one safefile_write() and safefile_commit(). */
int safefile_replace(const char *path, const void *data, size_t n);

/*
 * Brings path to a consistent state before it is read: SAFEFILE_PRESENT, SAFEFILE_RECOVERED,
 * -ENOENT if there is neither path nor a valid .tmp (an invalid one is removed), or another error.
 * valid (required) is called only when path is missing and the .tmp exists.
 */
int safefile_recover(const char *path, safefile_check valid, void *ctx);

/* safefile_recover(), then open(path, O_RDONLY): a file descriptor, or a negative errno. */
int safefile_open(const char *path, safefile_check valid, void *ctx);

/* <path>.tmp into buf: 0, or -ENAMETOOLONG. */
int safefile_tmp_path(const char *path, char *buf, size_t cap);

/* Makes the directory dir and any parent it lacks (mode 0755), except an absolute path's first
   component (/data: a mount point, never made): 0 if dir is there afterwards, or a negative
   errno (-ENOTDIR when a component is a file). */
int safefile_mkdirs(const char *dir);

#ifdef __cplusplus
}
#endif

#endif
