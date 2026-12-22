/* SPDX-License-Identifier: MIT */
/* The engine's own sound decoders (pcm.h): FFmpeg's integer ones, Tremor and libopus. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <libavutil/channel_layout.h>

#include "pcm.h"

#ifndef FW89_VIDEO_VORBIS
#define FW89_VIDEO_VORBIS 0
#endif
#ifndef FW89_VIDEO_OPUS
#define FW89_VIDEO_OPUS 0
#endif

#if FW89_VIDEO_VORBIS
#include "ivorbiscodec.h"
#include "codec_internal.h"
#endif
#if FW89_VIDEO_OPUS
#include <opus_multistream.h>
#endif

#include "ff.h"

#define MAX_CH      8
#define Q14         16384
#define OPUS_MAX_FR 5760 /* 120 ms at 48 kHz */

enum backend {
	B_LAVC,
	B_VORBIS,
	B_OPUS
};

struct vpcm {
	enum backend b;
	int in_ch, out_ch;
	uint32_t rate;
	int16_t gl[MAX_CH], gr[MAX_CH];
	int16_t *raw, *out; /* in_ch interleaved; out_ch interleaved */
	size_t raw_cap, out_cap; /* samples: the channels can change from frame to frame */

	AVCodecContext *dec;
	AVFrame *frame;
#if FW89_VIDEO_VORBIS
	vorbis_info vi;
	vorbis_comment vc;
	vorbis_dsp_state *vd;
	int64_t packetno;
#endif
#if FW89_VIDEO_OPUS
	OpusMSDecoder *od;
	int skip; /* samples still to drop at the start (pre-skip) */
#endif
};

static int16_t clip16(int32_t x) {
	return (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
}

/* --- Mixing down ---------------------------------------------------------------------------- */

void vpcm_mix_gains(const AVChannelLayout *layout, int in, int16_t *left, int16_t *right) {
	const int full = Q14, side = 11585 /* 1/sqrt(2) */, half = Q14 / 2;
	AVChannelLayout def = {0};
	int32_t sl = 0, sr = 0;

	if (!layout || layout->order == AV_CHANNEL_ORDER_UNSPEC || layout->nb_channels != in) {
		av_channel_layout_default(&def, in);
		layout = &def;
	}
	for (int c = 0; c < in; c++) {
		int l = half, r = half;

		switch (av_channel_layout_channel_from_index(layout, (unsigned)c)) {
			case AV_CHAN_FRONT_LEFT:
			case AV_CHAN_STEREO_LEFT:
			case AV_CHAN_FRONT_LEFT_OF_CENTER:
			case AV_CHAN_WIDE_LEFT:
				l = full;
				r = 0;
				break;
			case AV_CHAN_FRONT_RIGHT:
			case AV_CHAN_STEREO_RIGHT:
			case AV_CHAN_FRONT_RIGHT_OF_CENTER:
			case AV_CHAN_WIDE_RIGHT:
				l = 0;
				r = full;
				break;
			case AV_CHAN_FRONT_CENTER:
			case AV_CHAN_TOP_FRONT_CENTER:
				l = r = side;
				break;
			case AV_CHAN_LOW_FREQUENCY:
			case AV_CHAN_LOW_FREQUENCY_2:
				l = r = 0;
				break;
			case AV_CHAN_BACK_LEFT:
			case AV_CHAN_SIDE_LEFT:
			case AV_CHAN_SURROUND_DIRECT_LEFT:
			case AV_CHAN_TOP_FRONT_LEFT:
			case AV_CHAN_TOP_BACK_LEFT:
			case AV_CHAN_TOP_SIDE_LEFT:
			case AV_CHAN_SIDE_SURROUND_LEFT:
				l = side;
				r = 0;
				break;
			case AV_CHAN_BACK_RIGHT:
			case AV_CHAN_SIDE_RIGHT:
			case AV_CHAN_SURROUND_DIRECT_RIGHT:
			case AV_CHAN_TOP_FRONT_RIGHT:
			case AV_CHAN_TOP_BACK_RIGHT:
			case AV_CHAN_TOP_SIDE_RIGHT:
			case AV_CHAN_SIDE_SURROUND_RIGHT:
				l = 0;
				r = side;
				break;
			default:
				break;
		}
		left[c] = (int16_t)l;
		right[c] = (int16_t)r;
		sl += l;
		sr += r;
	}
	/* No more than full scale on either side, as FFmpeg's normalised mixdown. */
	int32_t most = sl > sr ? sl : sr;
	if (most > full)
		for (int c = 0; c < in; c++) {
			left[c] = (int16_t)(left[c] * full / most);
			right[c] = (int16_t)(right[c] * full / most);
		}
	av_channel_layout_uninit(&def);
}

static bool reserve(int16_t **b, size_t *cap, size_t frames, int ch) {
	size_t samples = frames * (size_t)ch;
	if (samples <= *cap)
		return true;
	int16_t *n = realloc(*b, samples * sizeof(int16_t));
	if (!n)
		return false;
	*b = n;
	*cap = samples;
	return true;
}

/* raw (in_ch interleaved) to the output, mixed down when there are more than two channels. */
static void emit(struct vpcm *p, const int16_t *raw, int frames, int64_t pts, vpcm_out out,
        void *ctx) {
	if (frames <= 0)
		return;
	if (p->in_ch == p->out_ch) {
		out(ctx, raw, frames, p->rate, pts);
		return;
	}
	if (!reserve(&p->out, &p->out_cap, (size_t)frames, p->out_ch))
		return;
	for (int i = 0; i < frames; i++, raw += p->in_ch) {
		int32_t l = 0, r = 0;
		for (int c = 0; c < p->in_ch; c++) {
			l += raw[c] * p->gl[c];
			r += raw[c] * p->gr[c];
		}
		p->out[2 * i] = clip16(l >> 14);
		p->out[2 * i + 1] = clip16(r >> 14);
	}
	out(ctx, p->out, frames, p->rate, pts);
}

static void set_channels(struct vpcm *p, int in, const AVChannelLayout *layout) {
	p->in_ch = in;
	p->out_ch = in > 2 ? 2 : in;
	if (in > 2 && in <= MAX_CH)
		vpcm_mix_gains(layout, in, p->gl, p->gr);
}

/* --- FFmpeg --------------------------------------------------------------------------------- */

static int16_t sample(const AVFrame *f, int c, int i, int nch) {
	const uint8_t *d = av_sample_fmt_is_planar(f->format) ? f->extended_data[c] : f->data[0];
	int k = av_sample_fmt_is_planar(f->format) ? i : i * nch + c;

	switch (f->format) {
		case AV_SAMPLE_FMT_U8:
		case AV_SAMPLE_FMT_U8P:
			return (int16_t)((d[k] - 128) * 256);
		case AV_SAMPLE_FMT_S16:
		case AV_SAMPLE_FMT_S16P:
			return ((const int16_t *)(const void *)d)[k];
		case AV_SAMPLE_FMT_S32:
		case AV_SAMPLE_FMT_S32P:
			return (int16_t)(((const int32_t *)(const void *)d)[k] >> 16);
		case AV_SAMPLE_FMT_FLT:
		case AV_SAMPLE_FMT_FLTP: {
			float x = ((const float *)(const void *)d)[k] * 32768.0f;
			return clip16((int32_t)(x < 0 ? x - 0.5f : x + 0.5f));
		}
		default:
			return 0;
	}
}

static void lavc_frame(struct vpcm *p, const AVFrame *f, vpcm_out out, void *ctx) {
	int nch = f->ch_layout.nb_channels, n = f->nb_samples;

	if (nch < 1 || nch > MAX_CH || n <= 0)
		return;
	if (nch != p->in_ch)
		set_channels(p, nch, &f->ch_layout);
	if (f->sample_rate > 0)
		p->rate = (uint32_t)f->sample_rate;
	/* emit and its consumer finish before av_frame_unref. Mono planar
	   S16 has the same sample order as one-channel packed S16. */
	bool packed = f->format == AV_SAMPLE_FMT_S16 ||
	              (nch == 1 && f->format == AV_SAMPLE_FMT_S16P);
	if (packed && !((uintptr_t)f->data[0] & 1u)) {
		emit(p, (const int16_t *)(const void *)f->data[0], n, f->best_effort_timestamp, out, ctx);
		return;
	}
	if (!reserve(&p->raw, &p->raw_cap, (size_t)n, nch))
		return;
	int16_t *o = p->raw;
	if (packed) {
		memcpy(o, f->data[0], (size_t)n * nch * sizeof(int16_t));
	} else if (f->format == AV_SAMPLE_FMT_S16P) {
		for (int c = 0; c < nch; c++) {
			const int16_t *s = (const int16_t *)(const void *)f->extended_data[c];
			for (int i = 0; i < n; i++)
				o[i * nch + c] = s[i];
		}
	} else if (f->format == AV_SAMPLE_FMT_S32P) {
		for (int c = 0; c < nch; c++) {
			const int32_t *s = (const int32_t *)(const void *)f->extended_data[c];
			for (int i = 0; i < n; i++)
				o[i * nch + c] = (int16_t)(s[i] >> 16);
		}
	} else {
		for (int i = 0; i < n; i++)
			for (int c = 0; c < nch; c++)
				o[i * nch + c] = sample(f, c, i, nch);
	}
	emit(p, p->raw, n, f->best_effort_timestamp, out, ctx);
}

static int lavc_open(struct vpcm *p, const AVCodecParameters *par) {
	const AVCodec *c = avcodec_find_decoder(par->codec_id);
	AVDictionary *o = NULL;

	if (!c)
		return -ENOTSUP;
	p->dec = avcodec_alloc_context3(c);
	p->frame = av_frame_alloc();
	if (!p->dec || !p->frame || avcodec_parameters_to_context(p->dec, par) < 0)
		return -ENOMEM;
	p->dec->thread_count = 1;
	/* AC-3 mixes down before its transforms, cheaper than all six channels. */
	av_dict_set(&o, "downmix", "stereo", 0);
	int r = avcodec_open2(p->dec, c, &o);
	av_dict_free(&o);
	if (r < 0)
		return -ENOTSUP;
	return 0;
}

static int lavc_decode(struct vpcm *p, const AVPacket *pkt, vpcm_out out, void *ctx) {
	int r = avcodec_send_packet(p->dec, pkt);

	while (avcodec_receive_frame(p->dec, p->frame) == 0) {
		lavc_frame(p, p->frame, out, ctx);
		av_frame_unref(p->frame);
	}
	return r == AVERROR(EAGAIN) ? 0 : r;
}

/* Vorbis's channel orders (its specification, 4.3.9; Opus's mapping family 1 too) as FFmpeg's
   layouts. */
static void vorbis_layout(int ch, AVChannelLayout *l) {
	static const enum AVChannel order[9][8] = {{AV_CHAN_NONE}, {AV_CHAN_FRONT_CENTER},
	        {AV_CHAN_FRONT_LEFT, AV_CHAN_FRONT_RIGHT},
	        {AV_CHAN_FRONT_LEFT, AV_CHAN_FRONT_CENTER, AV_CHAN_FRONT_RIGHT},
	        {AV_CHAN_FRONT_LEFT, AV_CHAN_FRONT_RIGHT, AV_CHAN_BACK_LEFT, AV_CHAN_BACK_RIGHT},
	        {AV_CHAN_FRONT_LEFT, AV_CHAN_FRONT_CENTER, AV_CHAN_FRONT_RIGHT, AV_CHAN_BACK_LEFT,
	                AV_CHAN_BACK_RIGHT},
	        {AV_CHAN_FRONT_LEFT, AV_CHAN_FRONT_CENTER, AV_CHAN_FRONT_RIGHT, AV_CHAN_BACK_LEFT,
	                AV_CHAN_BACK_RIGHT, AV_CHAN_LOW_FREQUENCY},
	        {AV_CHAN_FRONT_LEFT, AV_CHAN_FRONT_CENTER, AV_CHAN_FRONT_RIGHT, AV_CHAN_SIDE_LEFT,
	                AV_CHAN_SIDE_RIGHT, AV_CHAN_BACK_CENTER, AV_CHAN_LOW_FREQUENCY},
	        {AV_CHAN_FRONT_LEFT, AV_CHAN_FRONT_CENTER, AV_CHAN_FRONT_RIGHT, AV_CHAN_SIDE_LEFT,
	                AV_CHAN_SIDE_RIGHT, AV_CHAN_BACK_LEFT, AV_CHAN_BACK_RIGHT,
	                AV_CHAN_LOW_FREQUENCY}};

	if (ch < 1 || ch > 8 || av_channel_layout_custom_init(l, ch) < 0) {
		av_channel_layout_default(l, ch);
		return;
	}
	for (int i = 0; i < ch; i++)
		l->u.map[i].id = order[ch][i];
}

/* --- Vorbis (Tremor) ------------------------------------------------------------------------ */

#if FW89_VIDEO_VORBIS
/* The three headers from Xiph lacing (Matroska's and Ogg's extradata). */
static int xiph_split(const uint8_t *d, int len, const uint8_t *hdr[3], int hlen[3]) {
	if (len < 3 || d[0] != 2)
		return -1;
	int o = 1;
	for (int i = 0; i < 2; i++) {
		hlen[i] = 0;
		while (o < len && d[o] == 255)
			hlen[i] += d[o++];
		if (o >= len)
			return -1;
		hlen[i] += d[o++];
	}
	hlen[2] = len - o - hlen[0] - hlen[1];
	if (hlen[2] <= 0)
		return -1;
	hdr[0] = d + o;
	hdr[1] = hdr[0] + hlen[0];
	hdr[2] = hdr[1] + hlen[1];
	return 0;
}

struct tpacket {
	ogg_buffer buf;
	ogg_reference ref;
	ogg_packet op;
};

static void tpacket(struct tpacket *t, const uint8_t *d, int len, int64_t no) {
	memset(t, 0, sizeof(*t));
	t->buf.data = (unsigned char *)d;
	t->buf.size = len;
	t->buf.refcount = 1;
	t->ref.buffer = &t->buf;
	t->ref.length = len;
	t->op.packet = len > 0 ? &t->ref : NULL;
	t->op.bytes = len;
	t->op.b_o_s = no == 0;
	t->op.packetno = no;
	t->op.granulepos = -1;
}

static int vorbis_open(struct vpcm *p, const AVCodecParameters *par) {
	const uint8_t *hdr[3];
	int hlen[3];
	struct tpacket t;

	if (xiph_split(par->extradata, par->extradata_size, hdr, hlen) < 0)
		return -ENOTSUP;
	vorbis_info_init(&p->vi);
	vorbis_comment_init(&p->vc);
	for (int i = 0; i < 3; i++) {
		tpacket(&t, hdr[i], hlen[i], i);
		if (vorbis_dsp_headerin(&p->vi, &p->vc, &t.op) < 0)
			return -ENOTSUP;
	}
	if (p->vi.channels < 1 || p->vi.channels > MAX_CH)
		return -ENOTSUP;
	p->vd = vorbis_dsp_create(&p->vi);
	if (!p->vd)
		return -ENOMEM;
	AVChannelLayout l;
	vorbis_layout(p->vi.channels, &l);
	set_channels(p, p->vi.channels, &l);
	av_channel_layout_uninit(&l);
	p->rate = (uint32_t)p->vi.rate;
	p->packetno = 3;
	return 0;
}

static int vorbis_decode(struct vpcm *p, const AVPacket *pkt, vpcm_out out, void *ctx) {
	struct tpacket t;
	int64_t pts = pkt->pts;

	tpacket(&t, pkt->data, pkt->size, p->packetno++);
	if (vorbis_dsp_synthesis(p->vd, &t.op, 1) < 0)
		return AVERROR_INVALIDDATA;
	for (;;) {
		int n = vorbis_dsp_pcmout(p->vd, NULL, 0);
		if (n <= 0)
			break;
		if (!reserve(&p->raw, &p->raw_cap, (size_t)n, p->in_ch))
			return AVERROR(ENOMEM);
		n = vorbis_dsp_pcmout(p->vd, p->raw, n);
		vorbis_dsp_read(p->vd, n);
		emit(p, p->raw, n, pts, out, ctx);
		pts = AV_NOPTS_VALUE;
	}
	return 0;
}
#endif

/* --- Opus (libopus) ------------------------------------------------------------------------- */

#if FW89_VIDEO_OPUS
/* OpusHead (RFC 7845, 5.1): the decoder for its channel mapping. */
static int xopus_open(struct vpcm *p, const AVCodecParameters *par) {
	const uint8_t *h = par->extradata;
	int len = par->extradata_size, ch, streams, coupled, err;
	unsigned char map[255];

	if (len >= 19 && memcmp(h, "OpusHead", 8) == 0) {
		ch = h[9];
		p->skip = h[10] | h[11] << 8;
		if (h[18] == 0) {
			if (ch < 1 || ch > 2)
				return -ENOTSUP;
			streams = 1;
			coupled = ch == 2;
			map[0] = 0;
			map[1] = 1;
		} else {
			if (len < 21 + ch)
				return -ENOTSUP;
			streams = h[19];
			coupled = h[20];
			memcpy(map, h + 21, (size_t)ch);
		}
	} else {
		/* No header (MP4 without dOps): a stereo stream. */
		ch = par->ch_layout.nb_channels == 1 ? 1 : 2;
		streams = 1;
		coupled = ch == 2;
		map[0] = 0;
		map[1] = 1;
	}
	if (ch < 1 || ch > MAX_CH)
		return -ENOTSUP;
	p->od = opus_multistream_decoder_create(48000, ch, streams, coupled, map, &err);
	if (!p->od)
		return err == OPUS_ALLOC_FAIL ? -ENOMEM : -ENOTSUP;
	if (len >= 19 && memcmp(h, "OpusHead", 8) == 0) {
		int16_t gain = (int16_t)(h[16] | h[17] << 8);
		if (gain)
			opus_multistream_decoder_ctl(p->od, OPUS_SET_GAIN(gain));
	}
	AVChannelLayout l;
	vorbis_layout(ch, &l);
	set_channels(p, ch, &l);
	av_channel_layout_uninit(&l);
	p->rate = 48000;
	return 0;
}

static int xopus_decode(struct vpcm *p, const AVPacket *pkt, vpcm_out out, void *ctx) {
	if (!reserve(&p->raw, &p->raw_cap, OPUS_MAX_FR, p->in_ch))
		return AVERROR(ENOMEM);
	int n = opus_multistream_decode(
	        p->od, pkt->data, (opus_int32)pkt->size, p->raw, OPUS_MAX_FR, 0);
	if (n < 0)
		return AVERROR_INVALIDDATA;
	int skip = p->skip < n ? p->skip : n;
	p->skip -= skip;
	int64_t pts = pkt->pts;
	emit(p, p->raw + (size_t)skip * p->in_ch, n - skip, pts, out, ctx);
	return 0;
}
#endif

/* --- The interface -------------------------------------------------------------------------- */

bool vpcm_supported(enum AVCodecID id) {
	if (id == AV_CODEC_ID_VORBIS)
		return FW89_VIDEO_VORBIS;
	if (id == AV_CODEC_ID_OPUS)
		return FW89_VIDEO_OPUS;
	const AVCodec *c = avcodec_find_decoder(id);
	return c && c->type == AVMEDIA_TYPE_AUDIO;
}

struct vpcm *vpcm_open(const AVCodecParameters *par) {
	struct vpcm *p = calloc(1, sizeof(*p));
	int r = -ENOTSUP;

	if (!p)
		return NULL;
	p->rate = par->sample_rate > 0 ? (uint32_t)par->sample_rate : 0;
	set_channels(p, par->ch_layout.nb_channels > 0 ? par->ch_layout.nb_channels : 2,
	        &par->ch_layout);
	switch (par->codec_id) {
#if FW89_VIDEO_VORBIS
		case AV_CODEC_ID_VORBIS:
			p->b = B_VORBIS;
			r = vorbis_open(p, par);
			break;
#endif
#if FW89_VIDEO_OPUS
		case AV_CODEC_ID_OPUS:
			p->b = B_OPUS;
			r = xopus_open(p, par);
			break;
#endif
		default:
			if (par->codec_id == AV_CODEC_ID_VORBIS || par->codec_id == AV_CODEC_ID_OPUS)
				break;
			p->b = B_LAVC;
			r = lavc_open(p, par);
			break;
	}
	if (r < 0 || p->in_ch < 1 || p->in_ch > MAX_CH) {
		vpcm_close(p);
		return NULL;
	}
	return p;
}

void vpcm_close(struct vpcm *p) {
	if (!p)
		return;
	avcodec_free_context(&p->dec);
	av_frame_free(&p->frame);
#if FW89_VIDEO_VORBIS
	if (p->vd)
		vorbis_dsp_destroy(p->vd);
	if (p->b == B_VORBIS) {
		vorbis_comment_clear(&p->vc);
		vorbis_info_clear(&p->vi);
	}
#endif
#if FW89_VIDEO_OPUS
	if (p->od)
		opus_multistream_decoder_destroy(p->od);
#endif
	free(p->raw);
	free(p->out);
	free(p);
}

void vpcm_flush(struct vpcm *p) {
	if (p->dec)
		avcodec_flush_buffers(p->dec);
#if FW89_VIDEO_VORBIS
	if (p->vd)
		vorbis_dsp_restart(p->vd);
#endif
#if FW89_VIDEO_OPUS
	if (p->od)
		opus_multistream_decoder_ctl(p->od, OPUS_RESET_STATE);
#endif
}

int vpcm_channels(const struct vpcm *p) {
	return p->out_ch;
}

uint32_t vpcm_rate(const struct vpcm *p) {
	return p->rate;
}

int vpcm_decode(struct vpcm *p, const AVPacket *pkt, vpcm_out out, void *ctx) {
	switch (p->b) {
#if FW89_VIDEO_VORBIS
		case B_VORBIS:
			return vorbis_decode(p, pkt, out, ctx);
#endif
#if FW89_VIDEO_OPUS
		case B_OPUS:
			return xopus_decode(p, pkt, out, ctx);
#endif
		default:
			return lavc_decode(p, pkt, out, ctx);
	}
}
