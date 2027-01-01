/* SPDX-License-Identifier: MIT */
#include <dirent.h>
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
static int save_state(nj_vm *vm, const char *path) {
	char tmp[112];
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	if (nj_vm_can_save(vm) && nj_vm_save_file(vm, tmp) == NJ_OK && !rename(tmp, path))
		return NJ_OK;
	unlink(tmp);
	return NJ_ERR;
}
/* Nano before 0.6.5 kept its games in /data/nano. All of them go to its folder in the phone's memory,
   and with files there FW89 doesn't choose the card. */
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
				moved = !fw89_app_get_file_path("nano", e->d_name, now, sizeof(now)) &&
				        !rename(old, now);
			}
		if (dir)
			closedir(dir);
	}
	rmdir("/data/nano");
}

static bool game_folder(struct game *g, unsigned hash, char *files, size_t len) {
	char name[24];
	adopt_games();
	snprintf(name, sizeof(name), "%08x", hash);
	if (fw89_app_get_path(name, g->root, sizeof(g->root)))
		return false;
	strcat(name, "/files/");
	return !fw89_app_get_path(name, files, len);
}
static const char *run(struct game *g) {
	nj_u4 size = 0, jad_size = 0;
	void *jar = read_blob(g->path, &size);
	if (!jar)
		return "Cannot read JAR";
	unsigned hash = 2166136261u;
	for (unsigned i = 0; i < size; i++)
		hash = (hash ^ ((unsigned char *)jar)[i]) * 16777619u;
	char files[96], state[96], codes[96], jad_path[sizeof(g->path)];
	if (!game_folder(g, hash, files, sizeof(files))) {
		free(jar);
		return "Cannot open the game's folder";
	}
	snprintf(state, sizeof(state), "%s/state", g->root);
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
	const char *error = "Cannot allocate VM";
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
		if (nj_vm_load_file(vm, state) != NJ_OK) {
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
	error = "MIDlet closed";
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
			int rc = action == SAVE ? save_state(vm, state) : nj_vm_load_file(vm, state);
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
	g->done = true;
	bool detached = g->stop;
	pthread_mutex_unlock(&g->mutex);
	if (detached)
		nano_release(g);
	return NULL;
}
