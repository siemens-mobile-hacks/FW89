/* SPDX-License-Identifier: MIT */
/*
 * The zips of packages (.pkg89, store.c): in memory, or in a file, of which only the central
 * directory is kept and each member is read as it is asked for. What a member gives has passed its
 * CRC-32, which runs along with the reading.
 */
#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define PKG_MAX        (8u << 20)
#define PKG_RAM_RESERVE (512u << 10) /* leave free for the system, TLS and UI */
#define PKG_MEMBER_MAX 95 /* bytes of a name in a .pkg89, as fw89pkg.py has it */

struct zip_preview *zip_preview_begin(uint32_t budget);
void zip_preview_free(struct zip_preview *p);
int zip_preview_write(struct zip_preview *p, const uint8_t *data, uint32_t size, uint32_t have);

struct zip {
	const struct zip_preview *preview;
	const uint8_t *mem; /* the zip, or NULL: LEN bytes at BASE of the file FD */
	int fd;
	uint32_t base, len;
	uint8_t *dir; /* from the central directory on; not freed for one in memory */
	uint32_t dir_at, count;
	atomic_uint *read; /* counts the bytes read from the file, or NULL */
};

/* A central directory entry: its name, and where its bytes are. */
struct zip_member {
	char name[PKG_MEMBER_MAX + 1];
	uint32_t method, crc, at, csize, usize;
};

/* A member's bytes: MEM is to be freed, or NULL (they lie in the zip in memory). */
struct zip_data {
	const uint8_t *data;
	uint8_t *mem;
};

static inline uint32_t rd16(const uint8_t *p) {
	return p[0] | (uint32_t)p[1] << 8;
}

static inline uint32_t rd32(const uint8_t *p) {
	return rd16(p) | rd16(p + 2) << 16;
}

/* Up to LEN bytes of the file at offset OFF into BUF: how many, or -1. */
ssize_t zip_file_at(int fd, uint32_t off, void *buf, size_t len);

bool zip_open(struct zip *z, const uint8_t *mem, size_t len);
/* 0, or a negative errno; zip_close closes FD, also after an error. The zips fw89pkg.py makes have
 * no comment at the end. */
int zip_open_file(struct zip *z, int fd, uint32_t base, uint32_t len);
void zip_close(struct zip *z);

/* The member at *CD (from the directory's start), which moves to the next one. */
int zip_next(const struct zip *z, uint32_t *cd, struct zip_member *m);
/* The bytes of member M, m->usize of them. -EBADMSG: damaged. */
int zip_read(const struct zip *z, const struct zip_member *m, struct zip_data *out);
/* Every member, count of them in the directory's order: zip_free_all. After an error nothing is
 * kept, and BAD is the damaged member's name ("" for another error). */
int zip_read_all(const struct zip *z, struct zip_data **out, char bad[PKG_MEMBER_MAX + 1]);
/* The same check without keeping any of it. */
int zip_check_all(const struct zip *z, char bad[PKG_MEMBER_MAX + 1]);
void zip_free_all(const struct zip *z, struct zip_data *all);

/* Before a flash install from RAM, check workspace for expansion and linking.
 * A collection only needs room for one package at a time. */
int zip_check_room(const struct zip *z, size_t available, size_t largest);
bool zip_is_package(const char *name);
