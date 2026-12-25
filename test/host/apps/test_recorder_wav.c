/* SPDX-License-Identifier: MIT */
/* The voice recorder's file (apps/recorder/wav.c) read back with FW89's own WAV decoder: whole,
   cut anywhere, with lost blocks, paused and at the size limit. */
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

static void begin(uint64_t limit) {
	unlink(path);
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
	now_us = 5000000;
	phase = 0;
	CHECK(fd >= 0 && wav_begin(&w, fd, limit) == 0);
}

/* 20 ms of a 500 Hz tone. */
static int block(void) {
	int16_t pcm[160];
	for (int i = 0; i < 160; i++)
		pcm[i] = (int16_t)(8000 * sin(2 * M_PI * 500 * phase++ / 8000));
	int err = wav_put(&w, pcm, 160, now_us);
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
	CHECK((size_of() - WAV_HEADER) % FW89_IMA_BLOCK == 0);
	CHECK(wav_length(path, &ms) == 0 && ms >= 10000 && ms < 10070);
	long n = decode(path);
	CHECK(n >= 80000 && n < 80000 + FW89_IMA_SAMPLES);
	/* The tone comes back: its error is far under its level. */
	double err = 0, sum = 0;
	for (int i = 800; i < 80000; i++) {
		double want = 8000 * sin(2 * M_PI * 500 * i / 8000);
		err += (heard[i] - want) * (heard[i] - want);
		sum += want * want;
	}
	CHECK(err < sum / 100);
	FILE *f = fopen(path, "rb");
	uint8_t h[WAV_HEADER] = {0};
	CHECK(f && fread(h, 1, sizeof(h), f) == sizeof(h));
	fclose(f);
	uint32_t data = h[56] | h[57] << 8 | h[58] << 16 | (uint32_t)h[59] << 24;
	CHECK(data == (in_place ? (uint32_t)size_of() - WAV_HEADER : 0xffffffffu));
}

static void test_cut(void) {
	uint32_t ms;
	begin(1 << 30);
	for (int i = 0; i < 100; i++)
		block();
	CHECK(wav_sync(&w) == 0 && w.synced == w.bytes);
	off_t synced = size_of();
	CHECK(synced > WAV_HEADER + 100 * 80 - 2 * FW89_IMA_BLOCK);
	close(w.fd); /* the power goes: no wav_end */
	static const int cut[] = {0, 1, 100, 250, 253, 255, 256, 700};
	for (size_t i = 0; i < sizeof(cut) / sizeof(cut[0]); i++) {
		CHECK(truncate(path, synced - cut[i]) == 0);
		long n = decode(path);
		long whole = (synced - cut[i] - WAV_HEADER) / FW89_IMA_BLOCK * FW89_IMA_SAMPLES;
		CHECK(n >= whole && n < whole + FW89_IMA_SAMPLES);
		CHECK(wav_length(path, &ms) == 0 && ms > 1700 && ms <= 2000);
	}
	CHECK(truncate(path, WAV_HEADER) == 0);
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
	CHECK(decode(path) >= 3040 * 8);
	int peak = 0;
	for (int i = 9000; i < 15000; i++)
		peak = abs(heard[i]) > peak ? abs(heard[i]) : peak;
	CHECK(peak < 100);
}

static void test_limits(void) {
	uint32_t ms;
	int err = 0;
	begin(10 * FW89_IMA_BLOCK);
	for (int i = 0; i < 100 && !err; i++)
		err = block();
	CHECK(err == -ENOSPC && block() == -ENOSPC);
	CHECK(wav_end(&w, true) == -ENOSPC);
	CHECK(size_of() == WAV_HEADER + 10 * FW89_IMA_BLOCK);
	CHECK(wav_length(path, &ms) == 0 && ms == 631);
	CHECK(decode(path) == 10 * FW89_IMA_SAMPLES);

	int fd = open("/dev/full", O_WRONLY);
	CHECK(wav_begin(&w, fd, 1000) == -ENOSPC);
	close(fd);
	begin(1 << 30);
	CHECK(wav_end(&w, true) == 0 && w.bytes == 0);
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
	test_whole(true);
	test_whole(false);
	test_cut();
	test_gaps();
	test_limits();
	unlink(path);
	printf("%s\n", failures ? "FAIL" : "PASS");
	return failures != 0;
}
