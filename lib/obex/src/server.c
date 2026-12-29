/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <obex/bfb.h>
#include <obex/packet.h>
#include <obex/server.h>
#include <path/changed.h>

static const uint8_t uuid_flexmem[16] = {0x6B, 0x01, 0xCB, 0x31, 0x41, 0x06, 0x11, 0xD4,
                                         0x9A, 0x77, 0x00, 0x50, 0xDA, 0x3F, 0x47, 0x1F};
/* OBEX Folder Browsing, which gammu asks for after AT^SQWE=3; the stock firmware takes it. */
static const uint8_t uuid_fbs[16] = {0xF9, 0xEC, 0x7B, 0xC4, 0x95, 0x3C, 0x11, 0xD2,
                                     0x98, 0x4E, 0x52, 0x54, 0x00, 0xDC, 0x9E, 0x09};
static const char irmc_sync[] = "IRMC-SYNC";

/* The stock firmware's first connection id; every CONNECT still open adds 0x10000. */
#define CONN_ID_BASE 0x400

#define ROOT_MODIFIED "19970101T000000"
#define LISTING_TYPE  "x-obex/folder-listing"
#define OBEX_TYPES    "x-obex/"

#define TLV_INFO   0x32
#define TLV_OP     0x34
#define TLV_SRC    0x35
#define TLV_DST    0x36
#define TLV_OFFSET 0x37
#define TLV_ATTR   0x38
#define TLV_CRC    0x39

#define INFO_TOTAL 0x01
#define INFO_FREE  0x02

#define COPY_CHUNK 2048

/* What a request carries, its headers sorted out. */
struct req {
	uint8_t op;
	const uint8_t *name; /* NULL: no NAME header; else its value (maybe empty) */
	size_t name_len;
	const uint8_t *type;
	size_t type_len;
	const uint8_t *target;
	size_t target_len;
	const uint8_t *params;
	size_t params_len;
	size_t body_len;
	int has_body; /* BODY or END-OF-BODY */
	uint32_t length;
	int has_length; /* LENGTH */
};

static int parse_headers(const uint8_t *p, size_t n, size_t off, struct req *r) {
	struct obex_hdr h;
	int ret;

	while ((ret = obex_hdr_next(p, n, &off, &h)) > 0) {
		switch (h.id) {
		case OBEX_HDR_NAME:
			r->name = h.data;
			r->name_len = h.len;
			break;
		case OBEX_HDR_TYPE:
			r->type = h.data;
			r->type_len = h.len;
			break;
		case OBEX_HDR_TARGET:
			r->target = h.data;
			r->target_len = h.len;
			break;
		case OBEX_HDR_APP_PARAMS:
			r->params = h.data;
			r->params_len = h.len;
			break;
		case OBEX_HDR_LENGTH:
			r->length = h.value;
			r->has_length = 1;
			break;
		case OBEX_HDR_BODY:
		case OBEX_HDR_END_BODY:
			r->body_len += h.len;
			r->has_body = 1;
			break;
		default:
			break;
		}
	}
	return ret;
}

/* The value of TLV tag in Siemens application parameters, or NULL. */
static const uint8_t *find_tlv(const uint8_t *p, size_t n, uint8_t tag, size_t *len) {
	size_t i = 0;

	while (p && n - i >= 2) {
		size_t l = p[i + 1];
		if (l > n - i - 2)
			return NULL;
		if (p[i] == tag) {
			*len = l;
			return p + i + 2;
		}
		i += 2 + l;
	}
	return NULL;
}

static uint8_t errno_rsp(int err) {
	switch (err) {
	case ENOENT:
	case ENOTDIR:
	case ENAMETOOLONG:
	case EINVAL:
	case EILSEQ:
		return OBEX_RSP_NOT_FOUND;
	case ENOTEMPTY:
		return OBEX_RSP_PRECONDITION;
	case EEXIST:
	case EACCES:
	case EPERM:
	case EROFS:
	case EISDIR:
	case EBUSY:
	case EXDEV:
		return OBEX_RSP_FORBIDDEN;
	case ENOSPC:
	case EFBIG:
		return OBEX_RSP_DATABASE_FULL;
	default:
		return OBEX_RSP_INTERNAL;
	}
}

static size_t simple(uint8_t *rsp, size_t cap, uint8_t code) {
	struct obex_builder b;

	obex_build_start(&b, rsp, cap, code);
	return obex_build_end(&b);
}

uint8_t obex_errno_rsp(int err, int writing) {
	return writing && err == ENOMEM ? OBEX_RSP_DATABASE_FULL : errno_rsp(err);
}

static size_t report(struct obex_server *s, const char *op, const char *path, int err, uint8_t code,
                     uint8_t *rsp, size_t cap) {
	if (s->cfg.ops.failed)
		s->cfg.ops.failed(s->cfg.ops.ctx, op, path, err, code);
	return simple(rsp, cap, code);
}

/* The answer to a request that failed on the file system at path with err (0: no errno says
   why), which ops.failed hears of. */
static size_t fail(struct obex_server *s, const char *op, const char *path, int err, uint8_t *rsp,
                   size_t cap) {
	return report(s, op, path, err, obex_errno_rsp(err, 0), rsp, cap);
}

/* The same for a failure while writing a file. */
static size_t fail_write(struct obex_server *s, const char *op, const char *path, int err, uint8_t *rsp,
                         size_t cap) {
	return report(s, op, path, err, obex_errno_rsp(err, 1), rsp, cap);
}

/* A file or folder name: no separators, no "." or "..", no control characters. */
static int valid_name(const char *name) {
	if (!name[0] || !strcmp(name, ".") || !strcmp(name, ".."))
		return 0;
	for (const unsigned char *c = (const unsigned char *)name; *c; c++)
		if (*c < 0x20 || *c == '/' || *c == '\\' || *c == ':' || *c == 0x7F)
			return 0;
	return 1;
}

/* A NAME header's value as a valid name; -1 when it is not one. */
static int allowed(const struct obex_server *s, const char *name) {
	if (!s->cfg.file_browsing)
		return 1;
	/* Include FAT short names and names normalized by the filesystem. */
	size_t len = strlen(name);
	return len && name[len - 1] != '.' && name[len - 1] != ' ' &&
	       strncasecmp(name, "fw89bt", 6) &&
	       !strchr(name, '~');
}

static int decode_name(const struct obex_server *s, const struct req *r, char *out, size_t cap) {
	return obex_utf16_to_utf8(r->name, r->name_len, out, cap) > 0 && valid_name(out) && allowed(s, out) ? 0 : -1;
}

static int join(char *dst, size_t cap, const char *dir, const char *name) {
	int n = snprintf(dst, cap, "%s/%s", dir, name);
	return n > 0 && (size_t)n < cap ? 0 : -1;
}

static int find_root(const struct obex_server *s, const char *name) {
	for (size_t i = 0; i < s->cfg.nroots; i++)
		if (!strcasecmp(s->cfg.roots[i].name, name))
			return (int)i;
	return -1;
}

/* The root a file system path lies in, or -1. */
static int root_of(const struct obex_server *s, const char *path) {
	for (size_t i = 0; i < s->cfg.nroots; i++) {
		size_t n = strlen(s->cfg.roots[i].path);
		if (!strncmp(path, s->cfg.roots[i].path, n) && (path[n] == '/' || !path[n]))
			return (int)i;
	}
	return -1;
}

static int root_present(const struct obex_server *s, size_t i, uint64_t *total, uint64_t *avail) {
	uint64_t t, a;

	if (!s->cfg.ops.space)
		return 0;
	return s->cfg.ops.space(s->cfg.ops.ctx, s->cfg.roots[i].path, total ? total : &t, avail ? avail : &a) == 0;
}

/*
 * Replacing a file. NuttX's rename() leaves an existing destination intact and returns EEXIST, so
 * the old version steps aside as BACKUP_PREFIX + its name until the complete upload has the name.
 * A power cut in between leaves the backup, and its name says whose it is: recover_backups() puts
 * it back when the file is missing, and removes it when the new one is there. The names are
 * reserved by allowed(). The cable's server and Bluetooth's run in threads of their own: the lock
 * keeps one from recovering what the other is installing.
 */
#define BACKUP_PREFIX "FW89BT.BAK."

static pthread_mutex_t install_lock = PTHREAD_MUTEX_INITIALIZER;

static int set_aside(const char *path, char backup[OBEX_PATH_MAX]) {
	const char *name = strrchr(path, '/') + 1;
	int n = snprintf(backup, OBEX_PATH_MAX, "%.*s" BACKUP_PREFIX "%s", (int)(name - path), path, name);
	if (n > 0 && n < OBEX_PATH_MAX) {
		/* The file is there, so a backup of it is a leftover of an install that was cut. */
		unlink(backup);
		if (!rename(path, backup))
			return 0;
	}
	/* The name with the prefix is too long for the volume: a numbered one, which can't be put back
	   by itself. */
	for (unsigned i = 0; i < 100; i++) {
		struct stat st;
		n = snprintf(backup, OBEX_PATH_MAX, "%.*sFW89BT%02u.BAK", (int)(name - path), path, i);
		if (n < 0 || n >= OBEX_PATH_MAX)
			return ENAMETOOLONG;
		if (!stat(backup, &st))
			continue;
		return rename(path, backup) ? errno : 0;
	}
	return EEXIST;
}

static int replace(struct obex_server *s) {
	if (!rename(s->temporary, s->path))
		return 0;
	if (errno != EEXIST)
		return errno;
	struct stat st;
	if (stat(s->path, &st))
		return errno;
	if (!S_ISREG(st.st_mode))
		return EACCES;
	char backup[OBEX_PATH_MAX];
	int err = set_aside(s->path, backup);
	if (err)
		return err;
	if (rename(s->temporary, s->path)) {
		err = errno;
		if (rename(backup, s->path))
			return errno;
		return err;
	}
	return unlink(backup) ? errno : 0;
}

static int install_upload(struct obex_server *s) {
	pthread_mutex_lock(&install_lock);
	int err = replace(s);
	pthread_mutex_unlock(&install_lock);
	return err;
}

/* What a power cut during an install left in dir. */
static void recover_backups(struct obex_server *s, const char *dir) {
	const size_t prefix = sizeof(BACKUP_PREFIX) - 1;
	char backup[OBEX_PATH_MAX], path[OBEX_PATH_MAX];
	struct dirent *e;
	struct stat st;
	int found;

	pthread_mutex_lock(&install_lock);
	do {
		/* From the start again after each: the folder has changed. */
		DIR *d = opendir(dir);
		found = 0;
		while (d && !found && (e = readdir(d)) != NULL)
			found = !strncmp(e->d_name, BACKUP_PREFIX, prefix) && e->d_name[prefix] &&
			        !join(backup, sizeof(backup), dir, e->d_name) &&
			        !join(path, sizeof(path), dir, e->d_name + prefix);
		if (d)
			closedir(d);
		if (found && (stat(path, &st) == 0 ? unlink(backup) : rename(backup, path)) != 0) {
			if (s->cfg.ops.failed)
				s->cfg.ops.failed(s->cfg.ops.ctx, "RESTORE", path, errno, OBEX_RSP_INTERNAL);
			found = 0;
		}
	} while (found);
	pthread_mutex_unlock(&install_lock);
}

static void end_xfer(struct obex_server *s) {
	bool put = s->xfer == OBEX_XFER_PUT;
	struct stat st;
	int regular = s->fd >= 0 && fstat(s->fd, &st) == 0 && S_ISREG(st.st_mode);

	if (s->fd >= 0)
		close(s->fd);
	s->fd = -1;
	/* FlexMem keeps what an unfinished PUT wrote and folder browsing removes it, as the stock does
	   (doc/obex.md). */
	if (s->temporary[0]) {
		if (s->browsing || install_upload(s))
			unlink(s->temporary);
		s->temporary[0] = 0;
	} else if (s->browsing && s->xfer == OBEX_XFER_PUT && regular) {
		unlink(s->path);
	}
	if (put)
		path_changed(s->path);
	if (s->dir)
		closedir(s->dir);
	s->dir = NULL;
	free(s->listing);
	s->listing = NULL;
	s->listing_len = s->listing_off = s->listing_cap = 0;
	s->remaining = 0;
	s->put_bytes = 0;
	s->put_has_length = 0;
	s->xfer = OBEX_XFER_NONE;
}

void obex_server_init(struct obex_server *s, const struct obex_server_config *cfg) {
	memset(s, 0, sizeof(*s));
	s->cfg = *cfg;
	if (s->cfg.max_packet < OBEX_MIN_PACKET)
		s->cfg.max_packet = OBEX_MIN_PACKET;
	s->fd = -1;
	s->root = -1;
	s->peer_max = OBEX_MIN_PACKET;
}

void obex_server_reset(struct obex_server *s) {
	end_xfer(s);
	s->connected = 0;
	s->root = -1;
	s->cwd[0] = 0;
	s->peer_max = OBEX_MIN_PACKET;
}

void obex_server_free(struct obex_server *s) {
	end_xfer(s);
}

/* --- CONNECT, DISCONNECT ------------------------------------------------------------------------ */

static size_t do_connect(struct obex_server *s, const uint8_t *req, size_t n, uint8_t *rsp, size_t cap) {
	struct req r = {0};
	struct obex_builder b;
	uint16_t peer;
	int known;

	if (n < 7 || parse_headers(req, n, 7, &r) < 0)
		return simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
	known = !r.target ||
	        (r.target_len == 16 && (!memcmp(r.target, uuid_flexmem, 16) || !memcmp(r.target, uuid_fbs, 16))) ||
	        (r.target_len == sizeof(irmc_sync) - 1 && !memcmp(r.target, irmc_sync, r.target_len));
	if (!known || (s->cfg.file_browsing && (r.target_len != 16 || memcmp(r.target, uuid_fbs, 16))))
		return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
	end_xfer(s);
	peer = (uint16_t)(req[5] << 8 | req[6]);
	s->peer_max = peer < s->cfg.max_packet ? peer : s->cfg.max_packet;
	if (s->peer_max < OBEX_MIN_PACKET)
		s->peer_max = OBEX_MIN_PACKET;
	s->connected = 1;
	s->browsing = r.target_len == 16 && !memcmp(r.target, uuid_fbs, 16);
	s->root = -1;
	s->cwd[0] = 0;
	obex_build_start(&b, rsp, cap, OBEX_RSP_SUCCESS);
	obex_build_u8(&b, 0x10);
	obex_build_u8(&b, 0);
	obex_build_u16(&b, s->cfg.max_packet);
	if (r.target) {
		obex_build_hdr_u32(&b, OBEX_HDR_CONN_ID, CONN_ID_BASE + (s->sessions << 16));
		obex_build_hdr(&b, OBEX_HDR_WHO, r.target, r.target_len);
	}
	s->sessions++;
	return obex_build_end(&b);
}

static size_t do_disconnect(struct obex_server *s, uint8_t *rsp, size_t cap) {
	if (s->connected && s->sessions)
		s->sessions--;
	obex_server_reset(s);
	return simple(rsp, cap, OBEX_RSP_SUCCESS);
}

/* --- SETPATH ------------------------------------------------------------------------------------ */

static size_t do_setpath(struct obex_server *s, const uint8_t *req, size_t n, uint8_t *rsp, size_t cap) {
	struct req r = {0};
	char name[OBEX_PATH_MAX], path[OBEX_PATH_MAX];
	struct stat st;
	uint8_t flags;

	if (n < 5 || parse_headers(req, n, 5, &r) < 0)
		return simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
	end_xfer(s);
	flags = req[3];
	/* An empty Unicode Name may contain just the UTF-16 terminator.
	 * Only SETPATH treats it as a root (or parent) request. */
	int empty = !r.name_len || (r.name_len == 2 && !r.name[0] && !r.name[1]);
	if (flags & 0x01) {
		/* Up: from a root's top to the virtual root; the virtual root stays where it is. */
		if (s->root >= 0 && strlen(s->cwd) <= strlen(s->cfg.roots[s->root].path)) {
			s->root = -1;
			s->cwd[0] = 0;
		} else if (s->root >= 0)
			*strrchr(s->cwd, '/') = 0;
		if (empty)
			return simple(rsp, cap, OBEX_RSP_SUCCESS);
	} else if (empty) {
		s->root = -1;
		s->cwd[0] = 0;
		return simple(rsp, cap, OBEX_RSP_SUCCESS);
	}
	if (decode_name(s, &r, name, sizeof(name)))
		return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
	if (s->root < 0) {
		int i = find_root(s, name);
		if (i < 0 || !root_present(s, (size_t)i, NULL, NULL))
			return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
		s->root = i;
		snprintf(s->cwd, sizeof(s->cwd), "%s", s->cfg.roots[i].path);
		return simple(rsp, cap, OBEX_RSP_SUCCESS);
	}
	if (join(path, sizeof(path), s->cwd, name))
		return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
	if (stat(path, &st) == 0) {
		if (!S_ISDIR(st.st_mode))
			return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
	} else if (errno != ENOENT || (flags & 0x02) || s->cfg.read_only)
		return errno == ENOENT ? simple(rsp, cap, OBEX_RSP_NOT_FOUND)
		                       : fail(s, "SETPATH", path, errno, rsp, cap);
	else if (mkdir(path, 0777) != 0)
		return fail(s, "MKDIR", path, errno, rsp, cap);
	snprintf(s->cwd, sizeof(s->cwd), "%s", path);
	return simple(rsp, cap, OBEX_RSP_SUCCESS);
}

/* --- GET ---------------------------------------------------------------------------------------- */

struct buf {
	char *p;
	size_t len, cap, max;
	int failed;
};

static void put(struct buf *b, const char *s, size_t n) {
	if (b->failed)
		return;
	if (b->len + n > b->cap) {
		size_t cap = b->cap ? b->cap : 1024;
		char *p;
		while (cap < b->len + n)
			cap *= 2;
		if (cap > b->max)
			cap = b->max;
		if (b->len + n > cap || !(p = realloc(b->p, cap))) {
			b->failed = 1;
			return;
		}
		b->p = p;
		b->cap = cap;
	}
	memcpy(b->p + b->len, s, n);
	b->len += n;
}

static void puts_(struct buf *b, const char *s) {
	put(b, s, strlen(s));
}

/* XML-escaped: the stock firmware writes names as they are, which a name with & < > " or '
   turns into a listing no parser takes (doc/obex.md, differences). */
static void put_escaped(struct buf *b, const char *s) {
	for (; *s; s++) {
		switch (*s) {
		case '&': puts_(b, "&amp;"); break;
		case '<': puts_(b, "&lt;"); break;
		case '>': puts_(b, "&gt;"); break;
		case '"': puts_(b, "&quot;"); break;
		case '\'': puts_(b, "&apos;"); break;
		default: put(b, s, 1); break;
		}
	}
}

static void put_entry(struct buf *b, int dir, const char *name, unsigned long long size, const char *modified,
                      const char *user, const char *group) {
	char num[24];

	puts_(b, dir ? "<folder name=\"" : "<file name=\"");
	put_escaped(b, name);
	if (!dir) {
		snprintf(num, sizeof(num), "%llu", size);
		puts_(b, "\" size=\"");
		puts_(b, num);
	}
	puts_(b, "\" modified=\"");
	puts_(b, modified);
	puts_(b, "\" user-perm=\"");
	puts_(b, user);
	puts_(b, "\" group-perm=\"");
	puts_(b, group);
	puts_(b, "\" />\r\n");
}

static void format_time(const struct obex_server *s, time_t t, char out[32]) {
	struct tm tm;

	if (s->cfg.ops.local_time)
		t = s->cfg.ops.local_time(t);
	if (!gmtime_r(&t, &tm) || tm.tm_year < -1900 || tm.tm_year > 9999 - 1900) {
		snprintf(out, 32, "%s", ROOT_MODIFIED);
		return;
	}
	snprintf(out, 32, "%04d%02d%02dT%02d%02d%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
	         tm.tm_min, tm.tm_sec);
}

/* The most one entry takes: a name of NAME_MAX bytes, each escaped, and its attributes. */
#define LISTING_ENTRY_MAX 2048

/* The next part of the listing into its buffer, which the response has emptied: up to listing_max
   bytes of entries. s->dir stays open while there are more. */
static int fill_listing(struct obex_server *s, struct buf *b) {
	int readonly = s->cfg.read_only;
	struct dirent *e;
	char path[OBEX_PATH_MAX], modified[32];
	struct stat st;

	while (s->dir && b->len + LISTING_ENTRY_MAX <= b->max && !b->failed) {
		if (!(e = readdir(s->dir))) {
			closedir(s->dir);
			s->dir = NULL;
			break;
		}
		if (!allowed(s, e->d_name) || !strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") ||
		    join(path, sizeof(path), s->path, e->d_name) || stat(path, &st) != 0)
			continue;
		format_time(s, st.st_mtime, modified);
		if (S_ISDIR(st.st_mode))
			put_entry(b, 1, e->d_name, 0, modified, readonly ? "R" : "RWD", "");
		else
			put_entry(b, 0, e->d_name, (unsigned long long)st.st_size, modified,
			          readonly ? "R" : (st.st_mode & S_IWUSR ? "RWD" : "RD"),
			          readonly ? "" : s->cfg.roots[s->listing_root].file_group);
	}
	if (!s->dir)
		puts_(b, "</folder-listing>\r\n");
	s->listing = b->p;
	s->listing_len = b->len;
	s->listing_cap = b->cap;
	s->listing_off = 0;
	return b->failed ? -ENOMEM : 0;
}

static size_t listing_max(const struct obex_server *s) {
	size_t max = s->cfg.listing_max ? s->cfg.listing_max : 65536;
	return max < 2 * LISTING_ENTRY_MAX ? 2 * LISTING_ENTRY_MAX : max;
}

/* Starts the listing of dir (NULL: the virtual root), or -errno / -ENOMEM. */
static int start_listing(struct obex_server *s, const char *dir, int root) {
	struct buf b = {.max = listing_max(s)};
	int readonly = s->cfg.read_only;

	if (dir) {
		if (!readonly)
			recover_backups(s, dir);
		if (!(s->dir = opendir(dir)))
			return -errno;
		snprintf(s->path, sizeof(s->path), "%s", dir);
		s->listing_root = root;
	}
	puts_(&b, "<?xml version=\"1.0\"?>\r\n"
	          "<!DOCTYPE folder-listing SYSTEM \"obex-folder-listing.dtd\">\r\n"
	          "<folder-listing version=\"1.0\">\r\n");
	if (!dir)
		for (size_t i = 0; i < s->cfg.nroots; i++)
			if (root_present(s, i, NULL, NULL))
				put_entry(&b, 1, s->cfg.roots[i].name, 0, ROOT_MODIFIED,
				          readonly ? "R" : s->cfg.file_browsing ? "RW" : "W",
				          readonly ? "" : s->cfg.roots[i].group_perm);
	return fill_listing(s, &b);
}

/* The bytes of body one GET response carries. */
static size_t chunk_size(const struct obex_server *s, size_t limit) {
	size_t c = limit - 11;
	return s->cfg.body_chunk && s->cfg.body_chunk < c ? s->cfg.body_chunk : c;
}

/* The next response of a GET in progress; first adds LENGTH. A listing ends with an empty
   END-OF-BODY after its data, a file with its last data, as the stock firmware sends them. */
static size_t get_next(struct obex_server *s, uint8_t *rsp, size_t cap, int first) {
	struct obex_builder b;
	size_t limit = cap < s->peer_max ? cap : s->peer_max;
	size_t chunk = chunk_size(s, limit);

	if (s->xfer == OBEX_XFER_GET_LISTING) {
		if (s->listing_off == s->listing_len && s->dir) {
			struct buf more = {.p = s->listing, .cap = s->listing_cap, .max = listing_max(s)};
			int ret = fill_listing(s, &more);
			if (ret < 0) {
				end_xfer(s);
				return fail(s, "LIST", s->path, -ret, rsp, cap);
			}
		}
		size_t left = s->listing_len - s->listing_off, take = left < chunk ? left : chunk;
		obex_build_start(&b, rsp, limit, take ? OBEX_RSP_CONTINUE : OBEX_RSP_SUCCESS);
		/* The length of a listing that goes on past the buffer isn't known: LENGTH is optional. */
		if (first && !s->dir)
			obex_build_hdr_u32(&b, OBEX_HDR_LENGTH, (uint32_t)s->listing_len);
		obex_build_hdr(&b, take ? OBEX_HDR_BODY : OBEX_HDR_END_BODY, s->listing + s->listing_off, take);
		s->listing_off += take;
		if (!take)
			end_xfer(s);
		return obex_build_end(&b);
	}
	{
		size_t take = s->remaining < chunk ? s->remaining : chunk, got = 0;
		int last = take == s->remaining;
		uint8_t *data;

		obex_build_start(&b, rsp, limit, last ? OBEX_RSP_SUCCESS : OBEX_RSP_CONTINUE);
		if (first)
			obex_build_hdr_u32(&b, OBEX_HDR_LENGTH, s->remaining);
		obex_build_hdr(&b, last ? OBEX_HDR_END_BODY : OBEX_HDR_BODY, NULL, 0);
		if (b.overflow || take > b.cap - b.len) {
			end_xfer(s);
			return fail(s, "GET", s->path, 0, rsp, cap);
		}
		data = b.buf + b.len;
		while (got < take) {
			ssize_t r = read(s->fd, data + got, take - got);
			if (r <= 0) {
				int err = r < 0 ? errno : 0;
				end_xfer(s);
				return fail(s, "GET", s->path, err, rsp, cap);
			}
			got += (size_t)r;
		}
		/* The body header went in empty: give it its length now. */
		data[-2] = (uint8_t)((take + 3) >> 8);
		data[-1] = (uint8_t)(take + 3);
		b.len += take;
		s->remaining -= (uint32_t)take;
		if (last)
			end_xfer(s);
		return obex_build_end(&b);
	}
}

static size_t do_info(struct obex_server *s, const struct req *r, uint8_t *rsp, size_t cap) {
	size_t len, which = 0;
	const uint8_t *v = find_tlv(r->params, r->params_len, TLV_INFO, &len);
	uint64_t total = 0, avail = 0xFFFFFFFFu, value;
	struct obex_builder b;
	uint8_t tlv[6];

	if (!v || len < 1 || (v[0] != INFO_TOTAL && v[0] != INFO_FREE))
		return simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
	/* "32 <n> <kind> <len> \Name": a partition by its folder's name. Without the backslash, or
	   with a name of no partition, the stock firmware answers for the first (Data). */
	if (len >= 2 && v[1] <= len - 2) {
		char name[64];
		if (obex_utf16_to_utf8(v + 2, v[1], name, sizeof(name)) > 1 && name[0] == '\\') {
			int i = find_root(s, name + 1);
			if (i >= 0)
				which = (size_t)i;
		}
	}
	if (s->cfg.nroots == 0 || !root_present(s, which, &total, &avail)) {
		total = 0;
		avail = 0xFFFFFFFFu;
	}
	value = v[0] == INFO_TOTAL ? total : avail;
	if (value > 0xFFFFFFFFu)
		value = 0xFFFFFFFFu;
	tlv[0] = TLV_INFO;
	tlv[1] = 4;
	tlv[2] = (uint8_t)(value >> 24);
	tlv[3] = (uint8_t)(value >> 16);
	tlv[4] = (uint8_t)(value >> 8);
	tlv[5] = (uint8_t)value;
	obex_build_start(&b, rsp, cap, OBEX_RSP_SUCCESS);
	obex_build_hdr(&b, OBEX_HDR_APP_PARAMS, tlv, sizeof(tlv));
	return obex_build_end(&b);
}

static uint32_t get_u32(const uint8_t *p) {
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* The checksum of the first LEFT bytes of a file (doc/hw/obex-stock.md, facts 4 to 6). */
static size_t do_crc(struct obex_server *s, const char *path, uint32_t left, uint8_t *rsp, size_t cap) {
	uint8_t buf[COPY_CHUNK], tlv[4] = {TLV_CRC, 2};
	struct obex_builder b;
	uint16_t crc = 0;
	ssize_t n = 0;
	int fd = open(path, O_RDONLY), err;

	if (fd < 0)
		return report(s, "GET", path, errno, OBEX_RSP_NOT_FOUND, rsp, cap);
	while (left && (n = read(fd, buf, left < sizeof(buf) ? left : sizeof(buf))) > 0) {
		crc = bfb_crc_more(crc, buf, (size_t)n);
		left -= (uint32_t)n;
	}
	err = errno;
	close(fd);
	if (n < 0)
		return report(s, "GET", path, err, OBEX_RSP_NOT_FOUND, rsp, cap);
	tlv[2] = (uint8_t)(crc >> 8);
	tlv[3] = (uint8_t)crc;
	obex_build_start(&b, rsp, cap, OBEX_RSP_SUCCESS);
	obex_build_hdr(&b, OBEX_HDR_APP_PARAMS, tlv, sizeof(tlv));
	return obex_build_end(&b);
}

static size_t do_get(struct obex_server *s, const uint8_t *req, size_t n, uint8_t *rsp, size_t cap) {
	struct req r = {0};
	char name[OBEX_PATH_MAX], path[OBEX_PATH_MAX];
	const uint8_t *v;
	size_t len;
	struct stat st;

	if (parse_headers(req, n, 3, &r) < 0) {
		end_xfer(s);
		return simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
	}
	if (s->xfer == OBEX_XFER_GET_FILE || s->xfer == OBEX_XFER_GET_LISTING) {
		if (!r.name && !r.type && !r.params)
			return get_next(s, rsp, cap, 0);
		end_xfer(s);
	} else if (s->xfer != OBEX_XFER_NONE)
		end_xfer(s);

	if (r.type) {
		const char *dir = s->root < 0 ? NULL : s->cwd;
		int root = s->root, ret;

		if (r.type_len != sizeof(LISTING_TYPE) || memcmp(r.type, LISTING_TYPE, sizeof(LISTING_TYPE)))
			return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
		if (r.name && r.name_len) {
			if (decode_name(s, &r, name, sizeof(name)))
				return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
			if (root < 0) {
				root = find_root(s, name);
				if (root < 0 || !root_present(s, (size_t)root, NULL, NULL))
					return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
				snprintf(path, sizeof(path), "%s", s->cfg.roots[root].path);
			} else if (join(path, sizeof(path), s->cwd, name))
				return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
			dir = path;
		}
		ret = start_listing(s, dir, root);
		if (ret < 0) {
			end_xfer(s);
			return ret == -ENOENT ? simple(rsp, cap, OBEX_RSP_NOT_FOUND)
			                      : fail(s, "LIST", dir ? dir : "/", -ret, rsp, cap);
		}
		s->xfer = OBEX_XFER_GET_LISTING;
		return get_next(s, rsp, cap, 1);
	}
	if (r.params && !r.name && !s->cfg.file_browsing)
		return do_info(s, &r, rsp, cap);
	if (!r.name)
		return simple(rsp, cap, OBEX_RSP_SUCCESS);
	if (decode_name(s, &r, name, sizeof(name)))
		return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
	if (s->root < 0)
		return simple(rsp, cap, find_root(s, name) >= 0 ? OBEX_RSP_FORBIDDEN : OBEX_RSP_NOT_FOUND);
	if (join(path, sizeof(path), s->cwd, name) || stat(path, &st) != 0)
		return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
	if (S_ISDIR(st.st_mode))
		return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
	if ((v = find_tlv(r.params, r.params_len, TLV_CRC, &len)) != NULL)
		return len == 4 ? do_crc(s, path, get_u32(v), rsp, cap) : simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
	if ((s->fd = open(path, O_RDONLY)) < 0)
		return fail(s, "GET", path, errno, rsp, cap);
	snprintf(s->path, sizeof(s->path), "%s", path);
	s->remaining = (uint64_t)st.st_size > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)st.st_size;
	v = find_tlv(r.params, r.params_len, TLV_OFFSET, &len);
	if (v && len == 4) {
		uint32_t off = get_u32(v);
		/* Past the end the stock firmware sends empty packets for ever; FW89 an empty file. */
		if (off > s->remaining)
			off = s->remaining;
		if (lseek(s->fd, (off_t)off, SEEK_SET) < 0) {
			int err = errno;
			end_xfer(s);
			return fail(s, "GET", path, err, rsp, cap);
		}
		s->remaining -= off;
	}
	s->xfer = OBEX_XFER_GET_FILE;
	return get_next(s, rsp, cap, 1);
}

/* --- PUT ---------------------------------------------------------------------------------------- */

/* An absolute path of the move and copy parameters, "/Data/Misc/a.txt", to the file system's. */
static int map_path(struct obex_server *s, const uint8_t *v, size_t len, char *out, size_t cap) {
	char obex[OBEX_PATH_MAX], *part, *save = NULL;
	size_t used;
	int root;

	if (obex_utf16_to_utf8(v, len, obex, sizeof(obex)) < 2 || obex[0] != '/')
		return -1;
	part = strtok_r(obex + 1, "/", &save);
	if (!part || (root = find_root(s, part)) < 0 || !root_present(s, (size_t)root, NULL, NULL))
		return -1;
	used = (size_t)snprintf(out, cap, "%s", s->cfg.roots[root].path);
	if (used >= cap)
		return -1;
	while ((part = strtok_r(NULL, "/", &save)) != NULL) {
		int n;
		if (!valid_name(part))
			return -1;
		n = snprintf(out + used, cap - used, "/%s", part);
		if (n < 0 || (size_t)n >= cap - used)
			return -1;
		used += (size_t)n;
	}
	return 0;
}

static int copy_file(const char *src, const char *dst) {
	uint8_t buf[COPY_CHUNK];
	int in = open(src, O_RDONLY), out, err = 0;
	ssize_t n;
	off_t copied = 0;
	struct stat st;

	if (in < 0)
		return errno;
	out = open(dst, O_WRONLY | O_CREAT | O_EXCL, 0666);
	if (out < 0) {
		err = errno;
		close(in);
		return err;
	}
	while ((n = read(in, buf, sizeof(buf))) > 0) {
		for (ssize_t done = 0; done < n;) {
			ssize_t w = write(out, buf + done, (size_t)(n - done));
			if (w <= 0) {
				err = w < 0 ? errno : ENOSPC;
				goto out;
			}
			done += w;
		}
		copied += n;
	}
	/* A move deletes the original after this: only a whole copy that is stored will do. */
	if (n < 0 || fstat(in, &st) != 0 || fsync(out) != 0)
		err = errno;
	else if (copied != st.st_size)
		err = EIO;
out:
	if (close(out) != 0 && !err)
		err = errno;
	close(in);
	if (err)
		unlink(dst);
	return err;
}

static size_t do_move(struct obex_server *s, const struct req *r, const uint8_t *op, size_t oplen, uint8_t *rsp,
                      size_t cap) {
	size_t slen, dlen;
	const uint8_t *sv = find_tlv(r->params, r->params_len, TLV_SRC, &slen);
	const uint8_t *dv = find_tlv(r->params, r->params_len, TLV_DST, &dlen);
	char src[OBEX_PATH_MAX], dst[OBEX_PATH_MAX];
	struct stat st;
	int copy = oplen == 4 && !memcmp(op, "copy", 4);

	if (!copy && !(oplen == 4 && !memcmp(op, "move", 4)))
		return simple(rsp, cap, OBEX_RSP_NOT_IMPLEMENTED);
	if (!sv || !dv)
		return simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
	if (map_path(s, sv, slen, src, sizeof(src)) || map_path(s, dv, dlen, dst, sizeof(dst)) ||
	    stat(src, &st) != 0)
		return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
	if (!strcmp(src, dst))
		return simple(rsp, cap, OBEX_RSP_SUCCESS);
	{
		struct stat dst_st;
		if (stat(dst, &dst_st) == 0)
			return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
	}
	if (copy) {
		int err;
		if (S_ISDIR(st.st_mode))
			return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
		err = copy_file(src, dst);
		path_changed(dst);
		return err ? fail_write(s, "COPY", dst, err, rsp, cap) : simple(rsp, cap, OBEX_RSP_SUCCESS);
	}
	if (rename(src, dst) == 0) {
		path_changed(src);
		path_changed(dst);
		return simple(rsp, cap, OBEX_RSP_SUCCESS);
	}
	/* Between two volumes a file is copied and the original removed. */
	if (errno == EXDEV && !S_ISDIR(st.st_mode)) {
		int err = copy_file(src, dst);
		if (!err && unlink(src) != 0)
			err = errno;
		path_changed(src);
		path_changed(dst);
		return err ? fail_write(s, "MOVE", dst, err, rsp, cap) : simple(rsp, cap, OBEX_RSP_SUCCESS);
	}
	return fail(s, "MOVE", src, errno, rsp, cap);
}

static int write_all(int fd, const uint8_t *p, size_t n) {
	while (n) {
		ssize_t w = write(fd, p, n);
		if (w <= 0)
			return w < 0 ? errno : ENOSPC;
		p += w;
		n -= (size_t)w;
	}
	return 0;
}

static size_t put_body(struct obex_server *s, const struct req *r, const uint8_t *req, size_t n,
                       const char *path, int stage, uint8_t *rsp, size_t cap) {
	int final = req[0] & OBEX_FINAL, err = 0;
	struct obex_hdr h;
	size_t off = 3;

	if (r->has_length && !s->put_has_length) {
		s->put_length = r->length;
		s->put_has_length = 1;
	}
	s->put_bytes += r->body_len;
	int bad_size = s->put_has_length &&
	               ((r->has_length && r->length != s->put_length) || s->put_bytes > s->put_length ||
	                (final && s->put_bytes != s->put_length));
	if (path) {
		if (bad_size)
			return simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
		if (stage) {
			/* Another transfer or a power loss may have left the usual name
			   occupied. Only remove a file we created ourselves. */
			for (unsigned i = 0; i < 100; i++) {
				char name[13] = "FW89BT.TMP";
				if (i)
					snprintf(name, sizeof(name), "FW89BT%02u.TMP", i);
				if (join(s->temporary, sizeof(s->temporary), s->cwd, name)) {
					s->temporary[0] = 0;
					return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
				}
				s->fd = open(s->temporary, O_WRONLY | O_CREAT | O_EXCL, 0600);
				if (s->fd >= 0 || errno != EEXIST)
					break;
			}
		} else {
			s->fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
		}
		if (s->fd < 0) {
			s->temporary[0] = 0;
			return fail_write(s, "PUT", path, errno, rsp, cap);
		}
		snprintf(s->path, sizeof(s->path), "%s", path);
		s->xfer = OBEX_XFER_PUT;
	}
	/* parse_headers already validated the whole packet. Stream all its body fragments in order. */
	while (!bad_size && !err && obex_hdr_next(req, n, &off, &h) > 0)
		if (h.id == OBEX_HDR_BODY || h.id == OBEX_HDR_END_BODY)
			err = write_all(s->fd, h.data, h.len);

	if (final || err || bad_size) {
		struct stat st;
		int regular = fstat(s->fd, &st) == 0 && S_ISREG(st.st_mode);
		if (close(s->fd) != 0 && !err)
			err = errno;
		s->fd = -1;
		s->xfer = OBEX_XFER_NONE;
		/* A PUT that failed leaves nothing that looks like a whole file (an ABORT keeps it). */
		if (s->temporary[0]) {
			if (!err && !bad_size)
				err = install_upload(s);
			if (err || bad_size)
				unlink(s->temporary);
			s->temporary[0] = 0;
		} else if ((err || bad_size) && regular)
			unlink(s->path);
		path_changed(s->path);
	}
	if (bad_size)
		return simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
	if (err)
		return fail_write(s, "PUT", s->path, err, rsp, cap);
	return simple(rsp, cap, final ? OBEX_RSP_SUCCESS : OBEX_RSP_CONTINUE);
}

/* The attributes parameter is the listing's user-perm and group-perm in quotes, as "RWD""R". A file
 * without R is hidden and one without D a system file, which no file system here keeps; without W it
 * is read-only. */
static size_t set_attributes(struct obex_server *s, const char *path, const uint8_t *v, size_t len,
                             uint8_t *rsp, size_t cap) {
	const uint8_t *start = memchr(v, '"', len), *end = NULL;
	struct stat st;

	if (stat(path, &st))
		return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
	if (start)
		end = memchr(start + 1, '"', (size_t)(v + len - start - 1));
	if (!end || !memchr(start, 'R', (size_t)(end - start)) || !memchr(start, 'D', (size_t)(end - start)))
		return report(s, "ATTRIBUTES", path, ENOTSUP, OBEX_RSP_NOT_FOUND, rsp, cap);
	int write = memchr(start, 'W', (size_t)(end - start)) != NULL;
	/* /data keeps the mark, the card's driver has no chmod(): only what is there afterwards counts. */
	if (!(st.st_mode & S_IWUSR) != !write &&
	        (chmod(path, write ? st.st_mode | S_IWUSR : st.st_mode & ~(S_IWUSR | S_IWGRP | S_IWOTH)) ||
	         stat(path, &st) || !(st.st_mode & S_IWUSR) != !write))
		return report(s, "ATTRIBUTES", path, ENOTSUP, OBEX_RSP_NOT_FOUND, rsp, cap);
	return simple(rsp, cap, OBEX_RSP_SUCCESS);
}

static size_t do_put(struct obex_server *s, const uint8_t *req, size_t n, uint8_t *rsp, size_t cap) {
	struct req r = {0};
	char name[OBEX_PATH_MAX], path[OBEX_PATH_MAX];
	int final = req[0] & OBEX_FINAL, root;
	uint64_t avail;
	struct stat st;
	const uint8_t *v;
	size_t len;

	if (parse_headers(req, n, 3, &r) < 0) {
		end_xfer(s);
		return simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
	}
	/* A name or a parameter starts another request, also when the last file never got its final packet. */
	if (s->xfer == OBEX_XFER_PUT && !r.name && !r.params)
		return put_body(s, &r, req, n, NULL, 0, rsp, cap);
	end_xfer(s);

	if (s->cfg.read_only || (s->cfg.file_browsing && r.params))
		return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
	if ((v = find_tlv(r.params, r.params_len, TLV_OP, &len)) != NULL)
		return do_move(s, &r, v, len, rsp, cap);
	/* Without this a delete with a parameter that isn't served, or is cut short, would still delete. */
	const uint8_t *attributes = find_tlv(r.params, r.params_len, TLV_ATTR, &len);
	if (r.params && !attributes)
		return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
	if (!r.name)
		return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
	if (decode_name(s, &r, name, sizeof(name)))
		return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
	/* Nothing is created or deleted beside the partitions' folders. */
	if (s->root < 0)
		return simple(rsp, cap, final && !r.has_body ? OBEX_RSP_NOT_FOUND : OBEX_RSP_FORBIDDEN);
	if (join(path, sizeof(path), s->cwd, name))
		return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
	if (attributes)
		return set_attributes(s, path, attributes, len, rsp, cap);
	/* An object of OBEX's own, not a file. */
	if (r.type_len >= sizeof(OBEX_TYPES) - 1 && !strncasecmp((const char *)r.type, OBEX_TYPES, sizeof(OBEX_TYPES) - 1))
		return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
	if (final && !r.has_body) {
		if (r.has_length && r.length) /* the content is missing */
			return simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
		if (stat(path, &st) != 0)
			return simple(rsp, cap, OBEX_RSP_NOT_FOUND);
		if ((S_ISDIR(st.st_mode) ? rmdir(path) : unlink(path)) != 0)
			return fail(s, "DELETE", path, errno == EEXIST ? ENOTEMPTY : errno, rsp, cap);
		path_changed(path);
		return simple(rsp, cap, OBEX_RSP_SUCCESS);
	}
	int exists = stat(path, &st) == 0;
	if (exists && S_ISDIR(st.st_mode))
		return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
	/* A file its LENGTH says can't fit is refused before it is started: a partial one would
	   only take room. */
	if (r.has_length && (root = root_of(s, path)) >= 0 && root_present(s, (size_t)root, NULL, &avail) &&
	        r.length > avail)
		return report(s, "PUT", path, ENOSPC, OBEX_RSP_DATABASE_FULL, rsp, cap);
	/* An existing file stays until its replacement is complete, if both fit: LENGTH was checked
	   against the free space above. Without a LENGTH the volume may only have room for one. */
	return put_body(s, &r, req, n, path, s->cfg.file_browsing || (exists && r.has_length), rsp, cap);
}

/* --- dispatch ----------------------------------------------------------------------------------- */

size_t obex_server_request(struct obex_server *s, const uint8_t *req, size_t n, uint8_t *rsp, size_t cap) {
	if (n < 3 || obex_packet_length(req, n) != n)
		return simple(rsp, cap, OBEX_RSP_BAD_REQUEST);
	switch (req[0]) {
	case OBEX_OP_CONNECT:
		return do_connect(s, req, n, rsp, cap);
	case OBEX_OP_DISCONNECT:
		return do_disconnect(s, rsp, cap);
	case OBEX_OP_ABORT:
		end_xfer(s);
		return simple(rsp, cap, OBEX_RSP_SUCCESS);
	case OBEX_OP_SETPATH:
	case OBEX_OP_GET:
	case OBEX_OP_GET | OBEX_FINAL:
	case OBEX_OP_PUT:
	case OBEX_OP_PUT | OBEX_FINAL:
		if (!s->connected)
			return simple(rsp, cap, OBEX_RSP_FORBIDDEN);
		if (req[0] == OBEX_OP_SETPATH)
			return do_setpath(s, req, n, rsp, cap);
		if ((req[0] & 0x7F) == OBEX_OP_GET)
			return do_get(s, req, n, rsp, cap);
		return do_put(s, req, n, rsp, cap);
	default:
		end_xfer(s);
		return simple(rsp, cap, OBEX_RSP_NOT_IMPLEMENTED);
	}
}
