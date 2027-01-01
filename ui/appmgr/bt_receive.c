/* SPDX-License-Identifier: MIT */
/*
 * The files a Bluetooth device sends (doc/ui/README.md, "Receiving files"). Files that follow each
 * other are one batch: the app about it (apps/btreceive) runs while the batch lasts. At its end one
 * notice says what came and another what didn't, until the user has seen them.
 */
#include <fw89/system/app.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <bluetooth/service.h>
#include <fw89/fw89.h>
#include <fw89/system/bt_receive.h>

#include "ui/core.h"
#include "ui/sounds.h"

#define APP          "btreceive"
#define TICK_MS      300u
#define SHOW_MS      1000u /* a small file is there before the progress would be read */
#define SHOW_LATE_MS 3000u
#define OVER_MS      1500u /* without a file: the sender has no more */

static struct bluetooth_inbox in;

static struct {
	bool on;
	bool placed;               /* the app runs, in front or not: decided once */
	uint32_t since, last;      /* it began; a file was last seen to arrive or end */
	uint32_t received, failed; /* in's numbers when the last one ended */
	uint32_t seen;             /* received and failed at the last tick */
} batch;

/* What the notices are about, until they were read. */
static struct {
	unsigned files;
	bool shown;
	bool folder; /* it opens the folder, not the file */
	char path[sizeof(in.path)];
} unread;
static struct {
	unsigned files;
	bool shown;
} lost;

static unsigned rescan; /* mediad refuses while it scans: asked again, so many times */

/* {name} in TEXT. */
static void with_name(char *buf, size_t len, const char *text, const char *name) {
	const char *at = strstr(text, "{name}");
	int head = at ? (int)(at - text) : (int)strlen(text);
	snprintf(buf, len, "%.*s%s%s", head, text, at ? name : "", at ? at + 6 : "");
}

/* --- The progress --------------------------------------------------------------------------- */

/* Not for a file that is there in a moment. */
static bool worth_showing(uint32_t ms) {
	return ms >= SHOW_LATE_MS || (ms >= SHOW_MS && (!in.length || in.got < in.length / 2));
}

enum place {
	IN_FRONT,
	HIDDEN,
	LATER, /* something short is in front */
};

static enum place place(void) {
	const fw89_screen *f = ui_front();
	if (ui_status.locked || ui_call_shown || ui_call_live() || ui_sysmodal_get() != UI_SYS_NONE)
		return HIDDEN;
	if (f == ui_bt_screen() || !strcmp(f->def->id, "switcher"))
		return LATER;
	/* A question, another progress, a text being typed, or a program that has the whole screen. */
	if (f->ov != UI_OV_NONE || f->editor || f->term || f->full || (f->app && f->app == ui_power.keeper))
		return HIDDEN;
	return f->app || f->home || !strcmp(f->def->id, "menu") ? IN_FRONT : HIDDEN;
}

static void show_app(void) {
	enum place where = place();
	if (where == LATER)
		return;
	batch.placed = true;
	int err = where == IN_FRONT ? fw89_app_start(APP, NULL) : ui_app_background(APP);
	fw89_app *app = ui_app_running(APP);
	if (app)
		ui_app_pin(app, true);
	if (ui_test.trace)
		printf("ui: receiving, %s %d\n", where == IN_FRONT ? "shown" : "hidden", err);
	if (where == IN_FRONT) {
		ui_power_lit();
	} else if (!ui_front()->full && !ui_call_shown && ui_sysmodal_get() == UI_SYS_NONE) {
		char text[256];
		with_name(text, sizeof(text), ui_tr("ui.bt_file_coming"), in.name);
		ui_toast_show(text, FW89_ICON_BLUETOOTH);
		ui_power_lit();
	}
}

void fw89_receiving_get(struct fw89_receiving *out) {
	*out = (struct fw89_receiving){.got = in.got, .length = in.length,
	        .files = in.received - batch.received};
	snprintf(out->name, sizeof(out->name), "%s", in.name);
}

/* --- The notices ---------------------------------------------------------------------------- */

static void notice_read(void) {
	unread.files = 0;
	unread.shown = false;
}

static void notice_open(void) {
	/* A program is only shown: running or installing it is the user's to choose there. */
	if (unread.folder || fw89_file_open_in_app(unread.path) < 0)
		fw89_app_start("files", unread.path);
}

static void received_show(void) {
	char text[160];
	unread.folder = unread.files > 1;
	if (unread.folder)
		fw89_trn("ui.bt_files_received", (long)unread.files, text, sizeof(text));
	else
		snprintf(text, sizeof(text), "%s", fw89_path_file_name(unread.path));
	unread.shown = ui_notice_keep(ui_tr(unread.folder ? "ui.bt_files_title" : "ui.bt_file_title"), text,
	        ui_tr("files.open"), notice_open, notice_read);
}

static void lost_read(void) {
	lost.files = 0;
	lost.shown = false;
}

static void lost_show(void) {
	const char *why = ui_tr(in.why == BT_INBOX_NO_SPACE  ? "ui.bt_why_space"
	                        : in.why == BT_INBOX_ABORTED ? "ui.bt_why_sender"
	                        : in.why == BT_INBOX_UNSAVED ? "ui.bt_why_unsaved"
	                                                     : "ui.bt_why_link");
	char head[200], text[320];
	if (lost.files > 1)
		fw89_trn("ui.bt_files_lost", (long)lost.files, head, sizeof(head));
	else
		with_name(head, sizeof(head), ui_tr("ui.bt_file_lost"), in.lost);
	snprintf(text, sizeof(text), "%s\n%s", head, why);
	lost.shown = ui_notice_keep(NULL, text, NULL, NULL, lost_read);
}

/* False: one has no room yet. */
static bool notices_show(void) {
	if (unread.files && !unread.shown)
		received_show();
	if (lost.files && !lost.shown)
		lost_show();
	return (!unread.files || unread.shown) && (!lost.files || lost.shown);
}

/* --- The batch ------------------------------------------------------------------------------ */

static void batch_end(void) {
	unsigned came = in.received - batch.received, failed = in.failed - batch.failed;
	batch.on = false;
	batch.received = in.received;
	batch.failed = in.failed;
	fw89_app *app = ui_app_running(APP);
	if (app)
		ui_app_end(app);
	if (came) {
		unread.files += came;
		unread.shown = false;
		snprintf(unread.path, sizeof(unread.path), "%s", in.path);
		rescan = 100;
	}
	if (failed) {
		lost.files += failed;
		lost.shown = false;
	}
	if (came || failed)
		ui_ring_message();
}

void fw89_receiving_cancel(void) {
	bluetooth_inbox_cancel();
	if (batch.on)
		batch.last = ui_ms() - OVER_MS;
}

uint32_t ui_receive_tick(void) {
	uint32_t now = ui_ms();
	bluetooth_inbox(&in);
	uint32_t ended = in.received + in.failed;
	if (in.active || ended != batch.seen) {
		if (!batch.on) {
			batch.on = true;
			batch.placed = false;
			batch.since = now;
		}
		batch.last = now;
		batch.seen = ended;
	}
	if (batch.on && now - batch.last >= OVER_MS)
		batch_end();
	else if (batch.on && in.active && !batch.placed && worth_showing(now - batch.since))
		show_app();
	bool shown = notices_show();
	if (rescan && !batch.on)
		rescan = fw89_media_rescan() == -EBUSY ? rescan - 1 : 0;
	return batch.on || rescan || (!shown && !ui_power.dark) ? TICK_MS : UI_TICK_NONE;
}
