/* SPDX-License-Identifier: MIT */
/*
 * Drives whose last format a cut of power stopped (D125). sieffs mounts such a drive empty and
 * read-only and never formats it on its own; FW89 asks the user once a boot (ui/port/sgold_format.c)
 * and formats it only on a yes, here: a mount with "format", sieffs's format path, then the same
 * mount again. A drive that was found erased has nothing to lose: the UI formats it at the first
 * start.
 *
 * Console lines:
 *   storage: <point>: its last format was interrupted, read-only until formatted
 *   storage: <point>: blank, read-only until formatted
 *   storage: <point>: formatted on the user's yes, read-write
 *   storage: <point>: formatted for the first time, read-write
 *   storage: <point>: FAIL format <errno>[, read-only again]
 */
#include <nuttx/config.h>

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/statfs.h>
#include <syslog.h>
#include <unistd.h>

#include <nuttx/fs/fs.h>
#include <nuttx/mutex.h>

#include <board.h>

#include "fw89_storage_cut.h"
#include "fw89_storage_progress.h"

/* os/nuttx/patches/0005-sieffs.patch: statfs's f_type, and f_fsid.val[0] 1 while the drive's
 * blocks hold no file system. */
#define SIEFFS_MAGIC 0x53494546
#define FORMAT_POINT "/fw89format"

static struct cut {
	const char *device, *point, *options;
	unsigned blocks;
	bool blank, pending;
} g_cut[FW89_STORAGE_CUT_MAX];
static unsigned g_count;
static atomic_bool g_formatting;
static mutex_t g_lock = NXMUTEX_INITIALIZER;

static bool unformatted(const char *point) {
	struct statfs st;
	return statfs(point, &st) == 0 && st.f_type == SIEFFS_MAGIC && st.f_fsid.val[0] == 1;
}

void storage_cut_check(const char *device, const char *point, const char *options, bool writable,
        unsigned blocks, bool blank) {
	if (!writable || !unformatted(point))
		return;
	unsigned i = 0;
	while (i < g_count && strcmp(g_cut[i].point, point))
		i++;
	if (i == FW89_STORAGE_CUT_MAX)
		return;
	g_cut[i] = (struct cut){device, point, options, blocks, blank, true};
	if (i == g_count)
		g_count++;
	syslog(LOG_WARNING, "storage: %s: %s, read-only until formatted\n", point,
	        blank ? "blank" : "its last format was interrupted");
}

void storage_cut_block(uint32_t started_ms, bool erased) {
	if (atomic_load(&g_formatting))
		storage_progress_block(started_ms, erased);
}

bool fw89_storage_first(void) {
	return g_count && g_cut[0].blank && g_cut[0].pending;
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
	/* Nobody had it open. It is back at once, and the format has a point of its own: that takes
	 * minutes, and a folder which a service makes below a /data that isn't mounted would be in
	 * the way of the next mount. */
	nx_mount(c->device, point, "sieffs", 0, c->options);
	snprintf(options, sizeof(options), "%s,format", c->options);
	storage_progress_begin(c->blocks, fw89_board()->flash_block >> 10);
	atomic_store(&g_formatting, true);
	ret = nx_mount(c->device, FORMAT_POINT, "sieffs", 0, options);
	atomic_store(&g_formatting, false);
	storage_progress_phase(FW89_STORAGE_PHASE_FORMAT);
	if (ret == 0) {
		/* Not formatted: the blocks are another volume's. */
		if (unformatted(FORMAT_POINT))
			ret = -EIO;
		nx_umount2(FORMAT_POINT, 0);
	}
	for (unsigned i = 0; i < 20 && nx_umount2(point, 0) == -EBUSY; i++)
		usleep(100000);
	int back = nx_mount(c->device, point, "sieffs", 0, c->options);
	if (ret == 0)
		ret = back;
	storage_progress_end(ret);
	if (ret == 0) {
		c->pending = false;
		syslog(LOG_INFO, "storage: %s: formatted %s, read-write\n", point,
		        c->blank ? "for the first time" : "on the user's yes");
	} else {
		syslog(LOG_ERR, "storage: %s: FAIL format %d%s\n", point, ret,
		        back == 0 ? ", read-only again" : "");
	}
	nxmutex_unlock(&g_lock);
	return ret;
}
