/* SPDX-License-Identifier: MIT */
/*
 * `fw89 decode FILE [--backend NAME] [--time]` (debug builds): decodes FILE with audiod's decoder
 * registry, the best backend or NAME only, and prints the PCM's frame count and the SHA-256 of
 * its bytes (interleaved 16-bit little-endian), the line test/fixtures/audio/flac_pcm.py prints
 * on the host. --time leaves the hash out, so that us is the reading and decoding alone.
 *   PCM <frames> <sha256>
 *   decode: backend=<name> us=<wall time> dsp_frames=<n> dsp_refused=<n> dsp_us=<n>
 *           dsp_run_us=<n> slices=<n> max_slice_us=<n>        (one line; the DSP manager's
 *                                                               counters for this decode)
 * For mp3-dsp, dsp_frames and dsp_refused count single-channel granules.
 * For aac-dsp and m4a-dsp they count single-channel IMDCT rotations. Slices include FFT commands.
 *   decode: error <DEC_ERR_* or -errno>
 * test/emu/flac_dsp_test.py reads them.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <platform/dsp.h>

#include "audiod/decoder.h"
#include "debug_cmd.h"

#define CHUNK_FRAMES 4096

/* SHA-256 after FIPS 180-4, fed in pieces. */
struct sha256 {
	uint32_t h[8];
	uint8_t block[64];
	size_t fill;
	uint64_t bytes;
};

static const uint32_t K[64] = {0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b,
        0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
        0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6,
        0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d,
        0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585,
        0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
        0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa,
        0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static uint32_t ror(uint32_t x, unsigned int n) {
	return x >> n | x << (32 - n);
}

static void sha256_block(struct sha256 *s) {
	uint32_t w[64], v[8];

	for (int i = 0; i < 16; i++)
		w[i] = (uint32_t)s->block[4 * i] << 24 | (uint32_t)s->block[4 * i + 1] << 16 |
		       (uint32_t)s->block[4 * i + 2] << 8 | s->block[4 * i + 3];
	for (int i = 16; i < 64; i++)
		w[i] = (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10) + w[i - 7] +
		       (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 16];
	memcpy(v, s->h, sizeof(v));
	for (int i = 0; i < 64; i++) {
		uint32_t t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) +
		              ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
		uint32_t t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) +
		              ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
		memmove(v + 1, v, 7 * sizeof(v[0]));
		v[4] += t1;
		v[0] = t1 + t2;
	}
	for (int i = 0; i < 8; i++)
		s->h[i] += v[i];
}

static void sha256_init(struct sha256 *s) {
	static const uint32_t h0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f,
	        0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

	memset(s, 0, sizeof(*s));
	memcpy(s->h, h0, sizeof(h0));
}

static void sha256_update(struct sha256 *s, const void *data, size_t n) {
	const uint8_t *p = data;

	s->bytes += n;
	while (n--) {
		s->block[s->fill++] = *p++;
		if (s->fill == 64) {
			sha256_block(s);
			s->fill = 0;
		}
	}
}

static void sha256_hex(struct sha256 *s, char out[65]) {
	uint64_t bits = s->bytes * 8;
	uint8_t pad = 0x80, len[8];

	sha256_update(s, &pad, 1);
	pad = 0;
	while (s->fill != 56)
		sha256_update(s, &pad, 1);
	for (int i = 0; i < 8; i++)
		len[i] = (uint8_t)(bits >> (56 - 8 * i));
	sha256_update(s, len, 8);
	for (int i = 0; i < 8; i++)
		snprintf(out + 8 * i, 9, "%08lx", (unsigned long)s->h[i]);
}

static uint64_t now_us(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static int16_t pcm[CHUNK_FRAMES * 2];

static int decode_run(int argc, char *argv[], char *digest) {
	const char *path = argc > 1 ? argv[1] : NULL, *name = NULL;
	const struct dec_backend *b = NULL;
	struct dec_fd_reader fr;
	struct dec *d = NULL;
	struct dec_info info;
	struct dsp_flac_stats st;
	struct dsp_mp3_stats mp3;
	struct dsp_aac_stats aac;
	struct sha256 sha;
	struct stat sb;
	uint64_t frames = 0;
	bool timing = false;
	char hex[65];
	long n = 0;
	int fd, err;

	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "--backend") && i + 1 < argc)
			name = argv[++i];
		else if (!strcmp(argv[i], "--time"))
			timing = true;
		else
			path = NULL;
	}
	if (!path) {
		printf("decode: usage: fw89 decode FILE [--backend NAME] [--time]\n");
		return -1;
	}
	if (name && !(b = dec_backend_named(name))) {
		printf("decode: error no backend %s\n", name);
		return -1;
	}
	if ((fd = open(path, O_RDONLY)) < 0 || fstat(fd, &sb) < 0) {
		printf("decode: error %d\n", -errno);
		if (fd >= 0)
			close(fd);
		return -1;
	}
	dec_reader_fd(&fr, fd, (uint64_t)sb.st_size);
	dsp_flac_get_stats(&st, true);
	dsp_mp3_get_stats(&mp3, true);
	dsp_aac_get_stats(&aac, true);
	uint64_t t0 = now_us(), last_yield = t0;
	err = b ? dec_open_with(&d, &fr.r, path, b) : dec_open(&d, &fr.r, path);
	if (err == DEC_OK) {
		dec_get_info(d, &info);
		sha256_init(&sha);
		while ((n = dec_decode(d, pcm, CHUNK_FRAMES)) > 0) {
			if (!timing) {
				sha256_update(&sha, pcm, (size_t)n * info.channels * sizeof(pcm[0]));
				/* A long CPU-bound hash at shell priority can starve
				 * powerd for its entire watchdog interval. */
				uint64_t now = now_us();
				if (now - last_yield >= 1000000u) {
					usleep(10000);
					last_yield = now;
				}
			}
			frames += (uint64_t)n;
		}
	}
	uint64_t us = now_us() - t0;
	dsp_flac_get_stats(&st, false);
	if (err == DEC_OK && n == 0) {
		if (!strcmp(dec_backend_name(d), "mp3-dsp")) {
			dsp_mp3_get_stats(&mp3, false);
			st.frames = mp3.granules;
			st.refused = mp3.fallback;
			st.slices = mp3.slices;
			st.busy_us = mp3.busy_us;
			st.wait_us = mp3.wait_us;
			st.max_slice_us = mp3.max_slice_us;
		} else if (!strcmp(dec_backend_name(d), "aac-dsp") ||
		           !strcmp(dec_backend_name(d), "m4a-dsp")) {
			dsp_aac_get_stats(&aac, false);
			st.frames = aac.rotations;
			st.refused = aac.fallback;
			st.slices = aac.slices;
			st.busy_us = aac.busy_us;
			st.wait_us = aac.wait_us;
			st.max_slice_us = aac.max_slice_us;
		}
		if (!timing) {
			sha256_hex(&sha, hex);
			if (digest)
				memcpy(digest, hex, sizeof(hex));
			else
				printf("PCM %llu %s\n", (unsigned long long)frames, hex);
		}
		if (!digest)
			printf("decode: backend=%s us=%llu dsp_frames=%lu dsp_refused=%lu dsp_us=%llu "
			       "dsp_run_us=%llu slices=%lu max_slice_us=%lu\n",
			        dec_backend_name(d), (unsigned long long)us, (unsigned long)st.frames,
			        (unsigned long)st.refused, (unsigned long long)st.busy_us,
			        (unsigned long long)st.wait_us, (unsigned long)st.slices,
			        (unsigned long)st.max_slice_us);
	} else {
		printf("decode: error %ld\n", err != DEC_OK ? (long)err : n);
	}
	if (d)
		dec_close(d);
	close(fd);
	return err == DEC_OK && n == 0 ? 0 : -1;
}

int decode_cmd(int argc, char *argv[]) {
	return decode_run(argc, argv, NULL);
}

int debug_decode_hash(char *path, char *backend, char digest[65]) {
	char *args[] = {"decode", path, "--backend", backend};
	return decode_run(4, args, digest);
}
