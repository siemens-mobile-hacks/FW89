/* SPDX-License-Identifier: MIT */
/*
 * Drives whose last format a cut of power stopped (D125). sieffs mounts such a drive empty and
 * read-only and never formats it on its own; FW89 asks the user once a boot (ui/port/sgold_format.c)
 * and formats it only on a yes, here: the same mount again with "format", sieffs's format path.
 *
 * Console lines:
 *   storage: <point>: its last format was interrupted, read-only until formatted
 *   storage: <point>: formatted on the user's yes, read-write
 *   storage: <point>: FAIL format <errno>[, read-only again]
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/statfs.h>
#include <syslog.h>

#include <nuttx/fs/fs.h>
#include <nuttx/mutex.h>

#include "fw89_storage_cut.h"

/* os/nuttx/patches/0005-sieffs.patch: statfs's f_type, and f_fsid.val[0] 1 while the drive's
 * blocks hold no file system. */
#define SIEFFS_MAGIC 0x53494546

static struct cut {
	const char *device, *point, *options;
	bool pending;
} g_cut[FW89_STORAGE_CUT_MAX];
static unsigned g_count;
static mutex_t g_lock = NXMUTEX_INITIALIZER;

static bool unformatted(const char *point) {
	struct statfs st;
	return statfs(point, &st) == 0 && st.f_type == SIEFFS_MAGIC && st.f_fsid.val[0] == 1;
}

void storage_cut_check(const char *device, const char *point, const char *options, bool writable) {
	if (!writable || !unformatted(point))
		return;
	unsigned i = 0;
	while (i < g_count && strcmp(g_cut[i].point, point))
		i++;
	if (i == FW89_STORAGE_CUT_MAX)
		return;
	g_cut[i] = (struct cut){device, point, options, true};
	if (i == g_count)
		g_count++;
	syslog(LOG_WARNING, "storage: %s: its last format was interrupted, read-only until formatted\n",
	        point);
}

unsigned fw89_storage_cut(const char *points[], unsigned max) {
	unsigned n = 0;
	nxmutex_lock(&g_lock);
	for (unsigned i = 0; i < g_count; i++)
		if (g_cut[i].pending && n < max && unformatted(g_cut[i].point))
			points[n++] = g_cut[i].point;
	nxmutex_unlock(&g_lock);
	return n;
}

int fw89_storage_format_cut(const char *point) {
	struct cut *c = NULL;
	char options[192];
	int ret = nxmutex_lock(&g_lock);
	if (ret < 0)
		return ret;
	for (unsigned i = 0; i < g_count && !c; i++)
		if (g_cut[i].pending && !strcmp(g_cut[i].point, point))
			c = &g_cut[i];
	/* Mounted again by someone else since, or formatted: not the drive the user was asked about. */
	if (!c || !unformatted(point)) {
		nxmutex_unlock(&g_lock);
		return -ENOENT;
	}
	ret = nx_umount2(point, 0);
	if (ret < 0) {
		nxmutex_unlock(&g_lock);
		syslog(LOG_ERR, "storage: %s: FAIL format %d\n", point, ret);
		return ret;
	}
	snprintf(options, sizeof(options), "%s,format", c->options);
	ret = nx_mount(c->device, point, "sieffs", 0, options);
	if (ret == 0 && unformatted(point)) {
		/* The format did not happen (the blocks are another volume's): as before. */
		nx_umount2(point, 0);
		ret = -EIO;
	}
	if (ret == 0) {
		c->pending = false;
		syslog(LOG_INFO, "storage: %s: formatted on the user's yes, read-write\n", point);
	} else {
		bool back = nx_mount(c->device, point, "sieffs", 0, c->options) == 0;
		syslog(LOG_ERR, "storage: %s: FAIL format %d%s\n", point, ret,
		        back ? ", read-only again" : "");
	}
	nxmutex_unlock(&g_lock);
	return ret;
}
