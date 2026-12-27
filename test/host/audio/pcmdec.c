/* SPDX-License-Identifier: MIT */
/*
 * pcmdec: decodes a file through the decoder registry, for the host tests and the ARM bench.
 *
 *   pcmdec [-m] [-f] [-o OUT] [-c CHUNK] [-p FRAMES | -s MS]... FILE
 *
 *   -m        read the file into memory first (the memory reader; the ARM bench uses it)
 *   -f        open the probed stream as an unknown-length feed
 *   -o OUT    write the PCM (interleaved s16, native order) to OUT
 *   -c CHUNK  PCM frames per decode call (default 1152)
 *   -p N      play N frames;  -s MS  seek to MS. Applied in order; then the rest is played.
 *   -q        don't play the rest after the last -p/-s
 *   -b NAME   open with that backend only ("dr_flac", "flac-dsp", ...)
 *   -A N      register "aac-dsp" and "m4a-dsp" with the C model of the DSP synthesis
 *             (aacmodel.c), refusing every Nth job (0: none) so that the ARM synthesizes those
 *   -M N      register "mp3-dsp" with the C model of the DSP synthesis (mp3model.c), refusing
 *             every Nth granule (0: none) so that the ARM synthesizes those
 *   -L N      with -M or -A: the model loses the stream's state before every Nth job, as
 *             when another stream uses the DSP
 *   -R RATE   mono PCM for an output of RATE (dec_set_mono()); an error if the backend can't
 *   -S MS     in order with -p and -s: the stream's channels again, then a seek to MS
 *   -X        with -M or -A: direct output (dec_set_direct()); the model plays the granules
 *   -J FILE   with -A: write each job to FILE (its word count, then its words), for
 *             test_aac_teakra
 *   -D N      (host build) register "flac-dsp" with the C model of the DSP decoder
 *             (flacmodel.c), refusing every Nth frame (0: none) so that dr_flac takes those
 *
 * Prints one JSON object: the stream info, frames decoded, positions reached by the seeks,
 * the decode result, the peak heap (and on ARM the stack depth) of the decoder.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audiod/decoder.h"
#include "memcount.h"
#ifdef PCMDEC_AAC_MODEL
void aacmodel_init(unsigned refuse_every, const char *dump_path);
void aacmodel_lose(unsigned every);
void aacmodel_end(void);
unsigned aacmodel_count(void);
unsigned aacmodel_dequant(void);
int aacmodel_direct(struct dec *d, unsigned channels);
size_t aacmodel_played(const int16_t **pcm);
static bool aac_model;
#endif
#ifdef PCMDEC_MP3_MODEL
void mp3model_init(unsigned refuse_every);
void mp3model_lose(unsigned every);
unsigned mp3model_count(void);
unsigned mp3model_dequant(void);
int mp3model_direct(struct dec *d, unsigned channels);
size_t mp3model_played(const int16_t **pcm);
#endif
#if defined(PCMDEC_MP3_MODEL) || defined(PCMDEC_AAC_MODEL)
static bool direct;

static int set_direct(struct dec *d, unsigned channels) {
#ifdef PCMDEC_AAC_MODEL
	if (aac_model)
		return aacmodel_direct(d, channels);
#endif
#ifdef PCMDEC_MP3_MODEL
	return mp3model_direct(d, channels);
#else
	return DEC_ERR_UNSUPPORTED;
#endif
}

/* The frames the model played since the last call. */
static size_t played(const int16_t **pcm) {
#ifdef PCMDEC_AAC_MODEL
	if (aac_model)
		return aacmodel_played(pcm);
#endif
#ifdef PCMDEC_MP3_MODEL
	return mp3model_played(pcm);
#else
	return 0;
#endif
}
#endif
#ifdef PCMDEC_FLAC_MODEL
#include "flacmodel.h"
#endif

#ifndef PCMDEC_MEM_ONLY
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define MAX_OPS   32
#define MAX_CHUNK 8192

#ifdef PCMDEC_STACK_PAINT
#define PAINT_BYTES (96u * 1024)
#define PAINT_GAP   256u
static uint8_t *paint_top;

__attribute__((noinline)) static void stack_paint(void) {
	uint8_t *sp = __builtin_frame_address(0);
	paint_top = sp - PAINT_GAP;
	memset(paint_top - PAINT_BYTES, 0xA5, PAINT_BYTES);
}

static size_t stack_used(void) {
	uint8_t *p = paint_top - PAINT_BYTES;
	while (p < paint_top && *p == 0xA5)
		p++;
	return (size_t)(paint_top - p) + PAINT_GAP;
}
#endif

struct op {
	char kind; /* 'p' play, 's' seek */
	long arg;
};

static int16_t pcm[MAX_CHUNK * 2];

static long play(struct dec *d, uint8_t ch, long frames, size_t chunk, FILE *out, long *err) {
	long done = 0;

	while (frames < 0 || done < frames) {
		size_t want = chunk;
		if (frames >= 0 && (long)want > frames - done)
			want = (size_t)(frames - done);
		long n = dec_decode(d, pcm, want);
		if (n < 0) {
			*err = n;
			break;
		}
		const int16_t *got = pcm;
#if defined(PCMDEC_MP3_MODEL) || defined(PCMDEC_AAC_MODEL)
		if (direct && played(&got) != (size_t)n) {
			*err = -101; /* the granules played other frames than the decoder counted */
			break;
		}
#endif
		if (n == 0)
			break;
		if (out && fwrite(got, sizeof(int16_t) * ch, (size_t)n, out) != (size_t)n) {
			*err = -100;
			break;
		}
		done += n;
	}
	return done;
}

static void *read_all(const char *path, size_t *size) {
	FILE *f = fopen(path, "rb");
	uint8_t *buf = NULL;
	size_t cap = 0, len = 0;

	if (!f)
		return NULL;
	for (;;) {
		if (len == cap) {
			cap = cap ? cap * 2 : 1 << 16;
			uint8_t *nb = realloc(buf, cap);
			if (!nb) {
				free(buf);
				fclose(f);
				return NULL;
			}
			buf = nb;
		}
		size_t n = fread(buf + len, 1, cap - len, f);
		if (n == 0)
			break;
		len += n;
	}
	fclose(f);
	*size = len;
	return buf;
}

int main(int argc, char **argv) {
	struct op ops[MAX_OPS];
	int nops = 0;
	const char *outpath = NULL, *path = NULL, *backend = NULL;
	size_t chunk = 1152;
	bool mem = false, rest = true, feed = false;
	unsigned mono_rate = 0;
#ifdef PCMDEC_AAC_MODEL
	unsigned aac_refuse = 0;
	const char *jobs = NULL;
#endif
#ifdef PCMDEC_MP3_MODEL
	bool mp3_model = false;
	unsigned refuse = 0;
#endif
#ifdef PCMDEC_FLAC_MODEL
	struct flacmodel model = {0};
	bool use_model = false;
#endif

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (a[0] == '-' && a[1] && !a[2] && strchr("ocpsSbDMAJLR", a[1]) && i + 1 < argc) {
			const char *v = argv[++i];
			if (a[1] == 'o')
				outpath = v;
			else if (a[1] == 'b')
				backend = v;
			else if (a[1] == 'R')
				mono_rate = (unsigned)strtoul(v, NULL, 0);
			else if (a[1] == 'L') {
#ifdef PCMDEC_AAC_MODEL
				aacmodel_lose((unsigned)strtoul(v, NULL, 0));
#endif
#ifdef PCMDEC_MP3_MODEL
				mp3model_lose((unsigned)strtoul(v, NULL, 0));
#endif
			}
			else if (a[1] == 'J') {
#ifdef PCMDEC_AAC_MODEL
				jobs = v;
#endif
			}
			else if (a[1] == 'A') {
#ifdef PCMDEC_AAC_MODEL
				aac_model = true;
				aac_refuse = (unsigned)strtoul(v, NULL, 0);
#endif
			} else if (a[1] == 'M') {
#ifdef PCMDEC_MP3_MODEL
				mp3_model = true;
				refuse = (unsigned)strtoul(v, NULL, 0);
#endif
			} else if (a[1] == 'D') {
#ifdef PCMDEC_FLAC_MODEL
				use_model = true;
				model.refuse_every = (uint32_t)strtoul(v, NULL, 0);
#endif
			} else if (a[1] == 'c')
				chunk = (size_t)strtoul(v, NULL, 0);
			else if (nops < MAX_OPS)
				ops[nops++] = (struct op){a[1], strtol(v, NULL, 0)};
		} else if (strcmp(a, "-f") == 0) {
			feed = true;
		} else if (strcmp(a, "-m") == 0) {
			mem = true;
		} else if (strcmp(a, "-q") == 0) {
			rest = false;
#if defined(PCMDEC_MP3_MODEL) || defined(PCMDEC_AAC_MODEL)
		} else if (strcmp(a, "-X") == 0) {
			direct = true;
#endif
		} else {
			path = a;
		}
	}
	if (!path || chunk == 0 || chunk > MAX_CHUNK) {
		fprintf(stderr,
		        "usage: pcmdec [-m] [-f] [-o OUT] [-c CHUNK] [-p N | -s MS | -S MS]... [-q] [-b NAME] "
		        "[-D N] [-M N [-X]] [-A N [-J FILE]] [-L N] [-R RATE] FILE\n");
		return 2;
	}
#ifdef PCMDEC_MEM_ONLY
	mem = true;
#endif

	struct dec_mem_reader mr;
	const struct dec_reader *rd;
	void *data = NULL;
#ifndef PCMDEC_MEM_ONLY
	struct dec_fd_reader fr;
	int fd = -1;
#endif
	if (mem) {
		size_t size = 0;
		data = read_all(path, &size);
		if (!data) {
			fprintf(stderr, "pcmdec: cannot read %s\n", path);
			return 2;
		}
		dec_reader_mem(&mr, data, size);
		rd = &mr.r;
	} else {
#ifndef PCMDEC_MEM_ONLY
		struct stat st;
		fd = open(path, O_RDONLY);
		if (fd < 0 || fstat(fd, &st) != 0) {
			fprintf(stderr, "pcmdec: cannot open %s\n", path);
			return 2;
		}
		dec_reader_fd(&fr, fd, (uint64_t)st.st_size);
		rd = &fr.r;
#else
		return 2;
#endif
	}
	FILE *out = NULL;
	if (outpath) {
		out = fopen(outpath, "wb");
		if (!out) {
			fprintf(stderr, "pcmdec: cannot write %s\n", outpath);
			return 2;
		}
	}

	dec_register_arm();
#ifdef PCMDEC_AAC_MODEL
	if (aac_model)
		aacmodel_init(aac_refuse, jobs);
#endif
#ifdef PCMDEC_MP3_MODEL
	if (mp3_model)
		mp3model_init(refuse);
#endif
#ifdef PCMDEC_FLAC_MODEL
	if (use_model) {
		const struct dec_flac_dsp_ops fops = {flacmodel_frame, &model};
		dec_flac_dsp_init(&fops);
		dec_register(&dec_backend_flac_dsp);
	}
#endif
	memcount_reset_peak();
	size_t heap_base = memcount_current();
#ifdef PCMDEC_STACK_PAINT
	stack_paint();
#endif
	clock_t t0 = clock();
	struct dec *d = NULL;
	int r;
	if (feed) {
		struct dec_probe p;
		r = dec_probe(rd, path, &p);
		if (r == DEC_OK) {
			p.feed = true;
			p.size = p.audio_end = (uint64_t)1 << 40;
			r = dec_open_known(&d, rd, &p);
		}
	} else if (backend)
		r = dec_backend_named(backend) ? dec_open_with(&d, rd, path, dec_backend_named(backend))
		                               : DEC_ERR_ARG;
	else
		r = dec_open(&d, rd, path);
	struct dec_info info;
	long decoded = 0, err = 0, seeks[MAX_OPS];
	int nseeks = 0;
	memset(&info, 0, sizeof(info));
	if (r == DEC_OK) {
		dec_get_info(d, &info);
		if (mono_rate && dec_set_mono(d, mono_rate) == DEC_OK)
			info.channels = 1;
		else if (mono_rate) {
			fprintf(stderr, "pcmdec: %s has no mono output\n", dec_backend_name(d));
			dec_close(d);
			return 1;
		}
#if defined(PCMDEC_MP3_MODEL) || defined(PCMDEC_AAC_MODEL)
		if (direct && set_direct(d, info.channels) != DEC_OK)
			err = -102;
#endif
		for (int i = 0; i < nops && !err; i++) {
			if (ops[i].kind == 'p')
				decoded += play(d, info.channels, ops[i].arg, chunk, out, &err);
			else if (ops[i].kind == 'S' && dec_set_mono(d, 0) == DEC_OK) {
				struct dec_info again;
				dec_get_info(d, &again);
				info.channels = again.channels;
				seeks[nseeks++] = dec_seek(d, (uint32_t)ops[i].arg);
			} else
				seeks[nseeks++] = dec_seek(d, (uint32_t)(ops[i].arg < 0 ? 0 : ops[i].arg));
		}
		if (rest && !err)
			decoded += play(d, info.channels, -1, chunk, out, &err);
	}
	double cpu = (double)(clock() - t0) / CLOCKS_PER_SEC;
	size_t heap = memcount_peak() - heap_base;
#ifdef PCMDEC_STACK_PAINT
	size_t stack = stack_used();
#endif

	printf("{\"result\": %d, \"backend\": \"%s\", \"format\": \"%s\", \"rate\": %lu, "
	       "\"channels\": %u, \"duration_ms\": %lu, \"bitrate\": %lu, \"frames\": %llu, "
	       "\"seekable\": %s, \"decoded\": %ld, \"error\": %ld, \"heap_peak\": %lu, "
	       "\"cpu_s\": %.4f",
	        r, d ? dec_backend_name(d) : "", tags_format_name((enum tags_format)info.format),
	        (unsigned long)info.sample_rate, info.channels, (unsigned long)info.duration_ms,
	        (unsigned long)info.bitrate, (unsigned long long)info.frames,
	        info.seekable ? "true" : "false", decoded, err, (unsigned long)heap, cpu);
#ifdef PCMDEC_MP3_MODEL
	if (mp3_model)
		printf(", \"mp3_granules\": %u, \"mp3_dequant\": %u", mp3model_count(),
		        mp3model_dequant());
#endif
#ifdef PCMDEC_AAC_MODEL
	if (aac_model)
		printf(", \"aac_jobs\": %u, \"aac_dequant\": %u", aacmodel_count(), aacmodel_dequant());
#endif
#ifdef PCMDEC_STACK_PAINT
	printf(", \"stack\": %lu", (unsigned long)stack);
#endif
#ifdef PCMDEC_FLAC_MODEL
	if (use_model) {
		struct dec_flac_dsp_stats st;
		dec_flac_dsp_stats(&st, true);
		printf(", \"dsp_frames\": %lu, \"arm_frames\": %lu", (unsigned long)st.dsp_frames,
		        (unsigned long)st.arm_frames);
	}
#endif
	printf(", \"seeks\": [");
	for (int i = 0; i < nseeks; i++)
		printf("%s%ld", i ? ", " : "", seeks[i]);
	printf("]}\n");

	dec_close(d);
#ifdef PCMDEC_AAC_MODEL
	aacmodel_end();
#endif
	if (out)
		fclose(out);
	free(data);
#ifndef PCMDEC_MEM_ONLY
	if (fd >= 0)
		close(fd);
#endif
	if (memcount_current() != 0) {
		fprintf(stderr, "pcmdec: %lu bytes leaked\n", (unsigned long)memcount_current());
		return 3;
	}
	return 0;
}
