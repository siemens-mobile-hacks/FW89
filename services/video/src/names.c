/* SPDX-License-Identifier: MIT */
/* video_name and video_magic (video/video.h): what Files asks of every file, so they stay in the
   image when the engine is in the video package (D127). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <video/video.h>

bool video_name(const char *name) {
	static const char *const ext[] = {"3gp", "3g2", "3gpp", "mp4", "m4v", "mov", "avi", "flv",
	        "f4v", "mkv", "webm", "ts", "mts", "m2ts", "mpg", "mpeg", "vob", "ogv"};
	const char *dot = name ? strrchr(name, '.') : NULL;

	if (!dot)
		return false;
	for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++)
		if (strcasecmp(dot + 1, ext[i]) == 0)
			return true;
	return false;
}

bool video_magic(const uint8_t *h, size_t len) {
	if (len < 12)
		return false;
	if (memcmp(h, "RIFF", 4) == 0 && memcmp(h + 8, "AVI ", 4) == 0)
		return true;
	if (memcmp(h, "FLV\x01", 4) == 0)
		return true;
	if (h[0] == 0x1A && h[1] == 0x45 && h[2] == 0xDF && h[3] == 0xA3)
		return true;
	/* MPEG program stream (pack header); Ogg only with Theora (Ogg sound is Music's). */
	if (h[0] == 0 && h[1] == 0 && h[2] == 1 && h[3] == 0xBA)
		return true;
	if (memcmp(h, "OggS", 4) == 0)
		return len >= 35 && memcmp(h + 28, "\x80theora", 7) == 0;
	/* MPEG transport stream: sync bytes 188 bytes apart (BDAV's 192 with a 4-byte header). */
	if (h[0] == 0x47 && len >= 189 && h[188] == 0x47)
		return true;
	if (len >= 197 && h[4] == 0x47 && h[196] == 0x47)
		return true;
	if (memcmp(h + 4, "ftyp", 4) == 0)
		/* Music in MP4 is audiod's. */
		return memcmp(h + 8, "M4A ", 4) != 0 && memcmp(h + 8, "M4B ", 4) != 0 &&
		       memcmp(h + 8, "M4P ", 4) != 0;
	return memcmp(h + 4, "moov", 4) == 0 || memcmp(h + 4, "mdat", 4) == 0;
}

