/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fw89/bluetooth.h>
#include <fw89/device.h>
#include <fw89/fs.h>
#include <fw89/system/store.h>
#include "ui/core.h"
#include "idle.h"
#include "module.h"

static struct fw89_idle_info catalog[FW89_IDLE_MAX];
static unsigned count;
static struct fw89_idle_layout current;
static bool loaded;
static const char *const old_keys[] = {"music:player", "alarm:alarm", "calendar:reminder",
        "notes:note", "@:missed", "@:clock", ""};

unsigned fw89_idle_capacity(void) {
	return UI_SQUARE ? 4 : 6;
}

const struct fw89_idle_info *fw89_idle_info(unsigned i) {
	return i < count ? &catalog[i] : NULL;
}

const struct fw89_idle_info *fw89_idle_find(const char *key) {
	for (unsigned i = 0; i < count; i++)
		if (!strcmp(catalog[i].key, key))
			return &catalog[i];
	return NULL;
}

enum fw89_idle_widget ui_idle_kind(const char *key) {
	for (unsigned i = 0; i < FW89_IDLE_COUNT; i++)
		if (!strcmp(old_keys[i], key))
			return i;
	return FW89_IDLE_COUNT;
}

const char *fw89_idle_title(const struct fw89_idle_info *info) {
	if (!info)
		return ui_tr("extras.widget_add");
	return info->key[0] == '@' || ui_idle_kind(info->key) < FW89_IDLE_NONE ? ui_tr(info->title)
	                                                                       : info->title;
}

static void declare(const char *owner, const char *record, uint16_t icon) {
	if (count == FW89_IDLE_MAX || !record || strlen(owner) > 31)
		return;
	const char *sep = strchr(record, ':');
	if (!sep || sep == record || sep - record > 15 ||
	        strspn(record, "abcdefghijklmnopqrstuvwxyz0123456789_-") != (size_t)(sep - record))
		return;
	const char *kind = sep + 1;
	const char *name = strchr(kind, ':');
	if (!name || !name[1] || strlen(name + 1) >= sizeof(catalog[0].title))
		return;
	unsigned sizes = !strncmp(kind, "small:", 6)   ? 1
	                 : !strncmp(kind, "large:", 6) ? 2
	                 : !strncmp(kind, "both:", 5)  ? 3
	                                               : 0;
	if (!sizes)
		return;
	for (const char *p = name + 1; *p; p++)
		if ((unsigned char)*p < 32)
			return;
	struct fw89_idle_info *item = &catalog[count];
	snprintf(item->key, sizeof(item->key), "%s:%.*s", owner, (int)(sep - record), record);
	if (fw89_idle_find(item->key))
		return;
	strcpy(item->title, name + 1);
	item->sizes = sizes;
	item->icon = icon;
	count++;
}

/* Apps included in RAM images are linked into the image. Installed builds use the
 * same records in .fw89.manifest, without loading any app code on the idle screen. */
#define IMAGE(app, icon)                                               \
	do {                                                               \
		extern const char fw89_widget_##app[] __attribute__((weak));   \
		if (fw89_widget_##app)                                         \
			declare(#app, fw89_widget_##app + sizeof("widget"), icon); \
	} while (0)

static unsigned revision;
static bool ready;

bool ui_idle_changed(void) {
	return !ready || revision != fw89_store_revision();
}

static void discover(void) {
	if (!ui_idle_changed())
		return;
	revision = fw89_store_revision();
	count = 0;
	declare("@", "clock:large:extras.clock", FW89_ICON_CLOCK);
	declare("@", "free:small:extras.widget_free", FW89_ICON_SIM_CARD);
	declare("@", "date:small:extras.widget_date", FW89_ICON_CALENDAR_BLANK);
	declare("@", "network:small:extras.widget_net", FW89_ICON_CELL_TOWER);
	declare("@", "missed:both:extras.missed", FW89_ICON_BELL);
	declare("@", "profile:small:extras.widget_profile", FW89_ICON_SPEAKER_HIGH);
	if (fw89_bluetooth_is_supported())
		declare("@", "bt:small:extras.widget_bt", FW89_ICON_BLUETOOTH);
	IMAGE(music, FW89_ICON_MUSIC_NOTES);
	IMAGE(alarm, FW89_ICON_ALARM);
	IMAGE(calendar, FW89_ICON_CALENDAR_BLANK);
	IMAGE(notes, FW89_ICON_PENCIL_SIMPLE);
	ready = fw89_store_widgets(declare);
}

static void place(struct fw89_idle_layout *layout, unsigned i, const char *key, unsigned size) {
	layout->row[i] = (struct fw89_idle_entry){.size = size};
	snprintf(layout->row[i].key, sizeof(layout->row[i].key), "%s", key);
	if (size == 2)
		layout->row[i + 1] = (struct fw89_idle_entry){0};
}

static void legacy(struct fw89_idle_layout *out, unsigned top, unsigned bottom) {
	for (unsigned i = 0; i < FW89_IDLE_ROWS; i++)
		place(out, i, "", 1);
	if (top != FW89_IDLE_NONE)
		place(out, 0, old_keys[top], 2);
	if (bottom != FW89_IDLE_NONE)
		place(out, fw89_idle_capacity() - 2, old_keys[bottom], 2);
	if (!UI_SQUARE && fw89_device_has_card_slot())
		place(out, 2, "@:free", 1);
}

static bool valid(const struct fw89_idle_layout *layout, bool saving) {
	for (unsigned i = 0; i < fw89_idle_capacity();) {
		const struct fw89_idle_entry *r = &layout->row[i];
		if (!memchr(r->key, 0, sizeof(r->key)) || (r->size != 1 && r->size != 2) ||
		        i + r->size > fw89_idle_capacity() || (!*r->key && r->size != 1))
			return false;
		if (r->size == 2 && (r[1].size || *r[1].key))
			return false;
		if (*r->key) {
			const struct fw89_idle_info *info = fw89_idle_find(r->key);
			if (saving && (!info || !(info->sizes & r->size)))
				return false;
			for (unsigned j = 0; j < i; j++)
				if (!strcmp(r->key, layout->row[j].key))
					return false;
		}
		i += r->size;
	}
	return true;
}

struct saved_layout {
	uint8_t version, rows;
	struct fw89_idle_layout layout;
};

void fw89_idle_read(struct fw89_idle_layout *out) {
	discover();
	if (!loaded) {
		legacy(&current, FW89_IDLE_CLOCK, FW89_IDLE_PLAYER);
		char path[128];
		if (!fw89_app_get_file_path("mainmenu", "widget", path, sizeof(path))) {
			int fd = fw89_file_open_read(path);
			if (fd >= 0) {
				struct saved_layout saved = {0};
				ssize_t n = read(fd, &saved, sizeof(saved));
				close(fd);
				if (n == sizeof(saved) && saved.version == 1 &&
				        saved.rows == fw89_idle_capacity() && valid(&saved.layout, false))
					current = saved.layout;
				else if (n == 1 && saved.version <= FW89_IDLE_MISSED)
					legacy(&current, FW89_IDLE_CLOCK, saved.version);
				else if (n == 2 && saved.version < FW89_IDLE_COUNT &&
				         saved.rows < FW89_IDLE_COUNT &&
				         (saved.rows != saved.version || saved.rows == FW89_IDLE_NONE))
					legacy(&current, saved.rows, saved.version);
			}
			loaded = true;
		}
	}
	*out = current;
	for (unsigned i = 0; i < fw89_idle_capacity(); i++) {
		struct fw89_idle_entry *r = &out->row[i];
		if (!*r->key)
			continue;
		const struct fw89_idle_info *info = fw89_idle_find(r->key);
		if (!info || !(info->sizes & r->size)) {
			if (r->size == 2)
				place(out, i + 1, "", 1);
			place(out, i, "", 1);
		}
	}
}

int fw89_idle_save(const struct fw89_idle_layout *layout) {
	discover();
	if (!ready)
		return -EBUSY;
	if (!valid(layout, true))
		return -EINVAL;
	char path[128];
	struct saved_layout saved = {1, fw89_idle_capacity(), *layout};
	int err = fw89_app_get_file_path("mainmenu", "widget", path, sizeof(path));
	if (!err)
		err = fw89_file_replace(path, &saved, sizeof(saved));
	if (!err) {
		current = *layout;
		loaded = true;
	}
	return err;
}

int ui_idle_reset(void) {
	struct fw89_idle_layout layout;
	legacy(&layout, FW89_IDLE_CLOCK, FW89_IDLE_PLAYER);
	discover();
	if (!fw89_idle_find("music:player")) {
		place(&layout, fw89_idle_capacity() - 2, "", 1);
		place(&layout, fw89_idle_capacity() - 1, "", 1);
	}
	struct fw89_idle_layout old;
	fw89_idle_read(&old);
	return memcmp(&layout, &old, sizeof(layout)) ? fw89_idle_save(&layout) : 0;
}

bool ui_idle_network(void) {
	if (!loaded && !UI_SHELL_ONLY) {
		struct fw89_idle_layout layout;
		fw89_idle_read(&layout);
	}
	for (unsigned i = 0; i < fw89_idle_capacity(); i++)
		if (!strcmp(current.row[i].key, "@:network"))
			return true;
	return false;
}

bool fw89_idle_contains(enum fw89_idle_widget widget) {
	struct fw89_idle_layout layout;
	fw89_idle_read(&layout);
	for (unsigned i = 0; i < fw89_idle_capacity(); i++)
		if (layout.row[i].size && ui_idle_kind(layout.row[i].key) == widget)
			return true;
	return false;
}

enum fw89_idle_widget fw89_idle_get(bool top) {
	struct fw89_idle_layout layout;
	fw89_idle_read(&layout);
	unsigned i = top ? 0 : fw89_idle_capacity() - 1;
	enum fw89_idle_widget kind = ui_idle_kind(layout.row[i - (layout.row[i].size == 0)].key);
	return kind < FW89_IDLE_COUNT ? kind : FW89_IDLE_NONE;
}

#ifndef __NuttX__
/* Legacy layout fixture for host UI walks. */
int fw89_idle_set(bool top, enum fw89_idle_widget widget) {
	if ((unsigned)widget >= FW89_IDLE_COUNT)
		return -EINVAL;
	struct fw89_idle_layout layout;
	legacy(&layout, top ? widget : fw89_idle_get(true), top ? fw89_idle_get(false) : widget);
	return fw89_idle_save(&layout);
}

#endif

struct value {
	struct value *next;
	fw89_app *app;
	char key[48], first[64], second[128];
};
static struct value *values;

void ui_idle_closed(fw89_app *app) {
	bool changed = false;
	for (struct value **p = &values; *p;) {
		struct value *v = *p;
		if (v->app == app) {
			*p = v->next;
			changed = true;
			lv_free(v);
		} else
			p = &v->next;
	}
	if (changed)
		ui_idle_redraw();
}

void ui_idle_line(char *out, size_t cap, const char *s) {
	size_t n = s ? strcspn(s, "\r\n") : 0;
	if (n >= cap) {
		n = cap - 1;
		while (n && ((unsigned char)s[n] & 192) == 128)
			n--;
	}
	if (n)
		memcpy(out, s, n);
	out[n] = 0;
}

int fw89_app_widget_set(fw89_app *app, const char *id, const char *first, const char *second) {
	if (!app || !app->def || !app->running || app->closing || !id || !*id || strlen(id) > 15)
		return -EINVAL;
	char key[48];
	const char *owner = app->module ? module_name(app->module) : app->def->id;
	if (!owner || strlen(owner) > 31)
		return -EINVAL;
	snprintf(key, sizeof(key), "%s:%s", owner, id);
	struct value *v = values;
	while (v && (v->app != app || strcmp(key, v->key)))
		v = v->next;
	if (!v) {
		if (!first)
			return 0;
		discover();
		if (!fw89_idle_find(key))
			return -ENOENT;
		v = lv_malloc(sizeof(*v));
		if (!v)
			return -ENOMEM;
		*v = (struct value){.next = values, .app = app};
		strcpy(v->key, key);
		values = v;
	}
	char a[64], b[128];
	ui_idle_line(a, sizeof(a), first);
	ui_idle_line(b, sizeof(b), first ? second : NULL);
	if (!strcmp(a, v->first) && !strcmp(b, v->second))
		return 0;
	strcpy(v->first, a);
	strcpy(v->second, b);
	for (unsigned i = 0; i < fw89_idle_capacity(); i++)
		if (!strcmp(current.row[i].key, key)) {
			ui_idle_redraw();
			break;
		}
	return 0;
}

const char *ui_idle_text(const char *key, bool second) {
	if (ui_status.locked)
		return second ? "" : ui_tr("extras.hidden");
	for (struct value *v = values; v; v = v->next)
		if (!strcmp(key, v->key) && *v->first)
			return second ? v->second : v->first;
	return NULL;
}
