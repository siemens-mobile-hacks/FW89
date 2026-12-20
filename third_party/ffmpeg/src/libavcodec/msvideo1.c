/*
 * Microsoft Video-1 Decoder
 * Copyright (C) 2003 The FFmpeg project
 *
 * This file is part of FFmpeg.
 *
 * FFmpeg is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FFmpeg is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FFmpeg; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

/**
 * @file
 * Microsoft Video-1 Decoder by Mike Melanson (melanson@pcisys.net)
 * For more information about the MS Video-1 format, visit:
 *   http://www.pcisys.net/~melanson/codecs/
 */

#include <string.h>

#include "libavutil/internal.h"
#include "libavutil/intreadwrite.h"
#include "libavutil/video_hint.h"
#include "avcodec.h"
#include "codec_internal.h"
#include "decode.h"

#define PALETTE_COUNT 256
#define CHECK_STREAM_PTR(n) \
  if ((stream_ptr + n) > s->size ) { \
    av_log(s->avctx, AV_LOG_ERROR, " MS Video-1 warning: stream_ptr out of bounds (%d >= %d)\n", \
      stream_ptr + n, s->size); \
    return; \
  }

typedef struct Msvideo1Context {

    AVCodecContext *avctx;
    AVFrame *frame;

    const unsigned char *buf;
    int size;

    int mode_8bit;  /* if it's not 8-bit, it's 16-bit */

    uint32_t pal[256];
    unsigned runs;
    AVVideoRect rect[384];
} Msvideo1Context;

static av_cold int msvideo1_decode_init(AVCodecContext *avctx)
{
    Msvideo1Context *s = avctx->priv_data;

    s->avctx = avctx;

    if (avctx->width < 4 || avctx->height < 4)
        return AVERROR_INVALIDDATA;

    /* figure out the colorspace based on the presence of a palette */
    if (s->avctx->bits_per_coded_sample == 8) {
        s->mode_8bit = 1;
        avctx->pix_fmt = AV_PIX_FMT_PAL8;
        if (avctx->extradata_size >= AVPALETTE_SIZE)
            memcpy(s->pal, avctx->extradata, AVPALETTE_SIZE);
    } else {
        s->mode_8bit = 0;
        avctx->pix_fmt = AV_PIX_FMT_RGB555;
    }

    s->frame = av_frame_alloc();
    if (!s->frame)
        return AVERROR(ENOMEM);

    return 0;
}

static void msvideo1_decode_8bit(Msvideo1Context *s)
{
    int block_ptr, pixel_ptr;
    int total_blocks;
    int pixel_x, pixel_y;  /* pixel width and height iterators */
    int block_x, block_y;  /* block width and height iterators */
    int blocks_wide, blocks_high;  /* width and height in 4x4 blocks */
    int block_inc;
    int row_dec;

    /* decoding parameters */
    int stream_ptr;
    unsigned char byte_a, byte_b;
    unsigned short flags;
    int skip_blocks;
    unsigned char colors[8];
    unsigned char *pixels = s->frame->data[0];
    int stride = s->frame->linesize[0];

    stream_ptr = 0;
    skip_blocks = 0;
    blocks_wide = s->avctx->width / 4;
    blocks_high = s->avctx->height / 4;
    total_blocks = blocks_wide * blocks_high;
    block_inc = 4;
    row_dec = stride + 4;

    for (block_y = blocks_high; block_y > 0; block_y--) {
        block_ptr = ((block_y * 4) - 1) * stride;
        for (block_x = blocks_wide; block_x > 0; block_x--) {
            /* check if this block should be skipped */
            if (skip_blocks) {
                block_ptr += block_inc;
                skip_blocks--;
                total_blocks--;
                continue;
            }

            pixel_ptr = block_ptr;

            /* get the next two bytes in the encoded data stream */
            CHECK_STREAM_PTR(2);
            byte_a = s->buf[stream_ptr++];
            byte_b = s->buf[stream_ptr++];

            /* check if the decode is finished */
            if ((byte_a == 0) && (byte_b == 0) && (total_blocks == 0))
                return;
            else if ((byte_b & 0xFC) == 0x84) {
                /* skip code, but don't count the current block */
                skip_blocks = ((byte_b - 0x84) << 8) + byte_a - 1;
            } else if (byte_b < 0x80) {
                /* 2-color encoding */
                flags = (byte_b << 8) | byte_a;

                CHECK_STREAM_PTR(2);
                colors[0] = s->buf[stream_ptr++];
                colors[1] = s->buf[stream_ptr++];

                for (pixel_y = 0; pixel_y < 4; pixel_y++) {
                    for (pixel_x = 0; pixel_x < 4; pixel_x++, flags >>= 1)
                        pixels[pixel_ptr++] = colors[(flags & 0x1) ^ 1];
                    pixel_ptr -= row_dec;
                }
            } else if (byte_b >= 0x90) {
                /* 8-color encoding */
                flags = (byte_b << 8) | byte_a;

                CHECK_STREAM_PTR(8);
                memcpy(colors, &s->buf[stream_ptr], 8);
                stream_ptr += 8;

                for (pixel_y = 0; pixel_y < 4; pixel_y++) {
                    for (pixel_x = 0; pixel_x < 4; pixel_x++, flags >>= 1)
                        pixels[pixel_ptr++] =
                            colors[((pixel_y & 0x2) << 1) +
                                (pixel_x & 0x2) + ((flags & 0x1) ^ 1)];
                    pixel_ptr -= row_dec;
                }
            } else {
                /* 1-color encoding */
                colors[0] = byte_a;

                for (pixel_y = 0; pixel_y < 4; pixel_y++) {
                    for (pixel_x = 0; pixel_x < 4; pixel_x++)
                        pixels[pixel_ptr++] = colors[0];
                    pixel_ptr -= row_dec;
                }
            }

            block_ptr += block_inc;
            total_blocks--;
        }
    }

    /* make the palette available on the way out */
    if (s->avctx->pix_fmt == AV_PIX_FMT_PAL8)
        memcpy(s->frame->data[1], s->pal, AVPALETTE_SIZE);
}

/* A run of changed 4x4 blocks in one row. On a busy picture the
 * scaler can always use the complete frame instead. */
static inline void changed(Msvideo1Context *s, int start, int end, int row)
{
    if (start < end && s->runs < FF_ARRAY_ELEMS(s->rect))
        s->rect[s->runs++] = (AVVideoRect){ start * 4, row * 4, (end - start) * 4, 4 };
}

/* Every code and payload is an even number of bytes. Pick the ARM926
 * halfword loads once per packet, keeping byte loads for odd addresses. */
#define LOAD(p) (aligned ? AV_RL16A(p) : AV_RL16(p))
static av_always_inline void unpack16(Msvideo1Context *s, int aligned)
{
    const int width = s->avctx->width / 4, height = s->avctx->height / 4;
    const int stride = s->frame->linesize[0] / 2;
    uint16_t *pixels = (uint16_t *)s->frame->data[0];
    const uint8_t *p = s->buf, *end = p + s->size;
    int skip = 0, skipped = 0;

    s->runs = 0;
    for (int y = height - 1; y >= 0; y--) {
        int start = skip;
        if (skip >= width) {
            skip -= width;
            continue;
        }
        skip = 0;
        for (int x = start; x < width;) {
            uint16_t *out = pixels + (4 * y + 3) * stride + 4 * x;
            if (end - p < 2)
                goto truncated;
            unsigned flags = LOAD(p);
            p += 2;
            if ((flags & 0xfc00) == 0x8400) {
                int n = flags & 0x3ff;
                if (!n)
                    goto truncated;
                skipped += n;
                /* Merge short interior gaps. Repainting up to three
                 * skipped blocks costs less than another rectangle. */
                if (n > 3 || x + n >= width || start == x) {
                    changed(s, start, x, y);
                    start = x + n;
                }
                x += n;
                if (x > width)
                    skip = x - width;
                continue;
            }
            if (flags & 0x8000) {
                uint32_t pair = flags * 0x10001U;
                for (int i = 0; i < 4; i++) {
                    AV_WN32A(out - i * stride, pair);
                    AV_WN32A(out - i * stride + 2, pair);
                }
            } else {
                if (end - p < 4)
                    goto truncated;
                uint16_t a = LOAD(p), b = LOAD(p + 2);
                if (a & 0x8000) {
                    if (end - p < 16)
                        goto truncated;
                    for (int i = 0; i < 4; i++) {
                        int j = (i & 1) * 2 - (i & 2) * stride;
                        uint16_t c = LOAD(p + 4 * i), d = LOAD(p + 4 * i + 2);
                        unsigned f = flags >> ((i & 1) * 2 + (i & 2) * 4);
                        AV_WL32A(out + j, (f & 1 ? c : d) | ((unsigned)(f & 2 ? c : d) << 16));
                        AV_WL32A(out + j - stride, (f & 16 ? c : d) |
                                                   ((unsigned)(f & 32 ? c : d) << 16));
                    }
                    p += 16;
                } else {
                    uint32_t pairs[4] = { b * 0x10001U, a | (unsigned)b << 16,
                                         b | (unsigned)a << 16, a * 0x10001U };
                    for (int i = 0; i < 4; i++, flags >>= 4) {
                        AV_WL32A(out - i * stride, pairs[flags & 3]);
                        AV_WL32A(out - i * stride + 2, pairs[(flags >> 2) & 3]);
                    }
                    p += 4;
                }
            }
            x++;
        }
        changed(s, start, width, y);
    }
    /* Dense updates are cheaper to scale as a whole picture. */
    if (skipped >= width * height / 4)
        return;
truncated:
    s->runs = FF_ARRAY_ELEMS(s->rect);
}

#undef LOAD

static void msvideo1_decode_16bit(Msvideo1Context *s)
{
    if ((uintptr_t)s->buf & 1)
        unpack16(s, 0);
    else
        unpack16(s, 1);
}

static int msvideo1_decode_frame(AVCodecContext *avctx, AVFrame *rframe,
                                 int *got_frame, AVPacket *avpkt)
{
    const uint8_t *buf = avpkt->data;
    int buf_size = avpkt->size;
    Msvideo1Context *s = avctx->priv_data;
    int ret;

    s->buf = buf;
    s->size = buf_size;

    // Discard frame if its smaller than the minimum frame size
    if (buf_size < (avctx->width/4) * (avctx->height/4) / 512) {
        av_log(avctx, AV_LOG_ERROR, "Packet is too small\n");
        return AVERROR_INVALIDDATA;
    }

    if ((ret = ff_reget_buffer(avctx, s->frame, 0)) < 0)
        return ret;

    if (s->mode_8bit) {
        ff_copy_palette(s->pal, avpkt, avctx);
    }

    if (s->mode_8bit)
        msvideo1_decode_8bit(s);
    else
        msvideo1_decode_16bit(s);

    if ((ret = av_frame_ref(rframe, s->frame)) < 0)
        return ret;

    if (!s->mode_8bit && (avctx->flags2 & AV_CODEC_FLAG2_FAST) &&
        s->runs < FF_ARRAY_ELEMS(s->rect)) {
        AVVideoHint *hint = av_video_hint_create_side_data(rframe, s->runs);
        if (hint) {
            hint->type = AV_VIDEO_HINT_TYPE_CHANGED;
            if (s->runs)
                memcpy(av_video_hint_rects(hint), s->rect, s->runs * sizeof(*s->rect));
        }
    }

    *got_frame      = 1;

    /* report that the buffer was completely consumed */
    return buf_size;
}

static av_cold int msvideo1_decode_end(AVCodecContext *avctx)
{
    Msvideo1Context *s = avctx->priv_data;

    av_frame_free(&s->frame);

    return 0;
}

const FFCodec ff_msvideo1_decoder = {
    .p.name         = "msvideo1",
    CODEC_LONG_NAME("Microsoft Video 1"),
    .p.type         = AVMEDIA_TYPE_VIDEO,
    .p.id           = AV_CODEC_ID_MSVIDEO1,
    .priv_data_size = sizeof(Msvideo1Context),
    .init           = msvideo1_decode_init,
    .close          = msvideo1_decode_end,
    FF_CODEC_DECODE_CB(msvideo1_decode_frame),
    .p.capabilities = AV_CODEC_CAP_DR1,
};
