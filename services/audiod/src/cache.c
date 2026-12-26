/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cache.h"
#include "thread.h"

enum {
	B_EMPTY,
	B_LOADING,
	B_READY
};

struct block {
	uint8_t state;
	uint8_t slot;
	uint32_t gen;   /* the file's generation when the block was read */
	uint64_t index; /* block number in the file */
	size_t len;
	uint32_t used; /* LRU tick */
	uint8_t *data;
};

struct cfile {
	bool pause_ahead; /* After an I/O error, retry only on demand. */
	int fd;
	uint32_t gen;
	uint64_t size;
	uint64_t seq; /* the decoder's sequential position */
};

/* A block the decoder waits for is read again this often after an error, and after so long at
 * first, then twice as long each time: 700 ms, which the player's rings cover (doc/audiod.md). */
#define RETRIES  3u
#define RETRY_MS 100u

/* The read-ahead takes this many blocks with one read. The file system holds its lock for a whole
 * read, however long: behind another program's large ones a block at a time would be too little for
 * a WAV file. It also lets the card rest in between. */
#define RUN 4u

struct acache {
	pthread_mutex_t mu;
	pthread_cond_t wake;  /* to the reader */
	pthread_cond_t ready; /* to readers of blocks and to close */
	pthread_t thread;
	bool quit;
	size_t bs;
	unsigned int n;
	struct block *blk;
	uint8_t *run; /* RUN blocks, NULL: the read-ahead goes block by block */
	struct cfile f[ACACHE_FILES];
	unsigned int active;
	int io_slot; /* the slot the reader is reading, -1 */
	bool demand;
	unsigned int demand_slot;
	uint64_t demand_index;
	int demand_err;
	uint32_t tick;
	acache_hook hook;
	void *hook_arg;
	struct acache_stats st;
	atomic_uint slowest_ms;
	uint32_t waited_ms;
};

static uint32_t now_ms(void) {
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

/* Returns 0 or a negative errno. */
static int read_block(int fd, uint8_t *data, size_t want, uint64_t off) {
	size_t got = 0;

	while (got < want) {
		ssize_t r = pread(fd, data + got, want - got, (off_t)(off + got));

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return r < 0 ? -errno : -EIO;
		got += (size_t)r;
	}
	return 0;
}

static struct block *find(struct acache *c, unsigned int slot, uint64_t index) {
	for (unsigned int i = 0; i < c->n; i++) {
		struct block *b = &c->blk[i];

		if (b->state != B_EMPTY && b->slot == slot && b->index == index && b->gen == c->f[slot].gen)
			return b;
	}
	return NULL;
}

/* Blocks the read-ahead keeps: the active file's from its sequential position on. */
static unsigned int ahead_blocks(const struct acache *c) {
	return c->n > 6 ? c->n - 4 : c->n / 2 + 1;
}

static bool protected(const struct acache *c, const struct block *b) {
	const struct cfile *f = &c->f[c->active];
	uint64_t first = f->seq / c->bs;

	if (b->state == B_LOADING)
		return true;
	if (b->state == B_EMPTY || b->gen != c->f[b->slot].gen || c->f[b->slot].fd < 0)
		return false;
	return b->slot == c->active && b->index >= first && b->index < first + ahead_blocks(c);
}

static struct block *victim(struct acache *c) {
	struct block *best = NULL;

	for (unsigned int i = 0; i < c->n; i++) {
		struct block *b = &c->blk[i];

		if (b->state == B_EMPTY || b->gen != c->f[b->slot].gen || c->f[b->slot].fd < 0)
			return b;
		if (protected(c, b))
			continue;
		if (!best || (int32_t)(b->used - best->used) < 0)
			best = b;
	}
	return best;
}

/* What the reader should read next; false when nothing. Demand reads may evict anything that
 * isn't loading; read-ahead only what it doesn't protect. */
static bool next_job(struct acache *c, unsigned int *slot, uint64_t *index, unsigned int *count,
        bool *is_demand) {
	*count = 1;
	if (c->demand) {
		if (find(c, c->demand_slot, c->demand_index)) {
			c->demand = false;
		} else {
			*slot = c->demand_slot;
			*index = c->demand_index;
			*is_demand = true;
			return true;
		}
	}
	const struct cfile *f = &c->f[c->active];

	if (f->fd < 0 || f->pause_ahead)
		return false;
	uint64_t first = f->seq / c->bs, last = (f->size + c->bs - 1) / c->bs;

	uint64_t end = first + ahead_blocks(c);

	for (uint64_t i = first; i < end && i < last; i++) {
		if (find(c, c->active, i))
			continue;
		unsigned int n = 1, most = c->run && ahead_blocks(c) >= 2 * RUN ? RUN : 1;

		while (n < most && i + n < end && i + n < last && !find(c, c->active, i + n))
			n++;
		/* Wait for a full run while plenty is there, unless the file ends before it. */
		if (n < most && i + n == end && end < last && i - first >= ahead_blocks(c) / 2)
			return false;
		*slot = c->active;
		*index = i;
		*count = n;
		*is_demand = false;
		return true;
	}
	return false;
}

static void loading(struct acache *c, struct block *b, unsigned int slot, uint64_t index) {
	b->state = B_LOADING;
	b->slot = (uint8_t)slot;
	b->index = index;
	b->gen = c->f[slot].gen;
	b->len = 0;
}

static void *reader_main(void *arg) {
	struct acache *c = arg;

	unsigned int tries = 0;

	pthread_mutex_lock(&c->mu);
	while (!c->quit) {
		unsigned int slot;
		uint64_t index;
		bool is_demand;
		struct block *b[RUN];
		unsigned int count, n = 0;

		if (next_job(c, &slot, &index, &count, &is_demand))
			for (; n < count && (b[n] = victim(c)); n++)
				loading(c, b[n], slot, index + n);
		if (!n) {
			pthread_cond_wait(&c->wake, &c->mu);
			continue;
		}
		c->io_slot = (int)slot;
		int fd = c->f[slot].fd;
		uint64_t off = index * c->bs;
		size_t want = n * c->bs;
		uint8_t *data = n > 1 ? c->run : b[0]->data;

		if (off + want > c->f[slot].size)
			want = (size_t)(c->f[slot].size - off);
		pthread_mutex_unlock(&c->mu);

		if (c->hook)
			c->hook(c->hook_arg, slot, off);
		uint32_t t0 = now_ms();
		int err = read_block(fd, data, want, off);

		for (unsigned int i = 0; n > 1 && !err && i < n; i++) {
			size_t at = i * c->bs;

			memcpy(b[i]->data, data + at, want - at < c->bs ? want - at : c->bs);
		}
		uint32_t took = now_ms() - t0;

		pthread_mutex_lock(&c->mu);
		if (took > c->slowest_ms)
			c->slowest_ms = took;
		c->io_slot = -1;
		c->st.reads++;
		if (err && is_demand && tries < RETRIES && c->f[slot].fd == fd && !c->quit) {
			unsigned int ms = RETRY_MS << tries++;

			c->st.retries++;
			c->st.error = err;
			c->f[slot].pause_ahead = true;
			b[0]->state = B_EMPTY;
			pthread_cond_broadcast(&c->ready); /* drop() may wait */
			pthread_mutex_unlock(&c->mu);
			printf("audiod: read at %llu failed %d, again in %u ms\n", (unsigned long long)off, err,
			        ms);
			nanosleep(&(struct timespec){.tv_nsec = (long)ms * 1000000}, NULL);
			pthread_mutex_lock(&c->mu);
			continue;
		}
		tries = 0;
		c->f[slot].pause_ahead = err != 0;
		for (unsigned int i = 0; i < n; i++) {
			size_t at = i * c->bs;

			b[i]->state = err ? B_EMPTY : B_READY;
			b[i]->len = err ? 0 : want - at < c->bs ? want - at : c->bs;
			if (!err)
				b[i]->used = ++c->tick;
		}
		if (err) {
			c->st.error = err;
			if (is_demand && c->demand && c->demand_slot == slot && c->demand_index == index) {
				c->demand = false;
				c->demand_err = err;
			}
		}
		pthread_cond_broadcast(&c->ready);
	}
	pthread_mutex_unlock(&c->mu);
	return NULL;
}

struct acache *acache_create(size_t block_size, unsigned int blocks, int prio) {
	struct acache *c = calloc(1, sizeof(*c));

	if (!c || blocks < 2 || block_size == 0)
		goto fail;
	c->bs = block_size;
	c->n = blocks;
	c->io_slot = -1;
	c->blk = calloc(blocks, sizeof(*c->blk));
	if (!c->blk)
		goto fail;
	for (unsigned int i = 0; i < blocks; i++)
		if (!(c->blk[i].data = malloc(block_size)))
			goto fail;
	c->run = malloc(RUN * block_size);
	for (unsigned int i = 0; i < ACACHE_FILES; i++)
		c->f[i].fd = -1;
	pthread_mutex_init(&c->mu, NULL);
	pthread_cond_init(&c->wake, NULL);
	pthread_cond_init(&c->ready, NULL);
	if (audiod_thread_start(&c->thread, "audiod-read", prio, AUDIOD_STACK_READER, reader_main, c) !=
	        0) {
		pthread_mutex_destroy(&c->mu);
		pthread_cond_destroy(&c->wake);
		pthread_cond_destroy(&c->ready);
		goto fail;
	}
	return c;
fail:
	if (c && c->blk)
		for (unsigned int i = 0; i < blocks; i++)
			free(c->blk[i].data);
	if (c) {
		free(c->blk);
		free(c->run);
	}
	free(c);
	return NULL;
}

void acache_destroy(struct acache *c) {
	if (!c)
		return;
	pthread_mutex_lock(&c->mu);
	c->quit = true;
	pthread_cond_broadcast(&c->wake);
	pthread_mutex_unlock(&c->mu);
	pthread_join(c->thread, NULL);
	for (unsigned int i = 0; i < ACACHE_FILES; i++)
		if (c->f[i].fd >= 0)
			close(c->f[i].fd);
	for (unsigned int i = 0; i < c->n; i++)
		free(c->blk[i].data);
	free(c->blk);
	free(c->run);
	pthread_mutex_destroy(&c->mu);
	pthread_cond_destroy(&c->wake);
	pthread_cond_destroy(&c->ready);
	free(c);
}

void acache_set_hook(struct acache *c, acache_hook hook, void *arg) {
	pthread_mutex_lock(&c->mu);
	c->hook = hook;
	c->hook_arg = arg;
	pthread_mutex_unlock(&c->mu);
}

static ssize_t f_read(void *ctx, void *buf, size_t n) {
	struct acache_file *af = ctx;
	struct acache *c = af->c;
	uint8_t *out = buf;
	size_t done = 0;

	if (af->pos >= af->size)
		return 0;
	if (n > af->size - af->pos)
		n = (size_t)(af->size - af->pos);
	pthread_mutex_lock(&c->mu);
	struct cfile *f = &c->f[af->slot];

	if (af->pos == af->last_end) {
		uint64_t old = f->seq / c->bs;

		f->seq = af->pos + n;
		if (f->seq / c->bs != old)
			pthread_cond_signal(&c->wake);
	}
	while (done < n) {
		uint64_t at = af->pos + done, index = at / c->bs;
		struct block *b = find(c, af->slot, index);

		if (!b || b->state != B_READY) {
			uint32_t t0 = now_ms(), waited;

			c->st.misses++;
			c->demand = true;
			c->demand_slot = af->slot;
			c->demand_index = index;
			c->demand_err = 0;
			pthread_cond_signal(&c->wake);
			while (!(b = find(c, af->slot, index)) || b->state != B_READY) {
				if (c->demand_err || f->fd < 0)
					break;
				if (!c->demand) {
					/* Read, then evicted before we woke up: ask again. */
					c->demand = true;
					c->demand_slot = af->slot;
					c->demand_index = index;
					pthread_cond_signal(&c->wake);
				}
				pthread_cond_wait(&c->ready, &c->mu);
			}
			waited = now_ms() - t0;
			c->waited_ms += waited;
			if (waited > c->st.max_wait_ms)
				c->st.max_wait_ms = waited;
			if (!b || b->state != B_READY) {
				c->demand = false;
				if (done)
					break;
				pthread_mutex_unlock(&c->mu);
				return -1;
			}
		} else {
			c->st.hits++;
		}
		size_t in = (size_t)(at - index * c->bs), k = b->len > in ? b->len - in : 0;

		if (k == 0)
			break;
		if (k > n - done)
			k = n - done;
		memcpy(out + done, b->data + in, k);
		b->used = ++c->tick;
		done += k;
	}
	if (done < n && f->fd < 0) {
		pthread_mutex_unlock(&c->mu);
		return done ? (ssize_t)done : -1;
	}
	pthread_mutex_unlock(&c->mu);
	af->pos += done;
	af->last_end = af->pos;
	return (ssize_t)done;
}

static int f_seek(void *ctx, uint64_t off) {
	struct acache_file *af = ctx;

	if (off > af->size)
		return -1;
	af->pos = off;
	return 0;
}

static uint64_t f_size(void *ctx) {
	return ((struct acache_file *)ctx)->size;
}

static void drop(struct acache *c, unsigned int slot) {
	struct cfile *f = &c->f[slot];

	while (c->io_slot == (int)slot)
		pthread_cond_wait(&c->ready, &c->mu);
	if (f->fd >= 0)
		close(f->fd);
	f->fd = -1;
	f->gen++;
	f->pause_ahead = false;
	f->size = f->seq = 0;
	for (unsigned int i = 0; i < c->n; i++)
		if (c->blk[i].slot == slot && c->blk[i].state == B_READY)
			c->blk[i].state = B_EMPTY;
	pthread_cond_broadcast(&c->ready);
}

int acache_open(struct acache *c, unsigned int slot, const char *path, struct acache_file *af) {
	struct stat sb;
	int fd;

	if (slot >= ACACHE_FILES)
		return -EINVAL;
	fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	if (fstat(fd, &sb) != 0) {
		int err = -errno;

		close(fd);
		return err;
	}
	pthread_mutex_lock(&c->mu);
	drop(c, slot);
	c->f[slot].fd = fd;
	c->f[slot].size = (uint64_t)sb.st_size;
	c->f[slot].seq = 0;
	pthread_cond_signal(&c->wake);
	pthread_mutex_unlock(&c->mu);

	memset(af, 0, sizeof(*af));
	af->c = c;
	af->slot = slot;
	af->size = (uint64_t)sb.st_size;
	af->r.read = f_read;
	af->r.seek = f_seek;
	af->r.size = f_size;
	af->r.ctx = af;
	return 0;
}

void acache_close(struct acache *c, unsigned int slot) {
	if (slot >= ACACHE_FILES)
		return;
	pthread_mutex_lock(&c->mu);
	drop(c, slot);
	pthread_mutex_unlock(&c->mu);
}

void acache_set_active(struct acache *c, unsigned int slot) {
	if (slot >= ACACHE_FILES)
		return;
	pthread_mutex_lock(&c->mu);
	c->active = slot;
	pthread_cond_signal(&c->wake);
	pthread_mutex_unlock(&c->mu);
}

uint32_t acache_waited_ms(struct acache *c) {
	pthread_mutex_lock(&c->mu);
	uint32_t ms = c->waited_ms;

	pthread_mutex_unlock(&c->mu);
	return ms;
}

uint32_t acache_slowest_ms(struct acache *c) {
	/* Without the lock: the output thread asks, and the decoder may hold it below the UI. */
	return atomic_exchange(&c->slowest_ms, 0);
}

void acache_get_stats(struct acache *c, struct acache_stats *s) {
	pthread_mutex_lock(&c->mu);
	*s = c->st;
	const struct cfile *f = &c->f[c->active];
	uint64_t ahead = 0;

	if (f->fd >= 0)
		for (uint64_t i = f->seq / c->bs;; i++) {
			const struct block *b = find(c, c->active, i);

			if (!b || b->state != B_READY)
				break;
			ahead = (i * c->bs + b->len) - f->seq;
		}
	s->ahead_bytes = (uint32_t)ahead;
	pthread_mutex_unlock(&c->mu);
}
