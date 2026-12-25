/* SPDX-License-Identifier: MIT */
/*
 * lib/path: POSIX path strings (D17: no drive letters). Pure string work: nothing here touches
 * the file system or follows symbolic links.
 */
#ifndef FW89_PATH_PATH_H
#define FW89_PATH_PATH_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Normalises path in place: repeated slashes collapse, "." components go, ".." removes the
 * component before it, and a trailing slash goes (except for "/"). A relative path keeps the
 * ".." components it cannot resolve ("a/../../b" -> "../b"); an empty result is ".".
 * Returns 0, or -EINVAL for an empty path or a ".." above the root of an absolute path.
 */
int path_normalize(char *path);

/*
 * Joins base and rel into dst (capacity cap) and normalises the result. An absolute rel
 * replaces base. Returns 0, -EINVAL as path_normalize, or -ENAMETOOLONG if dst is too small.
 */
int path_join(char *dst, size_t cap, const char *base, const char *rel);

/*
 * Resolves rel inside the directory root, for sandboxes: rel is taken relative to root even
 * when it starts with "/", and the result must stay inside root. root must be absolute.
 * Returns 0, -EINVAL for an empty rel or a relative root, -EPERM when ".." would leave root, or
 * -ENAMETOOLONG.
 */
int path_join_safe(char *dst, size_t cap, const char *root, const char *rel);

/* True if the normalised path is dir itself or inside it (component-wise: "/data2" is not
 * inside "/data"). Inside /data and /card names count as their file systems take them, ignoring
 * the case of ASCII letters. */
bool path_is_within(const char *path, const char *dir);
/* True if both normalised paths name the same file or folder, by the same rule. */
bool path_same(const char *a, const char *b);

/* The last component ("" for "/" and for a path ending in "/"). Points into path. */
const char *path_basename(const char *path);

/* The length of the directory part: "/a/b" -> 2 ("/a"), "/a" -> 1 ("/"), "a" -> 0. */
size_t path_dirname_len(const char *path);

/* The extension of the last component without the dot, or "" (".profile" has none). */
const char *path_extension(const char *path);

#ifdef __cplusplus
}
#endif

#endif
