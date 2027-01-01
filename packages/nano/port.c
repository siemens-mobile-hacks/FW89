/* SPDX-License-Identifier: MIT */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include "port.h"
#include <fw89/fs.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The SDK exports the double precision forms. */
float acosf(float x) {
	return acos(x);
}
float tanf(float x) {
	return tan(x);
}
double cbrt(double x) {
	return x < 0 ? -pow(-x, 1.0 / 3) : pow(x, 1.0 / 3);
}
double fmin(double a, double b) {
	return -fmax(-a, -b);
}
float fminf(float a, float b) {
	return fmin(a, b);
}
float fmaxf(float a, float b) {
	return fmax(a, b);
}
int chmod(const char *path, mode_t mode) {
	(void)path;
	(void)mode;
	return -1;
}

nj_u4 nano_ms(void *arg) {
	(void)arg;
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000u + t.tv_nsec / 1000000;
}
static int wall_time(void *arg, nj_datetime *out) {
	(void)arg;
	struct timespec t;
	struct tm tm;
	clock_gettime(CLOCK_REALTIME, &t);
	if (!localtime_r(&t.tv_sec, &tm))
		return 0;
	*out = (nj_datetime){tm.tm_year + 1900, tm.tm_mon, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
	        t.tv_nsec / 1000000, tm.tm_wday, 0};
	return 1;
}
static int display(void *arg, int *w, int *h, int *stride, void **pixels) {
	struct game *g = arg;
	*w = g->width;
	*h = g->height;
	*stride = *w * 2;
	*pixels = g->pixels;
	return NJ_PIXFMT_RGB565;
}
static void present(void *arg, int x, int y, int w, int h) {
	struct game *g = arg;
	(void)x;
	(void)y;
	(void)w;
	(void)h;
	pthread_mutex_lock(&g->mutex);
	if (g->width == g->screen_w && g->height == g->screen_h)
		memcpy(g->frame, g->pixels, g->width * g->height * 2);
	else {
		int dw = g->screen_w, dh = dw * g->height / g->width;
		if (dh > g->screen_h) {
			dh = g->screen_h;
			dw = dh * g->width / g->height;
		}
		uint16_t *dst = g->frame + (g->screen_h - dh) / 2 * g->screen_w + (g->screen_w - dw) / 2;
		unsigned step = (g->width << 16) / dw;
		for (int row = 0; row < dh; row++, dst += g->screen_w) {
			const uint16_t *src = g->pixels + (row * g->height / dh) * g->width;
			for (int col = 0; col < dw; col++)
				dst[col] = src[col * step >> 16];
		}
	}
	g->dirty = true;
	pthread_mutex_unlock(&g->mutex);
}
static void vibrate(void *arg, int ms) {
	struct game *g = arg;
	pthread_mutex_lock(&g->mutex);
	g->vibration = ms;
	pthread_mutex_unlock(&g->mutex);
}
static int poll_key(void *arg, nj_event *ev) {
	struct game *g = arg;
	pthread_mutex_lock(&g->mutex);
	int pending = g->head != g->tail;
	if (pending)
		*ev = g->keys[g->tail++ % 32];
	pthread_mutex_unlock(&g->mutex);
	return pending;
}
static void *allocate(void *arg, nj_size n) {
	(void)arg;
	void *p = NULL;
	return posix_memalign(&p, NJ_OBJ_ALIGN, n) ? NULL : p;
}
static void release(void *arg, void *p) {
	(void)arg;
	free(p);
}
static void log_line(void *arg, int level, const char *msg) {
	(void)arg;
	(void)level;
	printf("nano: %s\n", msg);
}
static bool stopped(struct game *g) {
	pthread_mutex_lock(&g->mutex);
	bool stop = g->stop;
	pthread_mutex_unlock(&g->mutex);
	return stop;
}
static void delay(void *arg, nj_u4 ms) {
	while (ms > 20 && !stopped(arg)) {
		usleep(20000);
		ms -= 20;
	}
	if (ms <= 20)
		usleep(ms * 1000);
}
static int pump(nj_vm *vm, void *arg) {
	if (stopped(arg))
		return 1;
	nj_midp_frame(vm);
	return 0;
}
static void *read_blob(const char *path, nj_u4 *size) {
	struct stat st;
	if (stat(path, &st) || st.st_size <= 0 || st.st_size > 8 * 1024 * 1024)
		return NULL;
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	*size = st.st_size;
	void *data = malloc(*size);
	if (data && fread(data, 1, *size, f) != *size) {
		free(data);
		data = NULL;
	}
	fclose(f);
	return data;
}
/* A snapshot is .tmp while Nano writes it and .new once it is whole, until it has the old one's
   place. Finishes what a power cut left. */
static bool finish_state(const char *path) {
	char tmp[112], whole[112];
	struct stat st;
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	snprintf(whole, sizeof(whole), "%s.new", path);
	unlink(tmp);
	return stat(whole, &st) || ((!unlink(path) || errno == ENOENT) && !rename(whole, path));
}
/* Written by Nano itself: in one piece it would need the heap's size in memory once more. */
static int save_state(nj_vm *vm, const char *path) {
	char tmp[112], whole[112];
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	snprintf(whole, sizeof(whole), "%s.new", path);
	if (!nj_vm_can_save(vm) || !finish_state(path))
		return NJ_ERR;
	if (nj_vm_save_file(vm, tmp) != NJ_OK || rename(tmp, whole)) {
		unlink(tmp);
		return NJ_ERR;
	}
	return finish_state(path) ? NJ_OK : NJ_ERR;
}
static int load_state(nj_vm *vm, const char *path) {
	finish_state(path);
	return nj_vm_load_file(vm, path);
}
/* A power cut leaves at most one save unfinished. Finished here, the game can list and delete its
 * store. */
static void finish_save(const char *root) {
	char path[sizeof(((struct game *)0)->root) + NAME_MAX + 2] = "";
	const struct dirent *e;
	DIR *dir = opendir(root);
	while (dir && !*path && (e = readdir(dir))) {
		size_t n = strlen(e->d_name);
		if (n > 4 && !strcmp(e->d_name + n - 4, ".~fw"))
			snprintf(path, sizeof(path), "%s/%.*s", root, (int)n - 4, e->d_name);
	}
	if (dir)
		closedir(dir);
	int fd = *path ? fw89_file_open_read(path) : -1;
	if (fd >= 0)
		close(fd);
}
/* Nano before 0.6.5 kept its games in /data/nano. */
static void adopt_games(void) {
	char old[48], now[96];
	const struct dirent *e;
	bool moved = true;
	while (moved) {
		moved = false;
		DIR *dir = opendir("/data/nano");
		while (dir && !moved && (e = readdir(dir)))
			if (strlen(e->d_name) == 8) {
				snprintf(old, sizeof(old), "/data/nano/%.8s", e->d_name);
				moved = !fw89_app_get_path(e->d_name, now, sizeof(now)) && !rename(old, now);
			}
		if (dir)
			closedir(dir);
	}
	rmdir("/data/nano");
}

/* Nano before 0.6.6 kept the snapshot and the files a game writes itself among its savegames. */
static void move_large(const char *home, unsigned hash) {
	char old[88], now[80];
	snprintf(old, sizeof(old), "%s/%08x/files", home, hash);
	snprintf(now, sizeof(now), "%s/files-%08x", home, hash);
	if (rmdir(old)) { /* not empty */
		rmdir(now);
		rename(old, now);
	}
	snprintf(old, sizeof(old), "%s/%08x/state", home, hash);
	snprintf(now, sizeof(now), "%s/state-%08x", home, hash);
	finish_state(now);
	rename(old, now);
	/* Beside a snapshot the new one was never whole. */
	strcat(old, ".new");
	if (rename(old, now) && errno == EEXIST)
		unlink(old);
}

enum {
	GONE,
	STAYS
};

/* One savegame from the card to the phone, whole before the card's goes. The newer of two stays. An
   older one on the card is set aside there: once the phone's clock is wrong, it could pass for the
   newer. GONE or STAYS for the card's, or -errno. */
static int fetch_save(const char *from, const char *to) {
	struct stat card, phone;
	bool there = !stat(to, &phone);
	if ((!there && errno != ENOENT) || stat(from, &card))
		return -errno;
	if (there && phone.st_mtime >= card.st_mtime) {
		char aside[sizeof(((struct game *)0)->root) + NAME_MAX + 6];
		snprintf(aside, sizeof(aside), "%s.old", from);
		return rename(from, aside) ? STAYS : GONE;
	}
	enum {
		PIECE = 4096
	};
	fw89_file_update *update;
	char *data = malloc(PIECE);
	int fd = data ? open(from, O_RDONLY) : -1;
	int err = fd < 0 ? -errno : fw89_file_update_begin(to, &update);
	if (!err) {
		ssize_t n;
		while ((n = read(fd, data, PIECE)) > 0 && !(err = fw89_file_update_write(update, data, n)))
			;
		if (n < 0)
			err = -errno;
		if (err)
			fw89_file_update_cancel(update);
		else
			err = fw89_file_update_commit(update);
	}
	if (fd >= 0)
		close(fd);
	free(data);
	return err ? err : unlink(from) ? STAYS : GONE;
}

/* Not what is set aside, nor a snapshot that couldn't be moved: it can take 4 MiB. */
static bool is_save(const struct dirent *e) {
	size_t n = strlen(e->d_name);
	return e->d_type == DT_REG && (n < 5 || strcmp(e->d_name + n - 4, ".old")) &&
	       strcmp(e->d_name, "state") && strcmp(e->d_name, "state.new");
}

/* Nano 0.6.5 kept the savegames on a memory card too. 0, or -errno if one can't come to the phone:
   the game would begin anew, and its next save would pass for the newer. */
static int fetch_saves(const char *root, const char *card) {
	char from[sizeof(((struct game *)0)->root) + NAME_MAX + 2], to[sizeof(from)];
	for (int stay = 0;;) {
		const struct dirent *e;
		DIR *dir = opendir(card);
		int skip = stay;
		*from = 0;
		while (dir && !*from && (e = readdir(dir))) {
			if (!is_save(e) || skip-- > 0)
				continue;
			snprintf(from, sizeof(from), "%s/%s", card, e->d_name);
			snprintf(to, sizeof(to), "%s/%s", root, e->d_name);
		}
		if (dir)
			closedir(dir);
		if (!*from) {
			rmdir(card);
			return 0;
		}
		int ret = fetch_save(from, to);
		if (ret < 0)
			return ret;
		stay += ret == STAYS;
	}
}

/* Savegames stay in the phone. The snapshot and what a game writes itself go to the card, under
   names whose first part is the game's own, by which FW89 chooses the drive. NULL, or what went
   wrong. */
static const char *game_folders(
        struct game *g, unsigned hash, char *files, char *state, size_t len) {
	static const char failed[] = "Cannot open the game's folder";
	char name[24], phone[48], card[48], old[sizeof(g->root)];
	adopt_games();
	snprintf(name, sizeof(name), "%08x/", hash);
	if (fw89_app_get_path(name, g->root, sizeof(g->root)) ||
	        fw89_app_get_path("", phone, sizeof(phone)))
		return failed;
	finish_save(g->root);
	move_large(phone, hash);
	if (!fw89_app_get_large_path("", card, sizeof(card)) && strcmp(card, phone)) {
		move_large(card, hash);
		snprintf(old, sizeof(old), "%s/%08x", card, hash);
		int err = fetch_saves(g->root, old);
		if (err)
			return err == -ENOSPC ? "No room for the saved games. Free some space in the phone."
			                      : "Cannot move the saved games to the phone";
	}
	snprintf(name, sizeof(name), "files-%08x/", hash);
	if (fw89_app_get_large_path(name, files, len))
		return failed;
	snprintf(name, sizeof(name), "state-%08x", hash);
	return fw89_app_get_large_path(name, state, len) ? failed : NULL;
}
static const char closed[] = "MIDlet closed";
static const char *run(struct game *g) {
	nj_u4 size = 0, jad_size = 0;
	void *jar = read_blob(g->path, &size);
	if (!jar)
		return "Cannot read JAR";
	unsigned hash = 2166136261u;
	for (unsigned i = 0; i < size; i++)
		hash = (hash ^ ((unsigned char *)jar)[i]) * 16777619u;
	char files[96], state[96], codes[96], jad_path[sizeof(g->path)];
	const char *error = game_folders(g, hash, files, state, sizeof(files));
	if (error) {
		free(jar);
		return error;
	}
	snprintf(codes, sizeof(codes), "%s/cheats.txt", g->root);
	nj_port port = {.ud = g,
	        .millis = nano_ms,
	        .display_init = display,
	        .display_present = present,
	        .input_poll = poll_key,
	        .alloc = allocate,
	        .free = release,
	        .sleep_ms = delay,
	        .log = log_line,
	        .now = wall_time,
	        .rms_dir = g->root,
	        .fs_dir = files,
	        .vibrate = vibrate};
	nano_audio(&port);
	nano_device(&port);
	if (g->network)
		nano_network(&port);
	nj_vm *vm = nj_vm_create(&port, g->heap * 1024u);
	error = "Cannot allocate VM";
	nj_app *app = NULL;
	void *jad = NULL;
	if (!vm)
		goto out;
	nj_vm_set_device(vm, nj_device_at(g->device));
	nj_vm_set_frame_hook(vm, pump, g);
	nj_vm_set_speed(vm, g->speed);
	nj_vm_set_frame_cap(vm, g->fps ? g->fps : 30);
	if (*g->font && !nj_vm_use_font_file(vm, g->font)) {
		error = "Cannot load font";
		goto out;
	}
	strcpy(jad_path, g->path);
	strcpy(strrchr(jad_path, '.'), ".jad");
	jad = read_blob(jad_path, &jad_size);
	app = nj_app_open_with_jad(vm, jar, size, jad, jad_size);
	if (!app) {
		error = "Invalid JAR";
		goto out;
	}
	const char *cls = nj_app_midlet_class(app, g->midlet);
	if (!cls) {
		error = "Missing MIDlet";
		goto out;
	}
	if (g->restore) {
		if (load_state(vm, state) != NJ_OK) {
			error = "Cannot restore state";
			goto out;
		}
	} else {
		nj_ref exc = 0;
		nj_ref mid = nj_vm_new_midlet(vm, cls, &exc);
		if (!mid || nj_vm_start_app_async(vm, mid) != NJ_OK) {
			error = "Cannot start MIDlet";
			goto out;
		}
	}
	if (g->cheats)
		nj_vm_cheat_load(vm, codes);
	printf("nano: started %s %s\n", cls, g->root);
	error = closed;
	while (nj_vm_running(vm)) {
		pthread_mutex_lock(&g->mutex);
		bool stop = g->stop, paused = g->paused;
		if (g->tools && !stop) {
			bool entering = !g->parked;
			/* Only the tools screen can touch the VM until its destroy callback. */
			g->parked = vm;
			pthread_mutex_unlock(&g->mutex);
			if (entering)
				nano_audio_end(g);
			usleep(20000);
			continue;
		}
		enum action action = g->action;
		g->action = NONE;
		pthread_mutex_unlock(&g->mutex);
		if (stop)
			break;
		if (action) {
			if (action == LOAD)
				nano_audio_end(g);
			int rc = action == SAVE ? save_state(vm, state) : load_state(vm, state);
			pthread_mutex_lock(&g->mutex);
			printf("nano: state %s %d\n", action == SAVE ? "save" : "load", rc);
			strcpy(g->notice, rc != NJ_OK      ? "State unavailable"
			                  : action == SAVE ? "State saved"
			                                   : "State loaded");
			pthread_mutex_unlock(&g->mutex);
		}
		if (paused) {
			nano_audio_end(g);
			usleep(30000);
			continue;
		}
		nano_audio_tick(g, nano_ms(g));
		/* Successful frames already pace themselves, including runnable Java threads. */
		if (nj_midp_frame(vm) != NJ_OK)
			usleep(1000);
	}
	nj_vm_set_halt_after_ms(vm, 500);
	nj_midp_destroy_app(vm, 1);
out:
	if (app)
		nj_app_close(vm, app);
	if (vm)
		nj_vm_destroy(vm);
	nano_audio_end(g);
	nano_disconnect(g);
	free(jad);
	free(jar);
	return error;
}
void nano_release(struct game *g) {
	pthread_mutex_destroy(&g->mutex);
	free(g->baseline);
	free(g->frame);
	free(g->blocks);
	free(g->pixels);
	free(g);
}
void *nano_worker(void *arg) {
	struct game *g = arg;
	const char *result = run(g);
	pthread_mutex_lock(&g->mutex);
	strcpy(g->result, result);
	g->failed = result != closed;
	g->done = true;
	bool detached = g->stop;
	pthread_mutex_unlock(&g->mutex);
	if (detached)
		nano_release(g);
	return NULL;
}
