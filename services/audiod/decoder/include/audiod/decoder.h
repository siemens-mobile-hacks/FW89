/* SPDX-License-Identifier: MIT */
/*
 * audiod's decoder registry: one interface over every v1 format (D10). Each format has one or
 * more backends with a rank; dec_open() tries them from the highest rank down, so a FW89 DSP
 * decoder (DEC_RANK_DSP) eligible for automatic selection is preferred and the ARM decoder (DEC_RANK_ARM) is the fallback (D11).
 *
 * Output is what the DSP PCM path takes (doc/hw/dsp-audio-el71.md): interleaved signed 16-bit
 * samples in native byte order, mono or stereo, at the stream's own sample rate. Resampling to
 * 32/44.1/48 kHz (D22) is audiod's job, not the decoders'.
 */
#ifndef FW89_AUDIOD_DECODER_H
#define FW89_AUDIOD_DECODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "tags/tags.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
	DEC_OK = 0,
	DEC_ERR_IO = -1,          /* the reader failed */
	DEC_ERR_FORMAT = -2,      /* not a file any backend recognises */
	DEC_ERR_UNSUPPORTED = -3, /* recognised, but this variant isn't decoded (layer II, ALAC...) */
	DEC_ERR_NOMEM = -4,
	DEC_ERR_CORRUPT = -5, /* the stream is damaged beyond what the decoder can skip */
	DEC_ERR_ARG = -6,
};

/* Byte source. Decoders work on files and on test buffers through it. */
struct dec_reader {
	/* Reads up to n bytes at the current position: count, 0 at the end, -1 on error. */
	ssize_t (*read)(void *ctx, void *buf, size_t n);
	/* Moves to an absolute offset: 0, or -1 on error. */
	int (*seek)(void *ctx, uint64_t off);
	/* Total size in bytes. */
	uint64_t (*size)(void *ctx);
	void *ctx;
};

/* A reader over a file descriptor. */
struct dec_fd_reader {
	struct dec_reader r;
	int fd;
	uint64_t pos, size;
};
void dec_reader_fd(struct dec_fd_reader *fr, int fd, uint64_t size);

/* A reader over a buffer. */
struct dec_mem_reader {
	struct dec_reader r;
	const uint8_t *data;
	size_t size, pos;
};
void dec_reader_mem(struct dec_mem_reader *mr, const void *data, size_t size);

/* What dec_probe() found: the format and lib/tags' stream info. */
struct dec_probe {
	uint8_t format; /* enum tags_format */
	bool feed; /* length is an upper bound, EOF comes from the reader */
	uint8_t channels;
	uint32_t sample_rate;
	uint32_t duration_ms;
	uint32_t bitrate;
	uint64_t audio_start, audio_end; /* the stream without leading and trailing tags */
	uint64_t size;
};

struct dec_info {
	uint8_t format;   /* enum tags_format */
	uint8_t channels; /* of the PCM decode() delivers: 1 or 2 */
	bool seekable;
	uint32_t sample_rate; /* of the PCM decode() delivers */
	uint32_t duration_ms; /* 0 when unknown */
	uint32_t bitrate;     /* average bits per second, 0 when unknown */
	uint64_t frames;      /* total PCM frames when known exactly, else 0 */
};

enum dec_rank {
	DEC_RANK_ARM = 100,
	DEC_RANK_DSP = 200,
};

/*
 * Direct output (doc/mp3-dsp.md): a granule the output's DSP synthesizes and plays itself. It
 * plays frames [head, head + frames) of the job's output (audiod/mp3_synth.h or
 * audiod/aac_synth.h as codec says, channels as in its flags); a NULL job is frames of silence,
 * or with again, frames of the last job's output (an AAC frame plays in two halves).
 */
enum { DEC_DIRECT_MP3, DEC_DIRECT_AAC, DEC_DIRECT_RAW_AAC, DEC_DIRECT_FLAC };
struct dec_direct_granule {
	uint16_t *job;
	size_t words;
	uint16_t head, frames;
	uint8_t codec;
	bool again;
};
typedef void (*dec_direct_sink)(void *ctx, const struct dec_direct_granule *g);

struct dec_backend {
	const char *name;
	uint8_t format; /* enum tags_format */
	uint16_t rank;  /* enum dec_rank */
	size_t state_size;
	/* state is zeroed, state_size bytes, aligned for any type. The reader is positioned at 0
	 * and stays valid until close. Returns DEC_OK or DEC_ERR_*; close is not called on
	 * failure, so open frees what it allocated. */
	int (*open)(void *state, const struct dec_reader *rd, const struct dec_probe *probe);
	void (*info)(void *state, struct dec_info *out);
	/* Up to max_frames PCM frames into pcm: the count, 0 at the end, or DEC_ERR_*. */
	long (*decode)(void *state, int16_t *pcm, size_t max_frames);
	/* Moves to ms from the start; returns the position reached in ms or DEC_ERR_*. */
	long (*seek)(void *state, uint32_t ms);
	void (*close)(void *state);
	/* Optional. Prefer low latency while the output ring runs low. */
	void (*urgent)(void *state, bool low);
	/* Optional: direct output (dec_set_direct()). */
	int (*direct)(void *state, dec_direct_sink sink, void *ctx);
	int (*passthrough)(void *state, dec_direct_sink sink, void *ctx, unsigned limit);
	/* Optional: mono PCM for an output of out_rate (dec_set_mono()). */
	int (*mono)(void *state, unsigned out_rate);
};

#define DEC_MAX_BACKENDS 20

/* Adds a backend; DEC_ERR_ARG when the table is full or b is incomplete. Registering the same
 * backend twice is a no-op. Not thread-safe: audiod registers at start-up (and the DSP manager
 * through audiod), before it opens any file. */
int dec_register(const struct dec_backend *b);
void dec_unregister(const struct dec_backend *b);
/* Registers the built-in ARM decoders. */
void dec_register_arm(void);
/* The apps store's library lookup (sdk/src/store.c), for the backends in the "codecs" package
   (DEC_LIBRARY, D131): open maps library NAME and resolves N names into ADDRS; 0 or -errno. */
struct dec_library_ops {
	int (*open)(const char *name, const char *const *names, unsigned n, void **addrs,
	        const void **handle);
	void (*close)(const void *handle);
	/* Optional exports on a held library. NULL when an older package lacks the feature. */
	void *(*lookup)(const void *handle, const char *name);
};
void dec_set_library_ops(const struct dec_library_ops *ops);
/* Debug comparisons (audio.dsp_decoders = 2): FLAC feeds of video go to flac-dsp, which costs more
 * ARM time than FFmpeg there. */
void dec_set_force_dsp_codecs(bool enable);
bool dec_force_dsp_codecs(void);
/* The best backend for a format, or NULL. */
const struct dec_backend *dec_backend_for(uint8_t format);
/* The registered backend of that name ("dr_flac", "flac-dsp", ...), or NULL. */
const struct dec_backend *dec_backend_named(const char *name);
/* dec_open() tries b first for its format (NULL: rank order only). For the debug commands
 * (`fw89 play --backend`); b must stay registered. Returns the previous preference. */
const struct dec_backend *dec_prefer(const struct dec_backend *b);

/* Finds the format from the content, and from the extension of name (may be NULL) when the
 * content doesn't settle it. */
int dec_probe(const struct dec_reader *rd, const char *name, struct dec_probe *out);

struct dec;

/* Probes, then opens the highest-ranked backend for the format that accepts the stream. */
int dec_open(struct dec **out, const struct dec_reader *rd, const char *name);
/* Opens the highest-ranked backend for p->format that accepts the stream, without probing:
 * for a stream the caller describes, which may not be readable near its end (audiod's feeds,
 * audiod/feed.h). p->audio_start and p->audio_end bound the stream. */
int dec_open_known(struct dec **out, const struct dec_reader *rd, const struct dec_probe *p);
/* The same as dec_open with one backend only. */
int dec_open_with(struct dec **out, const struct dec_reader *rd, const char *name,
        const struct dec_backend *b);
void dec_get_info(const struct dec *d, struct dec_info *out);
const char *dec_backend_name(const struct dec *d);
void dec_set_urgent(struct dec *d, bool low);
/* The output is mono at out_rate: dec_decode() then delivers mono, still at the stream's rate, and
 * may leave out what out_rate can't carry; 0: the stream's channels again. dec_get_info() keeps those.
 * Before the first dec_decode(), or before a dec_seek(). DEC_ERR_UNSUPPORTED if the backend can't: the
 * caller mixes. */
int dec_set_mono(struct dec *d, unsigned out_rate);
/* Sends d's granules to sink instead of decoding them to PCM (NULL: PCM again). Meanwhile
 * dec_decode() returns whole frames and leaves pcm alone; the sink gets those frames' granules
 * during the call. DEC_ERR_UNSUPPORTED if the backend can't. Takes effect from the next frame;
 * a seek starts the synthesis afresh either way. */
/* A raw AAC job carries one unframed LC access unit. head is its exact
 * byte length before word padding. An empty job requires a PCM restart. */
int dec_set_passthrough(struct dec *d, dec_direct_sink sink, void *ctx, unsigned limit);
int dec_set_direct(struct dec *d, dec_direct_sink sink, void *ctx);
long dec_decode(struct dec *d, int16_t *pcm, size_t max_frames);
long dec_seek(struct dec *d, uint32_t ms);
void dec_close(struct dec *d);

#ifdef __cplusplus
}
#endif

#endif
