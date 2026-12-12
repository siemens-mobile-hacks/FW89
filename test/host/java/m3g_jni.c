/* SPDX-License-Identifier: MIT */
/*
 * The natives of fw89.m3g.Render for the host's JDK (test_m3g_java.py): the same renderer
 * (services/java/src/m3g.c) behind JNI, whose names are KNI's. The checks of m3g_kni.c are
 * not repeated: the callers are FW89's own classes and the test's MIDlet.
 */
#include <jni.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <zlib.h>

#include "m3g.h"

#define MAX_PIN 16

struct pins {
	JNIEnv *env;
	int n;
	jarray a[MAX_PIN];
	void *p[MAX_PIN];
};

static void *pin(struct pins *s, jarray a) {
	if (!a)
		return NULL;
	void *p = (*s->env)->GetPrimitiveArrayCritical(s->env, a, NULL);
	s->a[s->n] = a;
	s->p[s->n++] = p;
	return p;
}

static void unpin(struct pins *s) {
	while (s->n > 0) {
		s->n--;
		(*s->env)->ReleasePrimitiveArrayCritical(s->env, s->a[s->n], s->p[s->n], 0);
	}
}

static jint len(JNIEnv *env, jarray a) {
	return a ? (*env)->GetArrayLength(env, a) : 0;
}

JNIEXPORT void JNICALL Java_fw89_m3g_Render_draw(JNIEnv *env, jclass cls, jintArray dst, jint scan,
                                                  jshortArray depth, jintArray st, jfloatArray fl,
                                                  jobject pos, jobject nrm, jobject col,
                                                  jobject tc0, jobject tc1, jintArray tex0,
                                                  jintArray tex1, jintArray indices,
                                                  jintArray lengths, jintArray scratch) {
	(void)cls;
	struct pins s = {env, 0, {0}, {0}};
	struct m3g_target t = {pin(&s, dst), scan, pin(&s, depth)};
	struct m3g_draw d;
	memset(&d, 0, sizeof(d));
	d.st = pin(&s, st);
	d.fl = pin(&s, fl);
	d.pos = (struct m3g_array){pin(&s, pos), d.st[S_POS_TYPE], 3};
	if (d.st[S_FLAGS] & F_LIGHTING)
		d.nrm = (struct m3g_array){pin(&s, nrm), d.st[S_NRM_TYPE], 3};
	if (d.st[S_COL_TYPE]) {
		int ct = d.st[S_COL_TYPE];
		d.col = (struct m3g_array){pin(&s, col), ct == 1 ? 17 : 4, d.st[S_COL_COMPS]};
	}
	jobject tc[2] = {tc0, tc1};
	jintArray tex[2] = {tex0, tex1};
	for (int u = 0; u < 2; u++) {
		const int32_t *ts = &d.st[S_TEX + u * S_TEX_SIZE];
		if (!ts[TX_ON])
			continue;
		d.tex[u] = pin(&s, tex[u]);
		d.tc[u] = (struct m3g_array){pin(&s, tc[u]), ts[TX_TYPE], ts[TX_COMPS]};
	}
	d.indices = pin(&s, indices);
	d.lengths = pin(&s, lengths);
	d.nlengths = len(env, lengths);
	d.scratch = pin(&s, scratch);
	if (len(env, depth) < len(env, dst))
		t.depth = NULL;
	m3g_draw(&t, &d);
	unpin(&s);
}

JNIEXPORT void JNICALL Java_fw89_m3g_Render_clear(JNIEnv *env, jclass cls, jintArray dst, jint scan,
                                                   jshortArray depth, jint x0, jint y0, jint x1,
                                                   jint y1, jint argb, jboolean color,
                                                   jboolean dz, jboolean ta) {
	(void)cls;
	struct pins s = {env, 0, {0}, {0}};
	struct m3g_target t = {pin(&s, dst), scan, pin(&s, depth)};
	if (len(env, depth) < len(env, dst))
		t.depth = NULL;
	if (x1 > x0 && y1 > y0)
		m3g_clear(&t, x0, y0, x1, y1, (uint32_t)argb, color, dz, ta);
	unpin(&s);
}

JNIEXPORT void JNICALL Java_fw89_m3g_Render_background(JNIEnv *env, jclass cls, jintArray dst,
                                                        jint scan, jintArray st, jintArray img) {
	(void)cls;
	struct pins s = {env, 0, {0}, {0}};
	struct m3g_target t = {pin(&s, dst), scan, NULL};
	m3g_background(&t, pin(&s, st), pin(&s, img));
	unpin(&s);
}

JNIEXPORT void JNICALL Java_fw89_m3g_Render_sprite(JNIEnv *env, jclass cls, jintArray dst,
                                                    jint scan, jshortArray depth, jintArray img,
                                                    jintArray st) {
	(void)cls;
	struct pins s = {env, 0, {0}, {0}};
	struct m3g_target t = {pin(&s, dst), scan, pin(&s, depth)};
	if (len(env, depth) < len(env, dst))
		t.depth = NULL;
	m3g_sprite(&t, pin(&s, img), pin(&s, st));
	unpin(&s);
}

JNIEXPORT void JNICALL Java_fw89_m3g_Render_morph(JNIEnv *env, jclass cls, jintArray out,
                                                   jobject src, jint type, jint n, jint w,
                                                   jboolean first) {
	(void)cls;
	struct pins s = {env, 0, {0}, {0}};
	int32_t *o = pin(&s, out);
	m3g_morph(o, pin(&s, src), type, n, w, first);
	unpin(&s);
}

JNIEXPORT void JNICALL Java_fw89_m3g_Render_skin(JNIEnv *env, jclass cls, jintArray pos,
                                                  jintArray nrm, jobject spos, jint ptype,
                                                  jobject snrm, jint ntype, jint n,
                                                  jfloatArray mats, jintArray ranges, jint bones,
                                                  jintArray wsum) {
	(void)cls;
	struct pins s = {env, 0, {0}, {0}};
	int32_t *p = pin(&s, pos), *q = pin(&s, nrm);
	const void *sp = pin(&s, spos), *sn = q ? pin(&s, snrm) : NULL;
	m3g_skin(p, q, sp, ptype, sn, ntype, n, pin(&s, mats), pin(&s, ranges), bones,
	         pin(&s, wsum));
	unpin(&s);
}

JNIEXPORT jint JNICALL Java_fw89_m3g_Render_inflate(JNIEnv *env, jclass cls, jbyteArray src,
                                                     jint off, jint n, jbyteArray dst) {
	(void)cls;
	struct pins s = {env, 0, {0}, {0}};
	const uint8_t *in = pin(&s, src);
	uint8_t *out = pin(&s, dst);
	uLongf outlen = (uLongf)len(env, dst);
	int r = uncompress(out, &outlen, in + off, (uLong)n);
	unpin(&s);
	return r == Z_OK ? (jint)outlen : -1;
}
