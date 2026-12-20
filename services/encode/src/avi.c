/* SPDX-License-Identifier: MIT */
/*
 * An AVI writer for recordings (encode.h, "AVI"): RIFF AVI with OpenDML indexes, Motion JPEG and
 * IMA ADPCM. The header is kept in RAM and its counts and sizes rewritten at every sync point.
 */
#include <errno.h>
#include <string.h>
#include <encode/encode.h>

#define STRH_LEN           56
#define SUPER_HEAD         24
#define STD_HEAD           24
#define NOT_KEY            0x80000000u
#define AVIF_ISINTERLEAVED 0x100u
#define AVIF_TRUSTCKTYPE   0x800u

/* Offsets of the header's fields that change. */
enum {
	F_RIFF,
	F_AVIH_BYTES,
	F_AVIH_FRAMES,
	F_AVIH_BUFFER,
	F_VIDEO_LENGTH,
	F_VIDEO_BUFFER,
	F_VIDEO_SUPERS,
	F_VIDEO_ENTRIES,
	F_AUDIO_LENGTH,
	F_AUDIO_SUPERS,
	F_AUDIO_ENTRIES,
	F_DMLH_FRAMES,
	F_MOVI,
	F_COUNT
};

struct out {
	uint8_t *p;
	size_t at;
};

static void le16(struct out *o, uint32_t v) {
	o->p[o->at++] = (uint8_t)v;
	o->p[o->at++] = (uint8_t)(v >> 8);
}
static void le32(struct out *o, uint32_t v) {
	le16(o, v & 0xffff);
	le16(o, v >> 16);
}
static void cc(struct out *o, const char *f) {
	memcpy(o->p + o->at, f, 4);
	o->at += 4;
}
static void zero(struct out *o, size_t n) {
	memset(o->p + o->at, 0, n);
	o->at += n;
}
static size_t open_chunk(struct out *o, const char *f) {
	cc(o, f);
	le32(o, 0);
	return o->at;
}
static size_t open_list(struct out *o, const char *type) {
	size_t start = open_chunk(o, "LIST");
	cc(o, type);
	return start;
}
static void set32(uint8_t *p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}
static void close_chunk(struct out *o, size_t start) {
	set32(o->p + start - 4, (uint32_t)(o->at - start));
}

static void super_index(struct out *o, const char *id, uint32_t *supers, uint32_t *entries) {
	size_t c = open_chunk(o, "indx");
	le16(o, 4); /* longs an entry */
	o->p[o->at++] = 0;
	o->p[o->at++] = 0; /* AVI_INDEX_OF_INDEXES */
	*supers = (uint32_t)o->at;
	le32(o, 0);
	cc(o, id);
	zero(o, 12);
	*entries = (uint32_t)o->at;
	zero(o, 16u * ENC_AVI_SUPER);
	close_chunk(o, c);
}

static size_t build_header(struct enc_avi *a) {
	_Static_assert(F_COUNT <= sizeof(a->field) / sizeof(a->field[0]), "fields");
	const struct enc_avi_config *c = &a->c;
	uint32_t *field = a->field;
	struct out o = {a->header, 0};
	memset(a->header, 0, sizeof(a->header));
	field[F_RIFF] = (uint32_t)open_chunk(&o, "RIFF") - 4;
	cc(&o, "AVI ");
	size_t hdrl = open_list(&o, "hdrl");
	size_t avih = open_chunk(&o, "avih");
	le32(&o, 1000000u / c->fps);
	field[F_AVIH_BYTES] = (uint32_t)o.at;
	le32(&o, 0);
	le32(&o, 0);
	le32(&o, AVIF_ISINTERLEAVED | AVIF_TRUSTCKTYPE);
	field[F_AVIH_FRAMES] = (uint32_t)o.at;
	le32(&o, 0);
	le32(&o, 0);
	le32(&o, a->streams);
	field[F_AVIH_BUFFER] = (uint32_t)o.at;
	le32(&o, 0);
	le32(&o, c->width);
	le32(&o, c->height);
	zero(&o, 16);
	close_chunk(&o, avih);

	size_t strl = open_list(&o, "strl");
	size_t strh = open_chunk(&o, "strh");
	cc(&o, "vids");
	cc(&o, "MJPG");
	zero(&o, 12); /* flags, priority, language, initial frames */
	le32(&o, 1);
	le32(&o, c->fps);
	le32(&o, 0);
	field[F_VIDEO_LENGTH] = (uint32_t)o.at;
	le32(&o, 0);
	field[F_VIDEO_BUFFER] = (uint32_t)o.at;
	le32(&o, 0);
	le32(&o, 0xffffffffu);
	le32(&o, 0);
	le16(&o, 0);
	le16(&o, 0);
	le16(&o, c->width);
	le16(&o, c->height);
	close_chunk(&o, strh);
	size_t strf = open_chunk(&o, "strf");
	le32(&o, 40);
	le32(&o, c->width);
	le32(&o, c->height);
	le16(&o, 1);
	le16(&o, 24);
	cc(&o, "MJPG");
	le32(&o, (uint32_t)c->width * c->height * 3u);
	zero(&o, 16);
	close_chunk(&o, strf);
	super_index(&o, "00dc", &field[F_VIDEO_SUPERS], &field[F_VIDEO_ENTRIES]);
	close_chunk(&o, strl);

	if (c->rate) {
		strl = open_list(&o, "strl");
		strh = open_chunk(&o, "strh");
		cc(&o, "auds");
		zero(&o, 16); /* handler, flags, priority, language, initial frames */
		/* A unit is a block: scale / rate seconds exactly, as FFmpeg writes it. */
		le32(&o, ENC_IMA_BLOCK_SAMPLES);
		le32(&o, c->rate);
		le32(&o, 0);
		field[F_AUDIO_LENGTH] = (uint32_t)o.at;
		le32(&o, 0);
		le32(&o, ENC_IMA_BLOCK);
		le32(&o, 0xffffffffu);
		le32(&o, ENC_IMA_BLOCK);
		zero(&o, 8);
		close_chunk(&o, strh);
		strf = open_chunk(&o, "strf");
		le16(&o, 0x0011); /* WAVE_FORMAT_IMA_ADPCM */
		le16(&o, 1);
		le32(&o, c->rate);
		le32(&o, c->rate * ENC_IMA_BLOCK / ENC_IMA_BLOCK_SAMPLES);
		le16(&o, ENC_IMA_BLOCK);
		le16(&o, 4);
		le16(&o, 2);
		le16(&o, ENC_IMA_BLOCK_SAMPLES);
		close_chunk(&o, strf);
		super_index(&o, "01wb", &field[F_AUDIO_SUPERS], &field[F_AUDIO_ENTRIES]);
		close_chunk(&o, strl);
	}

	size_t odml = open_list(&o, "odml");
	size_t dmlh = open_chunk(&o, "dmlh");
	field[F_DMLH_FRAMES] = (uint32_t)o.at;
	zero(&o, 248);
	close_chunk(&o, dmlh);
	close_chunk(&o, odml);
	close_chunk(&o, hdrl);

	/* The movi list on a 512-byte boundary. */
	size_t junk = open_chunk(&o, "JUNK");
	size_t pad = (512 - (o.at + 12) % 512) % 512;
	zero(&o, pad);
	close_chunk(&o, junk);
	field[F_MOVI] = (uint32_t)open_list(&o, "movi") - 4;
	return o.at;
}

static int flush(struct enc_avi *a) {
	if (!a->used)
		return 0;
	int ret = a->write(a->ctx, a->buf, a->used);
	a->used = 0;
	return ret;
}

static int put(struct enc_avi *a, const void *data, size_t n) {
	a->pos += n;
	if (n > a->cap) {
		int ret = flush(a);
		return ret ? ret : a->write(a->ctx, data, n);
	}
	if (a->used + n > a->cap) {
		int ret = flush(a);
		if (ret)
			return ret;
	}
	memcpy(a->buf + a->used, data, n);
	a->used += n;
	return 0;
}

static int put_chunk_head(struct enc_avi *a, const char *id, uint32_t n) {
	uint8_t h[8];
	memcpy(h, id, 4);
	set32(h + 4, n);
	return put(a, h, 8);
}

#define IX_SIZE (STD_HEAD + 8u * ENC_AVI_IX) /* a standard index chunk's data */

static const char *const ix_ids[2][2] = {{"ix00", "00dc"}, {"ix01", "01wb"}};

static void ix_head(const struct enc_avi_index *ix, unsigned s, uint8_t *h) {
	struct out o = {h, 0};
	le16(&o, 2);
	h[o.at++] = 0;
	h[o.at++] = 1; /* AVI_INDEX_OF_CHUNKS */
	le32(&o, ix->n);
	cc(&o, ix_ids[s][1]);
	le32(&o, (uint32_t)ix->base);
	le32(&o, (uint32_t)(ix->base >> 32));
	le32(&o, 0);
}

static uint8_t *super_entry(struct enc_avi *a, unsigned s, uint32_t i) {
	return a->header + a->field[s ? F_AUDIO_ENTRIES : F_VIDEO_ENTRIES] + 16u * i;
}

/* A new segment of stream s: its standard index chunk reserved here, at its full size, and its
   super index entry. The entries are written into it at every sync point, so a file cut short
   has an index up to its last one. */
static int open_segment(struct enc_avi *a, unsigned s) {
	static const uint8_t zeros[256];
	struct enc_avi_index *ix = &a->ix[s];
	if (a->supers[s] == ENC_AVI_SUPER)
		return -EFBIG;
	ix->at = a->pos;
	ix->n = ix->synced = 0;
	ix->base = 0;
	ix->open = true;
	uint8_t *e = super_entry(a, s, a->supers[s]);
	set32(e, (uint32_t)ix->at);
	set32(e + 4, (uint32_t)(ix->at >> 32));
	set32(e + 8, 8u + IX_SIZE);
	set32(e + 12, 0);
	a->supers[s]++;
	set32(a->header + a->field[s ? F_AUDIO_SUPERS : F_VIDEO_SUPERS], a->supers[s]);
	uint8_t h[STD_HEAD];
	ix_head(ix, s, h);
	int ret = put_chunk_head(a, ix_ids[s][0], IX_SIZE);
	if (!ret)
		ret = put(a, h, sizeof(h));
	for (size_t left = IX_SIZE - STD_HEAD; !ret && left;) {
		size_t k = left < sizeof(zeros) ? left : sizeof(zeros);
		ret = put(a, zeros, k);
		left -= k;
	}
	return ret;
}

/* The open segments' entries not in the file yet (the buffer is written). */
static int store_indexes(struct enc_avi *a) {
	for (unsigned s = 0; s < a->streams; s++) {
		struct enc_avi_index *ix = &a->ix[s];
		if (!ix->open || ix->synced == ix->n)
			continue;
		uint8_t h[STD_HEAD];
		ix_head(ix, s, h);
		int ret = a->pwrite(a->ctx, h, sizeof(h), ix->at + 8);
		while (!ret && ix->synced < ix->n) {
			uint8_t e[64 * 8];
			uint32_t first = ix->synced, k = ix->n - first;
			if (k > 64)
				k = 64;
			for (uint32_t i = 0; i < k; i++) {
				set32(e + 8 * i, ix->entry[first + i][0]);
				set32(e + 8 * i + 4, ix->entry[first + i][1]);
			}
			ret = a->pwrite(a->ctx, e, 8u * k, ix->at + 8 + STD_HEAD + 8u * first);
			ix->synced += k;
		}
		if (ret)
			return ret;
		set32(super_entry(a, s, a->supers[s] - 1) + 12, ix->n);
	}
	return 0;
}

static int patch(struct enc_avi *a, size_t from, size_t to) {
	return a->pwrite(a->ctx, a->header + from, to - from, from);
}

int enc_avi_sync(struct enc_avi *a) {
	int ret = flush(a);
	if (!ret)
		ret = store_indexes(a);
	if (ret)
		return ret;
	uint8_t *h = a->header;
	const uint32_t *field = a->field;
	uint32_t frames = a->extended ? a->first_riff_slots : a->slots;
	if (!a->extended) {
		set32(h + field[F_RIFF], (uint32_t)(a->pos - 8));
		set32(h + field[F_MOVI], (uint32_t)(a->pos - field[F_MOVI] - 4));
	}
	set32(h + field[F_AVIH_FRAMES], frames);
	set32(h + field[F_AVIH_BUFFER], a->max_chunk);
	set32(h + field[F_AVIH_BYTES], a->max_chunk * a->c.fps + a->c.rate / 2u);
	set32(h + field[F_VIDEO_LENGTH], a->slots);
	set32(h + field[F_VIDEO_BUFFER], a->max_chunk);
	set32(h + field[F_DMLH_FRAMES], a->slots);
	/* Everything but the super index entries, then all of these (a few KB at most). */
	ret = patch(a, 0, field[F_VIDEO_ENTRIES]);
	if (!ret)
		ret = patch(a, field[F_VIDEO_ENTRIES], field[F_VIDEO_ENTRIES] + 16u * a->supers[0]);
	if (a->c.rate) {
		set32(h + field[F_AUDIO_LENGTH], a->blocks);
		if (!ret)
			ret = patch(a, field[F_VIDEO_ENTRIES] + 16u * ENC_AVI_SUPER, field[F_AUDIO_ENTRIES]);
		if (!ret)
			ret = patch(a, field[F_AUDIO_ENTRIES], field[F_AUDIO_ENTRIES] + 16u * a->supers[1]);
		if (!ret)
			ret = patch(a, field[F_AUDIO_ENTRIES] + 16u * ENC_AVI_SUPER, a->header_len);
	} else if (!ret) {
		ret = patch(a, field[F_VIDEO_ENTRIES] + 16u * ENC_AVI_SUPER, a->header_len);
	}
	if (!ret && a->extended) {
		uint8_t v[4];
		set32(v, (uint32_t)(a->pos - a->riff - 8));
		ret = a->pwrite(a->ctx, v, 4, a->riff + 4);
		set32(v, (uint32_t)(a->pos - a->movi - 8));
		if (!ret)
			ret = a->pwrite(a->ctx, v, 4, a->movi + 4);
	}
	if (!ret)
		a->syncs++;
	return ret;
}

/* Ends the RIFF in progress and starts a RIFF AVIX. */
static int next_riff(struct enc_avi *a) {
	int ret = enc_avi_sync(a);
	if (ret)
		return ret;
	a->ix[0].open = a->ix[1].open = false;
	if (!a->extended)
		a->first_riff_slots = a->slots;
	a->extended = true;
	a->riff = a->pos;
	a->movi = a->pos + 12;
	uint8_t h[24];
	memcpy(h, "RIFF", 4);
	set32(h + 4, 16);
	memcpy(h + 8, "AVIXLIST", 8);
	set32(h + 16, 4);
	memcpy(h + 20, "movi", 4);
	return put(a, h, sizeof(h));
}

/* One chunk of stream s with its index entry. */
static int chunk(struct enc_avi *a, unsigned s, const void *data, size_t n, bool key) {
	static const char *const ids[2] = {"00dc", "01wb"};
	const size_t total = 8 + n + (n & 1);
	/* Room for both streams' index chunks and a RIFF AVIX's start too. */
	const uint64_t reserve = 2u * (8u + IX_SIZE) + 512u;
	struct enc_avi_index *ix = &a->ix[s];
	if (a->pos + total + reserve > ENC_AVI_FILE_MAX)
		return -EFBIG;
	int ret = 0;
	if (a->pos + total + reserve - a->riff > (a->c.riff_max ? a->c.riff_max : ENC_AVI_RIFF_MAX)) {
		ret = next_riff(a);
	} else if (ix->open && (ix->n == ENC_AVI_IX || (s == 0 && ix->n == ENC_AVI_SEGMENT_FRAMES))) {
		ret = enc_avi_sync(a);
		ix->open = false;
	}
	if (!ret && !ix->open)
		ret = open_segment(a, s);
	if (ret)
		return ret;
	uint64_t at = a->pos + 8;
	if (!ix->n)
		ix->base = at;
	ix->entry[ix->n][0] = (uint32_t)(at - ix->base);
	ix->entry[ix->n][1] = (uint32_t)n | (key ? 0 : NOT_KEY);
	ix->n++;
	if (n > a->max_chunk)
		a->max_chunk = (uint32_t)n;
	ret = put_chunk_head(a, ids[s], (uint32_t)n);
	if (!ret && n)
		ret = put(a, data, n);
	if (!ret && (n & 1))
		ret = put(a, "", 1);
	return ret;
}

int enc_avi_begin(struct enc_avi *a, const struct enc_avi_config *c, enc_write_fn write,
        enc_pwrite_fn pwrite, void *ctx, uint8_t *buf, size_t cap) {
	if (!c->width || !c->height || !c->fps || !write || !pwrite || cap < 64u * 1024u)
		return -EINVAL;
	memset(a, 0, offsetof(struct enc_avi, header));
	a->c = *c;
	a->write = write;
	a->pwrite = pwrite;
	a->ctx = ctx;
	a->buf = buf;
	a->cap = cap;
	a->streams = c->rate ? 2 : 1;
	a->header_len = build_header(a);
	a->movi = a->field[F_MOVI] - 4;
	a->pos = a->header_len;
	set32(a->header + a->field[F_RIFF], (uint32_t)(a->header_len - 8));
	set32(a->header + a->field[F_MOVI], 4);
	return write(ctx, a->header, a->header_len);
}

int enc_avi_video(struct enc_avi *a, const void *data, size_t n, uint32_t duration, bool sync) {
	int ret = 0;
	if (sync && a->pictures)
		ret = enc_avi_sync(a);
	/* Times in 1 / (fps x timescale) s, so a slot is ENC_MP4_VIDEO_TIMESCALE of them. A
	   picture takes the slots from its start's to its end's, each rounded; one that would take
	   none (shown for less than about half a slot) is dropped and the next takes its slot. */
	const uint64_t half = ENC_MP4_VIDEO_TIMESCALE / 2;
	const uint64_t start = a->t * a->c.fps, end = (a->t + duration) * a->c.fps;
	uint32_t first = (uint32_t)((start + half) / ENC_MP4_VIDEO_TIMESCALE);
	uint32_t last = (uint32_t)((end + half) / ENC_MP4_VIDEO_TIMESCALE);
	if (first < a->slots)
		first = a->slots;
	if (last <= first) {
		a->dropped++;
	} else {
		while (!ret && a->slots < first) {
			ret = chunk(a, 0, NULL, 0, false);
			a->slots++;
		}
		if (!ret) {
			ret = chunk(a, 0, data, n, true);
			a->slots++;
			a->pictures++;
		}
	}
	a->t += duration;
	return ret;
}

int enc_avi_audio(struct enc_avi *a, const void *data, size_t n) {
	if (!a->c.rate)
		return -EINVAL;
	int ret = chunk(a, 1, data, n, true);
	a->blocks++;
	return ret;
}

int enc_avi_end(struct enc_avi *a) {
	const uint64_t end = a->t * a->c.fps;
	uint32_t last = (uint32_t)((end + ENC_MP4_VIDEO_TIMESCALE / 2) / ENC_MP4_VIDEO_TIMESCALE);
	int ret = 0;
	while (!ret && a->slots < last) {
		ret = chunk(a, 0, NULL, 0, false);
		a->slots++;
	}
	int synced = enc_avi_sync(a);
	return ret ? ret : synced;
}
