/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum fw89_picture_format {
	FW89_PICTURE_UNKNOWN,
	FW89_PICTURE_JPEG,
	FW89_PICTURE_PNG,
	FW89_PICTURE_GIF,
	FW89_PICTURE_WEBP,
	FW89_PICTURE_BMP,
	FW89_PICTURE_WBMP,
	FW89_PICTURE_TGA,
	FW89_PICTURE_PNM,
	FW89_PICTURE_ICO,
	FW89_PICTURE_BMX
};

#define FW89_STRUCT_V_PICTURE_INFO 1
struct fw89_picture_info {
	uint8_t format;        /* enum fw89_picture_format */
	uint8_t quarter_turns; /* clockwise, to show it upright */
	uint16_t frame_count;
	uint32_t width, height;
	bool animated; /* more than one frame */
	bool progressive;
	bool interlaced;
	bool has_transparency;
	bool lossless;
	bool unsupported; /* fw89_picture_open refuses it */
	bool is_preview;  /* too large to decode: this is the small picture inside the file */
};

enum fw89_picture_mode {
	FW89_PICTURE_MODE_FIT,     /* scaled to fit the box */
	FW89_PICTURE_MODE_PREVIEW, /* only the small picture inside a JPEG, at once */
	FW89_PICTURE_MODE_FAST,    /* a JPEG without the second scaling: up to twice the box */
	/* Since 1.2. The small picture inside a JPEG if there is one, else the first frame, scaled to
	   fit. The box is for the picture turned upright (info.quarter_turns), and an animation counts
	   as a still, so that nothing after the frame is read. */
	FW89_PICTURE_MODE_THUMBNAIL
};
#define FW89_STRUCT_V_PICTURE_OPTIONS 1
struct fw89_picture_options {
	uint32_t max_width, max_height; /* the box the copy fits in */
	uint32_t background_rgb;        /* 0xRRGGBB, under transparent pixels */
	uint8_t mode;                   /* enum fw89_picture_mode */
	bool crop_enabled;
	struct {
		uint32_t x, y, width, height;
	} crop;                                              /* positive dimensions when enabled */
	bool (*progress)(unsigned per_mille, void *context); /* false cancels; may be NULL */
	void *context;
};

#define FW89_STRUCT_V_PICTURE 1
struct fw89_picture {
	struct fw89_picture_info info;
	uint16_t *pixels; /* RGB565, width x height */
	uint32_t width, height;
	uint32_t frame_ms;          /* an animation: how long this frame shows */
	uint32_t frame_number;      /* from 0 */
	uint32_t peak_memory_bytes; /* bytes the decoding took (JPEG), else 0 */
};

/* Worker only. Consumes the picture and releases its decoded pixels and any borrow of the source
 * buffer. */
void fw89_picture_close(struct fw89_picture *picture);

/* Returns the static display name of a picture format, such as JPEG. */
const char *fw89_picture_format_name(enum fw89_picture_format format);

/* Worker only. Probes file contents and returns the format, dimensions and features. No pixel
 * decode is required, but counting an animation's frames reads the whole file. */
int fw89_picture_get_info(const char *path, struct fw89_picture_info *out);

/* Worker only. Decodes into the current buffer and wraps to frame zero. A still image is unchanged.
 */
int fw89_picture_load_next_frame(struct fw89_picture *picture);

/* Worker only. Decodes the first frame. On success, close once. Pixel data is borrowed until the
 * next frame or close. */
int fw89_picture_open(
        const char *path, const struct fw89_picture_options *options, struct fw89_picture **out);

/* Worker only. Keeps the input bytes borrowed and unchanged through picture_close. On failure, *out
 * is NULL. */
int fw89_picture_open_from_memory(const void *data, size_t size,
        const struct fw89_picture_options *options, struct fw89_picture **out);

#ifdef __cplusplus
}
#endif
