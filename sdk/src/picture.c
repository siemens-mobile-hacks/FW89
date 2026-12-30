/* SPDX-License-Identifier: MIT */
/* fw89/picture.h on services/mediad's decoders (mediad/picture.h). */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <fw89/picture.h>
#include <mediad/picture.h>

_Static_assert(
        (int)FW89_PICTURE_ICO == (int)PIC_ICO && FW89_PICTURE_UNSUPPORTED == PIC_F_UNSUPPORTED &&
                FW89_PICTURE_ANIMATED == PIC_F_ANIMATED && FW89_PICTURE_PREVIEW == PIC_F_PREVIEW &&
                FW89_PICTURE_OPEN_PREVIEW == PIC_OPEN_PREVIEW &&
                FW89_PICTURE_OPEN_NATIVE == PIC_OPEN_NATIVE,
        "fw89/picture.h follows mediad/picture.h");

struct wrap {
	struct fw89_picture pub; /* first: the app's pointer */
	struct pic *p;
};

static void info_of(const struct pic_info *in, struct fw89_picture_info *out) {
	out->format = in->format;
	out->flags = in->flags;
	out->turns = in->turns;
	out->frames = in->frames;
	out->w = in->w;
	out->h = in->h;
}

static void sync(struct wrap *w) {
	w->pub.px = w->p->px;
	w->pub.w = w->p->w;
	w->pub.h = w->p->h;
	w->pub.delay_ms = w->p->delay_ms;
	w->pub.frame = w->p->frame;
	w->pub.mem_peak = w->p->mem_peak;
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

int fw89_picture_probe(const char *path, struct fw89_picture_info *info) {
	struct pic_info in = {0};
	int ret = pic_probe(path, &in);
	info_of(&in, info);
	return ret;
}

const char *fw89_picture_format_name(int format) {
	static const char *const names[] = {
	        "", "JPEG", "PNG", "GIF", "WebP", "BMP", "WBMP", "TGA", "PNM", "ICO", "BMX"};
	return format >= 0 && format < (int)(sizeof(names) / sizeof(names[0])) ? names[format] : "";
}

static int wrap_open(const char *path, const void *data, size_t len,
        const struct fw89_picture_opts *o, struct fw89_picture **out) {
	struct pic_opts po = {.max_w = o->max_w,
	        .max_h = o->max_h,
	        .bg = o->bg,
	        .progress = o->progress,
	        .ctx = o->ctx,
	        .crop = {o->crop.x, o->crop.y, o->crop.w, o->crop.h},
	        .flags = o->flags};
	struct wrap *w = calloc(1, sizeof(*w));
	*out = NULL;
	if (!w)
		return -ENOMEM;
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
        const char *path, const struct fw89_picture_opts *o, struct fw89_picture **out) {
	return wrap_open(path, NULL, 0, o, out);
}

int fw89_picture_open_mem(const void *data, size_t len, const struct fw89_picture_opts *o,
        struct fw89_picture **out) {
	return wrap_open(NULL, data, len, o, out);
}

int fw89_picture_next(struct fw89_picture *p) {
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
