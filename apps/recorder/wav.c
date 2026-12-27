/* SPDX-License-Identifier: MIT */
#include "wav.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define JITTER_US  30000 /* a block's time may be off by a tick or two */
#define FILL_MAX   (60 * WAV_RATE)
#define UNKNOWN    0xffffffffu /* a size that is not known yet: players read to the end */
#define HEADER_MAX 60
#define AMR_MAGIC  "#!AMR\n"
#define AMR_FRAME  (FW89_CAPTURE_AMR_WORDS * 2) /* 12.2 kbit/s */
#define AMR_MS     20
#define AMR_GOOD   0x04 /* the first byte's quality bit */

static void le32(uint8_t *p, uint32_t v) {
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> 8 * i);
}

static uint32_t get32(const uint8_t *p) {
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

unsigned wav_header(enum wav_format format) {
	return format == WAV_PCM ? 44 : format == WAV_IMA ? HEADER_MAX : sizeof(AMR_MAGIC) - 1;
}

unsigned wav_bytes_s(enum wav_format format) {
	return format == WAV_PCM   ? WAV_RATE * 2
	       : format == WAV_IMA ? WAV_RATE * FW89_IMA_BLOCK / FW89_IMA_SAMPLES
	                           : AMR_FRAME * 1000 / AMR_MS;
}

/* Returns its length. */
static size_t header(uint8_t h[HEADER_MAX], enum wav_format format, uint32_t data) {
	const bool pcm = format == WAV_PCM;
	const unsigned len = wav_header(format);
	if (format == WAV_AMR) {
		memcpy(h, AMR_MAGIC, len);
		return len;
	}
	memcpy(h, "RIFF....WAVEfmt ", 16);
	le32(h + 4, data == UNKNOWN ? UNKNOWN : data + len - 8);
	le32(h + 16, pcm ? 16 : 20);
	le32(h + 20, (pcm ? 1 : 0x11) | 1 << 16); /* mono */
	le32(h + 24, WAV_RATE);
	le32(h + 28, wav_bytes_s(format));
	le32(h + 32, pcm ? 2 | 16 << 16 : FW89_IMA_BLOCK | 4 << 16);
	if (!pcm) {
		le32(h + 36, 2 | FW89_IMA_SAMPLES << 16);
		memcpy(h + 40, "fact", 4);
		le32(h + 44, 4);
		le32(h + 48, data == UNKNOWN ? 0 : data / FW89_IMA_BLOCK * FW89_IMA_SAMPLES);
	}
	memcpy(h + len - 8, "data", 4);
	le32(h + len - 4, data);
	return len;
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

int wav_begin(struct wav *w, int fd, enum wav_format format, uint64_t limit) {
	uint8_t h[HEADER_MAX];
	size_t done;
	memset(w, 0, sizeof(*w));
	w->fd = fd;
	w->format = format;
	w->limit = limit;
	return w->err = put_all(fd, h, header(h, format, UNKNOWN), &done);
}

static void flush(struct wav *w) {
	size_t done = 0;
	if (!w->err && w->used)
		w->err = put_all(w->fd, w->out, w->used, &done);
	w->bytes += done;
	w->used = 0;
}

/* Room for n more bytes in the file; else what is there is written and the recording is full. */
static bool fits(struct wav *w, unsigned n) {
	if (w->bytes + w->used + n <= w->limit)
		return true;
	flush(w);
	if (!w->err)
		w->err = -ENOSPC;
	return false;
}

static void sample(struct wav *w, int16_t v) {
	if (w->format == WAV_PCM) {
		if (w->err || !fits(w, 2))
			return;
		w->out[w->used++] = (uint8_t)v;
		w->out[w->used++] = (uint8_t)((uint16_t)v >> 8);
	} else {
		w->pcm[w->have++] = v;
		if (w->have < FW89_IMA_SAMPLES)
			return;
		w->have = 0;
		if (w->err || !fits(w, FW89_IMA_BLOCK))
			return;
		fw89_ima_encode(&w->state, w->pcm, w->out + w->used);
		w->used += FW89_IMA_BLOCK;
	}
	if (w->used == sizeof(w->out))
		flush(w);
}

int wav_put(struct wav *w, const int16_t *pcm, unsigned n, uint64_t t_us) {
	/* The time is the last sample's. */
	if (w->next_us && t_us > w->next_us + JITTER_US) {
		uint64_t lost = (t_us - w->next_us) * WAV_RATE / 1000000;
		for (uint64_t i = 0; i < lost && i < FILL_MAX && !w->err; i++)
			sample(w, 0);
	}
	for (unsigned i = 0; i < n && !w->err; i++)
		sample(w, pcm[i]);
	w->next_us = t_us + (uint64_t)n * 1000000 / WAV_RATE;
	return w->err;
}

int wav_put_amr(struct wav *w, const int16_t frame[FW89_CAPTURE_AMR_WORDS], uint64_t t_us) {
	uint8_t lost[AMR_FRAME] = {((const uint8_t *)frame)[0] & ~AMR_GOOD}; /* players fade it out */
	unsigned n = 0;
	if (w->next_us && t_us > w->next_us + JITTER_US)
		n = (unsigned)((t_us - w->next_us + AMR_MS * 500) / (AMR_MS * 1000));
	n = n < FILL_MAX / WAV_RATE * 1000 / AMR_MS ? n : FILL_MAX / WAV_RATE * 1000 / AMR_MS;
	for (unsigned i = 0; i <= n && !w->err && fits(w, AMR_FRAME); i++) {
		memcpy(w->out + w->used, i < n ? (const void *)lost : frame, AMR_FRAME);
		w->used += AMR_FRAME;
		if (w->used == sizeof(w->out))
			flush(w);
	}
	w->next_us = t_us + AMR_MS * 1000;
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
	if (in_place && w->format != WAV_AMR && w->bytes < UNKNOWN - HEADER_MAX) {
		uint8_t h[HEADER_MAX];
		size_t done, len = header(h, w->format, (uint32_t)w->bytes);
		if (lseek(w->fd, 0, SEEK_SET) == 0) {
			int r = put_all(w->fd, h, len, &done);
			err = err ? err : r;
		} else if (!err) {
			err = -errno;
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

uint64_t wav_bytes_ms(enum wav_format format, uint64_t bytes) {
	if (format == WAV_AMR)
		return bytes / AMR_FRAME * AMR_MS;
	uint64_t samples = format == WAV_PCM ? bytes / 2 : bytes * FW89_IMA_SAMPLES / FW89_IMA_BLOCK;
	return samples * 1000 / WAV_RATE;
}

uint64_t wav_ms_bytes(enum wav_format format, uint64_t ms) {
	if (format == WAV_AMR)
		return ms / AMR_MS * AMR_FRAME;
	uint64_t samples = ms * WAV_RATE / 1000;
	return format == WAV_PCM ? samples * 2 : samples * FW89_IMA_BLOCK / FW89_IMA_SAMPLES;
}

uint32_t wav_ms(const struct wav *w) {
	uint64_t n = w->bytes + w->used;
	if (w->format == WAV_AMR)
		return (uint32_t)wav_bytes_ms(w->format, n);
	n = w->format == WAV_PCM ? n / 2 : n / FW89_IMA_BLOCK * FW89_IMA_SAMPLES + w->have;
	return (uint32_t)(n * 1000 / WAV_RATE);
}

int wav_length(const char *path, uint32_t *ms) {
	uint8_t h[16];
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -errno;
	int err = -EINVAL;
	uint32_t rate = 0;
	const int amr = sizeof(AMR_MAGIC) - 1;
	const ssize_t got = fstat(fd, &st) == 0 ? read(fd, h, 12) : -1;
	if (got >= amr && !memcmp(h, AMR_MAGIC, (size_t)amr)) {
		/* The sizes of the types 0 to 7 (RFC 4867). A sound that begins with another is none of the
		   recorder's or the stock's. */
		static const uint8_t size[] = {13, 14, 16, 18, 20, 21, 27, 32};
		const unsigned type = got > amr ? h[amr] >> 3 & 15 : 0;
		if (type < sizeof(size)) {
			*ms = (uint32_t)((uint64_t)(st.st_size - amr) / size[type] * AMR_MS);
			err = 0;
		}
	} else if (got == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) {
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
