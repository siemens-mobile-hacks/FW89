/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "safefile/safefile.h"
#include "service.h"

void mediad_config_default(struct mediad_config *cfg) {
	memset(cfg, 0, sizeof(*cfg));
	/* Regular density (EL71); the S75 passes the compact sizes. The glue takes them from
	 * the generated theme (doc/ui/tokens.json "cover"), and the background from it too. */
	cfg->thumb_sizes[MDT_THUMB] = 36;
	cfg->thumb_sizes[MDT_WIDGET] = 52;
	cfg->thumb_sizes[MDT_PLAYER] = 128;
	cfg->thumb_png_max_pixels = 256 * 256;
	cfg->thumb_jpeg_max_pixels = 1024 * 1024;
	cfg->thumb_max_input = 2u * 1024 * 1024;
	cfg->thumb_pack_budget = 4u * 1024 * 1024;
	cfg->max_tracks = 20000;
	cfg->queue_max = 5000;
}

static bool copy_dir(char *dst, size_t cap, const char *src) {
	size_t n;

	if (!src || (n = strlen(src)) == 0 || n >= cap || src[0] != '/')
		return false;
	strcpy(dst, src);
	return md_path_normalize(dst);
}

static bool index_ok(const char *tmp, void *ctx) {
	struct mdx x;
	(void)ctx;
	if (mdx_open(&x, tmp) != MDX_OK)
		return false;
	mdx_close(&x);
	return true;
}

static bool pack_ok(const char *tmp, void *ctx) {
	(void)ctx;
	return mdt_complete(tmp);
}

static bool queue_ok(const char *tmp, void *ctx) {
	(void)ctx;
	return md_queue_file_ok(tmp);
}

static bool state_ok(const char *tmp, void *ctx) {
	(void)ctx;
	return md_state_file_ok(tmp);
}

/* Finishes the renames a power cut interrupted and removes stale .tmp files (D28). */
static void recover_files(struct mediad *md) {
	safefile_recover(md->idx_path, index_ok, NULL);
	safefile_recover(md->pack_path, pack_ok, NULL);
	safefile_recover(md->queue_path, queue_ok, NULL);
	safefile_recover(md->state_path, state_ok, NULL);
}

struct mediad *mediad_create(const struct mediad_config *cfg) {
	struct mediad *md = md_calloc(1, sizeof(*md));
	struct timespec ts;

	if (!md)
		return NULL;
	md->cfg = *cfg;
	md->idx.fd = -1;
	md->thumbs.fd = -1;
	md->cur = MDX_NONE;
	for (unsigned i = 0; i < MEDIAD_MAX_ROOTS && cfg->roots[i]; i++) {
		if (copy_dir(md->roots[md->n_roots], sizeof(md->roots[0]), cfg->roots[i]))
			md->n_roots++;
	}
	if (!copy_dir(md->cache_dir, sizeof(md->cache_dir), cfg->cache_dir) ||
	        (cfg->playlist_dir &&
	                !copy_dir(md->playlist_dir, sizeof(md->playlist_dir), cfg->playlist_dir))) {
		md_free(md);
		return NULL;
	}
	md->cfg.cache_dir = md->cache_dir;
	md->cfg.playlist_dir = md->playlist_dir;
	snprintf(md->idx_path, sizeof(md->idx_path), "%s/library.idx", md->cache_dir);
	snprintf(md->pack_path, sizeof(md->pack_path), "%s/thumbs.pack", md->cache_dir);
	snprintf(md->queue_path, sizeof(md->queue_path), "%s/queue.m3u8", md->cache_dir);
	snprintf(md->state_path, sizeof(md->state_path), "%s/queue.state", md->cache_dir);
	snprintf(md->state_path2, sizeof(md->state_path2), "%s/queue.state2", md->cache_dir);
	md_writer_init(&md->state_writer, md->state_path, md->state_path2);
	memcpy(md->tc.sizes, cfg->thumb_sizes, sizeof(md->tc.sizes));
	md->tc.bg = cfg->thumb_bg;
	md->tc.png_max_pixels = cfg->thumb_png_max_pixels;
	md->tc.jpeg_max_pixels = cfg->thumb_jpeg_max_pixels;
	md->tc.max_input = cfg->thumb_max_input;
	md->rng = cfg->seed;
	if (!md->rng) {
		clock_gettime(CLOCK_REALTIME, &ts);
		md->rng = (uint32_t)ts.tv_nsec ^ (uint32_t)ts.tv_sec ^ 0xA5A5A5A5u;
	}
	mkdir(md->cache_dir, 0755);
	recover_files(md);
	if (mdx_open(&md->idx, md->idx_path) == MDX_OK)
		md->generation = md->idx.h.generation;
	/* A pack made for other sizes (another density) is dropped. */
	if (mdt_open(&md->thumbs, md->pack_path) == MDT_ERR_FORMAT ||
	        (md->thumbs.fd >= 0 && memcmp(md->thumbs.sizes, md->tc.sizes, sizeof(md->tc.sizes)))) {
		mdt_close(&md->thumbs);
		remove(md->pack_path);
		mdt_open(&md->thumbs, md->pack_path);
	}
	md_folder_init(md);
	md_queue_load(md);
	return md;
}

void mediad_destroy(struct mediad *md) {
	if (!md)
		return;
	md_scan_abort(md);
	if (md->qlen)
		mediad_save_state(md);
	md_writer_wait(&md->state_writer);
	md_folder_destroy(md);
	mdx_close(&md->idx);
	mdt_close(&md->thumbs);
	md_free(md->items);
	md_free(md->order);
	md_free(md->pl_ids);
	md_free(md);
}

void mediad_set_legacy(struct mediad *md, uint8_t legacy, bool reparse) {
	if (legacy != md->cfg.legacy)
		reparse = true;
	md->cfg.legacy = legacy;
	md->reparse = md->reparse || reparse;
}

int mediad_scan_start(struct mediad *md) {
	return md_scan_start(md);
}

void mediad_scan_abort(struct mediad *md) {
	md_scan_abort(md);
}

int mediad_scan_step(struct mediad *md, unsigned budget) {
	return md_scan_step(md, budget);
}

void mediad_scan_stats(const struct mediad *md, struct mediad_scan_stats *out) {
	*out = md->stats;
}

struct mdx *mediad_index(struct mediad *md) {
	return &md->idx;
}

struct mdt *mediad_thumbs(struct mediad *md) {
	return &md->thumbs;
}

static int pl_cb(void *ctx, const char *path) {
	struct mediad *md = ctx;
	uint32_t id;

	if (md->pl_n >= md->cfg.queue_max)
		return -1;
	if (mdx_find_path(&md->idx, path, &id) == MDX_OK)
		md->pl_ids[md->pl_n++] = id;
	return 0;
}

static bool load_playlist(struct mediad *md, uint32_t id) {
	struct mdx_playlist p;
	char path[MDX_PATH_MAX];

	if (md->pl_ids && md->pl_id == id && md->pl_gen == md->generation)
		return true;
	if (mdx_playlist(&md->idx, id, &p) != MDX_OK ||
	        mdx_string(&md->idx, p.path, path, sizeof(path)) <= 0)
		return false;
	if (!md->pl_ids) {
		md->pl_ids = md_alloc(md->cfg.queue_max * sizeof(uint32_t));
		if (!md->pl_ids)
			return false;
	}
	md->pl_n = 0;
	if (md_playlist_read(path, md->cfg.legacy, pl_cb, md) < 0) {
		md_free(md->pl_ids);
		md->pl_ids = NULL;
		md->pl_n = 0;
		return false;
	}
	md->pl_id = id;
	md->pl_gen = md->generation;
	return true;
}

/* The tracks from OFFSET on of the artist's albums; how many there are at most N. IDS may be
 * NULL to count them. */
static uint32_t artist_tracks(
        struct mediad *md, uint32_t artist, uint32_t offset, uint32_t n, uint32_t *ids) {
	uint32_t albums = mdx_view_count(&md->idx, MDX_V_ARTIST_ALBUMS, artist), got = 0;

	for (uint32_t i = 0; i < albums && got < n; i++) {
		uint32_t album, tracks;
		if (mdx_view_page(&md->idx, MDX_V_ARTIST_ALBUMS, artist, i, 1, &album) != 1)
			break;
		tracks = mdx_view_count(&md->idx, MDX_V_ALBUM_TRACKS, album);
		if (offset >= tracks) {
			offset -= tracks;
			continue;
		}
		uint32_t k = tracks - offset < n - got ? tracks - offset : n - got;
		if (ids)
			k = mdx_view_page(&md->idx, MDX_V_ALBUM_TRACKS, album, offset, k, ids + got);
		if (!k)
			break;
		got += k;
		offset = 0;
	}
	return got;
}

uint32_t mediad_view_count(struct mediad *md, uint32_t view, uint32_t parent) {
	if (view == MEDIAD_V_QUEUE)
		return md->qlen;
	if (view == MEDIAD_V_PLAYLIST_TRACKS)
		return load_playlist(md, parent) ? md->pl_n : 0;
	if (view == MEDIAD_V_ARTIST_TRACKS)
		return artist_tracks(md, parent, 0, UINT32_MAX, NULL);
	if (view >= MDX_V_COUNT)
		return 0;
	return mdx_view_count(&md->idx, (enum mdx_view)view, parent);
}

uint32_t mediad_view_page(struct mediad *md, uint32_t view, uint32_t parent, uint32_t offset,
        uint32_t n, uint32_t *ids) {
	if (view == MEDIAD_V_QUEUE || view == MEDIAD_V_PLAYLIST_TRACKS) {
		uint32_t total = mediad_view_count(md, view, parent);
		if (offset >= total)
			return 0;
		if (n > total - offset)
			n = total - offset;
		for (uint32_t i = 0; i < n; i++)
			ids[i] = view == MEDIAD_V_QUEUE ? md->items[md->order[offset + i]]
			                                : md->pl_ids[offset + i];
		return n;
	}
	if (view == MEDIAD_V_ARTIST_TRACKS)
		return artist_tracks(md, parent, offset, n, ids);
	if (view >= MDX_V_COUNT)
		return 0;
	return mdx_view_page(&md->idx, (enum mdx_view)view, parent, offset, n, ids);
}

static void fill_now(struct mediad *md, struct mediad_msg *reply) {
	struct mediad_now now;

	mediad_now(md, &now);
	reply->u.now.generation = now.generation;
	reply->u.now.track = now.track;
	reply->u.now.pos = now.pos;
	reply->u.now.len = now.len;
	reply->u.now.position_ms = now.position_ms;
	reply->u.now.state = now.state;
	reply->u.now.shuffle = now.shuffle;
	reply->u.now.repeat = now.repeat;
}

static int path_part(struct mediad *md, const struct mediad_msg *req) {
	uint32_t at = req->u.part.offset;
	size_t n = strnlen(req->u.part.text, sizeof(req->u.part.text));

	if (!at)
		md->asked[0] = '\0';
	if (strlen(md->asked) != at || at + n >= sizeof(md->asked))
		return MEDIAD_EINVAL;
	memcpy(md->asked + at, req->u.part.text, n);
	md->asked[at + n] = '\0';
	return MEDIAD_EOK;
}

void mediad_handle(struct mediad *md, const struct mediad_msg *req, struct mediad_msg *reply) {
	int r = MEDIAD_EOK;
	struct mediad_now now;

	memset(reply, 0, sizeof(*reply));
	reply->type = req->type;
	switch (req->type) {
		case MEDIAD_REQ_STATUS:
			reply->u.status.generation = md->generation;
			reply->u.status.tracks = mdx_count(&md->idx, MDX_T_TRACKS);
			reply->u.status.scanned = md->stats.audio;
			reply->u.status.scanning = md->scan != NULL;
			break;
		case MEDIAD_REQ_RESCAN:
			r = md_scan_start(md);
			break;
		case MEDIAD_REQ_COUNT:
		case MEDIAD_REQ_PAGE: {
			uint32_t view = req->u.query.view, parent = req->u.query.parent;
			uint32_t n = req->u.query.n < MEDIAD_PAGE_MAX ? req->u.query.n : MEDIAD_PAGE_MAX;
			reply->u.page.view = (uint8_t)view;
			reply->u.page.offset = req->u.query.offset;
			reply->u.page.total = mediad_view_count(md, view, parent);
			if (req->type == MEDIAD_REQ_PAGE)
				reply->u.page.n = (uint8_t)mediad_view_page(
				        md, view, parent, req->u.query.offset, n, reply->u.page.ids);
			break;
		}
		case MEDIAD_REQ_QUEUE_SET:
			r = mediad_queue_set(md, req->u.query.view, req->u.query.parent, req->u.query.offset);
			break;
		case MEDIAD_REQ_QUEUE_ADD:
			r = mediad_queue_add(md, req->u.item.id, req->u.item.flag != 0);
			break;
		case MEDIAD_REQ_QUEUE_ADD_VIEW:
			r = mediad_queue_add_view(
			        md, req->u.query.view, req->u.query.parent, req->u.query.n != 0);
			break;
		case MEDIAD_REQ_QUEUE_REMOVE:
			r = mediad_queue_remove(md, req->u.item.id);
			break;
		case MEDIAD_REQ_QUEUE_CLEAR:
			r = mediad_queue_clear(md);
			break;
		case MEDIAD_REQ_QUEUE_JUMP:
			r = mediad_queue_jump(md, req->u.item.id);
			break;
		case MEDIAD_REQ_NEXT:
			r = mediad_next(md);
			break;
		case MEDIAD_REQ_PREV:
			r = mediad_prev(md);
			break;
		case MEDIAD_REQ_SHUFFLE:
			mediad_set_shuffle(md, req->u.item.flag != 0);
			break;
		case MEDIAD_REQ_REPEAT:
			if (req->u.item.flag > MEDIAD_REPEAT_ALL)
				r = MEDIAD_EINVAL;
			else
				mediad_set_repeat(md, (enum mediad_repeat)req->u.item.flag);
			break;
		case MEDIAD_REQ_NOW:
			fill_now(md, reply);
			break;
		case MEDIAD_REQ_PATH:
			r = path_part(md, req);
			break;
		case MEDIAD_REQ_PLAY_FILE:
			/* Another client's parts may have come between. */
			r = req->u.item.id == mdx_path_hash(md->asked, MDX_HASH_INIT)
			            ? mediad_play_file(md, md->asked)
			            : MEDIAD_EBUSY;
			if (r == MEDIAD_EOK)
				fill_now(md, reply);
			break;
		case MEDIAD_REQ_PLAY:
			mediad_now(md, &now);
			/* The scan may bring the held queue's songs back: not another queue meanwhile. */
			r = now.track != MDX_NONE        ? mediad_resume(md)
			    : md->queue_held && md->scan ? MEDIAD_EBUSY
			                                 : MEDIAD_ERANGE;
			break;
		case MEDIAD_REQ_QUEUE_SAVE: {
			char name[MEDIAD_NAME_MAX];
			if (!memchr(req->u.name, '\0', sizeof(req->u.name))) {
				r = MEDIAD_EINVAL;
				break;
			}
			memcpy(name, req->u.name, sizeof(name));
			r = mediad_queue_save(md, name);
			break;
		}
		default:
			r = MEDIAD_EINVAL;
			break;
	}
	reply->status = (int16_t)r;
}
