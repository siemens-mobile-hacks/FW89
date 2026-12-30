/* SPDX-License-Identifier: MIT */
#include "inbox.h"
#include <bluetooth/service.h>
#include <obex/packet.h>
#include <storaged/storaged.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/vfs.h>
#else
#include <sys/statfs.h>
#endif

#ifndef INBOX_CARD
#define INBOX_CARD "/card"
#define INBOX_PHONE "/data"
#endif

enum { NAME_BYTES = 120, KEEP_FREE = 64 << 10, CHECK_EVERY = 32 << 10 };

/* The worker remembers interrupted transfers across a card pull, without allocating
 * more memory if cards are swapped repeatedly or a damaged volume refuses unlinks. */
#define PART_SUFFIX "/.fw89-receiving-%u.part"
enum { MAX_DISCARDED = 8 };
static struct partial {
	uint32_t card_id;
	unsigned number;
} discarded[MAX_DISCARDED];
static unsigned n_discarded, part_number;

struct inbox {
	int fd;
	bool named, failed;
	bool cancelled; /* by the user: until the peer's session ends */
	uint32_t length, got, checked;
	char name[NAME_BYTES + 1];
	char dir[32], path[NAME_BYTES + 48];
	struct partial part;
	char staging[64];
	bool on_card;
	uint32_t generation;
};

struct inbox *inbox_open(void) {
	struct inbox *b = calloc(1, sizeof(*b));
	if (b)
		b->fd = -1;
	bt_inbox_cancelled(); /* one that came too late for the last file */
	return b;
}

/* A pulled card may still have a directory entry for a failed transfer. Retry only the
 * paths this worker created, on the card they belong to, before receiving another file. */
static void reap_partials(const struct storaged_card *card) {
	for (unsigned i = 0; i < n_discarded;) {
		if (discarded[i].card_id == card->id) {
			char path[64];
			snprintf(path, sizeof(path), INBOX_CARD "/Bluetooth" PART_SUFFIX,
			        discarded[i].number);
			if (!unlink(path) || errno == ENOENT) {
				discarded[i] = discarded[--n_discarded];
				continue;
			}
		}
		i++;
	}
}

static bool same_mount(const struct inbox *b) {
	if (!b->on_card)
		return true;
	struct storaged_card card;
	storaged_get(&card);
	return card.state == STORAGED_MOUNTED && card.generation == b->generation &&
	       card.id == b->part.card_id;
}

static void discard_part(struct inbox *b) {
	if (b->fd >= 0) {
		close(b->fd);
		b->fd = -1;
	}
	if (same_mount(b) && (!unlink(b->staging) || errno == ENOENT))
		return;
	if (b->on_card) {
		if (n_discarded == MAX_DISCARDED) {
			--n_discarded;
			memmove(discarded, discarded + 1, n_discarded * sizeof(*discarded));
		}
		discarded[n_discarded++] = b->part;
	}
}

/* A file that never started is told of only if the phone couldn't take it. */
static void drop(struct inbox *b, int why) {
	bool begun = b->fd >= 0;
	if (begun)
		discard_part(b);
	if (begun || why == BT_INBOX_NO_SPACE || why == BT_INBOX_UNSAVED)
		bt_inbox_end(b->name, why);
	b->named = b->failed = false;
	b->length = b->got = b->checked = 0;
	b->name[0] = 0;
}

/* The peer's session ended, or it starts one. */
static void session(struct inbox *b, int why) {
	drop(b, bt_inbox_cancelled() ? BT_INBOX_CANCELLED : why);
	b->cancelled = false;
}

void inbox_reset(struct inbox *b) {
	session(b, BT_INBOX_LOST);
}

void inbox_poll(struct inbox *b) {
	if (!bt_inbox_cancelled())
		return;
	drop(b, BT_INBOX_CANCELLED);
	b->cancelled = true;
}

void inbox_close(struct inbox *b) {
	if (b)
		session(b, BT_INBOX_LOST);
	free(b);
}

/* What the peer calls the file, as a name a FAT card takes, its end kept when it is too long. */
static void set_name(struct inbox *b, const uint8_t *utf16, size_t n) {
	char all[1024];
	if (obex_utf16_to_utf8(utf16, n, all, sizeof(all)) < 0)
		all[0] = 0;
	const char *s = all;
	for (const char *p = all; *p; p++)
		if (*p == '/' || *p == '\\')
			s = p + 1;
	while (*s == ' ' || *s == '.')
		s++;
	size_t len = strlen(s);
	while (len && (s[len - 1] == ' ' || s[len - 1] == '.'))
		len--;
	const char *dot = strrchr(s, '.');
	size_t ext = dot && dot < s + len && (size_t)(s + len - dot) <= 12 ? (size_t)(s + len - dot) : 0;
	size_t base = len - ext;
	if (base + ext > NAME_BYTES) {
		base = NAME_BYTES - ext;
		while (base && ((unsigned char)s[base] & 0xc0) == 0x80)
			base--;
	}
	snprintf(b->name, sizeof(b->name), "%.*s%.*s", (int)base, s, (int)ext, s + len - ext);
	for (char *p = b->name; *p; p++)
		if ((unsigned char)*p < ' ' || *p == 127 || strchr(":*?\"<>|", *p))
			*p = '_';
	if (!b->name[0])
		strcpy(b->name, "file");
	b->named = true;
}

/* b->path: b->name in b->dir, with " (2)" and so on before the extension when it is taken. */
static int free_path(struct inbox *b) {
	const char *dot = strrchr(b->name, '.');
	int base = dot && dot != b->name ? (int)(dot - b->name) : (int)strlen(b->name);
	struct stat st;
	snprintf(b->path, sizeof(b->path), "%s/%s", b->dir, b->name);
	for (unsigned i = 2; !stat(b->path, &st); i++) {
		if (i == 1000)
			return -EEXIST;
		snprintf(b->path, sizeof(b->path), "%s/%.*s (%u)%s", b->dir, base, b->name, i, b->name + base);
	}
	return 0;
}

/* Starts the file on ROOT: 0, or the answer that refuses it. */
static uint8_t start_on(struct inbox *b, const char *root, bool on_card) {
	struct storaged_card card = {0};
	if (on_card) {
		storaged_get(&card);
		if (card.state != STORAGED_MOUNTED)
			return OBEX_RSP_UNAVAILABLE;
		reap_partials(&card);
	}
	struct statfs st;
	if (statfs(root, &st) || !st.f_blocks)
		return OBEX_RSP_UNAVAILABLE;
	if ((uint64_t)st.f_bavail * st.f_bsize < (uint64_t)b->length + KEEP_FREE)
		return OBEX_RSP_DATABASE_FULL;
	snprintf(b->dir, sizeof(b->dir), "%s/Bluetooth", root);
	if (mkdir(b->dir, 0755) && errno != EEXIST)
		return OBEX_RSP_UNAVAILABLE;
	/* A received name cannot begin with a dot. Each part still needs exclusive creation:
	 * another application may have used the name, or a previous boot may have left it. */
	for (unsigned i = 0; i < 1000; i++) {
		snprintf(b->staging, sizeof(b->staging), "%s" PART_SUFFIX, b->dir, ++part_number);
		b->fd = open(b->staging, O_WRONLY | O_CREAT | O_EXCL, 0644);
		if (b->fd >= 0 || errno != EEXIST)
			break;
	}
	if (b->fd < 0)
		return OBEX_RSP_UNAVAILABLE;
	b->part = (struct partial){card.id, part_number};
	b->generation = card.generation;
	b->on_card = on_card;
	if (free_path(b)) {
		discard_part(b);
		return OBEX_RSP_CONFLICT;
	}
	bt_inbox_start(b->name, b->length);
	return 0;
}

static uint8_t start(struct inbox *b) {
	if (!b->named)
		strcpy(b->name, "file");
	uint8_t rsp = start_on(b, INBOX_CARD, true);
	return rsp ? start_on(b, INBOX_PHONE, false) : 0;
}

static uint8_t body(struct inbox *b, const uint8_t *p, size_t n) {
	uint8_t rsp = b->fd < 0 ? start(b) : 0;
	if (rsp)
		return rsp;
	/* A peer needn't say how long the file is, or be right about it. */
	if (b->got + n - b->checked >= CHECK_EVERY) {
		struct statfs st;
		if (fstatfs(b->fd, &st) || (uint64_t)st.f_bavail * st.f_bsize < KEEP_FREE + n)
			return OBEX_RSP_DATABASE_FULL;
		b->checked = b->got;
	}
	while (n) {
		ssize_t w = write(b->fd, p, n);
		if (w <= 0)
			return w < 0 && errno == ENOSPC ? OBEX_RSP_DATABASE_FULL : OBEX_RSP_INTERNAL;
		p += w;
		n -= (size_t)w;
		b->got += (uint32_t)w;
	}
	bt_inbox_got(b->got);
	return 0;
}

static uint8_t finish(struct inbox *b) {
	int rc = fsync(b->fd);
	rc |= close(b->fd);
	b->fd = -1;
	/* The name may have been taken since: look again. */
	if (rc || !same_mount(b) || free_path(b) || rename(b->staging, b->path)) {
		discard_part(b);
		return OBEX_RSP_INTERNAL;
	}
	printf("bluetooth: received %u bytes\n", (unsigned)b->got);
	bt_inbox_end(b->path, 0);
	return 0;
}

static int why(uint8_t rsp) {
	switch (rsp) {
		case OBEX_RSP_DATABASE_FULL:
			return BT_INBOX_NO_SPACE;
		case OBEX_RSP_INTERNAL:
		case OBEX_RSP_UNAVAILABLE:
		case OBEX_RSP_CONFLICT:
			return BT_INBOX_UNSAVED;
		default:
			return BT_INBOX_LOST;
	}
}

static uint8_t put(struct inbox *b, const uint8_t *in, size_t len) {
	size_t at = 3;
	struct obex_hdr h;
	int rc;
	uint8_t rsp = 0;
	bool final = in[0] & OBEX_FINAL, content = false;
	while (!rsp && (rc = obex_hdr_next(in, len, &at, &h)) > 0) {
		if (h.id == OBEX_HDR_NAME && b->fd < 0)
			set_name(b, h.data, h.len);
		else if (h.id == OBEX_HDR_LENGTH && b->fd < 0)
			b->length = h.value;
		else if (h.id == OBEX_HDR_BODY || h.id == OBEX_HDR_END_BODY) {
			content = true;
			rsp = body(b, h.data, h.len);
		}
	}
	if (!rsp && rc < 0)
		rsp = OBEX_RSP_BAD_REQUEST;
	/* Without a body it would delete the file it names. */
	if (!rsp && final && !content && b->fd < 0)
		rsp = OBEX_RSP_FORBIDDEN;
	if (!rsp && final)
		rsp = finish(b);
	if (!rsp && !final)
		return OBEX_RSP_CONTINUE;
	if (rsp)
		printf("bluetooth: file refused, %s\n", obex_rsp_name(rsp));
	drop(b, why(rsp));
	/* A sender may put several packets of a refused file before it looks: refuse those too. */
	b->failed = rsp && !final;
	return rsp ? rsp : OBEX_RSP_SUCCESS;
}

static bool has_name(const uint8_t *in, size_t len) {
	size_t at = 3;
	struct obex_hdr h;
	while (obex_hdr_next(in, len, &at, &h) > 0)
		if (h.id == OBEX_HDR_NAME)
			return true;
	return false;
}

size_t inbox_request(struct inbox *b, const uint8_t *in, size_t len, uint8_t *out,
                     unsigned max_packet) {
	uint8_t rsp;
	size_t n = 3;
	switch (in[0]) {
		case OBEX_OP_CONNECT:
			session(b, BT_INBOX_LOST);
			rsp = len < 7 ? OBEX_RSP_BAD_REQUEST : OBEX_RSP_SUCCESS;
			out[3] = 0x10;
			out[4] = 0;
			out[5] = max_packet >> 8;
			out[6] = max_packet;
			n = 7;
			break;
		case OBEX_OP_DISCONNECT:
			session(b, BT_INBOX_ABORTED);
			rsp = OBEX_RSP_SUCCESS;
			break;
		case OBEX_OP_ABORT:
			drop(b, BT_INBOX_ABORTED);
			rsp = OBEX_RSP_SUCCESS;
			break;
		case OBEX_OP_PUT:
		case OBEX_OP_PUT | OBEX_FINAL:
			inbox_poll(b);
			if (b->cancelled) {
				rsp = OBEX_RSP_FORBIDDEN;
				break;
			}
			/* A name starts another file, also when the last one was refused or never got its final
			 * packet. */
			if (has_name(in, len))
				drop(b, BT_INBOX_LOST);
			if (b->failed) {
				rsp = OBEX_RSP_FORBIDDEN;
				b->failed = !(in[0] & OBEX_FINAL);
			} else {
				rsp = put(b, in, len);
			}
			break;
		case OBEX_OP_GET:
		case OBEX_OP_GET | OBEX_FINAL:
			rsp = OBEX_RSP_NOT_FOUND; /* no business card */
			break;
		default:
			rsp = OBEX_RSP_NOT_IMPLEMENTED;
			break;
	}
	out[0] = rsp;
	out[1] = 0;
	out[2] = n;
	return n;
}
