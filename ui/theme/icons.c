/* SPDX-License-Identifier: MIT */
/*
 * The icon packs in use (fw89/system/icon_packs.h, doc/ui/icon-packs.md) and drawing from them. An
 * installed pack is its .7cicons file, as it came, in ICONS_DIR under its id; the image's own are
 * the same files in ICONS_ROM_DIR: on /rom in a RAM boot, else the icons package's
 * (FW89_ICONS_PACKAGE), which can't be read while the store writes and may be missing. The packs of
 * a group are the chosen one and those it falls back on; their pictures are decoded when first drawn
 * and kept while an object shows them, and after that until others need the room.
 */
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/system/store.h>
#include <safefile/safefile.h>

#define UI_ICON_NAMES
#include "ui/core.h"
#include "ui/icon_pack.h"
#include "ui/port.h"
#include "ui/theme_store.h"

#ifndef ICONS_DIR /* the host tests' own */
#define ICONS_DIR FW89_VAR_SETTINGS "/icons"
#endif
#ifndef ICONS_ROM_DIR
#define ICONS_ROM_DIR "/rom"
#endif
#define SUFFIX ".7cicons"
#define DIR_LEN \
	(sizeof(ICONS_DIR) > sizeof(ICONS_ROM_DIR) ? sizeof(ICONS_DIR) : sizeof(ICONS_ROM_DIR))
#define PATH_LEN    (DIR_LEN + FW89_ICON_PACK_ID_MAX + sizeof(SUFFIX) + sizeof(".tmp"))
#define ROM_MAX     16 /* packs in the image */
#define PACKS_MAX   (ROM_MAX + FW89_ICON_PACK_MAX)
#define CACHE_MAX   (UI_DENSITY_COMPACT ? 32u * 1024 : 96u * 1024) /* pictures nothing shows */
#define COPY_STEP   8192u
#define APP_KEY_LEN 96
#define PACK_PX_MIN 12 /* the packs' smallest pictures */

struct image {
	struct image *next;
	const struct ui_pack *pack; /* NULL once the pack isn't in use */
	const struct ui_pack_item *item;
	unsigned refs;
	uint32_t used; /* order of the last use */
	bool mono;
	lv_image_dsc_t dsc;
	uint8_t px[];
};

static struct {
	char id[FW89_ICON_PACK_ID_MAX]; /* "" for FW89's icons */
	struct ui_pack *packs[PACKS_MAX];
	unsigned n;
} G[FW89_ICON_GROUPS];

static struct image *images;
static size_t idle_bytes;
static uint32_t use_count;
static bool missed; /* a picture of the packs in use couldn't be read */

struct listed {
	char id[FW89_ICON_PACK_ID_MAX];
	char name[sizeof(((struct fw89_icon_pack_info *)0)->name)];
	char fallback[FW89_ICON_PACK_ID_MAX];
	enum fw89_icon_group group;
	bool rom;
};
static struct listed *list; /* the image's first, each part sorted by id */
static unsigned nlist, ninstalled;
static bool listed;

/* --- Installed packs ------------------------------------------------------------------------ */

static void file_path(char *buf, const char *id) {
	snprintf(buf, PATH_LEN, ICONS_DIR "/%s" SUFFIX, id);
}

static void rom_path(char *buf, const char *id) {
	snprintf(buf, PATH_LEN, ICONS_ROM_DIR "/%s" SUFFIX, id);
}

bool fw89_icon_pack_in_image(const char *id) {
	char path[PATH_LEN];
	rom_path(path, id);
	return !access(path, R_OK);
}

static bool valid(const char *path, void *ctx) {
	(void)ctx;
	struct ui_pack *p;
	int ret = ui_pack_open(path, &p);
	ui_pack_close(p);
	return !ret;
}

/* The image's pack goes before an installed one with its id. */
static int open_pack(const char *id, struct ui_pack **out) {
	char path[PATH_LEN];
	bool rom = fw89_icon_pack_in_image(id);
	(rom ? rom_path : file_path)(path, id);
	*out = NULL;
	int ret = rom ? 0 : safefile_recover(path, valid, NULL);
	if (ret >= 0)
		ret = ui_pack_open(path, out);
	if (!ret && strcmp((*out)->info.id, id)) {
		ui_pack_close(*out);
		*out = NULL;
		ret = -EBADMSG;
	}
	return ret;
}

static int compare_listed(const void *a, const void *b) {
	const struct listed *x = a, *y = b;
	return x->rom != y->rom ? y->rom - x->rom : strcmp(x->id, y->id);
}

static void refresh(void) {
	if (listed)
		return;
	free(list);
	nlist = ninstalled = 0;
	list = calloc(PACKS_MAX, sizeof(*list));
	char (*ids)[FW89_ICON_PACK_ID_MAX] = calloc(PACKS_MAX, sizeof(*ids));
	unsigned nrom = 0, n = 0;
	if (list && ids) {
		nrom = ui_store_ids(ICONS_ROM_DIR, SUFFIX, ids[0], sizeof(ids[0]), ROM_MAX);
		n = nrom + ui_store_ids(ICONS_DIR, SUFFIX, ids[nrom], sizeof(ids[0]), FW89_ICON_PACK_MAX);
	}
	for (unsigned i = 0; i < n; i++) {
		struct ui_pack *p;
		if (i >= nrom && fw89_icon_pack_in_image(ids[i]))
			continue;
		int ret = open_pack(ids[i], &p);
		if (ret) {
			printf("icons: %s: error %d\n", ids[i], ret);
			continue;
		}
		struct listed *l = &list[nlist++];
		strcpy(l->id, p->info.id);
		strcpy(l->name, p->info.name);
		strcpy(l->fallback, p->info.fallback);
		l->group = p->info.group;
		l->rom = i < nrom;
		ninstalled += !l->rom;
		ui_pack_close(p);
	}
	free(ids);
	if (nlist)
		qsort(list, nlist, sizeof(*list), compare_listed);
	listed = true;
}

static const struct listed *listed_id(const char *id) {
	refresh();
	for (unsigned i = 0; i < nlist; i++)
		if (!strcmp(list[i].id, id))
			return &list[i];
	return NULL;
}

static const struct listed *listed_at(enum fw89_icon_group group, unsigned index) {
	refresh();
	for (unsigned i = 0; i < nlist; i++)
		if (list[i].group == group && !index--)
			return &list[i];
	return NULL;
}

unsigned fw89_icon_pack_count(enum fw89_icon_group group) {
	unsigned n = 0;
	while (listed_at(group, n))
		n++;
	return n;
}

const char *fw89_icon_pack_id(enum fw89_icon_group group, unsigned index) {
	const struct listed *l = listed_at(group, index);
	return l ? l->id : NULL;
}

const char *fw89_icon_pack_name(enum fw89_icon_group group, unsigned index) {
	const struct listed *l = listed_at(group, index);
	return l ? l->name : NULL;
}

static int info_of(int ret, struct ui_pack *p, struct fw89_icon_pack_info *info) {
	if (!ret)
		*info = p->info;
	ui_pack_close(p);
	return ret;
}

int fw89_icon_pack_info(const char *id, struct fw89_icon_pack_info *info) {
	struct ui_pack *p;
	int ret = open_pack(id, &p);
	return info_of(ret, p, info);
}

int fw89_icon_pack_file_info(const char *path, struct fw89_icon_pack_info *info) {
	struct ui_pack *p;
	int ret = ui_pack_open(path, &p);
	return info_of(ret, p, info);
}

/* --- Pictures ------------------------------------------------------------------------------- */

static size_t image_bytes(const struct image *im) {
	return sizeof(*im) + im->dsc.data_size;
}

/* Frees what nothing shows: all of dropped packs, and the longest unused over the limit. */
static void trim(void) {
	for (;;) {
		struct image **drop = NULL;
		for (struct image **at = &images; *at; at = &(*at)->next) {
			struct image *im = *at;
			if (im->refs || (im->pack && idle_bytes <= CACHE_MAX))
				continue;
			if (!im->pack || !drop || im->used < (*drop)->used)
				drop = at;
			if (!im->pack)
				break;
		}
		if (!drop)
			return;
		struct image *im = *drop;
		*drop = im->next;
		idle_bytes -= image_bytes(im);
		free(im);
	}
}

static void release(struct image *im) {
	if (!im || --im->refs)
		return;
	idle_bytes += image_bytes(im);
	trim();
}

static struct image *hold(const struct ui_pack *p, const struct ui_pack_item *it) {
	struct image *im;
	for (im = images; im; im = im->next)
		if (im->pack == p && im->item == it) {
			if (!im->refs++)
				idle_bytes -= image_bytes(im);
			im->used = ++use_count;
			return im;
		}
	size_t bytes = ui_pack_bytes(p, it);
	im = calloc(1, sizeof(*im) + bytes);
	if (!im || ui_pack_pixels(p, it, im->px)) {
		missed = true;
		free(im);
		return NULL;
	}
	im->pack = p;
	im->item = it;
	im->refs = 1;
	im->used = ++use_count;
	im->mono = p->mono;
	im->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
	im->dsc.header.cf = p->mono ? LV_COLOR_FORMAT_A8 : LV_COLOR_FORMAT_RGB565A8;
	im->dsc.header.w = im->dsc.header.h = it->size;
	im->dsc.header.stride = it->size * (p->mono ? 1u : 2u);
	im->dsc.data_size = (uint32_t)bytes;
	im->dsc.data = im->px;
	im->next = images;
	images = im;
	return im;
}

/* --- The choice ----------------------------------------------------------------------------- */

static void unload(enum fw89_icon_group group) {
	for (unsigned i = 0; i < G[group].n; i++) {
		struct ui_pack *p = G[group].packs[i];
		for (struct image *im = images; im; im = im->next)
			if (im->pack == p) {
				im->pack = NULL;
				im->item = NULL;
			}
		ui_pack_close(p);
	}
	G[group].n = 0;
	trim();
}

/* The pack and those it falls back on. One that is gone ends the chain with FW89's icons. */
static int load(enum fw89_icon_group group, const char *id) {
	char next[FW89_ICON_PACK_ID_MAX];
	int ret = 0;
	snprintf(next, sizeof(next), "%s", id);
	unload(group);
	while (next[0] && !ui_pack_builtin(next) && G[group].n < PACKS_MAX) {
		struct ui_pack *p;
		int err = open_pack(next, &p);
		if (!err && p->info.group != group) {
			ui_pack_close(p);
			err = -EINVAL;
		}
		if (err) {
			printf("icons: %s: error %d\n", next, err);
			ret = G[group].n ? 0 : err;
			break;
		}
		G[group].packs[G[group].n++] = p;
		strcpy(next, p->info.fallback);
	}
	return ret;
}

const char *fw89_icon_pack_selected(enum fw89_icon_group group) {
	return G[group].id;
}

#ifdef FW89_ICONS_PACKAGE
/* The settings' choices: at the start the package isn't there yet, and it may come later. */
static char wanted[FW89_ICON_GROUPS][FW89_ICON_PACK_ID_MAX];

static void load_wanted(enum fw89_icon_group group) {
	const char *id = wanted[group];
	snprintf(G[group].id, sizeof(G[group].id), "%s", load(group, id) ? "" : id);
}

void ui_icons_load(enum fw89_icon_group group, const char *id) {
	snprintf(wanted[group], sizeof(wanted[group]), "%s", id);
}

/* Whether a pack in use is no longer the file it was read from. */
static bool replaced(const struct ui_pack *p) {
	struct ui_pack *now;
	bool same = !open_pack(p->info.id, &now) && now->n == p->n && !strcmp(now->path, p->path);
	for (unsigned i = 0; same && i < p->n; i++)
		same = now->items[i].offset == p->items[i].offset && now->items[i].crc == p->items[i].crc;
	ui_pack_close(now);
	return !same;
}

static atomic_bool opened;

/* On the thread that writes to the store, which is held. */
static void package_changed(bool open) {
	if (!open)
		return;
	atomic_store(&opened, true);
	ui_port_wake();
}

void ui_icons_start(void) {
	static const char *const names[] = {"fw89_icons"};
	static void *addrs[1];
	static const struct fw89_store_pin pin = {.library = "icons", .names = names, .count = 1,
	        .addrs = addrs, .changed = package_changed};
	fw89_store_pin(&pin);
	atomic_store(&opened, false);
	for (unsigned g = 0; g < FW89_ICON_GROUPS; g++)
		load_wanted((enum fw89_icon_group)g);
}

void ui_icons_follow(void) {
	if (!atomic_exchange(&opened, false))
		return;
	bool again = missed;
	missed = false;
	listed = false;
	for (unsigned g = 0; g < FW89_ICON_GROUPS; g++) {
		again |= wanted[g][0] && !G[g].n;
		for (unsigned i = 0; i < G[g].n && !again; i++)
			again = replaced(G[g].packs[i]);
	}
	if (!again)
		return;
	for (unsigned g = 0; g < FW89_ICON_GROUPS; g++)
		load_wanted((enum fw89_icon_group)g);
	ui_rebuild_all();
}
#else
void ui_icons_load(enum fw89_icon_group group, const char *id) {
	snprintf(G[group].id, sizeof(G[group].id), "%s", load(group, id) ? "" : id);
}
#endif

int fw89_icon_pack_select(enum fw89_icon_group group, const char *id) {
	char chosen[FW89_ICON_PACK_ID_MAX];
	if ((size_t)snprintf(chosen, sizeof(chosen), "%s", id) >= sizeof(chosen))
		return -EINVAL;
	int ret = load(group, chosen);
	if (ret)
		load(group, G[group].id);
	else
		strcpy(G[group].id, chosen);
#ifdef FW89_ICONS_PACKAGE
	if (!ret)
		strcpy(wanted[group], chosen);
#endif
	if (!ret)
		ret = ui_icons_store(group, chosen);
	ui_rebuild_all();
	return ret;
}

int fw89_icon_pack_reset(void) {
	int first = 0;
	for (unsigned g = 0; g < FW89_ICON_GROUPS; g++) {
#ifdef FW89_ICONS_PACKAGE
		wanted[g][0] = '\0';
#endif
		/* The setting may name a pack that didn't load at the start. */
		int ret = G[g].id[0] ? fw89_icon_pack_select((enum fw89_icon_group)g, "")
		                     : ui_icons_store((enum fw89_icon_group)g, "");
		first = first ? first : ret;
	}
	return first;
}

int fw89_icon_pack_export(const char *id, const char *folder, char *path, size_t len) {
	char from[PATH_LEN];
	const struct listed *l = listed_id(id);
	if (!l)
		return -ENOENT;
	(l->rom ? rom_path : file_path)(from, id);
	return ui_store_export(from, folder, id, SUFFIX, path, len);
}

/* Reads the packs in use again when they use id, whose file was replaced or removed, or lacked it.
 */
static void reload(const char *id) {
	bool changed = false;
	for (unsigned g = 0; g < FW89_ICON_GROUPS; g++)
		for (unsigned i = 0; i < G[g].n; i++) {
			const struct fw89_icon_pack_info *info = &G[g].packs[i]->info;
			if (strcmp(info->id, id) && strcmp(info->fallback, id))
				continue;
			load((enum fw89_icon_group)g, G[g].id);
			changed = true;
			break;
		}
	if (changed)
		ui_rebuild_all();
}

int fw89_icon_pack_delete(const char *id) {
	char path[PATH_LEN], gone[FW89_ICON_PACK_ID_MAX];
	const struct listed *l = listed_id(id);
	if (!l)
		return -ENOENT;
	if (l->rom)
		return -EPERM;
	strcpy(gone, l->id); /* id may be the list's */
	if (!strcmp(G[l->group].id, gone)) {
		int ret = fw89_icon_pack_select(l->group, "");
		if (ret < 0)
			return ret;
	}
	file_path(path, gone);
	if (unlink(path) < 0)
		return -errno;
	listed = false;
	reload(gone);
	return 0;
}

/* --- Installing ----------------------------------------------------------------------------- */

struct fw89_icon_install {
	struct ui_pack *pack;
	uint8_t *buf;     /* a picture, or a part of the file */
	unsigned checked; /* pictures */
	bool copying;
	uint32_t at, size; /* bytes of it */
	char path[PATH_LEN];
	struct safefile to;
};

static int check_fallback(const struct fw89_icon_pack_info *info) {
	const char *id = info->fallback;
	for (unsigned depth = 0; depth <= PACKS_MAX; depth++) {
		if (!id[0] || ui_pack_builtin(id))
			return 0;
		if (!strcmp(id, info->id))
			return -ELOOP;
		const struct listed *l = listed_id(id);
		if (!l || l->group != info->group)
			return -ENOENT;
		id = l->fallback;
	}
	return -ELOOP;
}

int fw89_icon_install_open(const char *path, struct fw89_icon_install **out) {
	struct stat st;
	*out = NULL;
	struct fw89_icon_install *in = calloc(1, sizeof(*in));
	if (!in)
		return -ENOMEM;
	in->to.fd = -1;
	int ret = ui_pack_open(path, &in->pack);
	if (!ret) {
		const struct fw89_icon_pack_info *info = &in->pack->info;
		const struct listed *old = listed_id(info->id);
		ret = old && old->rom                            ? -EPERM
		      : old && old->group != info->group         ? -EEXIST
		      : !old && ninstalled >= FW89_ICON_PACK_MAX ? -ENOSPC
		                                                 : check_fallback(info);
	}
	if (!ret)
		ret = ui_pack_hold(in->pack);
	if (!ret && fstat(in->pack->fd, &st) < 0)
		ret = -errno;
	if (!ret) {
		in->size = (uint32_t)st.st_size;
		in->buf = malloc(96 * 96 * 3 > COPY_STEP ? 96 * 96 * 3 : COPY_STEP);
		ret = in->buf ? 0 : -ENOMEM;
	}
	if (ret) {
		fw89_icon_install_close(in);
		return ret;
	}
	*out = in;
	return 0;
}

int fw89_icon_install_step(struct fw89_icon_install *in) {
	const struct ui_pack *p = in->pack;
	int ret;
	if (in->checked < p->n) {
		ret = ui_pack_pixels(p, &p->items[in->checked], in->buf);
		in->checked++;
		return ret ? ret : (int)(500 * in->checked / p->n);
	}
	if (!in->copying) {
		in->copying = true;
		file_path(in->path, p->info.id);
		ret = safefile_mkdirs(ICONS_DIR);
		if (ret >= 0)
			ret = safefile_begin(&in->to, in->path);
		return ret < 0 ? ret : 500;
	}
	if (in->at < in->size) {
		ssize_t n = pread(p->fd, in->buf, COPY_STEP, (off_t)in->at);
		if (n <= 0)
			return n < 0 ? -errno : -EIO;
		ret = safefile_write(&in->to, in->buf, (size_t)n);
		in->at += (uint32_t)n;
		return ret < 0 ? ret : (int)(500 + (uint64_t)499 * in->at / (in->size + 1));
	}
	ret = safefile_commit(&in->to);
	listed = false;
	if (ret < 0)
		return ret;
	reload(p->info.id);
	return 1000;
}

void fw89_icon_install_close(struct fw89_icon_install *in) {
	if (!in)
		return;
	if (in->to.fd >= 0)
		safefile_abort(&in->to);
	ui_pack_close(in->pack);
	free(in->buf);
	free(in);
}

/* --- Drawing -------------------------------------------------------------------------------- */

/* What an icon's object shows from the packs, over the glyph's empty label. */
struct art {
	struct image *im; /* NULL: the glyph */
	bool status;
	uint8_t max; /* pixels */
	/* The animation: */
	const struct ui_pack *pack;
	const struct ui_pack_item *frames; /* the first */
	struct image *shown;               /* the frame in place of im while it plays */
};

static void draw_art(lv_event_t *e) {
	const struct art *a = lv_event_get_user_data(e);
	lv_obj_t *obj = lv_event_get_current_target_obj(e);
	const struct image *im = a->shown ? a->shown : a->im;
	if (!im)
		return;
	lv_draw_image_dsc_t d;
	lv_draw_image_dsc_init(&d);
	d.src = &im->dsc;
	d.opa = lv_obj_get_style_text_opa(obj, 0);
	d.recolor = lv_obj_get_style_text_color(obj, 0);
	d.recolor_opa = im->mono ? LV_OPA_COVER : LV_OPA_TRANSP;
	lv_area_t at;
	lv_obj_get_coords(obj, &at);
	int32_t size = im->dsc.header.w;
	at.x1 += (lv_area_get_width(&at) - size) / 2;
	at.y1 += (lv_area_get_height(&at) - size) / 2;
	at.x2 = at.x1 + size - 1;
	at.y2 = at.y1 + size - 1;
	lv_draw_image(lv_event_get_layer(e), &d, &at);
}

static void show_frame(void *var, int32_t frame);

static void free_art(lv_event_t *e) {
	struct art *a = lv_event_get_user_data(e);
	lv_anim_delete(lv_event_get_current_target_obj(e), show_frame);
	release(a->shown);
	release(a->im);
	lv_free(a);
}

static struct art *add_art(lv_obj_t *obj, unsigned max) {
	struct art *a = lv_malloc_zeroed(sizeof(*a));
	if (!a)
		return NULL;
	a->max = (uint8_t)max;
	lv_obj_add_event_cb(obj, draw_art, LV_EVENT_DRAW_MAIN_END, a);
	lv_obj_add_event_cb(obj, free_art, LV_EVENT_DELETE, a);
	return a;
}

static struct art *art_of(lv_obj_t *obj) {
	for (uint32_t i = 0; i < lv_obj_get_event_count(obj); i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(obj, i);
		if (lv_event_dsc_get_cb(d) == draw_art)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

/* The picture of a key, or of its second name if it isn't "", in the first pack of the group that
   has one. */
static struct image *find(
        enum fw89_icon_group group, const char *key, const char *second, unsigned max) {
	for (unsigned i = 0; i < G[group].n; i++) {
		const struct ui_pack *p = G[group].packs[i];
		const struct ui_pack_item *it = ui_pack_find(p, key, max);
		if (!it && *second)
			it = ui_pack_find(p, second, max);
		if (it)
			return hold(p, it);
	}
	return NULL;
}

int32_t ui_icon_art_px(enum ui_icon_size size) {
	int32_t px = ui_icon_px(size);
	bool packs = G[FW89_ICONS_STATUS].n || G[FW89_ICONS_SYSTEM].n;
	return size == UI_IS_STATUS && packs && px < PACK_PX_MIN ? PACK_PX_MIN : px;
}

void ui_icon_art_add(lv_obj_t *label, enum ui_icon_size size) {
	bool status = size == UI_IS_STATUS && G[FW89_ICONS_STATUS].n;
	if (!status && !G[FW89_ICONS_SYSTEM].n)
		return;
	struct art *a = add_art(label, (unsigned)ui_icon_art_px(size));
	if (a)
		a->status = status;
}

bool ui_icon_art_set(lv_obj_t *label, unsigned icon) {
	struct art *a = art_of(label);
	if (!a)
		return false;
	struct image *old = a->im;
	a->im = NULL;
	icon &= ~(unsigned)FW89_ICON_FILL;
	if (icon < sizeof(icon_names) / sizeof(icon_names[0])) {
		char key[64];
		if (a->status) {
			snprintf(key, sizeof(key), "status.%s", icon_names[icon]);
			a->im = find(FW89_ICONS_STATUS, key, "", a->max);
		}
		if (!a->im) {
			snprintf(key, sizeof(key), "system.%s", icon_names[icon]);
			a->im = find(FW89_ICONS_SYSTEM, key, "", a->max);
		}
	}
	if (a->im && a->im->dsc.header.w > lv_obj_get_style_width(label, 0))
		lv_obj_set_size(label, a->im->dsc.header.w, a->im->dsc.header.w);
	if (a->im != old)
		lv_obj_invalidate(label);
	release(old);
	return a->im != NULL;
}

/* An app's keys: its id as 7cmOS writes it, and the app of 7cmOS that does the same or "". A
   package's name with a dot is a key without "app.", too, with - for _. */
static void app_keys(const char *id, char key[APP_KEY_LEN], char second[APP_KEY_LEN]) {
	static const struct {
		const char *id, *second;
	} same[] = {
	        {"apps", "app.org.7cmos.store"},
	        {"gallery", "app.org.7cmos.pictures"},
	        {"messages", "app.org.7cmos.sms"},
	        {"midlet", "app.org.7cmos.j2me"},
	        {"simmenu", "app.org.7cmos.sim-services"},
	        {"speeddial", "app.org.7cmos.contacts"},
	};
	second[0] = '\0';
	if (!strcmp(id, UI_ICON_MENU_OTHER)) {
		strcpy(key, id);
		strcpy(second, "menu.folder");
		return;
	}
	bool package = strchr(id, '.');
	char *dashed = package ? second : key;
	snprintf(key, APP_KEY_LEN, "app.%s", id);
	snprintf(dashed, APP_KEY_LEN, "%s%s", package ? "" : "app.org.7cmos.", id);
	for (char *c = dashed; *c; c++)
		if (*c == '_')
			*c = '-';
	for (unsigned i = 0; i < sizeof(same) / sizeof(same[0]); i++)
		if (!strcmp(same[i].id, id))
			strcpy(second, same[i].second);
}

lv_obj_t *ui_app_icon(lv_obj_t *parent, const char *app, unsigned max, enum ui_color c) {
	char key[APP_KEY_LEN], second[APP_KEY_LEN];
	if (!app || !G[FW89_ICONS_APPS].n)
		return NULL;
	app_keys(app, key, second);
	struct image *im = find(FW89_ICONS_APPS, key, second, max);
	if (!im)
		return NULL;
	lv_obj_t *obj = ui_box(parent);
	lv_obj_set_size(obj, (int32_t)max, (int32_t)max);
	lv_obj_set_style_text_color(obj, ui_color(c), 0);
	struct art *a = add_art(obj, max);
	if (a)
		a->im = im;
	else
		release(im);
	return obj;
}

static void show_still(lv_obj_t *obj, struct art *a) {
	release(a->shown);
	a->shown = NULL;
	lv_obj_invalidate(obj);
}

/* Reads the frame, from 1. False if it can't be read, or not within a frame's time: decoding would
   take the UI's whole time. */
static bool next_frame(struct art *a, unsigned frame) {
	const struct ui_pack_item *it = a->frames + frame - 1;
	uint32_t start = lv_tick_get();
	struct image *im = hold(a->pack, it);
	if (im && lv_tick_elaps(start) * it->fps > 1000) {
		release(im);
		im = NULL;
	}
	if (!im)
		return false;
	release(a->shown);
	a->shown = im;
	return true;
}

/* LVGL counts the time a frame took to read, so a late frame doesn't delay those after it. */
static void show_frame(void *var, int32_t frame) {
	lv_obj_t *obj = var;
	struct art *a = art_of(obj);
	if (frame > a->frames->frames || a->shown->item == a->frames + frame - 1)
		return;
	if (next_frame(a, (unsigned)frame))
		lv_obj_invalidate(obj);
	else
		ui_app_icon_stop(obj);
}

static void frames_done(lv_anim_t *anim) {
	show_still(anim->var, art_of(anim->var));
}

void ui_app_icon_play(lv_obj_t *obj, const char *app) {
	struct art *a = art_of(obj);
	char key[APP_KEY_LEN], second[APP_KEY_LEN];
	if (!a || !a->im || ui_test.noanim || a->shown)
		return;
	app_keys(app, key, second);
	for (unsigned i = 0; i < G[FW89_ICONS_APPS].n; i++) {
		const struct ui_pack *p = G[FW89_ICONS_APPS].packs[i];
		const struct ui_pack_item *it = ui_pack_find_frames(p, key, a->max);
		if (!it && *second)
			it = ui_pack_find_frames(p, second, a->max);
		if (!it) {
			/* A pack's own still picture doesn't move as another pack's. */
			if (a->im->pack == p)
				return;
			continue;
		}
		a->pack = p;
		a->frames = it;
		if (!next_frame(a, 1))
			return;
		lv_obj_invalidate(obj);
		lv_anim_t anim;
		lv_anim_init(&anim);
		lv_anim_set_var(&anim, obj);
		lv_anim_set_exec_cb(&anim, show_frame);
		lv_anim_set_completed_cb(&anim, frames_done);
		/* The value after the last frame comes as the time ends: the last one has its time, too. */
		lv_anim_set_values(&anim, 1, it->frames + 1);
		lv_anim_set_duration(&anim, it->frames * 1000u / it->fps);
		lv_anim_start(&anim);
		return;
	}
}

void ui_app_icon_stop(lv_obj_t *obj) {
	struct art *a = art_of(obj);
	if (!a || !a->shown)
		return;
	lv_anim_delete(obj, show_frame);
	show_still(obj, a);
}
