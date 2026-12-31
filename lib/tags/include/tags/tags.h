/* SPDX-License-Identifier: MIT */
/*
 * Tag and stream-info reader for the audio formats of FW89 v1 (D10): ID3v1/v1.1, ID3v2.2-2.4,
 * MP4 ilst, Vorbis comments in Ogg and FLAC, FLAC PICTURE, WAV LIST/INFO.
 *
 * The reader never allocates. It reads through a caller-supplied pread function with a small
 * window cache, bounds every declared size by the file size and fixed caps, and keeps only
 * what fits the fixed-size fields below. Pictures are not copied: tags_read() records where
 * the picture is, and tags_picture_open()/tags_picture_read() stream it later.
 */
#ifndef FW89_TAGS_H
#define FW89_TAGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TAGS_TEXT_MAX  256 /* bytes, NUL included: title, artist, album artist, album */
#define TAGS_GENRE_MAX 64
#define TAGS_MIME_MAX  16

enum tags_format {
	TAGS_FMT_UNKNOWN = 0,
	TAGS_FMT_MP3, /* MPEG-1/2/2.5 layer III (layer I/II files are reported as MP3 too) */
	TAGS_FMT_AAC, /* raw ADTS */
	TAGS_FMT_M4A, /* MP4 with an AAC track */
	TAGS_FMT_MP4, /* MP4 with another codec (ALAC, ...): tags only, not playable in v1 */
	TAGS_FMT_FLAC,
	TAGS_FMT_VORBIS, /* Ogg Vorbis */
	TAGS_FMT_WAV,
	TAGS_FMT_AMR,
	TAGS_FMT_AMR_WB,
	TAGS_FMT_MIDI, /* Standard MIDI File: title (the first track's name) and duration */
	TAGS_FMT_SRT,  /* the stock phones' tone format (doc/hw/srt.md): duration */
	TAGS_FMT_IMY,
	TAGS_FMT_COUNT
};

/* Bits of struct tags.tag_types: which tags were found. */
enum {
	TAGS_HAS_ID3V1 = 1u << 0,
	TAGS_HAS_ID3V22 = 1u << 1,
	TAGS_HAS_ID3V23 = 1u << 2,
	TAGS_HAS_ID3V24 = 1u << 3,
	TAGS_HAS_MP4 = 1u << 4,
	TAGS_HAS_VORBIS = 1u << 5,
	TAGS_HAS_RIFF_INFO = 1u << 6,
	TAGS_HAS_FLAC_PICTURE = 1u << 7,
};

/* How Latin-1 text is interpreted: ID3v1, ID3v2 encoding 0, RIFF INFO, M3U. */
enum tags_legacy {
	TAGS_LEGACY_LATIN1 = 0,
	TAGS_LEGACY_CP1251,
};

enum tags_pic_coding {
	TAGS_PIC_RAW = 0,
	TAGS_PIC_UNSYNC, /* ID3v2 unsynchronisation: 0xFF 0x00 stored for 0xFF */
	TAGS_PIC_BASE64, /* METADATA_BLOCK_PICTURE in a Vorbis comment */
};

enum tags_pic_source {
	TAGS_PIC_NONE = 0,
	TAGS_PIC_ID3_APIC, /* ID3v2.3/2.4 APIC */
	TAGS_PIC_ID3_PIC,  /* ID3v2.2 PIC */
	TAGS_PIC_MP4_COVR,
	TAGS_PIC_FLAC,   /* FLAC PICTURE block */
	TAGS_PIC_VORBIS, /* METADATA_BLOCK_PICTURE */
};

enum tags_pic_mime {
	TAGS_MIME_OTHER = 0,
	TAGS_MIME_JPEG,
	TAGS_MIME_PNG,
};

/* Where an embedded picture is. Opaque to callers except for the documented fields. */
struct tags_picture {
	uint64_t offset; /* file offset of the first stored byte */
	uint64_t end;    /* end of the stored bytes in the current run (Ogg: the page body) */
	uint32_t length; /* decoded image bytes */
	uint32_t skip;   /* decoded bytes before the image (base64: the FLAC picture header) */
	uint32_t ogg_serial;
	uint8_t coding;   /* enum tags_pic_coding */
	uint8_t ogg;      /* the stored bytes continue across Ogg pages */
	uint8_t ogg_more; /* the packet continues on the next page after .end */
	uint8_t source;   /* enum tags_pic_source */
	uint8_t type;     /* ID3/FLAC picture type: 3 is the front cover */
	uint8_t mime;     /* enum tags_pic_mime */
};

struct tags {
	char title[TAGS_TEXT_MAX];
	char artist[TAGS_TEXT_MAX];
	char album_artist[TAGS_TEXT_MAX];
	char album[TAGS_TEXT_MAX];
	char genre[TAGS_GENRE_MAX];
	uint16_t year;
	uint16_t track, track_total;
	uint16_t disc, disc_total;
	uint16_t tag_types; /* TAGS_HAS_* */
	uint8_t format;     /* enum tags_format */
	uint8_t channels;
	bool damaged; /* something was malformed; the fields hold what could be read */
	bool has_picture;
	uint32_t sample_rate;
	uint32_t bitrate;     /* bits per second, average */
	uint32_t duration_ms; /* 0 when unknown */
	/* The stream without the tags around it: after leading ID3v2 tags, before ID3v1, APEv2 and
	 * appended ID3v2 tags. For MP3 and ADTS, audio_start is where the frame search begins. */
	uint64_t audio_start;
	uint64_t audio_end;
	struct tags_picture picture;
};

/* Reads up to n bytes at offset off. Returns the number read (short only at the end of the
 * file) or -1 on an I/O error. */
typedef ssize_t (*tags_pread_fn)(void *ctx, void *buf, size_t n, uint64_t off);

struct tags_io {
	tags_pread_fn pread;
	void *ctx;
	uint64_t size;
};

struct tags_options {
	uint8_t legacy;   /* enum tags_legacy */
	bool detect_utf8; /* Latin-1 text that is valid UTF-8 with non-ASCII bytes is read as UTF-8 */
	uint32_t max_picture; /* larger pictures are ignored; 0 = TAGS_DEFAULT_MAX_PICTURE */
};

#define TAGS_DEFAULT_MAX_PICTURE (2u * 1024 * 1024)

enum {
	TAGS_OK = 0,
	TAGS_ERR_IO = -1,     /* pread failed */
	TAGS_ERR_FORMAT = -2, /* no known audio format and no tags */
};

void tags_options_default(struct tags_options *opt);

/* Fills *out. Returns TAGS_OK when the format was recognised or any tag was found (check
 * out->damaged), otherwise a TAGS_ERR_* code; *out is always initialised. opt may be NULL. */
int tags_read(const struct tags_io *io, const struct tags_options *opt, struct tags *out);

/* Convenience wrappers over pread(2). */
int tags_read_fd(int fd, const struct tags_options *opt, struct tags *out);
int tags_read_path(const char *path, const struct tags_options *opt, struct tags *out);

/* Whether a file of this name (a path or its last part) plays as sound in this build. */
enum tags_sound {
	TAGS_SOUND_NO,
	TAGS_SOUND_MUSIC,
	TAGS_SOUND_TONE, /* MIDI: a ringtone, not in the library */
	TAGS_SOUND_LOOK, /* tags_sound_only() tells: a tone or subtitles, sound or a video */
};
enum tags_sound tags_sound_name(const char *name);
/* The file is one of the stock's tones (.srt), or an MP4 or 3GP without a picture track. False with
   errno set: it couldn't be read. */
bool tags_sound_only(const char *path);

const char *tags_format_name(enum tags_format format);

/* Frame headers, shared with audiod's MP3 and ADTS framers. */
struct tags_mpeg_frame {
	uint8_t version; /* 1, 2, or 25 for MPEG-2.5 */
	uint8_t layer;
	uint8_t channels;
	uint8_t padding;
	uint32_t bitrate; /* kbit/s */
	uint32_t sample_rate;
	uint32_t frame_len; /* bytes, header included */
	uint32_t samples;   /* PCM frames per frame */
};

/* Parses a 4-byte MPEG audio frame header. Free-format and reserved values are rejected. */
bool tags_mpeg_frame(const uint8_t b[4], struct tags_mpeg_frame *f);

struct tags_adts_frame {
	uint32_t sample_rate;
	uint32_t frame_len;  /* bytes, header included */
	uint8_t channels;    /* channel_configuration; 0 means "in the stream" */
	uint8_t object_type; /* MPEG-4 audio object type (ADTS profile + 1) */
	uint8_t rate_index;
	uint8_t header_len; /* 7, or 9 with a CRC */
	uint8_t raw_blocks; /* raw data blocks in the frame, 1-4 */
};

/* Parses a 7-byte ADTS header. */
bool tags_adts_frame(const uint8_t b[7], struct tags_adts_frame *f);

/* ADIF (ISO 13818-7 adif_header): one header, then raw data blocks with no framing. The values
 * are the first program config element's. */
struct tags_adif_header {
	uint32_t sample_rate;
	uint32_t bitrate;    /* bits per second (the peak when variable); 0 when not known */
	uint32_t header_len; /* bytes up to the first raw data block */
	uint8_t channels;    /* front, side and back elements and LFE, an SCE 1, a CPE 2 */
	uint8_t elements;    /* those elements */
	uint8_t first_id;    /* the first front element: syntax id (0 SCE, 1 CPE) and instance tag */
	uint8_t first_tag;
	uint8_t object_type; /* MPEG-4 audio object type (the profile + 1) */
	uint8_t rate_index;
	bool variable_rate;
};

/* Parses an ADIF header from the n bytes at b ("ADIF" first). Headers longer than
 * TAGS_ADIF_MAX bytes (many program configs with long comments) are refused. */
#define TAGS_ADIF_MAX 1024u
bool tags_adif_header(const uint8_t *b, size_t n, struct tags_adif_header *h);

/* Streaming a picture found by tags_read(). */
struct tags_picture_stream {
	const struct tags_io *io;
	struct tags_picture pic;
	uint64_t pos, end;
	uint32_t left;   /* image bytes still to deliver */
	uint32_t skip;   /* decoded bytes still to discard */
	uint8_t prev_ff; /* unsync: the previous stored byte was 0xFF */
	uint8_t more;    /* Ogg: the packet continues after end */
	uint8_t b64_n;   /* base64: decoded bytes pending in b64_out */
	uint8_t b64_pos;
	uint8_t b64_out[3];
	uint8_t buf_pos, buf_len;
	uint8_t buf[64];
	bool failed;
};

void tags_picture_open(
        struct tags_picture_stream *s, const struct tags_io *io, const struct tags_picture *pic);
/* Returns bytes delivered (0 at the end of the image) or -1 on a read or format error. */
ssize_t tags_picture_read(struct tags_picture_stream *s, void *buf, size_t n);

#ifdef __cplusplus
}
#endif

#endif
