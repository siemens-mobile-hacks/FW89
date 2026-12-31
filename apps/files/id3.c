/* SPDX-License-Identifier: MIT */
/* Edit one field without re-encoding other frames. Unsupported transforms
 * are read-only. The worker streams the original audio and untouched tags. */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "install.h"

enum {
	TITLE,
	ARTIST,
	ALBUM,
	YEAR,
	GENRE,
	COMMENT,
	TRACK,
	BAND,
	DISC,
	FIELDS
};
static const char *const keys[] = {"music.info_title", "music.info_artist", "music.info_album",
        "music.info_year", "music.info_genre", "files.tag_comment", "music.info_track",
        "files.tag_band", "files.tag_disc"};
static const char *const codes[][2] = {{"TT2", "TIT2"}, {"TP1", "TPE1"}, {"TAL", "TALB"},
        {"TYE", "TYER"}, {"TCO", "TCON"}, {"COM", "COMM"}, {"TRK", "TRCK"}, {"TP2", "TPE2"},
        {"TPA", "TPOS"}};
static const uint8_t offsets[] = {3, 33, 63, 93, 127, 97, 126};
static const uint8_t widths[] = {30, 30, 30, 4, 1, 30, 1};
struct tags {
	char path[FOP_PATH_MAX];
	struct stat original;
	uint8_t legacy[128];
	bool v1, v11, blocked[FIELDS], sync, can_sync;
	char change[256], previous[64];
	unsigned version, field;
	uint32_t start[FIELDS], end[FIELDS], tag_end;
	char values[FIELDS][256];
	uint8_t replacement[540];
	size_t len;
};
static uint32_t unpack(const uint8_t *b, int bytes, int bits) {
	uint32_t n = 0;
	for (int i = 0; i < bytes; i++) {
		if (bits == 7 && b[i] >= 128)
			return UINT32_MAX;
		n = (n << bits) | b[i];
	}
	return n;
}
static void pack(uint8_t *b, uint32_t n, int bytes, int bits) {
	while (bytes) {
		b[--bytes] = n & ((1u << bits) - 1);
		n >>= bits;
	}
}
static bool decode(char *out, const uint8_t *p, unsigned n, unsigned enc) {
	if (enc == 3) {
		if (n && !p[n - 1])
			n--;
		if (n >= 256 || memchr(p, 0, n))
			return false;
		memcpy(out, p, n);
		out[n] = 0;
		return true;
	}
	if (enc > 3)
		return false;
	bool little = false;
	if (enc == 1) {
		if (n < 2 || !((p[0] == 255 && p[1] == 254) || (p[0] == 254 && p[1] == 255)))
			return false;
		little = p[0] == 255;
		p += 2;
		n -= 2;
	}
	unsigned k = 0;
	while (n) {
		uint32_t u = *p;
		if (enc) {
			if (n < 2)
				return false;
			u = little ? p[0] + 256u * p[1] : p[0] * 256u + p[1];
			p++;
			n--;
		}
		p++;
		n--;
		if (!u) {
			if (n)
				return false;
			break;
		}
		if (k > 252 || (u >= 0xd800 && u <= 0xdfff))
			return false;
		if (u > 2047) {
			out[k++] = 0xe0 | (u >> 12);
			out[k++] = 0x80 | ((u >> 6) & 63);
		} else if (u > 127)
			out[k++] = 0xc0 | (u >> 6);
		out[k++] = u > 127 ? (0x80 | (u & 63)) : u;
	}
	out[k] = 0;
	return true;
}
static const char *code(unsigned v, unsigned i) {
	return v == 4 && i == YEAR ? "TDRC" : codes[i][v != 2];
}
static bool inspect(int fd, struct tags *t) {
	uint8_t h[10];
	if (fstat(fd, &t->original) || !S_ISREG(t->original.st_mode) || pread(fd, h, 10, 0) != 10)
		return false;
	off_t size = t->original.st_size;
	if (size >= 128 && pread(fd, t->legacy, 128, size - 128) == 128 &&
	        !memcmp(t->legacy, "TAG", 3)) {
		t->v1 = true;
		t->v11 = !t->legacy[125] && t->legacy[126];
		size -= 128;
	}
	if (!t->v1)
		memset(t->legacy, 0, sizeof(t->legacy));
	if (memcmp(h, "ID3", 3))
		return true;
	unsigned v = t->version = h[3];
	if (v < 2 || v > 4 || h[4] || h[5])
		return false;
	uint32_t len = unpack(h + 6, 4, 7);
	if (len > 0xfffffff || (off_t)(len + 10) > size)
		return false;
	t->tag_end = len + 10;
	unsigned head = v == 2 ? 6 : 10, id = v == 2 ? 3 : 4;
	uint32_t at = 10;
	for (unsigned count = 0; at < t->tag_end; count++) {
		if (count >= 4096)
			return false;
		unsigned left = t->tag_end - at;
		unsigned read_size = left < head ? left : head;
		if (pread(fd, h, read_size, at) != (ssize_t)read_size)
			return false;
		if (!h[0])
			break;
		if (left < head)
			return false;
		uint32_t n = unpack(h + id, id, v == 4 ? 7 : 8);
		if (!n || n > left - head)
			return false;
		for (unsigned i = 0; i < FIELDS; i++)
			if (!memcmp(h, code(v, i), id)) {
				uint8_t body[520];
				if (t->start[i] || n > sizeof(body) || (v != 2 && (h[8] || h[9])) ||
				        pread(fd, body, n, at + head) != (ssize_t)n) {
					t->blocked[i] = true;
					break;
				}
				unsigned from = 1;
				if (i == COMMENT) {
					if (n < 5 || memcmp(body + 1, "eng", 3)) {
						t->blocked[i] = true;
						break;
					}
					from = 4;
					if (body[0] == 1 && n >= 8 && body[4] == 255 && body[5] == 254)
						from += 2;
					if (body[from++] ||
					        ((body[0] == 1 || body[0] == 2) && (from >= n || body[from++]))) {
						t->blocked[i] = true;
						break;
					}
				}
				if (!decode(t->values[i], body + from, n - from, body[0]))
					t->blocked[i] = true;
				t->start[i] = at;
				t->end[i] = at + head + n;
				break;
			}
		at += head + n;
	}
	return true;
}
static bool encode(struct tags *t, const char *text) {
	unsigned v = t->version, i = t->field;
	if (strlen(text) > 255)
		return false;
	if (v == 1) {
		if (i > TRACK || (i == TRACK && !t->v11))
			return false;
		unsigned width = i == COMMENT && t->v11 ? 28 : widths[i];
		uint8_t *p = t->legacy + offsets[i];
		if (i == TRACK || i == GENRE) {
			char *end = NULL;
			long num = strtol(text, &end, 10);
			if (*end || num < 0 || num > 255)
				return false;
			*p = !*text && i == GENRE ? 255 : num;
		} else {
			size_t n = strlen(text);
			if (n > width)
				return false;
			for (size_t k = 0; k < n; k++)
				if ((unsigned char)text[k] >= 128)
					return false;
			memset(p, 0, width);
			memcpy(p, text, n);
		}
		return true;
	}
	t->len = 0;
	if (!*text)
		return true;
	unsigned head = v == 2 ? 6 : 10, id = v == 2 ? 3 : 4;
	uint8_t *p = t->replacement;
	memset(p, 0, sizeof(t->replacement));
	memcpy(p, code(v, i), id);
	p += head;
	*p++ = v == 4 ? 3 : 1;
	if (i == COMMENT) {
		memcpy(p, "eng", 3);
		p += 3;
		if (v == 4)
			*p++ = 0;
		else {
			*p++ = 255;
			*p++ = 254;
			*p++ = 0;
			*p++ = 0;
		}
	}
	if (v == 4) {
		memcpy(p, text, strlen(text));
		p += strlen(text);
	} else {
		*p++ = 255;
		*p++ = 254;
		const unsigned char *s = (const unsigned char *)text;
		while (*s) {
			unsigned u = *s++, extra = u < 128 ? 0 : u < 224 ? 1 : u < 240 ? 2 : 3;
			if (extra == 3)
				return false;
			if (extra)
				u &= extra == 1 ? 31 : 15;
			while (extra--) {
				if ((*s & 192) != 128)
					return false;
				u = (u << 6) | (*s++ & 63);
			}
			*p++ = u & 255;
			*p++ = u >> 8;
		}
	}
	t->len = (size_t)(p - t->replacement);
	pack(t->replacement + id, t->len - head, id, v == 4 ? 7 : 8);
	return true;
}
static bool unchanged(const struct tags *t) {
	struct stat st;
	return !lstat(t->path, &st) && S_ISREG(st.st_mode) && st.st_size == t->original.st_size &&
	       st.st_mtime == t->original.st_mtime && st.st_ino == t->original.st_ino &&
	       (st.st_mode & S_IWUSR);
}
static int write_bytes(int out, const void *data, size_t size) {
	const uint8_t *p = data;
	while (size) {
		ssize_t n = write(out, p, size);
		if (n <= 0)
			return n ? -errno : -EIO;
		p += n;
		size -= n;
	}
	return 0;
}
static int copy_region(fop *op, int in, int out, off_t at, off_t end) {
	uint8_t block[4096];
	while (at < end) {
		if (fop_stopped(op))
			return -ECANCELED;
		size_t n = end - at > (off_t)sizeof(block) ? sizeof(block) : (size_t)(end - at);
		if (pread(in, block, n, at) != (ssize_t)n)
			return -EIO;
		int err = write_bytes(out, block, n);
		if (err)
			return err;
		at += n;
	}
	return 0;
}
static int save(fop *op, void *ctx) {
	struct tags *t = ctx;
	if (!unchanged(t))
		return -EBUSY;
	char temp[FOP_PATH_MAX], backup[FOP_PATH_MAX];
	if (snprintf(temp, sizeof(temp), "%s.new", t->path) >= (int)sizeof(temp) ||
	        snprintf(backup, sizeof(backup), "%s.bak", t->path) >= (int)sizeof(backup))
		return -ENAMETOOLONG;
	struct stat st;
	if (!lstat(backup, &st) || errno != ENOENT)
		return -EEXIST;
	int in = open(t->path, O_RDONLY);
	if (in < 0)
		return -errno;
	int out = open(temp, O_WRONLY | O_CREAT | O_EXCL, t->original.st_mode & 0777);
	if (out < 0) {
		int r = -errno;
		close(in);
		return r;
	}
	int r = 0;
	off_t size = t->original.st_size, expected = size;
	if (t->version == 1) {
		r = copy_region(op, in, out, 0, size - (t->v1 ? 128 : 0));
		if (!r)
			r = write_bytes(out, t->legacy, 128);
		if (!t->v1)
			expected += 128;
	} else {
		unsigned field = t->field;
		uint32_t start = t->start[field] ? t->start[field] : 10;
		uint32_t end = t->end[field] ? t->end[field] : (t->tag_end ? 10 : 0);
		uint32_t len = start - 10 + t->len + t->tag_end - end;
		expected += 10 + (off_t)len - t->tag_end;
		uint8_t header[10] = {'I', 'D', '3', t->version};
		if (len > 0xfffffff)
			r = -EFBIG;
		pack(header + 6, len, 4, 7);
		if (!r)
			r = write_bytes(out, header, 10);
		if (!r)
			r = copy_region(op, in, out, 10, start);
		if (!r)
			r = write_bytes(out, t->replacement, t->len);
		if (!r)
			r = copy_region(op, in, out, end, size - (t->sync ? 128 : 0));
		if (!r && t->sync)
			r = write_bytes(out, t->legacy, 128);
	}
	if (!r && (fsync(out) || fstat(out, &st) || st.st_size != expected))
		r = -EIO;
	if (close(out) && !r)
		r = -EIO;
	close(in);
	if (!r && fop_stopped(op))
		r = -ECANCELED;
	if (!r && (!unchanged(t) || !lstat(backup, &st) || errno != ENOENT))
		r = -EBUSY;
	if (!r && rename(t->path, backup))
		r = -errno;
	if (!r && rename(temp, t->path)) {
		r = -errno;
		if (rename(backup, t->path))
			return r; /* Leave both complete copies for recovery. */
	}
	if (r)
		unlink(temp);
	else
		unlink(backup);
	return r;
}
static void saved(fw89_screen *s, struct fop_list *l, const struct fop_progress *p) {
	char path[FOP_PATH_MAX];
	fop_list_path(l, 0, path);
	if (p->err)
		files_error(s, "files.edit_tags", p->err, files_drive_of(path));
	else {
		files_refresh(files_of(s));
		files_media_changed(files_of(s), path);
		fw89_toast_show(fw89_tr("files.tag_saved"), FW89_ICON_CHECK);
	}
}
static const struct files_job job = {.run = save,
        .release = free,
        .ended = saved,
        .icon = FW89_ICON_FILE_AUDIO,
        .title = "files.edit_tags",
        .cant = "files.edit_tags"};
static void confirm(fw89_screen *s, bool yes) {
	struct files *f = files_of(s);
	struct tags *t = f->tags;
	if (!yes || !t || files_busy(f))
		return;
	struct fw89_media_now_playing now;
	char path[FOP_PATH_MAX];
	if (!fw89_media_query_now_playing(&now) && now.state != FW89_PLAYBACK_STOPPED &&
	        fw89_media_get_song_path(now.song_id, path, sizeof(path)) >= 0 && !strcmp(path, t->path)) {
		fw89_error_show(fw89_tr("files.tag_busy"));
		return;
	}
	struct fop_list *l = fop_list_of(t->path, false);
	if (!l)
		return;
	f->tags = NULL;
	files_run(s, l, &job, t);
	fop_list_put(l);
}
/* Synchronisation is explicit, and only offered for a lossless single-field change. */
static void sync_choice(fw89_screen *s, int i) {
	struct tags *t = files_of(s)->tags;
	if (!t || i < 0)
		return;
	t->sync = i == 1;
	confirm(s, true);
}
static bool prepare_sync(struct tags *t, const char *value) {
	if (t->version == 1 || !t->v1 || t->field > TRACK)
		return false;
	unsigned field = t->field, version = t->version;
	const uint8_t *p = t->legacy + offsets[field];
	if (field == GENRE || field == TRACK)
		snprintf(t->previous, sizeof(t->previous), "%u", *p);
	else {
		unsigned n = field == COMMENT && t->v11 ? 28 : widths[field];
		while (n && (!p[n - 1] || p[n - 1] == ' '))
			n--;
		if (!decode(t->previous, p, n, 0))
			return false;
	}
	t->version = 1;
	bool fits = encode(t, value);
	t->version = version;
	return fits;
}
static void ask(void *ctx) {
	struct files *f = ctx;
	struct tags *t = f->tags;
	if (!t || !f->folders || f->front != f->folders->screen)
		return;
	if (t->can_sync) {
		const char *items[] = {fw89_tr("files.only_v2"), fw89_tr("files.both_tags")};
		char title[176];
		snprintf(title, sizeof(title), "ID3v1 · %s → %.80s", t->previous, t->change);
		fw89_sheet(f->front, title, items, 2, 0, sync_choice);
		return;
	}
	struct fw89_dialog d = {.title = fw89_tr("files.tag_save"),
	        .subject = fw89_path_file_name(t->path),
	        .subject_info = fw89_tr(keys[t->field]),
	        .text = t->change,
	        .accept_label = fw89_tr("ui.ok"),
	        .dismiss_label = fw89_tr("ui.cancel"),
	        .answered = confirm};
	fw89_dialog_show(f->front, &d);
}
static bool edited(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct files *f = files_of(s);
	if (!f->tags)
		return true;
	if (!encode(f->tags, text)) {
		*why = fw89_tr("files.tag_legacy");
		return false;
	}
	struct tags *t = f->tags;
	snprintf(t->change, sizeof(t->change), "%s", text);
	t->can_sync = prepare_sync(t, text);
	return fw89_timer_start_once(f->app, 1, ask, f) > 0;
}
static void field_chosen(fw89_screen *s, int i) {
	struct tags *t = files_of(s)->tags;
	if (i < 0 || !t)
		return;
	if (t->blocked[i]) {
		fw89_error_show(fw89_tr("files.tag_error"));
		return;
	}
	t->field = i;
	struct fw89_editor_definition def = {.title = fw89_tr(keys[i]),
	        .text = t->values[i],
	        .max_characters = t->version == 1 ? (i == TRACK || i == GENRE ? 3 : widths[i]) : 255,
	        .done = edited};
	fw89_editor_push(files_of(s)->app, &def, NULL);
}
static void version_chosen(fw89_screen *s, int i) {
	struct tags *t = files_of(s)->tags;
	if (i < 0 || !t)
		return;
	if (i == 0 && !t->version)
		t->version = 4;
	if (i == 1)
		t->version = 1;
	if (i == 2)
		t->version = 3;
	if (t->version == 1) {
		memset(t->values, 0, sizeof(t->values));
		memset(t->blocked, 0, sizeof(t->blocked));
		if (!t->v1) {
			memset(t->legacy, 0, 128);
			memcpy(t->legacy, "TAG", 3);
			t->legacy[127] = 255;
			t->v11 = true;
		}
		for (unsigned k = 0; k <= TRACK; k++) {
			uint8_t *p = t->legacy + offsets[k];
			if (k == TRACK || k == GENRE) {
				if (*p != (k == TRACK ? 0 : 255))
					snprintf(t->values[k], 256, "%u", *p);
			} else {
				unsigned n = k == COMMENT && t->v11 ? 28 : widths[k];
				while (n && (!p[n - 1] || p[n - 1] == ' '))
					n--;
				if (!decode(t->values[k], p, n, 0))
					t->blocked[k] = true;
			}
		}
	}
	const char *items[FIELDS];
	for (unsigned k = 0; k < FIELDS; k++)
		items[k] = fw89_tr(keys[k]);
	fw89_sheet(s, fw89_tr("files.edit_tags"), items, t->version == 1 ? (t->v11 ? 7 : 6) : FIELDS, 0,
	        field_chosen);
}
void files_tags(fw89_screen *s, const char *path) {
	struct files *f = files_of(s);
	if (strcasecmp(fw89_path_extension(path), "mp3") || files_drive_readonly(files_drive_of(path)) ||
	        files_busy(f))
		return;
	free(f->tags);
	struct tags *t = f->tags = calloc(1, sizeof(*t));
	if (!t)
		return;
	snprintf(t->path, sizeof(t->path), "%s", path);
	int fd = open(path, O_RDONLY);
	bool ok = fd >= 0 && inspect(fd, t);
	if (fd >= 0)
		close(fd);
	if (!ok) {
		fw89_error_show(fw89_tr("files.tag_error"));
		return;
	}
	const char *items[] = {t->version == 2   ? "ID3v2.2"
	                       : t->version == 3 ? "ID3v2.3"
	                                         : "ID3v2.4",
	        t->v1 && !t->v11 ? "ID3v1" : "ID3v1.1", "ID3v2.3"};
	fw89_sheet(s, fw89_tr("files.tag_version"), items, t->version ? 2 : 3,
	        !t->version && t->v1 ? 1 : 0, version_chosen);
}
