/* SPDX-License-Identifier: MIT */
/* fw89/picture.h on services/mediad's decoders (mediad/picture.h). */
#include <fw89/system/picture.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <fw89/picture.h>
#include <mediad/picture.h>

_Static_assert((int)FW89_PICTURE_BMX == (int)PIC_BMX, "Picture formats must match");

struct wrap {
	struct fw89_picture pub; /* first: the app's pointer */
	struct pic *p;
	bool (*progress)(unsigned, void *);
	void *context;
};

static void info_of(const struct pic_info *in, struct fw89_picture_info *out) {
	out->format = in->format;
	out->animated = (in->flags & PIC_F_ANIMATED) != 0;
	out->progressive = (in->flags & PIC_F_PROGRESSIVE) != 0;
	out->interlaced = (in->flags & PIC_F_INTERLACED) != 0;
	out->has_transparency = (in->flags & PIC_F_ALPHA) != 0;
	out->lossless = (in->flags & PIC_F_LOSSLESS) != 0;
	out->unsupported = (in->flags & PIC_F_UNSUPPORTED) != 0;
	out->is_preview = (in->flags & PIC_F_PREVIEW) != 0;
	out->quarter_turns = in->turns;
	out->frame_count = in->frames;
	out->width = in->w;
	out->height = in->h;
}

static void sync(struct wrap *w) {
	w->pub.pixels = w->p->px;
	w->pub.width = w->p->w;
	w->pub.height = w->p->h;
	w->pub.frame_ms = w->p->delay_ms;
	w->pub.frame_number = w->p->frame;
	w->pub.peak_memory_bytes = w->p->mem_peak;
}

bool fw89_picture_name(const char *name) {
	static const char *const ext[] = {"jpg", "jpeg", "jpe", "jfif", "png", "gif", "webp", "bmp",
	        "dib", "wbmp", "wbm", "tga", "ppm", "pgm", "pnm", "ico", "cur", "bmx"};
	const char *dot = strrchr(name, '.');
	if (!dot || strchr(dot, '/'))
		return false;
	for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++)
		if (!strcasecmp(dot + 1, ext[i]))
			return true;
	return false;
}

int fw89_picture_get_info(const char *path, struct fw89_picture_info *info) {
	struct pic_info in = {0};
	int ret = pic_probe(path, &in);
	info_of(&in, info);
	return ret;
}

const char *fw89_picture_format_name(enum fw89_picture_format format) {
	static const char *const names[] = {
	        "", "JPEG", "PNG", "GIF", "WebP", "BMP", "WBMP", "TGA", "PNM", "ICO", "BMX"};
	return (unsigned)format < sizeof(names) / sizeof(names[0]) ? names[format] : "";
}

static bool report_progress(void *ctx, unsigned per_mille) {
	struct wrap *w = ctx;
	return w->progress(per_mille, w->context);
}

static int wrap_open(const char *path, const void *data, size_t len,
        const struct fw89_picture_options *o, struct fw89_picture **out) {
	if (!out)
		return -EINVAL;
	*out = NULL;
	if (!o || (!path && !data) || o->mode > FW89_PICTURE_MODE_THUMBNAIL ||
	        (o->crop_enabled && (!o->crop.width || !o->crop.height)))
		return -EINVAL;
	static const uint32_t flags[] = {[FW89_PICTURE_MODE_PREVIEW] = PIC_OPEN_PREVIEW,
	        [FW89_PICTURE_MODE_FAST] = PIC_OPEN_NATIVE,
	        [FW89_PICTURE_MODE_THUMBNAIL] = PIC_OPEN_THUMB | PIC_OPEN_STILL};
	struct wrap *w = calloc(1, sizeof(*w));
	if (!w)
		return -ENOMEM;
	w->progress = o->progress;
	w->context = o->context;
	struct pic_opts po = {.max_w = o->max_width, .max_h = o->max_height,
	        .bg = o->background_rgb, .progress = o->progress ? report_progress : NULL,
	        .ctx = w, .flags = flags[o->mode]};
	if (o->crop_enabled) {
		po.crop.x = o->crop.x;
		po.crop.y = o->crop.y;
		po.crop.w = o->crop.width;
		po.crop.h = o->crop.height;
	}
	int ret = path ? pic_open(path, &po, &w->p) : pic_open_mem(data, len, &po, &w->p);
	if (ret) {
		free(w);
		return ret;
	}
	info_of(&w->p->info, &w->pub.info);
	sync(w);
	*out = &w->pub;
	return 0;
}

int fw89_picture_open(
        const char *path, const struct fw89_picture_options *o, struct fw89_picture **out) {
	return wrap_open(path, NULL, 0, o, out);
}

int fw89_picture_open_from_memory(const void *data, size_t len, const struct fw89_picture_options *o,
        struct fw89_picture **out) {
	return wrap_open(NULL, data, len, o, out);
}

int fw89_picture_load_next_frame(struct fw89_picture *p) {
	struct wrap *w = (struct wrap *)p;
	int ret = pic_next(w->p);
	sync(w);
	return ret;
}

void fw89_picture_close(struct fw89_picture *p) {
	struct wrap *w = (struct wrap *)p;
	if (!w)
		return;
	pic_close(w->p);
	free(w);
}
