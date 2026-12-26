/* SPDX-License-Identifier: MIT */
/*
 * Word of files that came, went or changed, from whoever changed them (the file servers, the
 * debug console) to the one that keeps a list made from them (the SDK's Java list). It may be told
 * too often, not too seldom; what no one tells of is found the next time the list is checked.
 */
#ifndef FW89_PATH_CHANGED_H
#define FW89_PATH_CHANGED_H

#ifdef __cplusplus
extern "C" {
#endif

/* The file or folder at path was made, replaced, renamed (both names) or deleted. Any thread. */
void path_changed(const char *path);
/* fn is called on the thread that changed the file, so it must only take note. */
void path_on_changed(void (*fn)(const char *path));

#ifdef __cplusplus
}
#endif

#endif
