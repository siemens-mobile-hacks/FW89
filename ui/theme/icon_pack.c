/* SPDX-License-Identifier: MIT */
/*
 * The .7cicons reader (ui/icon_pack.h). What is accepted is what 7cmOS accepts, except ZIP64;
 * test/host/ui/test_icon_pack.py has the cases.
 */
#include <fw89/system/app.h>
#include "ui/icon_pack.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <lodepng.h>

#include <fw89/app.h>

#include <text/json.h>

/* lodepng is built with its user's allocator (services/mediad). */
void lodepng_free(void *ptr);

#define PNG_MAX     (128u * 1024)
#define ENTRIES_MAX 4096
#define STORE_MAX   (2u * 1024 * 1024) /* of all pictures, decoded */
#define KEY_MAX     96
#define FPS_MIN     6
#define FPS_MAX     12
#define END_SIZE    22
#define DIR_SIZE    46
#define LOCAL_SIZE  30

static uint16_t le16(const uint8_t *p) {
	return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t le32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int read_at(int fd, uint32_t off, void *buf, size_t len) {
	for (size_t got = 0; got < len;) {
		ssize_t n = pread(fd, (uint8_t *)buf + got, len - got, (off_t)(off + got));
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return n < 0 ? -errno : -EBADMSG;
		got += (size_t)n;
	}
	return 0;
}

/* --- The ZIP file --------------------------------------------------------------------------- */

struct zip {
	int fd;
	uint32_t size;
	uint8_t *dir;
	const uint8_t **entries; /* the directory's records, sorted by name */
	unsigned n;
};

struct name {
	const char *s;
	size_t len;
};

static int compare_names(struct name a, struct name b) {
	int d = memcmp(a.s, b.s, a.len < b.len ? a.len : b.len);
	return d ? d : (a.len > b.len) - (a.len < b.len);
}

static struct name entry_name(const uint8_t *e) {
	return (struct name){(const char *)e + DIR_SIZE, le16(e + 28)};
}

static int compare_entries(const void *a, const void *b) {
	return compare_names(
	        entry_name(*(const uint8_t *const *)a), entry_name(*(const uint8_t *const *)b));
}

static const uint8_t *zip_find(const struct zip *z, struct name name) {
	unsigned lo = 0, hi = z->n;
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		int d = compare_names(name, entry_name(z->entries[mid]));
		if (!d)
			return z->entries[mid];
		if (d < 0)
			hi = mid;
		else
			lo = mid + 1;
	}
	return NULL;
}

/* A relative path without empty, "." and ".." parts. */
static bool path_ok(struct name path) {
	size_t part = 0;
	if (!path.len || memchr(path.s, 0, path.len) || memchr(path.s, '\\', path.len))
		return false;
	for (size_t i = 0; i <= path.len; i++) {
		if (i < path.len && path.s[i] != '/')
			continue;
		size_t n = i - part;
		if ((!n && i < path.len) || (n == 1 && path.s[part] == '.') ||
		        (n == 2 && !memcmp(path.s + part, "..", 2)))
			return false;
		part = i + 1;
	}
	return true;
}

static int read_directory(struct zip *z, uint32_t at, uint32_t len) {
	if (!z->n || z->n > ENTRIES_MAX || len > z->size || at > z->size - len || len < z->n * DIR_SIZE)
		return -EBADMSG;
	z->dir = malloc(len);
	z->entries = malloc(z->n * sizeof(*z->entries));
	if (!z->dir || !z->entries)
		return -ENOMEM;
	int ret = read_at(z->fd, at, z->dir, len);
	if (ret)
		return ret;
	uint32_t total = 0;
	const uint8_t *e = z->dir, *end = z->dir + len;
	for (unsigned i = 0; i < z->n; i++) {
		if (end - e < DIR_SIZE || le32(e) != 0x02014b50)
			return -EBADMSG;
		size_t step = DIR_SIZE + (size_t)le16(e + 28) + le16(e + 30) + le16(e + 32);
		uint32_t length = le32(e + 24), mode = le32(e + 38) >> 16;
		if ((size_t)(end - e) < step || !path_ok(entry_name(e)) || (le16(e + 8) & 0x41) ||
		        length > PNG_MAX || (mode & 0170000) == 0120000 /* a link */)
			return -EBADMSG;
		total += length;
		if (total > UI_PACK_FILE_MAX)
			return -EBADMSG;
		z->entries[i] = e;
		e += step;
	}
	qsort(z->entries, z->n, sizeof(*z->entries), compare_entries);
	for (unsigned i = 1; i < z->n; i++)
		if (!compare_entries(&z->entries[i - 1], &z->entries[i]))
			return -EBADMSG;
	return 0;
}

static int zip_open(struct zip *z, const char *path) {
	struct stat st;
	*z = (struct zip){.fd = open(path, O_RDONLY)};
	if (z->fd < 0 || fstat(z->fd, &st) < 0)
		return -errno;
	if (!S_ISREG(st.st_mode) || st.st_size < END_SIZE)
		return -EBADMSG;
	if (st.st_size > (off_t)UI_PACK_FILE_MAX)
		return -EFBIG;
	z->size = (uint32_t)st.st_size;
	/* The end record is last, or before a comment of up to 64 KiB. */
	int ret = -EBADMSG;
	for (uint32_t tail = END_SIZE;; tail = 65535 + END_SIZE) {
		if (tail > z->size)
			tail = z->size;
		uint8_t *buf = malloc(tail);
		if (!buf)
			return -ENOMEM;
		ret = read_at(z->fd, z->size - tail, buf, tail);
		for (uint32_t i = tail - END_SIZE + 1; !ret && i-- > 0;) {
			const uint8_t *e = buf + i;
			if (le32(e) != 0x06054b50)
				continue;
			z->n = le16(e + 10);
			ret = le16(e + 4) || le16(e + 8) != z->n ? -EBADMSG : 0;
			uint32_t len = le32(e + 12), at = le32(e + 16);
			free(buf);
			return ret ? ret : read_directory(z, at, len);
		}
		free(buf);
		if (ret || tail != END_SIZE || tail == z->size)
			return ret ? ret : -EBADMSG;
	}
}

static void zip_close(struct zip *z) {
	if (z->fd >= 0)
		close(z->fd);
	free(z->dir);
	free(z->entries);
}

/* What it takes to read an entry, and its contents, to be freed. */
static void item_of(const uint8_t *e, struct ui_pack_item *it) {
	it->method = le16(e + 10) == 0 ? 0 : le16(e + 10) == 8 ? 8 : 0xFF;
	it->crc = le32(e + 16);
	it->packed = le32(e + 20);
	it->length = le32(e + 24);
	it->offset = le32(e + 42);
}

static int read_item(int fd, const struct ui_pack_item *it, uint8_t **out) {
	uint8_t local[LOCAL_SIZE];
	*out = NULL;
	if (it->method == 0xFF || !it->length || it->length > PNG_MAX || it->packed > 2 * PNG_MAX ||
	        (!it->method && it->packed != it->length))
		return -EBADMSG;
	int ret = read_at(fd, it->offset, local, sizeof(local));
	if (ret)
		return ret;
	if (le32(local) != 0x04034b50)
		return -EBADMSG;
	uint32_t at = it->offset + LOCAL_SIZE + le16(local + 26) + le16(local + 28);
	uint8_t *packed = malloc(it->packed ? it->packed : 1), *data = packed;
	if (!packed)
		return -ENOMEM;
	ret = read_at(fd, at, packed, it->packed);
	if (!ret && it->method) {
		data = malloc(it->length);
		long n = data ? fw89_inflate(data, it->length, packed, it->packed) : -ENOMEM;
		ret = n == (long)it->length ? 0 : n == -ENOMEM ? -ENOMEM : -EBADMSG;
	}
	if (!ret && lodepng_crc32(data, it->length) != it->crc)
		ret = -EBADMSG;
	if (data != packed)
		free(packed);
	if (ret) {
		free(data);
		return ret;
	}
	*out = data;
	return 0;
}

/* --- The manifest --------------------------------------------------------------------------- */

/* Which object or array of the manifest a value is in. */
enum where {
	IN_OTHER,
	IN_FILE,
	IN_RESOURCES,
	IN_RESOURCE,
	IN_ANIMATIONS,
	IN_ANIMATION,
	IN_VARIANT,
	IN_FRAMES,
};

struct reader {
	struct ui_pack *p;
	const struct zip *zip;
	size_t keys_len;
	unsigned cap;
	int error;     /* no memory */
	int version;   /* -1 without an integer schema_version */
	bool bad;      /* anything but the animations */
	bool bad_anim; /* which a file of version 1 may have, unread */
	bool has_id, has_name, has_version, has_type, has_resources, no_animations;
	unsigned stills_max;   /* the largest */
	unsigned first, items; /* the open icon's or animation's */
	unsigned size;         /* the open animation's */
	int fps;
};

static bool id_ok(const char *id, bool pack) {
	size_t n = strlen(id);
	if (!n || id[0] == '.' || id[n - 1] == '.' || strstr(id, ".."))
		return false;
	if (pack && (!strchr(id, '.') || !strncmp(id, "builtin.", 8)))
		return false;
	return strspn(id, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == n;
}

static bool text(const struct json_value *v, char *out, size_t cap) {
	bool ok = v->type == J_STRING && v->str.len && v->str.len < cap;
	for (size_t i = 0; ok && i < v->str.len; i++)
		ok = (unsigned char)v->str.s[i] >= 32;
	if (!ok)
		return false;
	memcpy(out, v->str.s, v->str.len);
	out[v->str.len] = '\0';
	return true;
}

static unsigned size_of(const struct json_string *s) {
	static const uint8_t sizes[] = {12, 14, 16, 20, 24, 28, 32, 40, 48, 96};
	for (unsigned i = 0; i < sizeof(sizes); i++) {
		char t[3] = {(char)('0' + sizes[i] / 10), (char)('0' + sizes[i] % 10), 0};
		if (json_is(s, t))
			return sizes[i];
	}
	return 0;
}

static bool add_key(struct reader *r, const struct json_string *name) {
	char *keys = realloc(r->p->keys, r->keys_len + KEY_MAX);
	if (!keys) {
		r->error = -ENOMEM;
		return false;
	}
	r->p->keys = keys;
	if (name->len >= KEY_MAX || r->keys_len + KEY_MAX > UINT16_MAX)
		return false;
	memcpy(keys + r->keys_len, name->s, name->len);
	keys[r->keys_len + name->len] = '\0';
	return !memchr(name->s, 0, name->len) && id_ok(keys + r->keys_len, false);
}

/* Adds the picture at the path v for the open key. */
static bool add_item(struct reader *r, const struct json_value *v, unsigned size, unsigned frame) {
	struct ui_pack *p = r->p;
	if (v->type != J_STRING || !size || v->str.len < 10 || memcmp(v->str.s, "icons/", 6) ||
	        memcmp(v->str.s + v->str.len - 4, ".png", 4))
		return false;
	const uint8_t *e = zip_find(r->zip, (struct name){v->str.s, v->str.len});
	if (!e || !le32(e + 24))
		return false;
	if (p->n == r->cap) {
		unsigned cap = r->cap ? r->cap * 2 : 64;
		struct ui_pack_item *more = realloc(p->items, cap * sizeof(*more));
		if (!more) {
			r->error = -ENOMEM;
			return false;
		}
		p->items = more;
		r->cap = cap;
	}
	struct ui_pack_item *it = &p->items[p->n++];
	*it = (struct ui_pack_item){
	        .key = (uint16_t)r->keys_len, .size = (uint8_t)size, .frame = (uint8_t)frame};
	item_of(e, it);
	return true;
}

static int enter(void *ctx, int where, const struct json_string *name) {
	struct reader *r = ctx;
	r->bad |= r->error != 0;
	if (r->error)
		return IN_OTHER;
	switch (where) {
		case IN_FILE:
			return json_is(name, "resources")    ? IN_RESOURCES
			       : json_is(name, "animations") ? IN_ANIMATIONS
			                                     : IN_OTHER;
		case IN_RESOURCES:
			r->first = r->p->n;
			r->bad |= !add_key(r, name);
			return r->bad ? IN_OTHER : IN_RESOURCE;
		case IN_ANIMATIONS:
			r->first = r->p->n;
			r->bad_anim |= !add_key(r, name);
			return r->bad_anim ? IN_OTHER : IN_ANIMATION;
		case IN_ANIMATION:
			r->items = r->p->n;
			r->size = size_of(name);
			r->fps = 0;
			return IN_VARIANT;
		case IN_VARIANT:
			return json_is(name, "frames") ? IN_FRAMES : IN_OTHER;
		default:
			return IN_OTHER;
	}
}

static void element(void *ctx, int where, const struct json_value *v) {
	struct reader *r = ctx;
	unsigned frame = r->p->n - r->items + 1;
	if (where != IN_FRAMES || r->bad_anim)
		return;
	r->bad_anim |= frame > UI_PACK_FRAMES_MAX || !add_item(r, v, r->size, frame);
}

static void file_member(
        struct reader *r, const struct json_string *name, const struct json_value *v) {
	static const char *const types[] = {"application_icons", "system_icons", "statusbar_icons"};
	struct fw89_icon_pack_info *i = &r->p->info;
	if (json_is(name, "schema_version")) {
		r->version = v->type != J_INTEGER ? -1 : v->integer < 0 ? 0 : v->integer;
	} else if (json_is(name, "id")) {
		r->has_id = text(v, i->id, sizeof(i->id)) && id_ok(i->id, true);
	} else if (json_is(name, "name")) {
		r->has_name = text(v, i->name, sizeof(i->name));
	} else if (json_is(name, "version")) {
		r->has_version = text(v, i->version, sizeof(i->version));
	} else if (json_is(name, "author")) {
		text(v, i->author, sizeof(i->author));
	} else if (json_is(name, "license")) {
		text(v, i->licence, sizeof(i->licence));
	} else if (json_is(name, "type")) {
		for (unsigned g = 0; g < FW89_ICON_GROUPS; g++)
			if (v->type == J_STRING && json_is(&v->str, types[g])) {
				i->group = (enum fw89_icon_group)g;
				r->has_type = true;
			}
	} else if (json_is(name, "fallback")) {
		if (v->type != J_NULL)
			r->bad |= !text(v, i->fallback, sizeof(i->fallback)) || !id_ok(i->fallback, false);
	} else if (json_is(name, "monochrome")) {
		r->p->mono = v->type == J_TRUE || (v->type == J_INTEGER && v->integer);
	} else if (json_is(name, "resources")) {
		r->has_resources = v->type == J_OBJECT;
	} else if (json_is(name, "animations")) {
		r->no_animations = v->type == J_NULL;
		r->bad_anim |= v->type != J_OBJECT && v->type != J_NULL;
	}
}

static void member(
        void *ctx, int where, const struct json_string *name, const struct json_value *v) {
	struct reader *r = ctx;
	struct ui_pack *p = r->p;
	switch (where) {
		case IN_FILE:
			file_member(r, name, v);
			break;
		case IN_RESOURCE: {
			unsigned size = size_of(name);
			if (r->bad)
				break;
			r->bad |= !add_item(r, v, size, 0);
			r->stills_max = size > r->stills_max ? size : r->stills_max;
			break;
		}
		case IN_RESOURCES:
		case IN_ANIMATIONS:
			/* An icon without pictures is an error. */
			if (v->type != J_OBJECT || p->n == r->first)
				*(where == IN_RESOURCES ? &r->bad : &r->bad_anim) = true;
			else
				r->keys_len += name->len + 1;
			break;
		case IN_ANIMATION: {
			unsigned count = p->n - r->items;
			if (r->bad_anim)
				break;
			if (v->type != J_OBJECT || !r->size || count < 2 || r->fps < FPS_MIN ||
			        r->fps > FPS_MAX) {
				r->bad_anim = true;
				break;
			}
			for (unsigned i = r->items; i < p->n; i++) {
				p->items[i].fps = (uint8_t)r->fps;
				p->items[i].frames = (uint8_t)count;
			}
			break;
		}
		case IN_VARIANT:
			if (json_is(name, "fps"))
				r->fps = v->type == J_INTEGER ? v->integer : 0;
			else if (json_is(name, "frames") && v->type != J_ARRAY)
				r->bad_anim = true;
			break;
		default:
			break;
	}
}

/* The stills first, each group in the file's order. */
static int compare_items(const void *a, const void *b) {
	const struct ui_pack_item *x = a, *y = b;
	if (!x->frame != !y->frame)
		return x->frame ? 1 : -1;
	return x->key != y->key     ? x->key - y->key
	       : x->size != y->size ? x->size - y->size
	                            : x->frame - y->frame;
}

static int read_manifest(struct ui_pack *p, const struct zip *zip, char *json, size_t size) {
	struct reader r = {.p = p, .zip = zip, .version = -1};
	struct json reader = {.ctx = &r, .enter = enter, .member = member, .element = element};
	struct json_value v;
	int ret = json_read(&reader, json, size, IN_FILE, &v);
	if (!ret)
		ret = r.error;
	if (ret)
		return ret;
	struct fw89_icon_pack_info *i = &p->info;
	if (v.type != J_OBJECT || reader.bad_names || !r.has_id || !r.has_name || !r.has_version ||
	        !r.has_resources || r.version < 0)
		return -EBADMSG;
	if (r.version != 1 && r.version != 2)
		return -EPROTONOSUPPORT;
	if (r.bad || !r.has_type || (r.stills_max > 40 && (r.version == 1 || i->group)))
		return -EBADMSG;
	if (!p->n)
		return -EBADMSG;
	qsort(p->items, p->n, sizeof(p->items[0]), compare_items);
	while (i->images < p->n && !p->items[i->images].frame)
		i->images++;
	if (r.version == 1 || r.no_animations) {
		p->n = i->images;
	} else if (r.bad_anim || (p->n > i->images && i->group)) {
		return -EBADMSG;
	}
	uint32_t total = 0;
	for (unsigned k = 0; k < p->n; k++) {
		total += (p->mono ? 1u : 3u) * p->items[k].size * p->items[k].size;
		i->animations += p->items[k].frame == 1;
	}
	if (p->n > ENTRIES_MAX || total > STORE_MAX)
		return -EFBIG;
	return p->n ? 0 : -EBADMSG; /* version 1 with animations only */
}

int ui_pack_open(const char *path, struct ui_pack **out) {
	struct zip zip;
	*out = NULL;
	struct ui_pack *p = calloc(1, sizeof(*p));
	if (!p)
		return -ENOMEM;
	p->fd = -1;
	int ret = zip_open(&zip, path);
	if (!ret) {
		const uint8_t *e = zip_find(&zip, (struct name){"manifest.json", 13});
		struct ui_pack_item it;
		uint8_t *json = NULL;
		if (e) {
			item_of(e, &it);
			ret = read_item(zip.fd, &it, &json);
		} else {
			ret = -EBADMSG;
		}
		p->path = strdup(path);
		if (!ret)
			ret = p->path ? read_manifest(p, &zip, (char *)json, it.length) : -ENOMEM;
		free(json);
	}
	zip_close(&zip);
	if (ret) {
		ui_pack_close(p);
		return ret;
	}
	*out = p;
	return 0;
}

void ui_pack_close(struct ui_pack *p) {
	if (!p)
		return;
	if (p->fd >= 0)
		close(p->fd);
	free(p->path);
	free(p->keys);
	free(p->items);
	free(p);
}

int ui_pack_hold(struct ui_pack *p) {
	if (p->fd < 0)
		p->fd = open(p->path, O_RDONLY);
	return p->fd < 0 ? -errno : 0;
}

/* --- Pictures ------------------------------------------------------------------------------- */

size_t ui_pack_bytes(const struct ui_pack *p, const struct ui_pack_item *it) {
	return (size_t)it->size * it->size * (p->mono ? 1 : 3);
}

int ui_pack_pixels(const struct ui_pack *p, const struct ui_pack_item *it, uint8_t *out) {
	uint8_t *png;
	int fd = p->fd < 0 ? open(p->path, O_RDONLY) : p->fd;
	if (fd < 0)
		return -errno;
	int ret = read_item(fd, it, &png);
	if (fd != p->fd)
		close(fd);
	if (ret)
		return ret;
	unsigned w, h, size = it->size;
	unsigned char *rgba = NULL;
	LodePNGState state;
	lodepng_state_init(&state);
	state.decoder.zlibsettings.max_output_size = size * (size * 8 + 1);
	unsigned err = lodepng_inspect(&w, &h, &state, png, it->length);
	if (!err && w == size && h == size)
		err = lodepng_decode(&rgba, &w, &h, &state, png, it->length);
	lodepng_state_cleanup(&state);
	free(png);
	if (err || !rgba) {
		lodepng_free(rgba);
		return err == 83 ? -ENOMEM : -EBADMSG;
	}
	size_t area = (size_t)size * size;
	uint8_t *alpha = p->mono ? out : out + 2 * area;
	for (size_t i = 0; i < area; i++) {
		const unsigned char *c = rgba + 4 * i;
		if (!p->mono) {
			unsigned px = (c[0] >> 3u) << 11 | (c[1] >> 2u) << 5 | c[2] >> 3u;
			out[2 * i] = (uint8_t)px;
			out[2 * i + 1] = (uint8_t)(px >> 8);
		}
		alpha[i] = c[3];
	}
	lodepng_free(rgba);
	return 0;
}

/* "app.org.7cmos.ID" may be "app.ID" in the file: 0 for neither, 2 for the key itself. */
static int key_matches(const char *have, const char *key) {
	static const char own[] = "app.org.7cmos.";
	if (!strcmp(have, key))
		return 2;
	return !strncmp(key, own, sizeof(own) - 1) && !strncmp(have, "app.", 4) &&
	       !strcmp(have + 4, key + sizeof(own) - 1);
}

static const struct ui_pack_item *find(
        const struct ui_pack *p, const char *key, unsigned max, unsigned frame) {
	const struct ui_pack_item *best = NULL;
	int best_match = 0;
	for (unsigned i = 0; i < p->n; i++) {
		const struct ui_pack_item *it = &p->items[i];
		if (it->frame != frame || it->size > max || (best && it->size < best->size))
			continue;
		int match = key_matches(p->keys + it->key, key);
		if (match && (!best || it->size > best->size || match > best_match)) {
			best = it;
			best_match = match;
		}
	}
	return best;
}

const struct ui_pack_item *ui_pack_find(const struct ui_pack *p, const char *key, unsigned max) {
	return find(p, key, max, 0);
}

const struct ui_pack_item *ui_pack_find_frames(
        const struct ui_pack *p, const char *key, unsigned max) {
	return find(p, key, max, 1);
}

bool ui_pack_builtin(const char *id) {
	return !strncmp(id, "builtin.", 8);
}
