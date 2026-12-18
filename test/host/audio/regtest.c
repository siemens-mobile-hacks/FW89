/* SPDX-License-Identifier: MIT */
/*
 * regtest: the decoder registry's ranking and fallback with fake DSP backends.
 *
 *   regtest AMR_FILE MP3_FILE
 *
 * A DSP backend outranks the ARM one (D22: AMR-NB through the mask ROM); one that refuses a
 * stream hands it to the ARM decoder; IO and memory errors are not retried; unregistering
 * restores the ARM decoder. A seek whose new decoder cannot be allocated leaves a working one.
 * Exits 0 when every check passes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audiod/decoder.h"
#include "memcount.h"

static int failures;

#define CHECK(cond)                                               \
	do {                                                          \
		if (!(cond)) {                                            \
			fprintf(stderr, "regtest:%d: %s\n", __LINE__, #cond); \
			failures++;                                           \
		}                                                         \
	} while (0)

struct fake {
	long left;
};

static int fake_result;
static int fake_opens;

static int fake_open(void *state, const struct dec_reader *rd, const struct dec_probe *p) {
	struct fake *f = state;
	(void)rd;
	fake_opens++;
	f->left = (long)p->duration_ms * 8; /* 8 kHz */
	return fake_result;
}

static void fake_info(void *state, struct dec_info *out) {
	(void)state;
	memset(out, 0, sizeof(*out));
	out->format = TAGS_FMT_AMR;
	out->channels = 1;
	out->sample_rate = 8000;
}

static long fake_decode(void *state, int16_t *pcm, size_t max) {
	struct fake *f = state;
	long n = f->left < (long)max ? f->left : (long)max;
	memset(pcm, 0, (size_t)n * sizeof(*pcm));
	f->left -= n;
	return n;
}

static long fake_seek(void *state, uint32_t ms) {
	(void)state;
	return ms;
}

static void fake_close(void *state) {
	(void)state;
}

static const struct dec_backend dsp_amr = {
        .name = "dsp-amr",
        .format = TAGS_FMT_AMR,
        .rank = DEC_RANK_DSP,
        .state_size = sizeof(struct fake),
        .open = fake_open,
        .info = fake_info,
        .decode = fake_decode,
        .seek = fake_seek,
        .close = fake_close,
};

static void *slurp(const char *path, size_t *size) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	void *buf = malloc((size_t)n);
	if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	*size = (size_t)n;
	return buf;
}

static const char *open_name(const void *data, size_t size, const char *name, int *result) {
	static char backend[32];
	struct dec_mem_reader mr;
	struct dec *d = NULL;

	dec_reader_mem(&mr, data, size);
	*result = dec_open(&d, &mr.r, name);
	snprintf(backend, sizeof(backend), "%s", d ? dec_backend_name(d) : "");
	dec_close(d);
	return backend;
}

int main(int argc, char **argv) {
	size_t amr_size, mp3_size;
	int r;

	if (argc != 3) {
		fprintf(stderr, "usage: regtest AMR_FILE MP3_FILE\n");
		return 2;
	}
	void *amr = slurp(argv[1], &amr_size);
	void *mp3 = slurp(argv[2], &mp3_size);
	if (!amr || !mp3) {
		fprintf(stderr, "regtest: cannot read the inputs\n");
		return 2;
	}

	dec_register_arm();
	CHECK(strcmp(dec_backend_for(TAGS_FMT_AMR)->name, "opencore-amrnb") == 0);
	CHECK(strcmp(open_name(amr, amr_size, "a.amr", &r), "opencore-amrnb") == 0 && r == DEC_OK);

	CHECK(dec_register(&dsp_amr) == DEC_OK);
	CHECK(dec_register(&dsp_amr) == DEC_OK); /* twice: no-op */
	CHECK(dec_backend_for(TAGS_FMT_AMR) == &dsp_amr);

	fake_result = DEC_OK;
	fake_opens = 0;
	CHECK(strcmp(open_name(amr, amr_size, "a.amr", &r), "dsp-amr") == 0 && r == DEC_OK);
	CHECK(fake_opens == 1);

	/* The DSP refuses the stream: the ARM decoder takes it. */
	fake_result = DEC_ERR_UNSUPPORTED;
	CHECK(strcmp(open_name(amr, amr_size, "a.amr", &r), "opencore-amrnb") == 0 && r == DEC_OK);
	fake_result = DEC_ERR_CORRUPT;
	CHECK(strcmp(open_name(amr, amr_size, "a.amr", &r), "opencore-amrnb") == 0 && r == DEC_OK);

	/* Out of memory or a failing reader is not the stream's fault: no second try. */
	fake_result = DEC_ERR_NOMEM;
	fake_opens = 0;
	open_name(amr, amr_size, "a.amr", &r);
	CHECK(r == DEC_ERR_NOMEM && fake_opens == 1);

	/* Other formats are untouched. */
	CHECK(strcmp(open_name(mp3, mp3_size, "b.mp3", &r), "pvmp3") == 0 && r == DEC_OK);

	/* A DSP backend for MP3 comes first (D108); one for AAC only when forced. */
	struct dec_backend experimental = dsp_amr;
	experimental.format = TAGS_FMT_MP3;
	experimental.name = "test-mp3-dsp";
	fake_result = DEC_OK;
	CHECK(dec_register(&experimental) == DEC_OK);
	CHECK(dec_backend_for(TAGS_FMT_MP3) == &experimental);
	CHECK(strcmp(open_name(mp3, mp3_size, "b.mp3", &r), experimental.name) == 0);
	CHECK(dec_backend_named(experimental.name) == &experimental);
	dec_unregister(&experimental);
	experimental.format = TAGS_FMT_AAC;
	experimental.name = "test-aac-dsp";
	CHECK(dec_register(&experimental) == DEC_OK);
	CHECK(dec_backend_for(TAGS_FMT_AAC) != &experimental);
	dec_set_force_dsp_codecs(true);
	CHECK(dec_backend_for(TAGS_FMT_AAC) == &experimental);
	dec_set_force_dsp_codecs(false);
	dec_unregister(&experimental);

	dec_unregister(&dsp_amr);
	CHECK(dec_backend_for(TAGS_FMT_AMR) != &dsp_amr);
	CHECK(strcmp(open_name(amr, amr_size, "a.amr", &r), "opencore-amrnb") == 0 && r == DEC_OK);

	/* AMR seeks with a fresh decoder; without memory for it the old one stays. */
	struct dec_mem_reader mr;
	struct dec *d = NULL;
	int16_t pcm[320];

	dec_reader_mem(&mr, amr, amr_size);
	CHECK(dec_open(&d, &mr.r, "a.amr") == DEC_OK);
	if (d) {
		CHECK(dec_decode(d, pcm, 320) == 320);
		memcount_fail_after(0);
		CHECK(dec_seek(d, 500) == DEC_ERR_NOMEM);
		memcount_fail_after(-1);
		CHECK(dec_decode(d, pcm, 320) == 320);
		CHECK(dec_seek(d, 1000) == 1000);
		CHECK(dec_decode(d, pcm, 320) == 320);
		dec_close(d);
	}

	/* Content wins over a wrong extension; unknown content is refused. */
	CHECK(strcmp(open_name(mp3, mp3_size, "wrong.ogg", &r), "pvmp3") == 0 && r == DEC_OK);
	static const uint8_t junk[64] = {1, 2, 3};
	open_name(junk, sizeof(junk), "junk.bin", &r);
	CHECK(r == DEC_ERR_FORMAT);

	free(amr);
	free(mp3);
	if (failures)
		fprintf(stderr, "regtest: %d checks failed\n", failures);
	else
		printf("regtest: ok\n");
	return failures ? 1 : 0;
}
