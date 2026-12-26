/* SPDX-License-Identifier: MIT */
/* The voice recorder's file (apps/recorder/wav.c), PCM and IMA ADPCM, read back with FW89's own
   WAV decoder: whole, cut anywhere, with lost blocks, paused and at the size limit. */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <audiod/decoder.h>

#include "wav.h"

static int failures;
#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

static char path[256];
static struct wav w;
static uint64_t now_us;
static unsigned phase;
static enum wav_format format;
/* Samples and bytes of the smallest part of a file: a sample or an ADPCM block. */
static unsigned unit, unit_bytes;

static void begin(uint64_t limit) {
	unlink(path);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
	now_us = 5000000;
	phase = 0;
	CHECK(fd >= 0 && wav_begin(&w, fd, format, limit) == 0);
}

/* 20 ms of a 500 Hz tone. */
static int block(void) {
	int16_t pcm[320];
	for (int i = 0; i < 320; i++)
		pcm[i] = (int16_t)(8000 * sin(2 * M_PI * 500 * phase++ / WAV_RATE));
	int err = wav_put(&w, pcm, 320, now_us);
	now_us += 20000;
	return err;
}

static off_t size_of(void) {
	struct stat st;
	return stat(path, &st) == 0 ? st.st_size : -1;
}

static int16_t heard[200000];

static long decode(const char *file) {
	struct dec_fd_reader rd;
	struct dec *d = NULL;
	int fd = open(file, O_RDONLY);
	long n = 0, r = -1;
	memset(heard, 0, sizeof(heard));
	dec_reader_fd(&rd, fd, (uint64_t)size_of());
	if (dec_open(&d, &rd.r, "x.wav") == DEC_OK) {
		while ((r = dec_decode(d, heard + n, 1000)) > 0)
			n += r;
		dec_close(d);
	}
	close(fd);
	return r < 0 ? r : n;
}

static void test_whole(bool in_place) {
	uint32_t ms = 0;
	begin(1 << 30);
	for (int i = 0; i < 500; i++)
		CHECK(block() == 0);
	CHECK(wav_ms(&w) == 10000);
	CHECK(wav_end(&w, in_place) == 0);
	CHECK((size_of() - wav_header(format)) % unit_bytes == 0);
	CHECK(wav_length(path, &ms) == 0 && ms >= 10000 && ms < 10035);
	long n = decode(path);
	CHECK(n >= 160000 && n < 160000 + unit);
	/* The tone comes back: its error is far under its level. */
	double err = 0, sum = 0;
	for (int i = 800; i < 160000; i++) {
		double want = 8000 * sin(2 * M_PI * 500 * i / WAV_RATE);
		err += (heard[i] - want) * (heard[i] - want);
		sum += want * want;
	}
	/* PCM is what came in, but for the player's volume scaling. */
	CHECK(err < sum / (format == WAV_PCM ? 1000000 : 100));
	FILE *f = fopen(path, "rb");
	uint8_t h[60] = {0};
	const unsigned len = wav_header(format);
	CHECK(f && fread(h, 1, len, f) == len && !memcmp(h + len - 8, "data", 4));
	fclose(f);
	uint32_t data = h[len - 4] | h[len - 3] << 8 | h[len - 2] << 16 | (uint32_t)h[len - 1] << 24;
	CHECK(data == (in_place ? (uint32_t)size_of() - len : 0xffffffffu));
}

static void test_cut(void) {
	uint32_t ms;
	begin(1 << 30);
	for (int i = 0; i < 100; i++)
		block();
	CHECK(wav_sync(&w) == 0 && w.synced == w.bytes);
	off_t synced = size_of();
	CHECK((unsigned)synced > wav_header(format) + 2 * wav_bytes_s(format) - 2 * unit_bytes);
	close(w.fd); /* the power goes: no wav_end */
	static const int cut[] = {0, 1, 100, 250, 253, 255, 256, 700};
	for (size_t i = 0; i < sizeof(cut) / sizeof(cut[0]); i++) {
		CHECK(truncate(path, synced - cut[i]) == 0);
		long n = decode(path);
		long whole = (synced - cut[i] - wav_header(format)) / unit_bytes * unit;
		CHECK(n >= whole && n < whole + FW89_IMA_SAMPLES);
		CHECK(wav_length(path, &ms) == 0 && ms > 1700 && ms <= 2000);
	}
	CHECK(truncate(path, wav_header(format)) == 0);
	CHECK(wav_length(path, &ms) == 0 && ms == 0);
	CHECK(truncate(path, 30) == 0);
	CHECK(wav_length(path, &ms) == -EINVAL);
}

static void test_gaps(void) {
	begin(1 << 30);
	for (int i = 0; i < 50; i++)
		block();
	now_us += 1000000;
	for (int i = 0; i < 50; i++)
		block();
	CHECK(wav_ms(&w) == 3000);
	now_us += 15000; /* jitter is no gap */
	block();
	CHECK(wav_ms(&w) == 3020);
	wav_pause(&w);
	now_us += 60000000;
	block();
	CHECK(wav_ms(&w) == 3040);
	CHECK(wav_end(&w, true) == 0);
	CHECK(decode(path) >= 3040 * 16);
	int peak = 0;
	for (int i = 18000; i < 30000; i++)
		peak = abs(heard[i]) > peak ? abs(heard[i]) : peak;
	CHECK(peak < 100);
}

static void test_limits(void) {
	uint32_t ms;
	int err = 0;
	begin(10 * FW89_IMA_BLOCK);
	const unsigned samples = 10 * FW89_IMA_BLOCK / unit_bytes * unit;
	for (int i = 0; i < 100 && !err; i++)
		err = block();
	CHECK(err == -ENOSPC && block() == -ENOSPC);
	CHECK(wav_end(&w, true) == -ENOSPC);
	CHECK(size_of() == wav_header(format) + 10 * FW89_IMA_BLOCK);
	CHECK(wav_length(path, &ms) == 0 && ms == (samples * 1000ull / WAV_RATE));
	CHECK(decode(path) == samples);

	int fd = open("/dev/full", O_WRONLY);
	CHECK(wav_begin(&w, fd, format, 1000) == -ENOSPC);
	close(fd);
	begin(1 << 30);
	CHECK(wav_end(&w, true) == 0 && w.bytes == 0);
	CHECK(wav_bytes_ms(format, wav_ms_bytes(format, 60000)) >= 59990);
	CHECK(wav_ms_bytes(format, 1000) - wav_bytes_s(format) < 2);
	begin(1 << 30);
	close(w.fd); /* as a pulled card: every write fails */
	err = 0;
	for (int i = 0; i < 200 && !err; i++)
		err = block();
	CHECK(err == -EBADF && wav_end(&w, true) == -EBADF);
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	snprintf(path, sizeof(path), "%s", argv[1]);
	dec_register_arm();
	for (format = WAV_PCM; format <= WAV_IMA; format++) {
		unit = format == WAV_PCM ? 1 : FW89_IMA_SAMPLES;
		unit_bytes = format == WAV_PCM ? 2 : FW89_IMA_BLOCK;
		test_whole(true);
		test_whole(false);
		test_cut();
		test_gaps();
		test_limits();
	}
	unlink(path);
	printf("%s\n", failures ? "FAIL" : "PASS");
	return failures != 0;
}
