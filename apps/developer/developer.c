/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>

static const struct fw89_app_def *entries[3];
static unsigned count;
/* GSM transmit, the owner's switch (decisions D38): read at every build; no row without telephony.
   Its line says both the kept setting and this session ("On after restart", "Refused: ..."). */
static struct fw89_transmit tx;
static bool has_tx;

#define LOG_TAIL 4096

/* The system log's newest lines (fw89_system_log): what dmesg.log gets, also when /data is not
   mounted. Built again when the screen comes back. */
static void log_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("developer.log"));
	char *text = malloc(LOG_TAIL);
	if (text && fw89_system_log(text, LOG_TAIL))
		fw89_textview(s, text);
	else
		fw89_textview(s, fw89_tr("developer.log_empty"));
	free(text);
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static const struct fw89_screen_def log_def = {.id = "developer-log", .build = log_build};

/* The narrow screen (the S75's) has its own shorter texts for the longer states. */
static const char *tx_state(void) {
	const bool narrow = fw89_ui_size(FW89_SIZE_SCREEN_W) < 200;
	if (tx.setting == tx.on)
		return fw89_tr(tx.on ? "developer.tx_on" : "developer.tx_off");
	if (tx.setting && tx.refused == FW89_TX_NO_CALIBRATION)
		return fw89_tr(narrow ? "developer.tx_no_cal_narrow" : "developer.tx_no_cal");
	if (tx.setting && tx.refused == FW89_TX_NO_IMEI)
		return fw89_tr(narrow ? "developer.tx_no_imei_narrow" : "developer.tx_no_imei");
	if (tx.setting)
		return fw89_tr(narrow ? "developer.tx_on_restart_narrow" : "developer.tx_on_restart");
	return fw89_tr(narrow ? "developer.tx_off_restart_narrow" : "developer.tx_off_restart");
}

static void developer_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	if (i == count + 1) {
		r->icon = FW89_ICON_AIRPLANE;
		r->label = fw89_tr("developer.transmit");
		r->sub = tx_state();
		return;
	}
	if (i == count) {
		r->icon = FW89_ICON_FILE_TEXT;
		r->label = fw89_tr("developer.log");
		return;
	}
	const struct fw89_app_def *app = entries[i];
	r->icon = app->icon;
	r->label = fw89_tr(app->name);
	if (app->status)
		r->sub = fw89_tr(app->status);
}

static void developer_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("developer.name"));
	has_tx = fw89_telephony_transmit_get(&tx) == 0;
	fw89_list(s, count + 1 + has_tx, FW89_ROW_MENU, developer_row, 0);
	fw89_list_digits(s, true);
	fw89_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void restart_chosen(fw89_screen *s, bool left) {
	(void)s;
	if (left)
		fw89_restart();
}

/* Kept for the next start: a restart is offered when it changes what this session does. */
static void tx_switch(fw89_screen *s) {
	bool on = !tx.setting;
	int ret = fw89_telephony_transmit_set(on, &tx);

	if (ret == -EPERM) {
		struct fw89_dialog d = {
		        .icon = FW89_ICON_WARNING | FW89_ICON_FILL,
		        .tone = FW89_TONE_WARN,
		        .title = fw89_tr("developer.tx_refused"),
		        .text = fw89_tr(tx.refused == FW89_TX_NO_IMEI ? "developer.tx_refused_imei" :
		                                                         "developer.tx_refused_cal"),
		        .right = fw89_tr("ui.ok"),
		};
		fw89_dialog_show(s, &d);
		return;
	}
	fw89_screen_rebuild(s);
	if (ret < 0) {
		fw89_toast(fw89_tr("developer.tx_failed"), FW89_ICON_WARNING);
		return;
	}
	if (tx.setting == tx.on)
		return;
	struct fw89_dialog d = {
	        .icon = FW89_ICON_AIRPLANE | FW89_ICON_FILL,
	        .tone = FW89_TONE_ACCENT,
	        .title = fw89_tr("developer.transmit"),
	        .text = fw89_tr(on ? "developer.tx_now_on" : "developer.tx_now_off"),
	        .left = fw89_tr("developer.tx_restart"),
	        .right = fw89_tr("developer.tx_later"),
	        .done = restart_chosen,
	};
	fw89_dialog_show(s, &d);
}

static void developer_activate(fw89_screen *s, unsigned row) {
	if (row == count + 1)
		tx_switch(s);
	else if (row == count)
		fw89_screen_push(fw89_screen_app(s), &log_def, NULL);
	else
		fw89_app_start(entries[row]->id, NULL);
}

static const struct fw89_screen_def developer_def = {
        .id = "developer", .build = developer_build, .activate = developer_activate};

static int developer_create(fw89_app *app) {
	static const char *const ids[] = {"cellmon", "hello", "uidemo"};
	count = 0;
	for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		for (unsigned j = 0; j < fw89_app_count(); j++) {
			const struct fw89_app_def *def = fw89_app_at(j);
			if (!strcmp(ids[i], def->id)) {
				entries[count++] = def;
				break;
			}
		}
	}
	return fw89_screen_push(app, &developer_def, NULL) ? 0 : -ENOMEM;
}

const struct fw89_app_def fw89_app_developer = {
        .id = "developer",
        .name = "developer.name",
        .status = "cellmon.name",
        .icon = FW89_ICON_WAVEFORM,
        .create = developer_create,
};
