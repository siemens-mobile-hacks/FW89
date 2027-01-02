/* SPDX-License-Identifier: MIT */
/*
 * The Java natives themselves (services/java/src: midp.c, gfx_kni.c, m3g_kni.c) on the KNI of
 * kni/, whose arrays move at every allocation on the Java heap: addresses kept over a collection,
 * arrays given twice, rectangles that wrap, paths that do not fit and a full Java heap.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <kni.h>
#include <sni.h>

#include "audiod/audiod.h"
#include "bus/bus.h"
#include "java/java.h"
#include "output_rate.h"
#include "java_internal.h"
#include "jpeg.h"
#include "keyscan.h"
#include "m3g.h"
#include "midi/midi.h"
#include "path_rule.h"
#include "path_text.h"
#include "platform/display.h"
#include "siemens_property.h"
#include "tags/tags.h"

#include "../lib/check.h"

/* --- The VM -------------------------------------------------------------------------------- */

#define OBJECTS 1024

union kni_param kni_params[32];
static struct object *heap[OBJECTS];
static int heap_count;
static int heap_room = INT_MAX; /* allocations until the Java heap is full */
static char thrown[64];

static size_t width(char kind) {
	switch (kind) {
		case 'B':
			return 1;
		case 'S':
		case 'C':
		case 'T':
			return 2;
		case 'J':
		case 'L':
			return 8;
	}
	return 4;
}

static struct object *new_object(char kind, jint len) {
	struct object *o = calloc(1, sizeof(*o));
	assert(o && heap_count < OBJECTS);
	o->kind = kind;
	o->len = len;
	o->data = calloc((size_t)len + !len, width(kind));
	heap[heap_count++] = o;
	return o;
}

static void heap_free(void) {
	while (heap_count > 0) {
		free(heap[--heap_count]->data);
		free(heap[heap_count]);
	}
	heap_room = INT_MAX;
	thrown[0] = 0;
	memset(kni_params, 0, sizeof(kni_params));
}

/* An allocation of the VM's: false when the heap is full. The collection moves the arrays. */
static bool collect(void) {
	for (int i = 0; i < heap_count; i++) {
		size_t n = (size_t)heap[i]->len * width(heap[i]->kind);
		void *to = malloc(n + 1);
		memcpy(to, heap[i]->data, n);
		free(heap[i]->data);
		heap[i]->data = to;
	}
	return heap_room-- > 0;
}

struct object *kni_object(jobject handle) {
	return *(jobject *)(void *)handle;
}

jobject kni_declare(jobject *slot, int *left) {
	assert((*left)-- > 0);
	return (jobject)(void *)slot;
}

static void set(jobject handle, struct object *o) {
	*(jobject *)(void *)handle = o;
}

void KNI_FindClass(const char *name, jclass c) {
	static struct object classes[128];
	set(c, NULL);
	if (!collect())
		return;
	assert(name[0] == '[' && name[2] == 0);
	classes[(int)name[1]].kind = name[1];
	set(c, &classes[(int)name[1]]);
}

jboolean KNI_IsInstanceOf(jobject h, jclass c) {
	return kni_object(h)->kind == kni_object(c)->kind;
}

jboolean KNI_IsSameObject(jobject a, jobject b) {
	return kni_object(a) == kni_object(b);
}

jsize KNI_GetArrayLength(jarray h) {
	return kni_object(h) ? kni_object(h)->len : -1;
}

jsize KNI_GetStringLength(jstring h) {
	return KNI_GetArrayLength(h);
}

void KNI_GetStringRegion(jstring h, jsize off, jsize n, jchar *out) {
	memcpy(out, (jchar *)kni_object(h)->data + off, (size_t)n * sizeof(*out));
}

static struct object *string(const char *utf8) {
	struct object *s = new_object('T', (jint)strlen(utf8) + 1);
	java_path_utf16(utf8, s->data);
	s->len = 0;
	while (((jchar *)s->data)[s->len])
		s->len++;
	return s;
}

void KNI_NewStringUTF(const char *s, jstring h) {
	set(h, NULL);
	if (collect())
		set(h, string(s));
}

void KNI_SetObjectArrayElement(jobjectArray h, jsize i, jobject from) {
	((struct object **)kni_object(h)->data)[i] = kni_object(from);
}

jint KNI_ThrowNew(const char *name, const char *message) {
	(void)message;
	snprintf(thrown, sizeof(thrown), "%s", name);
	return 0;
}

void *SNI_GetRawArrayPointer(jarray h) {
	return kni_object(h)->data;
}

int jvm_fw89_kind(jobject h) {
	return kni_object(h) ? kni_object(h)->kind : 0;
}

void SNI_NewArray(jint type, jint size, jarray h) {
	assert(type == SNI_STRING_ARRAY);
	set(h, NULL);
	if (collect())
		set(h, new_object('L', size));
}

void *SNI_GetReentryData(int *size) {
	(void)size;
	return NULL;
}

void *SNI_AllocateReentryData(int size) {
	(void)size;
	return NULL;
}

void SNI_BlockThread(void) {
}

void SNI_UnblockThread(void *thread) {
	(void)thread;
}

/* --- The rest of the service ------------------------------------------------------------------ */

static char scanned[JAVA_PATH_MAX + 2];

int java_keyscan(const char *path, const char *platform_jar) {
	(void)platform_jar;
	snprintf(scanned, sizeof(scanned), "%s", path);
	return 7;
}

int java_jpeg_decode(const uint8_t *data, size_t len, uint32_t *out, int *w, int *h,
        void (*sample)(void)) {
	(void)data, (void)len, (void)out, (void)w, (void)h, (void)sample;
	return -1;
}

void java_frame_announce(void) {
}

int java_frame_size(int *w, int *h) {
	(void)w, (void)h;
	return -ENOENT;
}

int java_frame_window(int w, int h, int x, int y, int dw, int dh, bool smooth) {
	(void)w, (void)h, (void)x, (void)y, (void)dw, (void)dh, (void)smooth;
	return 0;
}

bool java_frame_game(const int *src, int *screen, int count, int capacity, int stride, int x,
        int y, int w, int h) {
	(void)src, (void)screen, (void)count, (void)capacity, (void)stride;
	(void)x, (void)y, (void)w, (void)h;
	return false;
}

unsigned java_frame_write(const int *rgb, int count, int offset, int scanlength, int x, int y,
        int w, int h) {
	(void)rgb, (void)count, (void)offset, (void)scanlength;
	(void)x, (void)y, (void)w, (void)h;
	return 0;
}

void display_get_info(struct display_info *info) {
	memset(info, 0, sizeof(*info));
}

static struct bus *java_bus;

struct bus *javad_bus(void) {
	return java_bus;
}

int java_link_set(const char *url) {
	(void)url;
	return -EINVAL;
}

void java_siemens_platform(void) {
}

void java_native_sample(void) {
}

int midi_from_tones(const uint8_t *seq, size_t len, uint8_t **out, size_t *out_len) {
	(void)seq, (void)len, (void)out, (void)out_len;
	return -EINVAL;
}

bool midi_is_smf(const uint8_t *data, size_t len) {
	return len >= 4 && memcmp(data, "MThd", 4) == 0;
}

int midi_info(const uint8_t *data, size_t len, struct midi_info *info) {
	(void)data, (void)len, (void)info;
	return -EINVAL;
}

/* --- M3G ------------------------------------------------------------------------------------- */

void Java_fw89_m3g_Render_draw(void);
void Java_fw89_m3g_Render_clear(void);
void Java_fw89_m3g_Render_background(void);
void Java_fw89_m3g_Render_sprite(void);
void Java_fw89_m3g_Render_morph(void);
void Java_fw89_m3g_Render_skin(void);
jint Java_fw89_m3g_Render_inflate(void);

static jint *ints(struct object *o) {
	return o->data;
}

static int lit(struct object *px) {
	int n = 0;
	for (int i = 0; i < px->len; i++)
		n += ints(px)[i] != 0;
	return n;
}

enum { W = 16, H = 16 };

/* A triangle over half the picture; its parameters are the natives' draw()'s. */
static void draw_params(void) {
	heap_free();
	struct object *st = new_object('I', S_SIZE), *fl = new_object('F', L_SIZE);
	struct object *pos = new_object('S', 9), *ind = new_object('I', 256);
	struct object *lens = new_object('I', 1);
	jint *s = ints(st);
	s[S_COUNT] = 3;
	s[S_POS_TYPE] = 2;
	s[S_VP_W] = s[S_CLIP_X1] = W;
	s[S_VP_H] = s[S_CLIP_Y1] = H;
	s[S_FLAGS] = F_COLOR_WRITE;
	s[S_DEFAULT_COLOR] = -1;
	s[S_ALPHA_FACTOR] = 65536;
	float *f = fl->data;
	f[L_MV] = f[L_MV + 5] = f[L_MV + 10] = 1;
	f[L_PROJ] = f[L_PROJ + 5] = f[L_PROJ + 15] = 1;
	f[L_POS_SCALE] = f[L_DEPTH_FAR] = 1;
	static const jshort corners[9] = {-1, -1, 0, 1, -1, 0, 0, 1, 0};
	memcpy(pos->data, corners, sizeof(corners));
	ints(ind)[1] = 1;
	ints(ind)[2] = 2;
	ints(lens)[0] = 3;
	kni_params[1].o = new_object('I', W * H);
	kni_params[2].i = W;
	kni_params[3].o = new_object('S', W * H);
	kni_params[4].o = st;
	kni_params[5].o = fl;
	kni_params[6].o = pos;
	kni_params[13].o = ind;
	kni_params[14].o = lens;
	kni_params[15].o = new_object('I', 256);
}

static void test_draw(void) {
	draw_params();
	Java_fw89_m3g_Render_draw();
	CHECK_INT(lit(kni_params[1].o), W * H / 2);

	/* A bad trailing vertex rejects the draw before even the first triangle. */
	for (int i = 0; i < 2; i++) {
		draw_params();
		ints(kni_params[14].o)[0] = 4;
		ints(kni_params[13].o)[3] = i ? 3 : -1;
		Java_fw89_m3g_Render_draw();
		CHECK_INT(lit(kni_params[1].o), 0);
	}

	/* The picture and the scratch array are written: neither may be an array of the counts and
	   indices, nor each other. */
	static const int written[] = {1, 15}, read[] = {4, 13, 14, 1, 15};
	for (size_t i = 0; i < 2; i++) {
		for (size_t j = 0; j < 5; j++) {
			if (written[i] == read[j])
				continue;
			draw_params();
			struct object *o = new_object('I', 512), *old = kni_params[read[j]].o;
			memcpy(o->data, old->data, (size_t)old->len * sizeof(jint));
			if (read[j] == 14)
				o->len = 256;
			jint before[512];
			memcpy(before, o->data, sizeof(before));
			kni_params[written[i]].o = kni_params[read[j]].o = o;
			Java_fw89_m3g_Render_draw();
			CHECK(memcmp(before, o->data, (size_t)o->len * sizeof(jint)) == 0);
		}
	}

	/* Array type checks must not allocate, even with no Java heap space left. */
	draw_params();
	heap_room = 0;
	Java_fw89_m3g_Render_draw();
	CHECK_INT(heap_room, 0);
	CHECK_INT(lit(kni_params[1].o), W * H / 2);

	/* A type that is not the array's. */
	draw_params();
	ints(kni_params[4].o)[S_POS_TYPE] = 4;
	Java_fw89_m3g_Render_draw();
	CHECK_INT(lit(kni_params[1].o), 0);
}

static void test_clear(void) {
	heap_free();
	kni_params[1].o = new_object('I', W * H);
	kni_params[2].i = W;
	kni_params[3].o = new_object('S', W * H);
	kni_params[6].i = W;
	kni_params[7].i = 2;
	kni_params[8].i = -1;
	kni_params[9].i = kni_params[10].i = kni_params[11].i = 1;
	Java_fw89_m3g_Render_clear();
	CHECK_INT(lit(kni_params[1].o), 2 * W);
	CHECK_INT(((jshort *)kni_params[3].o->data)[2 * W - 1], -1);
}

static void test_background(void) {
	for (int same = 0; same < 2; same++) {
		heap_free();
		struct object *st = new_object('I', 64), *img = new_object('I', 1);
		jint *s = ints(st);
		s[BG_IW] = s[BG_IH] = s[BG_VW] = s[BG_VH] = 1;
		s[BG_CX1] = s[BG_CY1] = 8;
		s[BG_REPEAT_X] = s[BG_REPEAT_Y] = s[BG_CROP_W] = s[BG_CROP_H] = 1;
		ints(img)[0] = 0x7fffff;
		jint before[64];
		memcpy(before, s, sizeof(before));
		kni_params[1].o = same ? st : new_object('I', 64);
		kni_params[2].i = 8;
		kni_params[3].o = st;
		kni_params[4].o = img;
		Java_fw89_m3g_Render_background();
		CHECK(memcmp(before, st->data, sizeof(before)) == 0);
		if (!same)
			CHECK_INT(lit(kni_params[1].o), 64);
	}
	/* One row from the last column on, whose width wraps to 1. */
	jint *s = ints(kni_params[3].o);
	kni_params[1].o = new_object('I', 64);
	s[BG_CX0] = s[BG_VX] = INT_MAX;
	s[BG_CX1] = INT_MIN;
	s[BG_CY1] = 1;
	Java_fw89_m3g_Render_background();
	CHECK_INT(lit(kni_params[1].o), 0);
}

static void test_sprite(void) {
	for (int same = 0; same < 2; same++) {
		heap_free();
		struct object *st = new_object('I', 64), *img = new_object('I', 1);
		jint *s = ints(st);
		s[SP_X1] = s[SP_Y1] = 8 * 16;
		s[SP_CX1] = s[SP_CY1] = 8;
		s[SP_IW] = s[SP_IH] = s[SP_CROP_W] = s[SP_CROP_H] = 1;
		s[SP_FLAGS] = F_COLOR_WRITE | F_ALPHA_WRITE | F_TARGET_ALPHA;
		s[SP_FOG] = 65536;
		s[SP_ALPHA] = 65536;
		ints(img)[0] = -1;
		jint before[64];
		memcpy(before, s, sizeof(before));
		kni_params[1].o = same ? st : new_object('I', 64);
		kni_params[2].i = 8;
		kni_params[3].o = new_object('S', 64);
		kni_params[4].o = img;
		kni_params[5].o = st;
		Java_fw89_m3g_Render_sprite();
		CHECK(memcmp(before, st->data, sizeof(before)) == 0);
		if (!same)
			CHECK_INT(lit(kni_params[1].o), 64);
	}
}

static void test_morph(void) {
	heap_free();
	struct object *src = new_object('S', 3);
	((jshort *)src->data)[2] = 5;
	kni_params[1].o = new_object('I', 3);
	kni_params[2].o = src;
	kni_params[3].i = 2;
	kni_params[4].i = 3;
	kni_params[5].i = 65536;
	kni_params[6].i = 1;
	Java_fw89_m3g_Render_morph();
	CHECK_INT(ints(kni_params[1].o)[2], 5 * 256);
}

static void skin_params(void) {
	heap_free();
	struct object *src = new_object('S', 6), *mats = new_object('F', 36);
	struct object *ranges = new_object('I', 6);
	((jshort *)src->data)[0] = 10;
	((jshort *)src->data)[4] = 6;
	float *m = mats->data;
	for (int b = 0; b < 3; b++)
		m[b * 12] = m[b * 12 + 5] = m[b * 12 + 10] = 1;
	static const jint r[6] = {0, 2, 1, 0, 2, 1};
	memcpy(ranges->data, r, sizeof(r));
	kni_params[1].o = new_object('I', 6);
	kni_params[2].o = new_object('I', 6);
	kni_params[3].o = src;
	kni_params[4].i = 2;
	kni_params[5].o = src;
	kni_params[6].i = 2;
	kni_params[7].i = 2;
	kni_params[8].o = mats;
	kni_params[9].o = ranges;
	kni_params[10].i = 2;
	kni_params[11].o = new_object('I', 6);
}

static void test_skin(void) {
	skin_params();
	Java_fw89_m3g_Render_skin();
	jint *pos = ints(kni_params[1].o);
	CHECK(pos[0] == 10 && pos[1] == 0 && pos[4] == 6);
	CHECK(ints(kni_params[2].o)[0] != 0);

	static const int pairs[][2] = {{1, 9}, {2, 9}, {11, 9}, {11, 1}, {11, 2}};
	for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
		skin_params();
		struct object *o = kni_params[pairs[i][1]].o;
		ints(o)[5] = 1;
		jint before[6];
		memcpy(before, o->data, sizeof(before));
		kni_params[pairs[i][0]].o = o;
		Java_fw89_m3g_Render_skin();
		CHECK(memcmp(before, o->data, (size_t)o->len * sizeof(jint)) == 0);
	}
}

static void test_inflate(void) {
	/* zlib's stored block of "abc" */
	static const uint8_t z[] = {0x78, 1, 1, 3, 0, 0xfc, 0xff, 'a', 'b', 'c', 2, 0x4d, 1, 0x27};
	heap_free();
	kni_params[1].o = new_object('B', sizeof(z));
	memcpy(kni_params[1].o->data, z, sizeof(z));
	kni_params[3].i = sizeof(z);
	kni_params[4].o = new_object('B', 3);
	CHECK_INT(Java_fw89_m3g_Render_inflate(), 3);
	CHECK(memcmp(kni_params[4].o->data, "abc", 3) == 0);
}

/* --- Native.fill ------------------------------------------------------------------------------ */

void Java_fw89_midp_Native_fill(void);

static int filled(jint x0, jint y0, jint x1, jint y1, jint argb) {
	heap_free();
	kni_params[1].o = new_object('I', 16);
	kni_params[2].i = 4;
	kni_params[3].i = x0;
	kni_params[4].i = y0;
	kni_params[5].i = x1;
	kni_params[6].i = y1;
	kni_params[7].i = argb;
	Java_fw89_midp_Native_fill();
	return lit(kni_params[1].o);
}

static void test_fill(void) {
	CHECK_INT(filled(1, 1, 3, 3, -1), 4);
	/* x1 - x0 wraps to a large width. */
	CHECK_INT(filled(1, 0, INT_MIN, 1, -1), 0);
	CHECK_INT(filled(1, 0, INT_MIN, 1, 0x7fffffff), 0);
	CHECK_INT(filled(0, 1, 4, INT_MIN, -1), 0);
	CHECK_INT(filled(0, 0, 5, 1, -1), 0);
}

/* A saturated queue keeps the exit request even when a front event arrives after it. */
jint Java_fw89_midp_Native_getEvent(void);

static void test_exit_event(void) {
	midp_events_clear();
	CHECK(!midp_exit_requested());
	for (int i = 0; i < 64; i++) {
		const struct midp_event key = {.type = 1, .a = i};
		midp_event_post(&key);
	}
	midp_exit_post();
	CHECK(midp_exit_requested());
	const struct midp_event front = {.type = MIDP_EV_FRONT, .a = 1, .b = -1};
	midp_event_post(&front);

	heap_free();
	kni_params[1].o = new_object('I', 4);
	for (int i = 0; i < 63; i++) {
		CHECK_INT(Java_fw89_midp_Native_getEvent(), 1);
		CHECK_INT(ints(kni_params[1].o)[0], 1);
		CHECK_INT(ints(kni_params[1].o)[1], i);
	}
	CHECK_INT(Java_fw89_midp_Native_getEvent(), 1);
	CHECK_INT(ints(kni_params[1].o)[0], MIDP_EV_EXIT);
	CHECK_INT(Java_fw89_midp_Native_getEvent(), 0);
	midp_events_clear();
	CHECK(!midp_exit_requested());
}

/* One repeat of a key waits at a time: however long a MIDlet is busy, the release gets in. */
static void test_repeats(void) {
	struct midp_event key = {.type = 1, .a = 5, .b = 6, .c = 7},
	                  other = {.type = MIDP_EV_REPEAT, .a = 1};
	midp_events_clear();
	midp_event_post(&key);
	key.type = MIDP_EV_REPEAT;
	for (int i = 0; i < 100; i++) {
		midp_event_post(&key);
		midp_event_post(&other);
	}
	key.type = 2;
	midp_event_post(&key);
	static const int want[][2] = {{1, 5}, {MIDP_EV_REPEAT, 5}, {MIDP_EV_REPEAT, 1}, {2, 5}};
	heap_free();
	kni_params[1].o = new_object('I', 4);
	for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		CHECK_INT(Java_fw89_midp_Native_getEvent(), 1);
		CHECK_INT(ints(kni_params[1].o)[0], want[i][0]);
		CHECK_INT(ints(kni_params[1].o)[1], want[i][1]);
	}
	CHECK_INT(Java_fw89_midp_Native_getEvent(), 0);
	/* The next one counts again once the first was taken. */
	key.type = MIDP_EV_REPEAT;
	midp_event_post(&key);
	CHECK_INT(Java_fw89_midp_Native_getEvent(), 1);
	CHECK_INT(Java_fw89_midp_Native_getEvent(), 0);
}

/* A front event is heard when the event loop asks for the next one: hideNotify() has returned. */
static void test_front(void) {
	const struct midp_event key = {.type = 1}, front = {.type = MIDP_EV_FRONT, .b = -1};
	midp_events_clear();
	heap_free();
	kni_params[1].o = new_object('I', 4);
	CHECK(midp_front_heard());
	midp_event_post(&key);
	midp_event_post(&front);
	CHECK(!midp_front_heard());
	CHECK_INT(Java_fw89_midp_Native_getEvent(), 1);
	CHECK(!midp_front_heard());
	CHECK_INT(Java_fw89_midp_Native_getEvent(), 1);
	CHECK_INT(ints(kni_params[1].o)[0], MIDP_EV_FRONT);
	CHECK(!midp_front_heard());
	CHECK_INT(Java_fw89_midp_Native_getEvent(), 0);
	CHECK(midp_front_heard());
}

/* --- Music -------------------------------------------------------------------------------------
 */

jint Java_fw89_midp_Native_midiPlay(void);
jint Java_fw89_midp_Native_midiStop(void);

/* audiod's side: its track, and what the client asked for. */
static struct audiod_status playing;
static int pauses, plays;

static void *audiod(void *arg) {
	struct bus *b = arg;
	struct bus_msg m;
	while (bus_recv(b, &m, 5000) >= 0 && m.h.type != AUDIOD_REQ_SEEK) {
		if (m.h.type == AUDIOD_REQ_MIDI) {
			playing.track++;
			playing.format = TAGS_FMT_MIDI;
			playing.state = AUDIOD_PLAYING;
		} else if (m.h.type == AUDIOD_REQ_PAUSE) {
			pauses++;
			playing.state = AUDIOD_PAUSED;
		} else if (m.h.type == AUDIOD_REQ_PLAY) {
			plays++;
			playing.state = AUDIOD_PLAYING;
		} else if (m.h.type == AUDIOD_REQ_STOP) {
			playing.state = AUDIOD_STOPPED;
		}
		if (m.h.kind == BUS_K_REQUEST || m.h.kind == BUS_K_CALL)
			bus_reply(b, &m, 0, &playing, m.h.type == AUDIOD_REQ_STATUS ? sizeof(playing) : 0);
	}
	return NULL;
}

static jint play_midi(void) {
	heap_free();
	kni_params[1].o = new_object('B', 4);
	memcpy(kni_params[1].o->data, "MThd", 4);
	kni_params[3].i = 4;
	kni_params[5].i = -1;
	kni_params[6].i = 100;
	return Java_fw89_midp_Native_midiPlay();
}

/* A paused VM's music: only the run's own track is paused, and only that one goes on. */
static void test_music(void) {
	char prefix[24];
	pthread_t thread;
	snprintf(prefix, sizeof(prefix), "/fw89n%d.", (int)getpid());
	CHECK_INT(bus_set_prefix(prefix), 0);
	struct bus *b = bus_open(BUS_EP_AUDIOD, 0);
	java_bus = bus_open(BUS_EP_TEST0, 0);
	assert(b && java_bus && pthread_create(&thread, NULL, audiod, b) == 0);

	playing = (struct audiod_status){.track = 3, .state = AUDIOD_PLAYING, .format = TAGS_FMT_MIDI};
	CHECK(!midp_midi_pause()); /* the run has played nothing: another app's */
	jint track = play_midi();
	CHECK_INT(track, 4);
	CHECK(midp_midi_pause());
	midp_midi_resume();
	CHECK(pauses == 1 && plays == 1 && playing.state == AUDIOD_PLAYING);

	/* The user started other music meanwhile. */
	CHECK(midp_midi_pause());
	playing = (struct audiod_status){.track = 5, .state = AUDIOD_PAUSED, .format = TAGS_FMT_MP3};
	midp_midi_resume();
	CHECK_INT(plays, 1);
	CHECK(!midp_midi_pause());

	/* The game stopped it in hideNotify(). */
	kni_params[1].i = play_midi();
	CHECK_INT(Java_fw89_midp_Native_midiStop(), 0);
	CHECK(!midp_midi_pause());
	CHECK(pauses == 2 && plays == 1);
	midp_midi_stop();

	bus_send(java_bus, BUS_EP_AUDIOD, AUDIOD_REQ_SEEK, NULL, 0);
	pthread_join(thread, NULL);
	bus_close(b);
	bus_close(java_bus);
	java_bus = NULL;
}

jlong Java_fw89_midp_Native_monotonicMs(void);

static void test_clock(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	jlong now = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000,
	      got = Java_fw89_midp_Native_monotonicMs();
	CHECK(got >= now && got < now + 5000);
}

/* --- Files -------------------------------------------------------------------------------------- */

jint Java_fw89_midp_Native_open(void);
jint Java_fw89_midp_Native_close(void);
jint Java_fw89_midp_Native_remove(void);
jint Java_fw89_midp_Native_rename(void);
jint Java_fw89_midp_Native_exists(void);
jobject Java_fw89_midp_Native_list(void);
jint Java_fw89_midp_Native_mkdir(void);
jint Java_fw89_midp_Native_stat(void);
jlong Java_fw89_midp_Native_space(void);
jint Java_fw89_midp_Native_keyScan(void);

static char dir[64] = "/tmp/fw89-natives-XXXXXX";

/* dir/ and a name of 3-byte characters, len bytes in all, then end. */
static const char *long_path(size_t len, const char *end) {
	static char path[512];
	size_t n = (size_t)snprintf(path, sizeof(path), "%s/", dir);
	while (n % 3 != len % 3)
		path[n++] = 'x';
	for (; n < len; n += 3)
		memcpy(path + n, "\xe4\xb8\xad", 3);
	strcpy(path + n, end);
	return path;
}

static jint with_path(jint (*native)(void), const char *path) {
	heap_free();
	kni_params[1].o = string(path);
	kni_params[2].i = 3;
	return native();
}

static jint rename_paths(const char *from, const char *to) {
	heap_free();
	kni_params[1].o = string(from);
	kni_params[2].o = string(to);
	return Java_fw89_midp_Native_rename();
}

static jint stat_path(const char *path) {
	heap_free();
	kni_params[1].o = string(path);
	kni_params[2].o = new_object('J', 3);
	return Java_fw89_midp_Native_stat();
}

static jint space_path(void) {
	return (jint)Java_fw89_midp_Native_space();
}

static int entries(void) {
	int n = 0;
	DIR *d = opendir(dir);
	while (readdir(d))
		n++;
	closedir(d);
	return n - 2;
}

static bool there(const char *path) {
	return access(path, F_OK) == 0;
}

static void test_paths(void) {
	/* Two names that were the same after 127 bytes. */
	char store[300], backup[300], fits[300], over[300];
	strcpy(store, long_path(130, ".db"));
	strcpy(backup, long_path(130, ".db.bak"));
	int fd = with_path(Java_fw89_midp_Native_open, store);
	CHECK(fd >= 0);
	kni_params[1].i = fd;
	CHECK_INT(Java_fw89_midp_Native_close(), 0);
	CHECK(there(store));
	CHECK_INT(with_path(Java_fw89_midp_Native_exists, store), 1);
	CHECK_INT(with_path(Java_fw89_midp_Native_exists, backup), 0);
	CHECK(with_path(Java_fw89_midp_Native_remove, backup) < 0);
	CHECK(there(store));

	/* The longest path, and one byte more. */
	strcpy(fits, long_path(JAVA_PATH_MAX, ""));
	strcpy(over, long_path(JAVA_PATH_MAX, "y"));
	CHECK_INT(strlen(fits), JAVA_PATH_MAX);
	CHECK_INT(rename_paths(store, over), -ENAMETOOLONG);
	CHECK_INT(rename_paths(over, store), -ENAMETOOLONG);
	CHECK_INT(rename_paths(store, fits), 0);
	CHECK(there(fits) && !there(store));
	CHECK_INT(stat_path(fits), 0);
	CHECK_INT(with_path(Java_fw89_midp_Native_keyScan, fits), 7);
	CHECK_STR(scanned, fits);
	CHECK_INT(with_path(Java_fw89_midp_Native_open, over), -ENAMETOOLONG);
	CHECK_INT(with_path(Java_fw89_midp_Native_remove, over), -ENAMETOOLONG);
	CHECK_INT(with_path(Java_fw89_midp_Native_exists, over), -ENAMETOOLONG);
	CHECK_INT(with_path(Java_fw89_midp_Native_mkdir, over), -ENAMETOOLONG);
	CHECK_INT(with_path(Java_fw89_midp_Native_keyScan, over), -ENAMETOOLONG);
	CHECK_INT(with_path(space_path, over), -ENAMETOOLONG);
	CHECK_INT(stat_path(over), -ENAMETOOLONG);
	CHECK(there(fits));
	CHECK_INT(entries(), 1);

	/* A NUL would end the name for the file system: "<fits>\0y". */
	heap_free();
	kni_params[1].o = string(long_path(100, "\x01y"));
	((jchar *)kni_params[1].o->data)[kni_params[1].o->len - 2] = 0;
	kni_params[2].i = 3;
	CHECK_INT(Java_fw89_midp_Native_open(), -EINVAL);
	heap_free();
	CHECK_INT(Java_fw89_midp_Native_exists(), -EINVAL);
	CHECK_INT(with_path(Java_fw89_midp_Native_exists, ""), -EINVAL);
	CHECK_INT(entries(), 1);
	CHECK_INT(with_path(Java_fw89_midp_Native_remove, fits), 0);
}

jint Java_fw89_midp_Native_read(void);
jint Java_fw89_midp_Native_write(void);
jint Java_fw89_midp_Native_seek(void);
jint Java_fw89_midp_Native_length(void);
jint Java_fw89_midp_Native_truncate(void);

/* A descriptor open() did not give out is another service's. */
static void test_descriptors(void) {
	char path[128];
	snprintf(path, sizeof(path), "%s/other", dir);
	int other = open(path, O_CREAT | O_RDWR, 0644);
	CHECK_INT(write(other, "saved", 5), 5);
	int own = with_path(Java_fw89_midp_Native_open, path);
	CHECK(own >= 0 && own != other);
	for (int i = 0; i < 2; i++) {
		int fd = i ? other : own;
		heap_free();
		kni_params[1].i = fd;
		kni_params[2].j = 1;
		CHECK_INT(Java_fw89_midp_Native_seek(), i ? -EBADF : 0);
		CHECK_INT(Java_fw89_midp_Native_length(), i ? -EBADF : 5);
		kni_params[2].o = new_object('B', 2);
		kni_params[3].i = 0;
		kni_params[4].i = 2;
		CHECK_INT(Java_fw89_midp_Native_read(), i ? -EBADF : 2);
		CHECK_INT(Java_fw89_midp_Native_write(), i ? -EBADF : 2);
		kni_params[2].j = i ? 0 : 5;
		CHECK_INT(Java_fw89_midp_Native_truncate(), i ? -EBADF : 0);
		CHECK_INT(Java_fw89_midp_Native_close(), i ? -EBADF : 0);
	}
	char left[8] = "";
	CHECK_INT(pread(other, left, sizeof(left), 0), 5);
	CHECK(memcmp(left, "s", 1) == 0);
	close(other);
	unlink(path);
}

static void test_file_limit(void) {
	char saved[128], missing[128];
	snprintf(saved, sizeof(saved), "%s/saved", dir);
	snprintf(missing, sizeof(missing), "%s/missing", dir);
	int fd = open(saved, O_CREAT | O_RDWR, 0644);
	CHECK_INT(write(fd, "saved", 5), 5);
	for (int i = 0; i < 32; i++)
		CHECK(with_path(Java_fw89_midp_Native_open, saved) >= 0);
	const char *paths[] = {saved, missing};
	for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
		heap_free();
		kni_params[1].o = string(paths[i]);
		kni_params[2].i = 2;
		CHECK_INT(Java_fw89_midp_Native_open(), -EMFILE);
	}
	char contents[6] = "";
	CHECK_INT(pread(fd, contents, sizeof(contents), 0), 5);
	CHECK_STR(contents, "saved");
	CHECK(!there(missing));
	midp_files_close();
	CHECK(with_path(Java_fw89_midp_Native_open, saved) >= 0);
	midp_files_close();
	close(fd);
	unlink(saved);
	unlink(missing);
}

/* --- Arrays of another type ------------------------------------------------------------------- */

/* The natives of a jar's own Native are called with its types: a byte[] where an int[] is
   expected is a fourth of the bytes. */
static void test_kinds(void) {
	heap_free();
	kni_params[1].o = new_object('B', 16);
	kni_params[2].i = 4;
	kni_params[5].i = kni_params[6].i = 4;
	kni_params[7].i = -1;
	Java_fw89_midp_Native_fill();
	CHECK_INT(((jbyte *)kni_params[1].o->data)[0], 0);

	char path[128];
	snprintf(path, sizeof(path), "%s/kinds", dir);
	heap_free();
	kni_params[1].o = string(path);
	kni_params[2].o = new_object('I', 3);
	CHECK_INT(Java_fw89_midp_Native_stat() == 0, 0);
	close(open(path, O_CREAT | O_WRONLY, 0644));
	Java_fw89_midp_Native_stat();
	CHECK_INT(lit(kni_params[2].o), 0);
	kni_params[1].o = new_object('I', 1);
	ints(kni_params[1].o)[0] = '/';
	CHECK_INT(Java_fw89_midp_Native_exists(), -EINVAL);
	unlink(path);
}

/* --- What a MIDlet may open (path_rule.h) ------------------------------------------------------- */

extern struct path_rule midp_rule;

static void test_rule(void) {
	const char *was = midp_rule.drives[1];
	midp_rule.drives[1] = "/card";
	static const struct {
		const char *path;
		char may[5]; /* of r(ead), w(rite), d(elete), m(ake a directory) */
	} rows[] = {
		/* The user's files, on both drives. */
		{"/data/Pictures/a.jpg", "rwdm"},
		{"/card/Music", "rwdm"},
		{"/data/Other/../Pictures/./a.jpg", "rwdm"},
		{"/data/fw89var2", "rwdm"},
		{"/data/Games/fw89var", "rwdm"},
		{"/data/fw89", "rwdm"},
		/* A drive itself is only looked at. */
		{"/data", "rm"},
		{"/card/", "rm"},
		{"/data/x/..", "rm"},
		/* FW89's own folder, in every spelling the file systems take. */
		{"/data/fw89var", "m"}, /* on the way to the suite's own; it is there */
		{"/data/fw89var/settings/system", ""},
		{"/data/FW89Var/settings/system", ""},
		{"/data//fw89var//settings", ""},
		{"/data/./fw89var/settings", ""},
		{"/data/Pictures/../fw89var/settings", ""},
		{"/data/../data/fw89var/settings", ""},
		{"/card/../data/fw89var/settings", ""},
		{"/../../data/fw89var/settings", ""},
		{"/data/fw89var./settings", ""},
		{"/data/fw89var .. /settings", ""},
		{"/card/fw89var", ""},
		{"/card/fw89var/logs/dmesg.log", ""},
		{"/card/FW89VA~1/logs", ""},
		{"/card/fw1a2b~2/logs", ""},
		{"/data/fw89var/sms/../java/rms/Other/save.db", ""},
		/* Its own record stores, and no other suite's. */
		{"/data/fw89var/java/rms/Game/save.db", "rwdm"},
		{"/data/fw89var/java/rms/Game/files/x", "rwdm"},
		{"/data/fw89var/java/rms", "m"},
		{"/data/fw89var/java/rms/Game2/save.db", ""},
		{"/data/fw89var/java/rms/Game/../Other/save.db", ""},
		{"/data/fw89var/java/nojit", ""},
		{"/data/fw89var/java/options/Game", "r"},
		{"/data/fw89var/java/options/Other", ""},
		/* Outside the drives: only its jar and the .jad. */
		{"/dev/data", ""},
		{"/data/../dev/data", ""},
		{"/cache/x", ""},
		{"/config/x", ""},
		{"/", ""},
		{"/..", ""},
		{"/database", ""},
		{"/DATA/x", ""},
		{"data/x", ""},
		{"/rom/Game.jar", "r"},
		{"/rom/Game.jad", "r"},
		{"/rom/Game.txt", ""},
		{"/rom/Other.jar", ""},
	};
	midp_set_suite("Game", "/rom/./Game.jar");
	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		char got[5] = "", path[128];
		for (int use = PATH_READ; use <= PATH_MKDIR; use++) {
			snprintf(path, sizeof(path), "%s", rows[i].path);
			if (path_check(&midp_rule, path, (enum path_use)use) == 0)
				strncat(got, &"rwdm"[use], 1);
		}
		if (strcmp(got, rows[i].may) != 0)
			printf("%s: %s, not %s\n", rows[i].path, got, rows[i].may);
		CHECK_STR(got, rows[i].may);
	}
	/* What is opened is what was checked. */
	char path[] = "/data//Pictures/../Music/./a/";
	CHECK_INT(path_check(&midp_rule, path, PATH_READ), 0);
	CHECK_STR(path, "/data/Music/a");
	midp_rule.drives[1] = was;
}

/* The natives on two drives of the test's, whose one is a folder beside a secret. */
static void test_drives(void) {
	char drive[80], var[128], settings[160], secret[128], song[128], names[64] = "";
	struct path_rule was = midp_rule;
	snprintf(drive, sizeof(drive), "%s/drive", dir);
	snprintf(var, sizeof(var), "%s/fw89var", drive);
	snprintf(settings, sizeof(settings), "%s/settings", var);
	snprintf(secret, sizeof(secret), "%s/secret", dir);
	snprintf(song, sizeof(song), "%s/song", drive);
	CHECK(mkdir(drive, 0755) == 0 && mkdir(var, 0755) == 0);
	close(open(settings, O_CREAT | O_WRONLY, 0644));
	close(open(secret, O_CREAT | O_WRONLY, 0644));
	close(open(song, O_CREAT | O_WRONLY, 0644));
	midp_rule.drives[0] = drive;
	midp_rule.drives[1] = "/nowhere";

	const char *const kept[] = {settings, secret, var};
	for (int i = 0; i < 3; i++) {
		char way[200];
		snprintf(way, sizeof(way), "%s/x/../../%s", drive, kept[i] + strlen(dir) + 1);
		const char *const ways[] = {kept[i], way};
		for (int k = 0; k < 2; k++) {
			for (int mode = 1; mode <= 3; mode++) {
				heap_free();
				kni_params[1].o = string(ways[k]);
				kni_params[2].i = mode;
				CHECK_INT(Java_fw89_midp_Native_open(), -EACCES);
			}
			CHECK_INT(with_path(Java_fw89_midp_Native_remove, ways[k]), -EACCES);
			CHECK_INT(with_path(Java_fw89_midp_Native_exists, ways[k]), -EACCES);
			CHECK_INT(with_path(Java_fw89_midp_Native_mkdir, ways[k]), -EACCES);
			CHECK_INT(with_path(Java_fw89_midp_Native_keyScan, ways[k]), -EACCES);
			CHECK_INT(with_path(space_path, ways[k]), -EACCES);
			CHECK_INT(stat_path(ways[k]), -EACCES);
			CHECK_INT(rename_paths(ways[k], song), -EACCES);
			CHECK_INT(rename_paths(song, ways[k]), -EACCES);
			heap_free();
			kni_params[1].o = string(ways[k]);
			CHECK(Java_fw89_midp_Native_list() == NULL);
		}
		CHECK(there(kept[i]));
	}
	CHECK_INT(with_path(Java_fw89_midp_Native_remove, drive), -EACCES);

	/* The drive lists the song and not the folder; the song is the program's to change. */
	heap_free();
	kni_params[1].o = string(drive);
	struct object *l = Java_fw89_midp_Native_list();
	CHECK(l && l->len == 1);
	struct object *name = l && l->len ? ((struct object **)l->data)[0] : NULL;
	for (int i = 0; name && i < name->len; i++)
		names[i] = (char)((jchar *)name->data)[i];
	CHECK_STR(names, "song");
	CHECK_INT(with_path(Java_fw89_midp_Native_remove, song), 0);

	midp_rule = was;
	unlink(settings);
	unlink(secret);
	rmdir(var);
	rmdir(drive);
}

/* --- The suite's name ---------------------------------------------------------------------------- */

jobject Java_fw89_midp_Native_rmsDir(void);
void *fw89_java_lookup_native(const char *name);

static const char *old_dir;
int __real_access(const char *path, int mode);
int __wrap_access(const char *path, int mode);
int __wrap_access(const char *path, int mode) {
	if (old_dir)
		return strcmp(path, old_dir) == 0 ? 0 : -1;
	return __real_access(path, mode);
}

static void suite_is(const char *file, const char *want) {
	char name[40], got[128] = "";
	snprintf(name, sizeof(name), "%.*s", (int)java_suite_len(file), file);
	midp_set_suite(name, file);
	heap_free();
	struct object *s = Java_fw89_midp_Native_rmsDir();
	for (int i = 0; s && i < s->len; i++)
		got[i] = (char)((jchar *)s->data)[i];
	CHECK_STR(got, want);
}

static void test_suite(void) {
	old_dir = "";
	suite_is("Game.jar", JAVA_RMS_DIR "/Game/");
	suite_is("GAME.JAR", JAVA_RMS_DIR "/GAME/");
	suite_is("game.zip", JAVA_RMS_DIR "/game.zip/");
	/* Not the folder of all suites' stores, nor that of Java's own files. */
	suite_is("..jar", JAVA_RMS_DIR "/..jar/");
	suite_is("...jar", JAVA_RMS_DIR "/...jar/");
	/* What a version that kept the ending saved. */
	old_dir = JAVA_RMS_DIR "/GAME.JAR";
	suite_is("GAME.JAR", JAVA_RMS_DIR "/GAME.JAR/");
	old_dir = JAVA_RMS_DIR "/Game.jar";
	suite_is("Game.jar", JAVA_RMS_DIR "/Game/");
	old_dir = NULL;

	/* A CLDC program, whose class path has none of FW89's classes, gets none of the natives. */
	CHECK(fw89_java_lookup_native("Java_fw89_midp_Native_open") != NULL);
	midp_set_suite("", "");
	CHECK(fw89_java_lookup_native("Java_fw89_midp_Native_open") == NULL);
}

static void test_list(void) {
	char path[128];
	for (int i = 0; i < 300; i++) {
		snprintf(path, sizeof(path), "%s/%d.db", dir, i);
		close(open(path, O_CREAT | O_WRONLY, 0644));
	}
	heap_free();
	kni_params[1].o = string(dir);
	struct object *names = Java_fw89_midp_Native_list();
	CHECK(names && names->len == 300);
	bool seen[300] = {false};
	for (int i = 0; names && i < names->len; i++) {
		struct object *s = ((struct object **)names->data)[i];
		int n = 0;
		for (int k = 0; k < s->len && ((jchar *)s->data)[k] != '.'; k++)
			n = n * 10 + ((jchar *)s->data)[k] - '0';
		CHECK(n < 300 && !seen[n]);
		seen[n % 300] = true;
	}
	/* The heap fills up at the array, and at a name. */
	for (int room = 0; room < 3; room++) {
		heap_free();
		kni_params[1].o = string(dir);
		heap_room = room;
		CHECK(Java_fw89_midp_Native_list() == NULL);
		CHECK_STR(thrown, "java/lang/OutOfMemoryError");
	}
	heap_free();
	kni_params[1].o = string("/nowhere/at/all");
	CHECK(Java_fw89_midp_Native_list() == NULL);
	CHECK_STR(thrown, "");
	for (int i = 0; i < 300; i++) {
		snprintf(path, sizeof(path), "%s/%d.db", dir, i);
		unlink(path);
	}
}

/* --- The class path ----------------------------------------------------------------------------- */

static void test_class_path(void) {
	static const uint16_t want[] = {'/', 'J', '/', 0x422, 0xe9, 0x4e2d, 0xd83d, 0xde00, '.', 0};
	uint16_t got[32];
	java_path_utf16("/J/\xd0\xa2\xc3\xa9\xe4\xb8\xad\xf0\x9f\x98\x80.", got);
	CHECK(memcmp(got, want, sizeof(want)) == 0);
	/* Not UTF-8: every byte stays a unit, and the end is seen. */
	static const uint16_t odd[] = {0xd0, 'a', 0xe4, 0xb8, 0};
	java_path_utf16("\xd0" "a\xe4\xb8", got);
	CHECK(memcmp(got, odd, sizeof(odd)) == 0);
}

/* --- Siemens' system properties ------------------------------------------------------------------ */

static void test_siemens_properties(void) {
	static const char *const same[][2] = {
		{"com.siemens.IMEI", "350000000000006"},
		{"com.siemens.mp.IMEI", "350000000000006"},
		{"com.siemens.mp.imei", "350000000000006"},
		{"COM.SIEMENS.imei", "350000000000006"},
		{"com.siemens.OSVersion", "45"},
		{"com.siemens.mp.osversion", "45"},
		{"com.siemens.language", "en"},
		{"com.siemens.mp.systemfolder.pictures", "0:/Pictures/"},
		{"com.siemens.systemfolder.Pictures.Frames", "0:/Pictures/Frames/"},
		{"com.siemens.mp.systemfolder.java.games", "0:/Games/"},
		{"com.siemens.dateformat.long", "dd.MM.yyyy"},
		{"com.siemens.mp.DateFormat", "EU"},
		{"com.siemens.timeformat.short", "HH:mm"},
	};
	struct siemens_phone p = {.imei = "350000000000006", .version = "45", .language = "en", .h24 = true};
	for (size_t i = 0; i < sizeof(same) / sizeof(same[0]); i++) {
		const char *v = siemens_property(same[i][0], &p);
		CHECK_STR(v ? v : "null", same[i][1]);
	}
	p.h24 = false;
	CHECK_STR(siemens_property("com.siemens.timeformat.short", &p), "hh:mma");
	static const char *const none[] = {"com.siemens.MCC", "com.siemens.mp.msisdn", "com.siemens.",
	        "com.siemens.mp.", "com.siemens.IMEI2", "imei", "com.nokia.mid.imei",
	        "com.siemens.mp.mp.imei"};
	for (size_t i = 0; i < sizeof(none) / sizeof(none[0]); i++)
		CHECK(siemens_property(none[i], &p) == NULL);
}

/* --- The output buffer --------------------------------------------------------------------------- */

static void test_output(void) {
	static char in[3 * JAVA_OUTPUT_BYTES], out[3 * JAVA_OUTPUT_BYTES];
	for (size_t i = 0; i < sizeof(in); i++)
		in[i] = (char)(i * 7 + i / 256);
	CHECK_INT(java_output_read(out, sizeof(out)), 0);
	java_output_write(in, 10);
	CHECK(java_output_pending());
	CHECK_INT(java_output_read(out, 4), 4);
	CHECK_INT(java_output_read(out + 4, sizeof(out)), 6);
	CHECK(memcmp(in, out, 10) == 0);
	/* More than fits, in two calls and in one: the newest bytes are kept. */
	java_output_write(in, 4000);
	java_output_write(in + 4000, 200);
	CHECK_INT(java_output_read(out, 100), 100);
	CHECK_INT(java_output_read(out + 100, sizeof(out)), JAVA_OUTPUT_BYTES - 1 - 100);
	CHECK(memcmp(out, in + 4200 - (JAVA_OUTPUT_BYTES - 1), JAVA_OUTPUT_BYTES - 1) == 0);
	java_output_write(in, sizeof(in));
	CHECK_INT(java_output_read(out, sizeof(out)), JAVA_OUTPUT_BYTES - 1);
	CHECK(memcmp(out, in + sizeof(in) - (JAVA_OUTPUT_BYTES - 1), JAVA_OUTPUT_BYTES - 1) == 0);
	CHECK_INT(java_output_read(out, sizeof(out)), 0);
}

/* A program that prints without a pause for 3 s, then a last line and silence. */
static void test_output_rate(void) {
	struct java_output_rate r = {0};
	int announced = 0;
	CHECK_INT(java_output_due(&r, 5), -1);
	for (long long t = 1000; t < 4000; t++) {
		r.fresh = true;
		long due = java_output_due(&r, t);
		CHECK(due >= 0 && due <= JAVA_OUTPUT_MS);
		CHECK(t != 1000 || due == 0);
		announced += due == 0;
	}
	CHECK_INT(announced, 3000 / JAVA_OUTPUT_MS);
	CHECK(r.fresh);
	long left = java_output_due(&r, 4000);
	CHECK(left == 0 || java_output_due(&r, 4000 + left) == 0);
	CHECK_INT(java_output_due(&r, 9000), -1);
}

int main(int argc, char **argv) {
	static const struct {
		const char *name;
		void (*fn)(void);
	} tests[] = {
	        {"draw", test_draw},
	        {"clear", test_clear},
	        {"background", test_background},
	        {"sprite", test_sprite},
	        {"morph", test_morph},
	        {"skin", test_skin},
	        {"inflate", test_inflate},
	        {"fill", test_fill},
	        {"rule", test_rule},
	        {"drives", test_drives},
	        {"paths", test_paths},
	        {"exit_event", test_exit_event},
	        {"repeats", test_repeats},
	        {"front", test_front},
	        {"music", test_music},
	        {"clock", test_clock},
	        {"kinds", test_kinds},
	        {"descriptors", test_descriptors},
	        {"file_limit", test_file_limit},
	        {"suite", test_suite},
	        {"list", test_list},
	        {"class_path", test_class_path},
	        {"siemens_properties", test_siemens_properties},
	        {"output", test_output},
	        {"output_rate", test_output_rate},
	};
	if (!mkdtemp(dir))
		return 1;
	midp_rule.drives[1] = dir; /* the files of the tests below */
	for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
		if (argc < 2 || strcmp(argv[1], tests[i].name) == 0)
			tests[i].fn();
	}
	heap_free();
	rmdir(dir);
	return check_result("test_natives");
}
