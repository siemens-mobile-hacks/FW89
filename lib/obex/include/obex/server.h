/* SPDX-License-Identifier: MIT */
/*
 * The Siemens FlexMem OBEX server (doc/obex.md): one session's requests in, its responses out,
 * over POSIX files. The phone's folders appear as top-level folders of a virtual root, as the
 * stock firmware shows its partitions ("Data", "Cache", "Config", "MMCard").
 *
 * Everything here answers what the stock EL71 and S75 firmware answer, measured in the emulator
 * (doc/obex.md, "Measured on the stock firmware"); where FW89 differs on purpose, doc/obex.md says
 * so. A request that is malformed, truncated or out of order gets an error response; nothing a
 * client sends makes the server read or write outside its buffers.
 */
#ifndef FW89_OBEX_SERVER_H
#define FW89_OBEX_SERVER_H

#include <dirent.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define OBEX_PATH_MAX 512

struct obex_root {
	const char *name;        /* the folder in the root, e.g. "Data" */
	const char *path;        /* where it is mounted, e.g. "/data" */
	const char *group_perm;  /* the root folder's group-perm: "W", or "RW" for a memory card */
	const char *file_group;  /* the group-perm of the files in it: "", or "R" on a memory card */
};

struct obex_server_ops {
	void *ctx;
	/* The bytes a root's volume holds and has free, as the stock firmware reckons them; -1 when
	   nothing is mounted there (the folder is then not listed). */
	int (*space)(void *ctx, const char *path, uint64_t *total, uint64_t *avail);
	/* Optional: a request failed on the file system and was answered rsp. op is "GET", "LIST",
	   "PUT", "DELETE", "MKDIR", "SETPATH", "MOVE" or "COPY", path the file system's path, err
	   the errno (0 when none says why). */
	void (*failed)(void *ctx, const char *op, const char *path, int err, uint8_t rsp);
	/* Optional: the local time of a file's st_mtime, for the listings' times. */
	time_t (*local_time)(time_t utc);
};

struct obex_server_config {
	const struct obex_root *roots; /* the first is what the partition-less queries ask about */
	size_t nroots;
	uint16_t max_packet;      /* offered in CONNECT, at least OBEX_MIN_PACKET */
	uint16_t body_chunk;      /* bytes of a file or listing per GET response, at most */
	size_t listing_max;       /* the listing's buffer; a longer listing goes out in parts of it */
	struct obex_server_ops ops;
	int file_browsing; /* Only FBS. Reserve upload paths and disable FlexMem extensions. */
	int read_only;
};

enum obex_xfer {
	OBEX_XFER_NONE,
	OBEX_XFER_GET_FILE,
	OBEX_XFER_GET_LISTING,
	OBEX_XFER_PUT,
};

struct obex_server {
	struct obex_server_config cfg;
	int connected;
	int browsing;         /* connected to the folder browsing target */
	uint32_t sessions;    /* CONNECTs not yet disconnected, which the connection id counts */
	uint16_t peer_max;    /* the packet size both sides take */
	int root;             /* -1 in the virtual root, else the index of the root the cwd is in */
	char cwd[OBEX_PATH_MAX];
	enum obex_xfer xfer;
	int fd;
	char path[OBEX_PATH_MAX]; /* the file of a GET or PUT in progress, the folder of a listing */
	uint32_t remaining;   /* GET of a file: bytes still to send */
	uint64_t put_bytes;
	uint32_t put_length;
	int put_has_length;
	char temporary[OBEX_PATH_MAX];
	char *listing;
	size_t listing_len, listing_off, listing_cap;
	DIR *dir; /* a listing with entries still to read, of the folder path */
	int listing_root;
};

void obex_server_init(struct obex_server *s, const struct obex_server_config *cfg);
/* Ends any transfer and goes back to the root; the session count stays (as on the stock firmware
   when the link drops without a DISCONNECT). */
void obex_server_reset(struct obex_server *s);
void obex_server_free(struct obex_server *s);

/* One whole request packet (n is its length) to its response in rsp (at most cap bytes, which
   must be at least OBEX_MIN_PACKET). Returns the response's length; never 0. */
size_t obex_server_request(struct obex_server *s, const uint8_t *req, size_t n, uint8_t *rsp,
                           size_t cap);

/* The response to a file system error err (doc/obex.md, "Errors map"); 0 is Internal Server
   Error. writing: err came from writing a file, where ENOMEM is the volume's room running out
   (the sieffs glue reports an MTD without room as ENOMEM) and so Database Full. */
uint8_t obex_errno_rsp(int err, int writing);

#endif
