/* SPDX-License-Identifier: MIT */
/*
 * decioerr: a card that fails in the middle of a file, and comes back.
 *
 *   decioerr FILE BACKEND
 *
 * Reads from the middle of the file on fail once the file is open. The decoder must end with
 * DEC_ERR_IO, not as at the end of the file, and say so again when it is asked again or after a
 * seek into the bad part. When reads work again, a seek and what is decoded after it must be what
 * a decoder that never saw an error gives. BACKEND "auto" is the one the host picks; the DSP
 * backends run on the C models.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audiod/decoder.h"
#include "flacmodel.h"

void mp3model_init(unsigned refuse_every);
void aacmodel_init(unsigned refuse_every, const char *dump_path);

#define CHUNK 2048

struct card {
	struct dec_mem_reader mr;
	uint64_t pos, bad;
	bool failing;
};

static ssize_t card_read(void *ctx, void *buf, size_t n) {
	struct card *c = ctx;

	if (c->failing && c->pos + n > c->bad)
		return -1;
	ssize_t r = c->mr.r.read(c->mr.r.ctx, buf, n);
	if (r > 0)
		c->pos += (uint64_t)r;
	return r;
}

static int card_seek(void *ctx, uint64_t off) {
	struct card *c = ctx;

	c->pos = off;
	return c->mr.r.seek(c->mr.r.ctx, off);
}

static uint64_t card_size(void *ctx) {
	return ((struct card *)ctx)->mr.size;
}

static int failures;

static void check(bool ok, const char *what, long got) {
	if (!ok) {
		fprintf(stderr, "decioerr: %s: %ld\n", what, got);
		failures++;
	}
}

/* The PCM after a seek to ms: up to max frames, 0 when the seek or the decode fails. */
static long after_seek(struct dec *d, uint32_t ms, int16_t *pcm, long max, unsigned ch) {
	long pos = dec_seek(d, ms), n, done = 0;

	check(pos >= 0, "seek with the card back", pos);
	while (done < max && (n = dec_decode(d, pcm + done * ch, CHUNK)) != 0) {
		check(n > 0, "decode with the card back", n);
		if (n < 0)
			return 0;
		done += n;
	}
	return done;
}

int main(int argc, char **argv) {
	static struct flacmodel flac;
	const struct dec_flac_dsp_ops flac_ops = {.frame = flacmodel_frame, .ctx = &flac};
	static int16_t a[16 * CHUNK * 2], b[16 * CHUNK * 2];
	struct card card = {0}, good = {0};
	struct dec *d, *ref;
	struct dec_info info;

	if (argc < 3)
		return 2;
	dec_register_arm();
	bool pick = !strcmp(argv[2], "auto");
	if (!pick) {
		mp3model_init(0);
		aacmodel_init(0, NULL);
		dec_flac_dsp_init(&flac_ops);
		dec_register(&dec_backend_flac_dsp);
	}
	FILE *f = fopen(argv[1], "rb");
	if (!f)
		return 2;
	fseek(f, 0, SEEK_END);
	size_t size = (size_t)ftell(f);
	rewind(f);
	uint8_t *data = malloc(size);
	if (!data || fread(data, 1, size, f) != size)
		return 2;
	fclose(f);

	dec_reader_mem(&card.mr, data, size);
	dec_reader_mem(&good.mr, data, size);
	card.bad = size / 2;
	const struct dec_reader rd = {card_read, card_seek, card_size, &card},
	                        good_rd = {card_read, card_seek, card_size, &good};
	const struct dec_backend *be = pick ? NULL : dec_backend_named(argv[2]);
	int r = pick ? dec_open(&d, &rd, argv[1]) : dec_open_with(&d, &rd, argv[1], be);
	int r2 = pick ? dec_open(&ref, &good_rd, argv[1]) : dec_open_with(&ref, &good_rd, argv[1], be);
	if (r || r2) {
		fprintf(stderr, "decioerr: open %d %d\n", r, r2);
		return 1;
	}
	dec_get_info(d, &info);
	card.failing = true;
	long n;
	while ((n = dec_decode(d, a, CHUNK)) > 0)
		;
	check(n == DEC_ERR_IO, "decode into the bad part", n);
	n = dec_decode(d, a, CHUNK);
	check(n == DEC_ERR_IO, "decode again", n);
	n = dec_seek(d, info.duration_ms * 3 / 4);
	while (n >= 0 && (n = dec_decode(d, a, CHUNK)) > 0)
		;
	check(n == DEC_ERR_IO, "seek into the bad part, or decode there", n);
	card.failing = false;
	for (unsigned int i = 1; i < 4; i++) {
		long got = after_seek(d, info.duration_ms * i / 4, a, 15 * CHUNK, info.channels);
		long want = after_seek(ref, info.duration_ms * i / 4, b, 15 * CHUNK, info.channels);
		check(got == want && got > 0, "frames with the card back", got);
		check(!memcmp(a, b, (size_t)got * info.channels * sizeof(*a)), "samples with the card back", got);
	}
	dec_close(d);
	dec_close(ref);
	free(data);
	return failures != 0;
}
