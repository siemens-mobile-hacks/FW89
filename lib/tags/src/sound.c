/* SPDX-License-Identifier: MIT */
/* Which files play as sound: Files, the folder queue of mediad and the library ask the same. */
#include <fcntl.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tags/tags.h"

static bool in(const char *ext, const char *const *list, size_t n) {
	for (size_t i = 0; i < n; i++)
		if (!strcasecmp(ext, list[i]))
			return true;
	return false;
}
#define IN(ext, list) in(ext, list, sizeof(list) / sizeof((list)[0]))

enum tags_sound tags_sound_name(const char *name) {
	static const char *const music[] = {
	        "mp3",
	        "m4a",
	        "m4b",
	        "aac",
	        "wav",
	        "amr",
	        "awb",
#if !defined(FW89_SGOLD_FULL) || !defined(FW89_RAMBOOT)
	        "flac",
	        "ogg",
	        "oga",
#endif
	};
	static const char *const tones[] = {"mid", "midi", "kar", "imy"};
	/* A tone and subtitles have the same extension, a video and its sound alone too. */
	static const char *const look[] = {"srt", "mp4", "m4v", "mov", "3gp", "3gpp", "3g2"};
	const char *base = strrchr(name, '/');
	const char *dot = strrchr(base ? base : name, '.');

	if (!dot)
		return TAGS_SOUND_NO;
	return IN(dot + 1, music)   ? TAGS_SOUND_MUSIC
	       : IN(dot + 1, tones) ? TAGS_SOUND_TONE
	       : IN(dot + 1, look)  ? TAGS_SOUND_LOOK
	                            : TAGS_SOUND_NO;
}

enum {
	TRACK_SOUND = 1,
	TRACK_OTHER = 2, /* a picture, or something that makes no sense */
	ATOMS_MAX = 256
};

/* The kinds of the tracks in the MP4 atoms from pos to end, at a depth of moov/trak/mdia/hdlr.
   Reads the atoms' headers only. */
static unsigned tracks(int fd, uint64_t pos, uint64_t end, unsigned depth, unsigned *atoms) {
	static const char *const path[] = {"moov", "trak", "mdia", "hdlr"};
	unsigned found = 0;
	while (pos < end) {
		uint8_t h[20] = {0};
		if (++*atoms > ATOMS_MAX || end - pos < 8 || pread(fd, h, sizeof(h), (off_t)pos) < 8)
			return TRACK_OTHER;
		uint64_t size = 0, head = 8;
		for (int i = 0; i < 4; i++)
			size = size << 8 | h[i];
		if (size == 1) {
			head = 16;
			size = 0;
			for (int i = 0; i < 8; i++)
				size = size << 8 | h[8 + i];
		} else if (!size) {
			size = end - pos;
		}
		if (size < head || size > end - pos)
			return TRACK_OTHER;
		if (!memcmp(h + 4, path[depth], 4)) {
			if (depth == 3) /* version and flags, 4 more bytes, then the handler */
				return !memcmp(h + 16, "soun", 4)   ? TRACK_SOUND
				       : !memcmp(h + 16, "vide", 4) ? TRACK_OTHER
				                                    : 0;
			found |= tracks(fd, pos + head, pos + size, depth + 1, atoms);
			if (!depth || found & TRACK_OTHER)
				return found;
		}
		pos += size;
	}
	return found;
}

bool tags_sound_only(const char *path) {
	struct stat st;
	unsigned atoms = 0;
	char head[4];
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0)
		return false;
	bool sound = !fstat(fd, &st) && S_ISREG(st.st_mode) &&
	             pread(fd, head, sizeof(head), 0) == (ssize_t)sizeof(head) &&
	             (!memcmp(head, "SRTF", sizeof(head)) ||
	                     tracks(fd, 0, (uint64_t)st.st_size, 0, &atoms) == TRACK_SOUND);
	close(fd);
	return sound;
}
