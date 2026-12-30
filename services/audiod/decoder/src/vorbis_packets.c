/* SPDX-License-Identifier: MIT */
/* Tremor without Ogg framing. The caller keeps the packet times and mixes down the PCM. */
#include <stdlib.h>
#include <string.h>

#include "audiod/vorbis_packets.h"

#include "ivorbiscodec.h"
#include "codec_internal.h"

struct dec_vorbis_stream {
	vorbis_info vi;
	vorbis_comment vc;
	vorbis_dsp_state *vd;
	int64_t packetno;
};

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

static void stream_close(struct dec_vorbis_stream *s) {
	if (s->vd)
		vorbis_dsp_destroy(s->vd);
	vorbis_comment_clear(&s->vc);
	vorbis_info_clear(&s->vi);
	free(s);
}

static struct dec_vorbis_stream *stream_open(
        const uint8_t *d, int len, int *channels, uint32_t *rate) {
	if (!d || len < 3 || *d++ != 2)
		return NULL;
	/* Xiph lacing gives the lengths of the first two headers. Deduct each byte
	   from the remaining input before accumulating, even on malformed lacing. */
	int hlen[3] = {0, 0, len - 1};
	for (int i = 0; i < 2; i++) {
		int n;
		do {
			n = *d++;
			if (n + 1 >= hlen[2])
				return NULL;
			hlen[2] -= n + 1;
			hlen[i] += n;
		} while (n == 255);
		if (!hlen[i])
			return NULL;
	}

	struct dec_vorbis_stream *s = calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	vorbis_info_init(&s->vi);
	vorbis_comment_init(&s->vc);
	for (int i = 0; i < 3; i++) {
		struct tpacket t;
		if (*d != 1 + i * 2) /* identification, comments, setup */
			goto fail;
		tpacket(&t, d, hlen[i], i);
		if (vorbis_dsp_headerin(&s->vi, &s->vc, &t.op) < 0)
			goto fail;
		d += hlen[i];
	}
	if (s->vi.channels < 1 || s->vi.channels > 8)
		goto fail;
	s->vd = vorbis_dsp_create(&s->vi);
	if (!s->vd)
		goto fail;
	s->packetno = 3;
	*channels = s->vi.channels;
	*rate = (uint32_t)s->vi.rate;
	return s;

fail:
	stream_close(s);
	return NULL;
}

static int submit(struct dec_vorbis_stream *s, const uint8_t *data, int bytes) {
	struct tpacket t;

	if (!data || bytes <= 0)
		return -1;
	tpacket(&t, data, bytes, s->packetno++);
	if (vorbis_dsp_synthesis(s->vd, &t.op, 1) < 0)
		return -1;
	return vorbis_dsp_pcmout(s->vd, NULL, 0);
}

static int read_frames(struct dec_vorbis_stream *s, int16_t *pcm, int frames) {
	int n = vorbis_dsp_pcmout(s->vd, pcm, frames);
	vorbis_dsp_read(s->vd, n);
	return n;
}

static void flush(struct dec_vorbis_stream *s) {
	vorbis_dsp_restart(s->vd);
}

const struct dec_vorbis_packets dec_vorbis_packets_v1 = {
        .open = stream_open,
        .submit = submit,
        .read = read_frames,
        .flush = flush,
        .close = stream_close,
};
