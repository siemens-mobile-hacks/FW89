/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/bluetooth.h>
#include <fw89/system/ui.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/fw89.h>

#include <fw89/system/file_actions.h>

#define PATH_LEN 512

const char *file_action_label(enum file_action a) {
	static const char *const labels[] = {
	        [FILE_SEND] = "files.send_bt", [FILE_SHOW] = "files.show", [FILE_DELETE] = "files.delete"};
	return fw89_tr(labels[a]);
}

bool file_action_offered(enum file_action a) {
	return a != FILE_SEND || fw89_bluetooth_is_supported();
}

static void start_files(const char *arg) {
	if (fw89_app_start("files", arg) < 0)
		fw89_error_show(fw89_tr("files.cant_open"));
}

/* What keeps Files from sending is said here, so that it doesn't come in front for nothing. */
void file_send(const char *path) {
	struct fw89_bluetooth_status st;
	char peers[64][18], arg[PATH_LEN + 5];
	fw89_bluetooth_get_status(&st);
	if (st.state != FW89_BLUETOOTH_READY) {
		fw89_error_show(fw89_tr(st.state == FW89_BLUETOOTH_OFF ? "files.enable_bt" : "files.bt_changed"));
		return;
	}
	if (!fw89_bluetooth_bonds((char *)peers, sizeof(peers))) {
		fw89_error_show(fw89_tr("files.pair_bt"));
		return;
	}
	snprintf(arg, sizeof(arg), "send:%s", path);
	start_files(arg);
}

void file_show(const char *path) {
	start_files(path);
}

static char asked_path[PATH_LEN];
static void (*agreed)(fw89_screen *s, const char *path);

static void answered(fw89_screen *s, bool yes) {
	if (yes)
		agreed(s, asked_path);
}

void file_ask_delete(
        fw89_screen *s, const char *path, void (*yes)(fw89_screen *s, const char *path)) {
	char size[24] = "", text[160];
	struct stat st;
	bool found = !stat(path, &st), protected = found && !(st.st_mode & S_IWUSR);
	if (found)
		fw89_format_size(size, sizeof(size), (uint64_t)st.st_size);
	snprintf(text, sizeof(text), "%s%s%s", protected ? fw89_tr("files.err_protected") : "",
	        protected ? " " : "", fw89_tr("files.cant_undo"));
	snprintf(asked_path, sizeof(asked_path), "%s", path);
	agreed = yes;
	struct fw89_dialog dlg = {.icon = FW89_ICON_TRASH,
	        .tone = FW89_DIALOG_DANGER,
	        .title = fw89_tr("files.delete_file"),
	        .subject = fw89_path_file_name(asked_path),
	        .subject_info = size[0] ? size : NULL,
	        .text = text,
	        .accept_label = fw89_tr("files.delete"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = answered};
	fw89_dialog_show(s, &dlg);
}

bool file_delete(const char *path) {
	if (unlink(path)) {
		fw89_error_show(fw89_tr("files.cant_delete"));
		return false;
	}
	fw89_toast_show(fw89_tr("files.deleted"), FW89_ICON_TRASH);
	return true;
}
