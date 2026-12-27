/* SPDX-License-Identifier: MIT */
/* A recording's timing and muxing (encode.h, "Recordings"; D140). */
#include <errno.h>
#include <string.h>

#include "encode/encode.h"

#define ALIGN(n) (((n) + 7u) & ~(size_t)7u)
#define AU_MAX   (768u * 2u)

struct enc_rec {
	struct enc_rec_config c;
	struct enc_mp4 mp4;
	struct enc_avi *avi; /* in the work memory, for AVI only */
	struct enc_ima ima;
	void *m4v; /* MP4: the MPEG-4 encoder's work; AVI: the JPEG encoder's */
	uint8_t *vop[2];
	size_t vop_cap;
	int pending; /* the vop[] holding the picture not yet written, -1: none */
	size_t pending_len;
	bool pending_key;
	uint64_t pending_ticks;
	bool started, cut;
	uint64_t t0, last_key;
	uint32_t sequence;
	int64_t fed; /* samples a channel given to the sound's frames, from the codec's start */
	size_t frame; /* samples a channel the sound codec takes */
	size_t fill;  /* samples a channel in pcm */
	int16_t pcm[ENC_REC_AAC_FRAME * 2];
	uint8_t au[AU_MAX];
	struct enc_rec_stats st;
};

static size_t vop_cap(unsigned width, unsigned height) {
	return (size_t)width * height / 2u + 4096u;
}

static size_t coder_work(const struct enc_rec_config *c) {
	struct enc_picture im = {c->width, c->height, NULL, NULL};
	return c->format == ENC_REC_AVI ? enc_jpeg_work(&im) + 8u : enc_m4v_work(c->width, c->height);
}

static size_t avi_work(const struct enc_rec_config *c) {
	return c->format == ENC_REC_AVI ? ALIGN(sizeof(struct enc_avi)) : 0;
}

size_t enc_rec_work(const struct enc_rec_config *c, size_t fragment) {
	return ALIGN(sizeof(struct enc_rec)) + avi_work(c) + ALIGN(fragment) + ALIGN(coder_work(c)) +
	       2u * ALIGN(vop_cap(c->width, c->height));
}

static uint64_t ticks(const struct enc_rec *r, uint64_t t_us) {
	return t_us > r->t0 ? (t_us - r->t0) * ENC_MP4_VIDEO_TIMESCALE / 1000000u : 0;
}

static bool avi(const struct enc_rec *r) {
	return r->c.format == ENC_REC_AVI;
}

static void count_fragments(struct enc_rec *r) {
	uint32_t done = avi(r) ? r->avi->syncs : r->mp4.sequence;
	r->st.fragments += done - r->sequence;
	r->sequence = done;
	r->st.bytes = avi(r) ? r->avi->pos : r->mp4.written;
	if (avi(r))
		r->st.dropped = r->avi->dropped;
}

/* The JPEG encoder's output into a coded-picture buffer. */
struct sink {
	uint8_t *p;
	size_t n, cap;
};

static int to_buffer(void *ctx, const void *data, size_t n) {
	struct sink *k = ctx;
	if (k->n + n > k->cap)
		return -ENOSPC;
	memcpy(k->p + k->n, data, n);
	k->n += n;
	return 0;
}

int enc_rec_begin(struct enc_rec **out, const struct enc_rec_config *c, void *work, size_t size,
        size_t fragment) {
	const bool is_avi = c->format == ENC_REC_AVI;
	if (c->format > ENC_REC_AVI || !c->width || !c->height || c->width % 16 || c->height % 16 ||
	        !c->write || size < enc_rec_work(c, fragment))
		return -EINVAL;
	if (is_avi ? !c->quality || c->quality > 100 || !c->fps || !c->pwrite ||
	                     (c->rate && c->channels != 1)
	           : !c->qp || c->qp > 31 || (c->rate && (!c->aac || !c->channels || c->channels > 2)))
		return -EINVAL;
	uint8_t *p = work;
	struct enc_rec *r = (struct enc_rec *)(void *)p;
	memset(r, 0, sizeof(*r));
	r->c = *c;
	if (is_avi)
		r->c.delay = 0; /* an IMA ADPCM block starts with its first sample */
	r->pending = -1;
	p += ALIGN(sizeof(*r));
	r->avi = is_avi ? (struct enc_avi *)(void *)p : NULL;
	p += avi_work(c);
	uint8_t *frag = p;
	p += ALIGN(fragment);
	r->m4v = p;
	p += ALIGN(coder_work(c));
	r->vop_cap = vop_cap(c->width, c->height);
	r->vop[0] = p;
	r->vop[1] = p + ALIGN(r->vop_cap);
	r->frame = is_avi ? ENC_IMA_BLOCK_SAMPLES : ENC_REC_AAC_FRAME;
	if (is_avi) {
		const struct enc_avi_config ac = {c->width, c->height, c->fps, c->rate, c->riff_max};
		int ret = enc_avi_begin(r->avi, &ac, c->write, c->pwrite, c->ctx, frag, fragment);
		if (ret)
			return ret;
		r->st.bytes = r->avi->pos;
		*out = r;
		return 0;
	}
	int ret = enc_m4v_init(r->m4v, c->fast, c->fast_size, c->width, c->height);
	if (ret)
		return ret;
	uint8_t config[ENC_M4V_CONFIG_MAX];
	size_t config_len = enc_m4v_config(r->m4v, config);
	const struct enc_mp4_config mc = {.width = c->width,
	        .height = c->height,
	        .fps = c->fps,
	        .video_config = config,
	        .video_config_len = config_len,
	        .audio = c->rate != 0,
	        .sample_rate = c->rate,
	        .audio_bitrate = c->audio_bitrate,
	        .channels = (uint16_t)c->channels,
	        .audio_config = c->audio_config,
	        .audio_config_len = c->audio_config_len};
	ret = enc_mp4_begin(&r->mp4, &mc, c->write, c->ctx, frag, fragment);
	if (ret)
		return ret;
	r->st.bytes = r->mp4.written;
	*out = r;
	return 0;
}

static int write_pending(struct enc_rec *r, uint64_t end_ticks) {
	if (r->pending < 0)
		return 0;
	uint64_t d = end_ticks > r->pending_ticks ? end_ticks - r->pending_ticks : 1;
	int ret = avi(r) ? enc_avi_video(r->avi, r->vop[r->pending], r->pending_len, (uint32_t)d,
	                           r->pending_key)
	                 : enc_mp4_video(&r->mp4, r->vop[r->pending], r->pending_len, (uint32_t)d,
	                           r->pending_key);
	r->st.duration_us = end_ticks * 1000000u / ENC_MP4_VIDEO_TIMESCALE;
	r->pending = -1;
	count_fragments(r);
	return ret;
}

void enc_rec_cut(struct enc_rec *r) {
	r->cut = true;
}

int enc_rec_picture(struct enc_rec *r, const struct enc_picture *im, uint64_t t_us) {
	if (im->width != r->c.width || im->height != r->c.height)
		return -EINVAL;
	if (!r->started) {
		r->started = true;
		r->t0 = r->last_key = t_us;
	}
	bool key = !r->st.pictures || t_us - r->last_key >= (uint64_t)r->c.key_ms * 1000u;
	int slot = r->pending == 0 ? 1 : 0;
	unsigned qp = r->c.qp;
	struct enc_m4v_stats vs;
	long n;
	if (avi(r)) {
		/* Every picture is a JPEG; key marks a sync point. A picture too large for the buffer is
		   coded again at a lower quality. */
		unsigned q = r->c.quality;
		for (;;) {
			struct sink k = {r->vop[slot], 0, r->vop_cap};
			int err = enc_jpeg(im, q, to_buffer, &k, r->m4v);
			n = err ? err : (long)k.n;
			if (n != -ENOSPC || q <= 10)
				break;
			r->st.retries++;
			q /= 2;
		}
		vs.key = key;
	} else
		for (;;) {
			n = enc_m4v_vop(r->m4v, im, (uint32_t)((t_us - r->t0) / 1000u), key || r->cut, qp,
			        r->vop[slot], r->vop_cap, &vs);
			if (n != -ENOSPC || qp == 31)
				break;
			r->st.retries++;
			qp = qp * 2 > 31 ? 31 : qp * 2;
		}
	if (n < 0)
		return (int)n;
	/* A VOP coded again after -ENOSPC is an I-VOP. A cut's stays inside its fragment: a series of
	   zoom steps would write and sync one for each. */
	key = vs.key && (key || !r->cut);
	r->cut = false;
	uint64_t now = ticks(r, t_us);
	int ret = write_pending(r, now);
	if (ret)
		return ret;
	r->pending = slot;
	r->pending_len = (size_t)n;
	r->pending_key = key;
	r->pending_ticks = now;
	r->st.pictures++;
	if (key) {
		r->st.keys++;
		r->last_key = t_us;
	}
	return 0;
}

static int sound_frame(struct enc_rec *r) {
	r->fill = 0;
	if (avi(r)) {
		enc_ima_block(&r->ima, r->pcm, r->au);
		r->st.sound_frames++;
		int ret = enc_avi_audio(r->avi, r->au, ENC_IMA_BLOCK);
		count_fragments(r);
		return ret;
	}
	long n = r->c.aac(r->c.aac_ctx, r->pcm, r->au, sizeof(r->au));
	if (n < 0)
		return (int)n;
	if (!n)
		return 0;
	r->st.sound_frames++;
	int ret = enc_mp4_audio(&r->mp4, r->au, (size_t)n, ENC_REC_AAC_FRAME);
	count_fragments(r);
	return ret;
}

/* Appends m samples a channel (NULL: silence). */
static int append(struct enc_rec *r, const int16_t *pcm, size_t m) {
	const unsigned ch = r->c.channels;
	while (m) {
		size_t k = r->frame - r->fill;
		if (k > m)
			k = m;
		int16_t *dst = r->pcm + r->fill * ch;
		if (pcm) {
			memcpy(dst, pcm, k * ch * sizeof(*pcm));
			pcm += k * ch;
		} else {
			memset(dst, 0, k * ch * sizeof(*dst));
		}
		r->fill += k;
		r->fed += (int64_t)k;
		m -= k;
		if (r->fill == r->frame) {
			int ret = sound_frame(r);
			if (ret)
				return ret;
		}
	}
	return 0;
}

int enc_rec_sound(struct enc_rec *r, const int16_t *pcm, size_t n, uint64_t t_us) {
	if (!r->c.rate)
		return -EINVAL;
	if (!r->started)
		return 0;
	const unsigned ch = r->c.channels;
	size_t m = n / ch;
	const int64_t rate = r->c.rate, slack = rate * ENC_REC_SLACK_US / 1000000;
	/* Where the block's first sample belongs in the codec's input. */
	int64_t start_us = (int64_t)(t_us - r->t0) - (int64_t)m * 1000000 / rate;
	int64_t at = start_us * rate / 1000000 - r->c.delay;
	int64_t diff = at - r->fed;
	if (diff > slack) {
		r->st.silence += (uint32_t)diff;
		int ret = append(r, NULL, (size_t)diff);
		if (ret)
			return ret;
	} else if (diff < -slack) {
		size_t cut = (size_t)-diff < m ? (size_t)-diff : m;
		r->st.cut += (uint32_t)cut;
		pcm += cut * ch;
		m -= cut;
	}
	return append(r, pcm, m);
}

int enc_rec_end(struct enc_rec *r, uint64_t t_us) {
	int ret = 0;
	if (r->pending >= 0) {
		uint64_t end = ticks(r, t_us);
		if (end <= r->pending_ticks)
			end = r->pending_ticks + ENC_MP4_VIDEO_TIMESCALE / (r->c.fps ? r->c.fps : 10);
		ret = write_pending(r, end);
	}
	int flushed = avi(r) ? enc_avi_end(r->avi) : enc_mp4_flush(&r->mp4);
	count_fragments(r);
	return ret ? ret : flushed;
}

void enc_rec_get_stats(const struct enc_rec *r, struct enc_rec_stats *out) {
	*out = r->st;
}
