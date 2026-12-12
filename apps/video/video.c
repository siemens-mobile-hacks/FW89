/* SPDX-License-Identifier: MIT */
/*
 * Video: the player Files opens videos in (doc/ui/README.md, "Video"; doc/video.md). One
 * screen, the picture fitted between the bars, or full screen turned to landscape, and its Info
 * screen. fw89/video.h decodes on a thread of its own; a 20 ms timer copies its newest picture
 * into the view and draws the time over it while paused, scrubbing or just after a key.
 */
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <fw89/fw89.h>

#define TICK_MS   20
#define OSD_MS    3000
#define FULL_OSD_MS 2000 /* full screen: the time only around a scrub, seek, play or pause */
#define PATH_LEN  256
#define VIEW_NONE 0xffffffffu

struct player {
	fw89_app *app;
	fw89_screen *s, *info_s;
	fw89_video *fv;
	fw89_timer *tick;
	char path[PATH_LEN * 2], dir[PATH_LEN];
	char **names;
	unsigned n, at;
	int err;
	struct fw89_video_info info;
	enum fw89_video_state state;

	uint16_t *box; /* the image element's pixels: box_w x box_h, black around the picture */
	int box_w, box_h, pw, ph, turns; /* the picture: pw x ph, centred in the box */
	uint32_t seq;
	fw89_el img;
	bool has_img, in_front;

	uint32_t osd_until, osd_drawn; /* osd_drawn: the second shown, VIEW_NONE when hidden */
	uint8_t lr_role;
	bool scrubbing, call_paused;
	uint32_t scrub_ms;
};

static struct player *player_of(fw89_app *app) {
	return fw89_app_data(app);
}

/* --- The time over the picture ---------------------------------------------------------------- */

/* 3 x 5 digits, ':' and '/', a row a byte (bits 2..0, left to right). */
static const uint8_t glyphs[12][5] = {{7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7},
        {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1}, {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1},
        {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7}, {0, 2, 0, 2, 0}, {1, 1, 2, 4, 4}};

/* Drawing in the picture's own orientation: turned (counter-clockwise), its x runs up the box
   and its y from the box's left to its right. */
struct osd {
	struct player *p;
	int lw, lh, sc;
};

static uint16_t *at(const struct osd *o, int x, int y) {
	const struct player *p = o->p;
	if (p->turns)
		return &p->box[(size_t)(p->box_h - 1 - x) * p->box_w + y];
	return &p->box[(size_t)y * p->box_w + x];
}

static void fill(const struct osd *o, int x, int y, int w, int h, uint16_t c) {
	for (int j = y; j < y + h; j++)
		for (int i = x; i < x + w; i++)
			if (i >= 0 && j >= 0 && i < o->lw && j < o->lh)
				*at(o, i, j) = c;
}

static int text(const struct osd *o, int x, int y, const char *t, uint16_t c) {
	for (; *t; t++) {
		int g = *t == ':' ? 10 : *t == '/' ? 11 : *t >= '0' && *t <= '9' ? *t - '0' : -1;
		if (g >= 0)
			for (int r = 0; r < 5; r++)
				for (int b = 0; b < 3; b++)
					if (glyphs[g][r] & (4 >> b))
						fill(o, x + b * o->sc, y + r * o->sc, o->sc, o->sc, c);
		x += 4 * o->sc;
	}
	return x;
}

static void clock_text(char *buf, size_t len, uint32_t ms) {
	uint32_t s = ms / 1000;
	if (s >= 3600)
		snprintf(buf, len, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60),
		        (unsigned)(s % 60));
	else
		snprintf(buf, len, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

static struct osd osd_of(struct player *p) {
	struct osd o = {.p = p, .lw = p->turns ? p->box_h : p->box_w};
	o.lh = p->turns ? p->box_w : p->box_h;
	o.sc = o.lw >= 240 ? 3 : 2;
	return o;
}

static int band_h(const struct osd *o) {
	return 9 * o->sc;
}

static uint32_t shown_ms(struct player *p) {
	return p->scrubbing ? p->scrub_ms : fw89_video_position(p->fv);
}

static void draw_osd(struct player *p) {
	struct osd o = osd_of(p);
	int y0 = o.lh - band_h(&o), sc = o.sc;
	for (int j = y0; j < o.lh; j++)
		for (int i = 0; i < o.lw; i++) {
			uint16_t *px = at(&o, i, j);
			*px = (uint16_t)((*px >> 1) & 0x7bef);
		}
	uint32_t pos = shown_ms(p), d = p->info.duration_ms;
	int bw = o.lw - 4 * sc, done = d ? (int)((uint64_t)bw * (pos < d ? pos : d) / d) : 0;
	fill(&o, 2 * sc, y0 + sc, bw, sc, fw89_rgb(96, 96, 96));
	fill(&o, 2 * sc, y0 + sc, done, sc, fw89_rgb565(FW89_C_ACCENT));
	char a[16], b[16], line[40];
	clock_text(a, sizeof(a), pos);
	clock_text(b, sizeof(b), d);
	snprintf(line, sizeof(line), d ? "%s/%s" : "%s", a, b);
	text(&o, 2 * sc, y0 + 3 * sc, line, fw89_rgb(255, 255, 255));
	if (p->state != FW89_VIDEO_PLAYING && !p->scrubbing) {
		int x = o.lw - 2 * sc - 5 * sc;
		fill(&o, x, y0 + 3 * sc, 2 * sc, 5 * sc, fw89_rgb(255, 255, 255));
		fill(&o, x + 3 * sc, y0 + 3 * sc, 2 * sc, 5 * sc, fw89_rgb(255, 255, 255));
	}
}

static bool osd_visible(const struct player *p) {
	bool shown = p->scrubbing || (int32_t)(p->osd_until - fw89_ms()) > 0;
	return p->turns ? shown : shown || p->state != FW89_VIDEO_PLAYING;
}

/* Where the picture goes in the box: the engine copies it there directly. */
static uint16_t *pic_at(const struct player *p) {
	return &p->box[(size_t)((p->box_h - p->ph) / 2) * p->box_w + (p->box_w - p->pw) / 2];
}

/* The band under the time, black where it is outside the picture. */
static void clear_band(struct player *p, const struct osd *o) {
	int ox = (p->box_w - p->pw) / 2, oy = (p->box_h - p->ph) / 2;
	for (int j = o->lh - band_h(o); j < o->lh; j++)
		for (int i = 0; i < o->lw; i++) {
			int bx = p->turns ? j : i, by = p->turns ? p->box_h - 1 - i : j;
			if (bx < ox || bx >= ox + p->pw || by < oy || by >= oy + p->ph)
				*at(o, i, j) = 0;
		}
}

/* The time over the picture when shown. fresh: the engine just copied a new picture into the
   box; otherwise its last one is copied again, from under a time drawn before. */
static void compose(struct player *p, bool fresh) {
	struct osd o = osd_of(p);
	if (!fresh) {
		uint32_t seq = 0;
		if (p->fv && fw89_video_frame(p->fv, pic_at(p), p->box_w, &seq))
			p->seq = seq;
	}
	clear_band(p, &o);
	if (osd_visible(p)) {
		draw_osd(p);
		p->osd_drawn = shown_ms(p) / 1000;
	} else {
		p->osd_drawn = VIEW_NONE;
	}
	if (p->has_img && p->s)
		fw89_el_refresh(p->s, p->img);
}

/* The time over the picture for a while; in full screen nothing covers the picture. */
static void show_osd(struct player *p) {
	if (!p->turns)
		p->osd_until = fw89_ms() + OSD_MS;
}

/* After a scrub, seek, play or pause: in full screen too, more briefly. */
static void show_seek_osd(struct player *p) {
	p->osd_until = fw89_ms() + (p->turns ? FULL_OSD_MS : OSD_MS);
}

static void fmt(char *buf, size_t len, const char *key, int pairs, ...);

/* --- Playing ---------------------------------------------------------------------------------- */

static void layout(struct player *p) {
	int w = fw89_ui_size(FW89_SIZE_SCREEN_W), h = fw89_ui_size(FW89_SIZE_SCREEN_H);
	if (!p->turns)
		h -= fw89_ui_size(FW89_SIZE_STATUS_BAR) + fw89_ui_size(FW89_SIZE_HEADER) +
		     fw89_ui_size(FW89_SIZE_SOFTKEY_BAR);
	if (w != p->box_w || h != p->box_h || !p->box) {
		uint16_t *box = calloc((size_t)w * h, 2);
		if (!box)
			return;
		free(p->box);
		p->box = box;
		p->box_w = w;
		p->box_h = h;
	} else {
		memset(p->box, 0, (size_t)w * h * 2);
	}
	if (!p->fv)
		return;
	int pw, ph;
	fw89_video_view(p->fv, w, h, p->turns, &pw, &ph);
	p->pw = pw > 0 && pw <= w ? pw : 0;
	p->ph = ph > 0 && ph <= h ? ph : 0;
	p->seq = 0; /* the box was cleared: the picture again */
}

static void set_state(struct player *p, enum fw89_video_state st) {
	if (st == p->state)
		return;
	p->state = st;
	fw89_app_keep_screen_on(p->app, st == FW89_VIDEO_PLAYING);
	if (p->s)
		fw89_screen_rebuild(p->s); /* the centre softkey's icon */
}

static void tick(void *ctx) {
	struct player *p = ctx;
	if (!p->fv || !p->pw || !p->box)
		return;
	bool got = fw89_video_frame(p->fv, pic_at(p), p->box_w, &p->seq);
	set_state(p, fw89_video_state(p->fv));
	uint32_t want = osd_visible(p) ? shown_ms(p) / 1000 : VIEW_NONE;
	if (got || want != p->osd_drawn)
		compose(p, got);
}

static void ticking(struct player *p, bool on) {
	if (on && !p->tick && p->fv)
		p->tick = fw89_timer_start(p->app, TICK_MS, true, tick, p);
	else if (!on && p->tick) {
		fw89_timer_stop(p->tick);
		p->tick = NULL;
	}
}

static void pause_video(struct player *p) {
	if (p->fv && p->state == FW89_VIDEO_PLAYING) {
		fw89_video_pause(p->fv);
		set_state(p, FW89_VIDEO_PAUSED);
	}
}

static void play_pause(struct player *p) {
	if (!p->fv)
		return;
	if (p->state == FW89_VIDEO_PLAYING) {
		pause_video(p);
	} else {
		if (p->state == FW89_VIDEO_ENDED)
			fw89_video_seek(p->fv, 0);
		if (fw89_video_play(p->fv) == 0)
			set_state(p, FW89_VIDEO_PLAYING);
		p->call_paused = false;
	}
	show_seek_osd(p);
	tick(p);
}

static void close_video(struct player *p) {
	ticking(p, false);
	fw89_video_close(p->fv);
	p->fv = NULL;
	p->state = FW89_VIDEO_PAUSED;
	p->scrubbing = false;
	p->lr_role = 0;
	fw89_app_keep_screen_on(p->app, false);
	p->pw = p->ph = 0;
	p->seq = 0;
}

static void open_current(struct player *p, bool play) {
	close_video(p);
	if (p->n)
		snprintf(p->path, sizeof(p->path), "%s%s%s", p->dir,
		        p->dir[0] && p->dir[strlen(p->dir) - 1] != '/' ? "/" : "", p->names[p->at]);
	fw89_app_set_label(p->app, fw89_path_name(p->path));
	p->err = fw89_video_open(p->path, &p->fv);
	if (p->err) {
		p->fv = NULL;
	} else {
		fw89_video_info(p->fv, &p->info);
		if (!p->info.sound && p->info.audio[0]) {
			char t[48];
			fmt(t, sizeof(t), "video.no_sound", 1, "codec", p->info.audio);
			fw89_toast(t, FW89_ICON_INFO | FW89_ICON_FILL);
		}
		layout(p);
		if (play && fw89_video_play(p->fv) == 0)
			p->state = FW89_VIDEO_PLAYING;
		fw89_app_keep_screen_on(p->app, p->state == FW89_VIDEO_PLAYING);
		show_osd(p);
		if (p->in_front)
			ticking(p, true);
	}
	if (p->s)
		fw89_screen_rebuild(p->s);
}

/* --- The folder ------------------------------------------------------------------------------- */

static int by_name(const void *a, const void *b) {
	return fw89_collate(*(char *const *)a, *(char *const *)b);
}

static void free_names(struct player *p) {
	for (unsigned i = 0; i < p->n; i++)
		free(p->names[i]);
	free(p->names);
	p->names = NULL;
	p->n = p->at = 0;
}

/* The videos in path's folder, path among them even if its name isn't a video's. */
static void load_folder(struct player *p, const char *path) {
	free_names(p);
	size_t pl = fw89_path_parent_len(path);
	snprintf(p->dir, sizeof(p->dir), "%.*s", (int)pl, path);
	const char *self = fw89_path_name(path);
	unsigned cap = 0;
	DIR *d = opendir(p->dir);
	struct dirent *e;
	while (d && (e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.' || (!fw89_video_name(e->d_name) && strcmp(e->d_name, self)))
			continue;
		if (p->n == cap) {
			char **m = realloc(p->names, (cap = cap ? cap * 2 : 16) * sizeof(*m));
			if (!m)
				break;
			p->names = m;
		}
		if ((p->names[p->n] = strdup(e->d_name)) != NULL)
			p->n++;
	}
	if (d)
		closedir(d);
	qsort(p->names, p->n, sizeof(*p->names), by_name);
	for (unsigned i = 0; i < p->n; i++)
		if (!strcmp(p->names[i], self))
			p->at = i;
	if (!p->n)
		p->dir[0] = '\0'; /* the folder can't be listed: path alone */
}

static void step(struct player *p, bool forward) {
	if (p->n < 2)
		return;
	p->at = (p->at + (forward ? 1 : p->n - 1)) % p->n;
	open_current(p, true);
}

/* --- Info ------------------------------------------------------------------------------------- */

#define INFO_ROWS 10

struct info {
	unsigned n;
	const char *label[INFO_ROWS];
	char value[INFO_ROWS][96];
};

static void info_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct info *in = fw89_screen_ctx(s);
	r->label = fw89_tr(in->label[i]);
	r->sub = in->value[i];
	r->flags = FW89_ROW_KV | FW89_ROW_DATA2;
}

static void info_build(fw89_screen *s) {
	struct info *in = fw89_screen_ctx(s);
	fw89_title(s, fw89_tr("video.info_title"));
	fw89_list(s, in->n, FW89_ROW_DOUBLE, info_row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
}

static void info_destroy(fw89_screen *s) {
	struct player *p = player_of(fw89_screen_app(s));
	if (p && p->info_s == s)
		p->info_s = NULL;
	free(fw89_screen_ctx(s));
}

static const struct fw89_screen_def info_def = {
        .id = "video-info", .build = info_build, .destroy = info_destroy};

/* The string of key with each {name} replaced by its value; pairs of name and value. */
static void fmt(char *buf, size_t len, const char *key, int pairs, ...) {
	const char *src = fw89_tr(key);
	size_t o = 0;
	va_list ap;
	while (*src && o + 1 < len) {
		bool done = false;
		if (*src == '{') {
			va_start(ap, pairs);
			for (int i = 0; i < pairs && !done; i++) {
				const char *name = va_arg(ap, const char *), *value = va_arg(ap, const char *);
				size_t nl = strlen(name);
				if (!strncmp(src + 1, name, nl) && src[1 + nl] == '}') {
					o += (size_t)snprintf(buf + o, len - o, "%s", value);
					src += nl + 2;
					done = true;
				}
			}
			va_end(ap);
		}
		if (!done)
			buf[o++] = *src++;
		if (o >= len)
			o = len - 1;
	}
	buf[o] = '\0';
}

static void info_add(struct info *in, const char *label, const char *value) {
	if (in->n >= INFO_ROWS)
		return;
	in->label[in->n] = label;
	snprintf(in->value[in->n], sizeof(in->value[0]), "%s", value);
	in->n++;
}

static void kbps(char *buf, size_t len, uint32_t bps) {
	char k[16];
	snprintf(k, sizeof(k), "%u", (unsigned)((bps + 500) / 1000));
	fmt(buf, len, "video.kbps_value", 1, "kbps", k);
}

static void push_info(struct player *p) {
	if (!p->fv)
		return;
	struct info *in = calloc(1, sizeof(*in));
	if (!in)
		return;
	const struct fw89_video_info *vi = &p->info;
	char a[96], b[48], c[16];
	info_add(in, "video.name_label", fw89_path_name(p->path));
	info_add(in, "video.container", vi->container);
	char w[12], h[12];
	snprintf(w, sizeof(w), "%d", vi->w);
	snprintf(h, sizeof(h), "%d", vi->h);
	fmt(a, sizeof(a), "video.picture_value", 3, "codec", vi->video, "w", w, "h", h);
	if (vi->reduced)
		snprintf(a + strlen(a), sizeof(a) - strlen(a), ", %s", fw89_tr("video.reduced"));
	info_add(in, "video.picture", a);
	if (vi->fps_x100) {
		snprintf(c, sizeof(c), "%u.%02u", (unsigned)(vi->fps_x100 / 100),
		        (unsigned)(vi->fps_x100 % 100));
		fmt(a, sizeof(a), "video.fps_value", 1, "fps", c);
		info_add(in, "video.frame_rate", a);
	}
	if (vi->video_bps) {
		kbps(a, sizeof(a), vi->video_bps);
		info_add(in, "video.video_rate", a);
	}
	if (!vi->audio[0]) {
		info_add(in, "video.sound", fw89_tr("video.sound_none"));
	} else if (!vi->sound) {
		fmt(a, sizeof(a), "video.sound_silent", 1, "codec", vi->audio);
		info_add(in, "video.sound", a);
	} else {
		snprintf(c, sizeof(c), "%u", (unsigned)((vi->audio_rate + 500) / 1000));
		const char *ch = vi->audio_channels > 1 ? fw89_tr("video.stereo") : fw89_tr("video.mono");
		fmt(a, sizeof(a), "video.sound_value", 3, "codec", vi->audio, "khz", c, "ch", ch);
		info_add(in, "video.sound", a);
	}
	if (vi->audio_bps && vi->audio[0]) {
		kbps(a, sizeof(a), vi->audio_bps);
		info_add(in, "video.sound_rate", a);
	}
	if (vi->duration_ms) {
		clock_text(a, sizeof(a), vi->duration_ms);
		info_add(in, "video.duration", a);
	}
	struct fw89_video_stats st;
	fw89_video_stats(p->fv, &st);
	snprintf(b, sizeof(b), "%u", (unsigned)st.dropped);
	snprintf(c, sizeof(c), "%u", (unsigned)(st.shown + st.dropped));
	fmt(a, sizeof(a), "video.dropped_value", 2, "dropped", b, "total", c);
	info_add(in, "video.dropped", a);
	struct stat sb;
	if (stat(p->path, &sb) == 0) {
		fw89_format_size(a, sizeof(a), (uint64_t)sb.st_size);
		info_add(in, "video.file_size", a);
	}
	pause_video(p);
	if (!(p->info_s = fw89_screen_push(p->app, &info_def, in)))
		free(in);
}

/* --- The screen ------------------------------------------------------------------------------- */

static void rotate(struct player *p) {
	p->turns ^= 1;
	if (p->turns)
		p->osd_until = fw89_ms(); /* full screen starts with the picture alone */
	else
		show_osd(p);
	if (p->s)
		fw89_screen_rebuild(p->s);
}

static const char *error_key(int err) {
	switch (err) {
		case -EFBIG:
			return "video.err_big";
		case -ENOMEM:
			return "video.err_memory";
		case -ENOTSUP:
			return "video.err_kind";
		case -EBUSY:
			return "video.err_busy";
		case -ENOENT:
		case -EIO:
			return "video.err_read";
		default:
			return "video.err_damaged";
	}
}

static void view_build(fw89_screen *s) {
	struct player *p = player_of(fw89_screen_app(s));
	p->s = s;
	p->has_img = false;
	fw89_screen_style(s, p->turns && p->fv ? FW89_SCREEN_FULLSCREEN : FW89_SCREEN_NO_PAD);
	fw89_title_data(s, fw89_path_name(p->path));
	fw89_softkeys(s, fw89_tr("ui.options"),
	        !p->fv                           ? FW89_ICON_NONE
	        : p->state == FW89_VIDEO_PLAYING ? FW89_ICON_PAUSE
	                                         : FW89_ICON_PLAY,
	        fw89_tr("ui.back"));
	if (!p->fv) {
		if (p->err)
			fw89_empty(
			        s, FW89_ICON_WARNING, fw89_tr("video.cant_open"), fw89_tr(error_key(p->err)));
		else
			fw89_empty(s, FW89_ICON_PLAY, fw89_path_name(p->path), "");
		return;
	}
	layout(p);
	if (!p->box)
		return;
	fw89_el root = fw89_panel(s, FW89_GAP_0);
	p->img = fw89_el_image(s, root, 0, p->box, p->box_w, p->box_h, p->box_w);
	p->has_img = true;
	if (p->pw)
		compose(p, false);
}

static void scrub(struct player *p, bool forward, unsigned repeats) {
	if (!p->fv)
		return;
	if (!p->scrubbing) {
		p->scrubbing = true;
		p->scrub_ms = fw89_video_position(p->fv);
	}
	uint32_t step = repeats < 20 ? 2000 : repeats < 40 ? 5000 : 10000, d = p->info.duration_ms;
	if (forward) {
		uint32_t last = d > 1000 ? d - 1000 : 0;
		p->scrub_ms = d && p->scrub_ms + step > last ? (last > p->scrub_ms ? last : p->scrub_ms)
		                                             : p->scrub_ms + step;
	} else {
		p->scrub_ms = p->scrub_ms > step ? p->scrub_ms - step : 0;
	}
	tick(p);
}

static void scrub_end(struct player *p) {
	p->scrubbing = false;
	if (p->fv && fw89_video_seek(p->fv, p->scrub_ms) == 0 && p->state == FW89_VIDEO_ENDED &&
	        fw89_video_play(p->fv) == 0)
		set_state(p, FW89_VIDEO_PLAYING);
	show_seek_osd(p);
	tick(p);
}

static void volume_step(int d) {
	unsigned v = fw89_audio_volume();
	if (d > 0 && v < FW89_VOLUME_MAX)
		v++;
	else if (d < 0 && v > 0)
		v--;
	fw89_audio_set_volume(v);
	fw89_hud(v, FW89_VOLUME_MAX);
}

static const char *const option_keys[] = {"video.rotate", "video.info"};

static void option_chosen(fw89_screen *s, int i) {
	struct player *p = player_of(fw89_screen_app(s));
	if (i == 0)
		rotate(p);
	else if (i == 1)
		push_info(p);
}

static void options(struct player *p) {
	const char *items[2];
	for (size_t i = 0; i < 2; i++)
		items[i] = fw89_tr(option_keys[i]);
	fw89_sheet(p->s, NULL, items, 2, 0, option_chosen);
}

static bool view_key(fw89_screen *s, const struct fw89_key *k) {
	struct player *p = player_of(fw89_screen_app(s));
	bool press = k->type == FW89_KEY_PRESS;
	if (k->role == FW89_ROLE_LEFT || k->role == FW89_ROLE_RIGHT) {
		bool forward = k->role == FW89_ROLE_RIGHT;
		/* A short press goes to the next or previous video at its release; a held one scrubs,
		   and seeks once at the release. */
		if (press) {
			p->lr_role = k->role;
			p->scrubbing = false;
		} else if (k->type == FW89_KEY_REPEAT && p->lr_role == k->role) {
			scrub(p, forward, k->count);
		} else if (k->type == FW89_KEY_RELEASE && p->lr_role == k->role) {
			p->lr_role = 0;
			if (p->scrubbing)
				scrub_end(p);
			else
				step(p, forward);
		} else {
			return false;
		}
		return true;
	}
	if (k->type != FW89_KEY_PRESS && k->type != FW89_KEY_REPEAT)
		return false;
	switch (k->role) {
		case FW89_ROLE_UP:
		case FW89_ROLE_DOWN:
			volume_step(k->role == FW89_ROLE_UP ? 1 : -1);
			return true;
		case FW89_ROLE_CENTER:
			if (press)
				play_pause(p);
			return true;
		case FW89_ROLE_SOFT_LEFT:
			if (press)
				options(p);
			return true;
		default:
			break;
	}
	if (!press)
		return false;
	if (k->code == FW89_KC_HASH) {
		rotate(p);
		return true;
	}
	switch (fw89_key_digit(k)) {
		case 5:
			push_info(p);
			return true;
		default:
			show_osd(p);
			return false;
	}
}

static const char *view_where(fw89_screen *s) {
	return fw89_path_name(player_of(fw89_screen_app(s))->path);
}

static void view_destroy(fw89_screen *s) {
	struct player *p = player_of(fw89_screen_app(s));
	if (p->s == s) {
		p->s = NULL;
		p->has_img = false;
	}
}

static const struct fw89_screen_def view_def = {.id = "video",
        .build = view_build,
        .key = view_key,
        .destroy = view_destroy,
        .where = view_where};

/* --- The app ---------------------------------------------------------------------------------- */

/* A call coming in or going out pauses the video; it stays paused after the call. */
static void on_event(const struct fw89_event *ev, void *ctx) {
	struct player *p = ctx;
	uint8_t st = ev->u.call.state;
	if (ev->type == FW89_EV_CALL && st != FW89_CALL_NONE && st != FW89_CALL_ENDED &&
	        p->state == FW89_VIDEO_PLAYING) {
		pause_video(p);
		p->call_paused = true;
	}
}

static int video_create(fw89_app *app) {
	struct player *p = calloc(1, sizeof(*p));
	if (!p)
		return -ENOMEM;
	p->app = app;
	p->osd_drawn = VIEW_NONE;
	p->in_front = true;
	fw89_app_set_data(app, p);
	fw89_subscribe(app, FW89_EV_MASK(FW89_EV_CALL), on_event, p);
	p->s = fw89_screen_push(app, &view_def, NULL);
	return p->s ? 0 : -ENOMEM;
}

static void open_path(fw89_app *app, const char *arg, bool play) {
	struct player *p = player_of(app);
	if (!arg || arg[0] != '/' || !p->s)
		return;
	if (p->info_s)
		fw89_screen_pop(p->info_s);
	p->turns = 0;
	load_folder(p, arg);
	snprintf(p->path, sizeof(p->path), "%s", arg);
	open_current(p, play);
}

static void video_open_arg(fw89_app *app, const char *arg) {
	open_path(app, arg, true);
}

static void video_destroy(fw89_app *app) {
	struct player *p = player_of(app);
	if (!p)
		return;
	close_video(p);
	free_names(p);
	free(p->box);
	free(p);
}

static void video_pause_app(fw89_app *app) {
	struct player *p = player_of(app);
	p->in_front = false;
	pause_video(p);
	ticking(p, false);
}

static void video_resume(fw89_app *app) {
	struct player *p = player_of(app);
	p->in_front = true;
	ticking(p, true);
	show_osd(p);
}

/* Waits, on the UI thread, until the engine has shown a picture and then none for 300 ms (5 s at
   most): the walks' and tests' still frames after a cue, seek or turn. */
static void settle(struct player *p) {
	const struct timespec ten = {0, 10 * 1000 * 1000};
	bool any = false;
	for (int i = 0, idle = 0; p->fv && p->pw && p->box && i < 500 && (!any || idle < 30); i++) {
		if (fw89_video_frame(p->fv, pic_at(p), p->box_w, &p->seq)) {
			any = true;
			idle = 0;
			compose(p, true);
		} else {
			idle++;
		}
		nanosleep(&ten, NULL);
	}
	if (p->fv)
		set_state(p, fw89_video_state(p->fv));
	if (p->pw && p->box)
		compose(p, false);
}

/* fw89 video open PATH: as Files opens it; cue PATH: the same, paused at the start (the walks'
   still frames); play, pause, seek MS, rotate, info, settle; state. */
static int video_command(fw89_app *app, int argc, char *argv[]) {
	struct player *p = player_of(app);
	if (argc == 2 && (!strcmp(argv[0], "open") || !strcmp(argv[0], "cue"))) {
		open_path(app, argv[1], argv[0][0] == 'o');
		return 0;
	}
	if (argc == 2 && !strcmp(argv[0], "seek") && p->fv) {
		fw89_video_seek(p->fv, (uint32_t)strtoul(argv[1], NULL, 10));
		show_seek_osd(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "play")) {
		if (p->state != FW89_VIDEO_PLAYING)
			play_pause(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "pause")) {
		pause_video(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "rotate")) {
		rotate(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "settle")) {
		settle(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "info")) {
		push_info(p);
		return 0;
	}
	if (argc == 1 && !strcmp(argv[0], "state")) {
		static const char *const names[] = {"paused", "playing", "ended", "failed"};
		struct fw89_video_stats st = {0};
		if (p->fv)
			fw89_video_stats(p->fv, &st);
		printf("video: %s %s pos %u dur %u shown %u dropped %u av %d view %dx%d turns %d err "
		       "%d decoded %u sound %d osd %d%s\n",
		        fw89_path_name(p->path), p->fv ? names[p->state & 3] : "closed",
		        (unsigned)(p->fv ? fw89_video_position(p->fv) : 0), (unsigned)p->info.duration_ms,
		        (unsigned)st.shown, (unsigned)st.dropped, (int)st.av_ms, p->pw, p->ph, p->turns,
		        p->err, (unsigned)st.decoded, p->fv && p->info.sound, p->fv && osd_visible(p),
		        p->call_paused ? " call" : "");
		return 0;
	}
	return -1;
}

const struct fw89_app_def fw89_app_video = {.id = "video",
        .name = "video.name",
        .status = "video.status",
        .icon = FW89_ICON_PLAY,
        .create = video_create,
        .resume = video_resume,
        .pause = video_pause_app,
        .destroy = video_destroy,
        .open = video_open_arg,
        .menu_hidden = true,
        .command = video_command};
