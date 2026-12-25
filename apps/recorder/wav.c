/* SPDX-License-Identifier: MIT */
#include "wav.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define US_PER_SAMPLE (1000000 / FW89_CAPTURE_RATE)
#define JITTER_US     30000 /* a block's time may be off by a tick or two */
#define FILL_MAX      (60 * FW89_CAPTURE_RATE)
#define UNKNOWN       0xffffffffu /* a size that is not known yet: players read to the end */

static void le32(uint8_t *p, uint32_t v) {
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> 8 * i);
}

static uint32_t get32(const uint8_t *p) {
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void header(uint8_t h[WAV_HEADER], uint32_t data, uint32_t samples) {
	memcpy(h, "RIFF....WAVEfmt ", 16);
	le32(h + 4, data == UNKNOWN ? UNKNOWN : data + WAV_HEADER - 8);
	le32(h + 16, 20);
	le32(h + 20, 0x11 | 1 << 16); /* IMA ADPCM, mono */
	le32(h + 24, FW89_CAPTURE_RATE);
	le32(h + 28, FW89_CAPTURE_RATE * FW89_IMA_BLOCK / FW89_IMA_SAMPLES);
	le32(h + 32, FW89_IMA_BLOCK | 4 << 16);
	le32(h + 36, 2 | FW89_IMA_SAMPLES << 16);
	memcpy(h + 40, "fact", 4);
	le32(h + 44, 4);
	le32(h + 48, samples);
	memcpy(h + 52, "data", 4);
	le32(h + 56, data);
}

static int put_all(int fd, const uint8_t *p, size_t n, size_t *done) {
	for (*done = 0; *done < n;) {
		ssize_t r = write(fd, p + *done, n - *done);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return r < 0 ? -errno : -ENOSPC;
		*done += (size_t)r;
	}
	return 0;
}

int wav_begin(struct wav *w, int fd, uint64_t limit) {
	uint8_t h[WAV_HEADER];
	size_t done;
	memset(w, 0, sizeof(*w));
	w->fd = fd;
	w->limit = limit;
	header(h, UNKNOWN, 0);
	return w->err = put_all(fd, h, sizeof(h), &done);
}

static void flush(struct wav *w) {
	size_t done = 0;
	if (!w->err && w->used)
		w->err = put_all(w->fd, w->out, w->used, &done);
	w->bytes += done;
	w->used = 0;
}

static void sample(struct wav *w, int16_t v) {
	w->pcm[w->have++] = v;
	if (w->have < FW89_IMA_SAMPLES)
		return;
	w->have = 0;
	if (w->err)
		return;
	if (w->bytes + w->used + FW89_IMA_BLOCK > w->limit) {
		flush(w);
		if (!w->err)
			w->err = -ENOSPC;
		return;
	}
	fw89_ima_encode(&w->state, w->pcm, w->out + w->used);
	w->used += FW89_IMA_BLOCK;
	if (w->used == sizeof(w->out))
		flush(w);
}

int wav_put(struct wav *w, const int16_t *pcm, unsigned n, uint64_t t_us) {
	if (w->next_us && t_us > w->next_us + JITTER_US) {
		uint64_t lost = (t_us - w->next_us) / US_PER_SAMPLE;
		for (uint64_t i = 0; i < lost && i < FILL_MAX && !w->err; i++)
			sample(w, 0);
	}
	for (unsigned i = 0; i < n && !w->err; i++)
		sample(w, pcm[i]);
	w->next_us = t_us + (uint64_t)n * US_PER_SAMPLE;
	return w->err;
}

void wav_pause(struct wav *w) {
	w->next_us = 0;
}

int wav_sync(struct wav *w) {
	flush(w);
	if (!w->err && fsync(w->fd) != 0)
		w->err = -errno;
	if (!w->err)
		w->synced = w->bytes;
	return w->err;
}

int wav_end(struct wav *w, bool in_place) {
	while (w->have && !w->err)
		sample(w, 0);
	flush(w);
	int err = w->err;
	if (in_place && w->bytes < UNKNOWN - WAV_HEADER) {
		uint8_t h[WAV_HEADER];
		size_t done;
		header(h, (uint32_t)w->bytes,
		        (uint32_t)(w->bytes / FW89_IMA_BLOCK * FW89_IMA_SAMPLES));
		if (lseek(w->fd, 0, SEEK_SET) == 0) {
			int r = put_all(w->fd, h, sizeof(h), &done);
			err = err ? err : r;
		}
	}
	if (fsync(w->fd) == 0)
		w->synced = w->bytes;
	else if (!err)
		err = -errno;
	if (close(w->fd) != 0 && !err)
		err = -errno;
	w->fd = -1;
	return err;
}

uint64_t wav_bytes_ms(uint64_t bytes) {
	return bytes * FW89_IMA_SAMPLES / FW89_IMA_BLOCK * 1000 / FW89_CAPTURE_RATE;
}

uint32_t wav_ms(const struct wav *w) {
	uint64_t n = (w->bytes + w->used) / FW89_IMA_BLOCK * FW89_IMA_SAMPLES + w->have;
	return (uint32_t)(n * 1000 / FW89_CAPTURE_RATE);
}

int wav_length(const char *path, uint32_t *ms) {
	uint8_t h[16];
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -errno;
	int err = -EINVAL;
	uint32_t rate = 0;
	if (fstat(fd, &st) == 0 && read(fd, h, 12) == 12 && !memcmp(h, "RIFF", 4) &&
	        !memcmp(h + 8, "WAVE", 4)) {
		uint64_t size = (uint64_t)st.st_size;
		uint64_t at = 12;
		for (int i = 0; i < 16 && at + 8 <= size; i++) {
			if (lseek(fd, (off_t)at, SEEK_SET) < 0 || read(fd, h, 8) != 8)
				break;
			uint32_t len = get32(h + 4);
			at += 8;
			if (!memcmp(h, "data", 4)) {
				uint64_t n = len && len < size - at ? len : size - at;
				if (rate) {
					*ms = (uint32_t)(n * 1000 / rate);
					err = 0;
				}
				break;
			}
			if (!memcmp(h, "fmt ", 4) && len >= 16) {
				if (read(fd, h, 16) != 16)
					break;
				rate = get32(h + 8);
			}
			at += len + (uint64_t)(len & 1);
		}
	}
	close(fd);
	return err;
}
