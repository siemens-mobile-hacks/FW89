/* SPDX-License-Identifier: MIT */
/* "song-error" of runner.c: a library with one song, which mediad goes on to and audiod can't
 * open. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <mediad/msg.h>

#include "../../../services/mediad/src/internal.h"
#include "audiod/audiod.h"
#include "bus/bus.h"
#include "sdk_port.h"
#include "ui/core.h"

bool song_command(const char *out, const char *title);

bool song_command(const char *out, const char *title) {
	char path[400];
	struct mdxb_entry e = {.folder = "/sd/Music", .name = "a.mp3", .title = title, .artist = "",
	        .album_artist = "", .album = "", .genre = ""};
	struct mdxb *b = mdxb_new(1);
	snprintf(path, sizeof(path), "%s/library.idx", out);
	bool ok = b && !mdxb_add(b, &e) && !mdxb_write(b, path, 1, NULL);
	mdxb_free(b);
	if (!ok)
		return false;
	sdk_media_set_dir(out);

	struct bus_msg now_out = {.h = {.sender = BUS_EP_MEDIAD, .kind = BUS_K_EVENT, .type = MEDIAD_EVT_NOW}};
	struct mediad_msg now = {.type = MEDIAD_EVT_NOW};
	now.u.now.len = 1;
	now.u.now.track = strcmp(title, "-") ? 0 : 1; /* 1: not there */
	now.u.now.state = FW89_PLAYBACK_PLAYING;
	memcpy(now_out.data, &now, sizeof(now));
	ui_sdk_bus_in(&now_out);

	struct audiod_msg error = {.u.error = {.error = -EINVAL, .where = AUDIOD_AT_OPEN,
	                                   .source = AUDIOD_ERROR_FILE, .track = 1}};
	struct bus_msg m = {.h = {.sender = BUS_EP_AUDIOD, .kind = BUS_K_EVENT, .type = AUDIOD_EVT_ERROR}};
	memcpy(m.data, &error, sizeof(error));
	ui_sdk_bus_in(&m);

	now.u.now.track = MDX_NONE;
	now.u.now.len = 0;
	now.u.now.state = FW89_PLAYBACK_STOPPED;
	memcpy(now_out.data, &now, sizeof(now));
	ui_sdk_bus_in(&now_out);
	return true;
}
