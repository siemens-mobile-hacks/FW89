/* SPDX-License-Identifier: MIT */
/*
 * The C model of dsp/aac/synth.asm: the same operations in the same order, so the PCM matches the
 * DSP's word for word (doc/aac-dsp.md). x * c, a 32-bit value times a 16-bit factor, is
 * floor(x * c / 65536) as the DSP's two multiplies form it; sums stay below 2^35, within its
 * 36-bit accumulator, and a stored value keeps its low 32 bits. Shifts by a job's amount are
 * clamped to -32..32, as the DSP clamps sv. The tables are the DSP's, read by their XRAM
 * addresses.
 */
#include <audiod/aac_synth.h>

#include <stdint.h>
#include <string.h>

#include "aac_synth_tables.h"

#define LONG_PREV  0
#define SHORT_CUR  3
#define SLOT_ONE   4
#define SLOT_ZERO  5
/* The windowed IMDCT output y * w / 65536 is PCM with 11 fractional bits, the overlap (PCM / 2)
 * with 12. Each run adds the rounding term of what it makes, or the carry that holds it. */
#define PCM_BITS   11
#define PCM_ROUND  (1 << (PCM_BITS - 1))
#define OV_ROUND   (1 << PCM_BITS)

static int32_t wrap(int64_t v) {
	return (int32_t)(uint32_t)v;
}

static int64_t mac(int64_t acc, int32_t x, int16_t c) {
	return acc + (((int64_t)c * x) >> 16);
}

/* Left by s, or arithmetically right by -s. */
static int64_t shift(int64_t v, int s) {
	s = s > 32 ? 32 : s < -32 ? -32 : s;
	if (s >= 0)
		return (int64_t)((uint64_t)v << s);
	return v >> -s;
}

static uint16_t word(unsigned addr) {
	if (addr >= AAC_DSP_TAB_B && addr < AAC_DSP_TAB_B + sizeof(aac_synth_tab_b) / 2)
		return aac_synth_tab_b[addr - AAC_DSP_TAB_B];
	return aac_synth_tab_a[addr - AAC_DSP_TAB_A];
}

static int16_t q15(unsigned addr) {
	return (int16_t)word(addr);
}

static int32_t p43(unsigned q) {
	if (q > AAC_VALUE_MAX)
		return 0;
	if (q >= 256) {
		unsigned i = 2 * (q - 256);
		return (int32_t)(aac_synth_high[i] | (uint32_t)aac_synth_high[i + 1] << 16);
	}
	unsigned at = AAC_DSP_P43 + 2 * q;
	return (int32_t)(word(at) | (uint32_t)word(at + 1) << 16);
}

static int16_t frac(int gain) {
	return q15(AAC_DSP_FRAC + (unsigned)(gain & 3));
}

static int gain_shift(int gain) {
	return (gain >> 2) - 12;
}

void aac_synth_reset(struct aac_synth *s) {
	memset(s, 0, sizeof(*s));
}

/* The words of a channel, or SIZE_MAX if its counts are malformed. */
static size_t channel_words(const uint16_t *job, int ch, bool dequant) {
	unsigned count = job[AAC_JOB_COUNT0 + ch], segs = job[AAC_JOB_SEGS0 + ch];

	if (count > AAC_SYNTH_SAMPLES)
		return SIZE_MAX;
	if (!dequant)
		return segs == (count + 15) / 16 ? segs + count : SIZE_MAX;
	return segs * AAC_SEG_WORDS + count + job[AAC_JOB_PATCH0 + ch] * AAC_PATCH_WORDS +
	       job[AAC_JOB_TNS0 + ch];
}

size_t aac_synth_job_words(const uint16_t *job) {
	uint16_t flags = job[AAC_JOB_FLAGS];
	int channels = flags & AAC_JOB_STEREO ? 2 : 1;
	size_t words = AAC_JOB_HEADER;

	if (channels == 1 && job[AAC_JOB_STEREO_BANDS])
		return 0;
	for (int ch = 0; ch < channels; ch++) {
		size_t n = channel_words(job, ch, flags & AAC_JOB_DEQUANT);
		if (n == SIZE_MAX)
			return 0;
		words += n;
	}
	words += job[AAC_JOB_STEREO_BANDS] * (size_t)AAC_ST_WORDS;
	return words <= AAC_JOB_MAX_WORDS ? words : 0;
}

static bool span_ok(unsigned first, unsigned len) {
	unsigned windows = (first >> AAC_SEG_WINDOWS_SHIFT) + 1;
	first &= (1u << AAC_SEG_WINDOWS_SHIFT) - 1;
	return first + (windows - 1) * 128 + len <= AAC_SYNTH_SAMPLES &&
	       (windows == 1 || first % 128 + len <= 128);
}

/* The channel's spectrum from its words; the words after them, or NULL if malformed. */
static const uint16_t *load(int32_t *x, const uint16_t *job, int ch, const uint16_t *p,
        const uint16_t **tns) {
	unsigned count = job[AAC_JOB_COUNT0 + ch], segs = job[AAC_JOB_SEGS0 + ch];

	memset(x, 0, AAC_SYNTH_SAMPLES * sizeof(*x));
	if (!(job[AAC_JOB_FLAGS] & AAC_JOB_DEQUANT)) {
		const uint16_t *mant = p + segs;
		for (unsigned i = 0; i < count; i++) {
			unsigned e = p[i / 16];
			if (e > 16)
				return NULL;
			x[i] = wrap((int64_t)(int16_t)mant[i] * ((int64_t)1 << e));
		}
		*tns = NULL;
		return mant + count;
	}
	const uint16_t *values = p + segs * AAC_SEG_WORDS;
	unsigned at = 0;
	for (unsigned g = 0; g < segs; g++, p += AAC_SEG_WORDS) {
		unsigned first = p[0], len = p[1], windows = (first >> AAC_SEG_WINDOWS_SHIFT) + 1;
		int gain = (int16_t)p[2], sh = gain_shift(gain);
		int16_t f = frac(gain);
		if (!span_ok(first, len) || at + windows * len > count)
			return NULL;
		first &= (1u << AAC_SEG_WINDOWS_SHIFT) - 1;
		for (unsigned w = 0; w < windows; w++) {
			for (unsigned i = 0; i < len; i++) {
				uint16_t h = values[at++];
				int64_t v = shift(mac(0, p43(h & 0x1ff), f), sh);
				x[first + 128 * w + i] = wrap(h & AAC_VALUE_SIGN ? -v : v);
			}
		}
	}
	if (at != count)
		return NULL;
	p = values + count;
	for (unsigned i = 0; i < job[AAC_JOB_PATCH0 + ch]; i++, p += AAC_PATCH_WORDS) {
		if (p[0] >= AAC_SYNTH_SAMPLES)
			return NULL;
		x[p[0]] = (int32_t)(p[1] | (uint32_t)p[2] << 16);
	}
	*tns = p;
	return p + job[AAC_JOB_TNS0 + ch];
}

static bool stereo(int32_t *l, int32_t *r, const uint16_t *p, unsigned bands) {
	for (unsigned b = 0; b < bands; b++, p += AAC_ST_WORDS) {
		unsigned first = p[0], len = p[1], windows = (first >> AAC_SEG_WINDOWS_SHIFT) + 1;
		int16_t f = (int16_t)p[2];
		int sh = (int16_t)p[3];
		if (!span_ok(first, len))
			return false;
		first &= (1u << AAC_SEG_WINDOWS_SHIFT) - 1;
		for (unsigned w = 0; w < windows; w++) {
			for (unsigned i = 0; i < len; i++) {
				unsigned k = first + 128 * w + i;
				if (f) {
					r[k] = wrap(shift(mac(0, l[k], f), sh));
				} else {
					int32_t m = l[k], d = r[k];
					l[k] = wrap((int64_t)m + d);
					r[k] = wrap((int64_t)m - d);
				}
			}
		}
	}
	return true;
}

static bool tns(int32_t *x, const uint16_t *p, const uint16_t *end) {
	while (p < end) {
		if (end - p < AAC_TNS_WORDS)
			return false;
		unsigned first = p[0], len = p[1], order = p[2] & 0xff;
		int step = p[2] & AAC_TNS_DOWN ? -1 : 1, sh = (int16_t)p[3];
		const int16_t *a = (const int16_t *)(p + AAC_TNS_WORDS);
		p += AAC_TNS_WORDS + order;
		if (p > end || order > AAC_TNS_MAX_ORDER || first >= AAC_SYNTH_SAMPLES || !len ||
		        (step > 0 ? first + len > AAC_SYNTH_SAMPLES : len > first + 1))
			return false;
		for (unsigned i = 0; i < len; i++) {
			int n = (int)first + (int)i * step;
			int64_t acc = 0;
			for (unsigned j = 0; j < order && j < i; j++)
				acc = mac(acc, x[n - (int)(j + 1) * step], a[j]);
			x[n] = wrap(x[n] + shift(acc, sh));
		}
	}
	return true;
}

/* The DCT-IV of y[0..m) in place, its input shifted by e: pre-twiddle, complex FFT of m / 2,
 * post-twiddle. The results are 2^e / 4 times the transform. */
static void dct4(int32_t *y, unsigned m, int e) {
	bool lng = m == 1024;
	unsigned n = m / 2, fs = lng ? 1 : 4, bs = fs;
	unsigned f = lng ? AAC_DSP_SO : AAC_DSP_SE + 2, b = lng ? AAC_DSP_SO + 1023 : AAC_DSP_SE + 510;

	for (unsigned k = 0; k < m / 4; k++) {
		int16_t sk = q15(f), ck2 = q15(f + fs), ck = q15(b), sk2 = q15(b - bs);
		f += 2 * fs;
		b -= 2 * bs;
		int32_t a = y[2 * k], bv = y[m - 1 - 2 * k], c = y[m - 2 - 2 * k], d = y[2 * k + 1];
		y[2 * k] = wrap(shift(mac(mac(0, a, ck), bv, sk), e));
		y[2 * k + 1] = wrap(shift(mac(mac(0, bv, ck), a, (int16_t)-sk), e));
		y[m - 2 - 2 * k] = wrap(shift(mac(mac(0, c, ck2), d, sk2), e));
		y[m - 1 - 2 * k] = wrap(shift(mac(mac(0, d, ck2), c, (int16_t)-sk2), e));
	}
	for (unsigned i = 0, j = 0; i < n; i++) {
		if (i < j) {
			int32_t re = y[2 * i], im = y[2 * i + 1];
			y[2 * i] = y[2 * j];
			y[2 * i + 1] = y[2 * j + 1];
			y[2 * j] = re;
			y[2 * j + 1] = im;
		}
		unsigned bit = n / 2;
		while (bit && (j & bit)) {
			j ^= bit;
			bit >>= 1;
		}
		j |= bit;
	}
	for (unsigned h = 1; h < n; h *= 2) {
		for (unsigned k = 0; k < h; k++) {
			unsigned t = k * (1024 / h);
			int16_t alpha, beta;
			if (t <= 512) {
				alpha = q15(AAC_DSP_SE + 512 - t);
				beta = q15(AAC_DSP_SE + t);
			} else {
				alpha = (int16_t)-q15(AAC_DSP_SE + t - 512);
				beta = q15(AAC_DSP_SE + 1024 - t);
			}
			for (unsigned j = k; j < n; j += 2 * h) {
				int32_t *pa = y + 2 * j, *pb = y + 2 * (j + h);
				int64_t tr = mac(mac(0, pb[0], alpha), pb[1], beta) * 2;
				int64_t ti = mac(mac(0, pb[1], alpha), pb[0], (int16_t)-beta) * 2;
				int32_t ar = pa[0], ai = pa[1];
				pa[0] = wrap(ar + tr);
				pa[1] = wrap(ai + ti);
				pb[0] = wrap(ar - tr);
				pb[1] = wrap(ai - ti);
			}
		}
	}
	fs = bs = lng ? 1 : 8;
	f = AAC_DSP_SE;
	b = AAC_DSP_SE + 512;
	for (unsigned k = 0; k < m / 4; k++) {
		int16_t sk = q15(f), ck2 = q15(f + fs), ck = q15(b), sk2 = q15(b - bs);
		f += fs;
		b -= bs;
		int32_t zr = y[2 * k], zi = y[2 * k + 1], wr = y[m - 2 - 2 * k], wi = y[m - 1 - 2 * k];
		y[2 * k] = wrap(mac(mac(0, zr, ck), zi, sk));
		y[m - 1 - 2 * k] = wrap(mac(mac(0, zr, sk), zi, (int16_t)-ck));
		y[m - 2 - 2 * k] = wrap(mac(mac(0, wr, ck2), wi, sk2));
		y[2 * k + 1] = wrap(mac(mac(0, wr, sk2), wi, (int16_t)-ck2));
	}
}

static int16_t sat16(int64_t v) {
	return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

static void transform(struct aac_synth *s, int ch, uint16_t win, int16_t *pcm, int nch) {
	int32_t *x = s->x[ch];
	int16_t *ov = s->ov[ch];
	unsigned seq = win & 3, m = seq == 2 ? 128 : 1024;
	unsigned base[6], step[6];

	/* Full scale comes out of the FFT at 2^27: 16 times headroom for the overlap's aliasing and
	 * the coding noise, which bounds every stage of the FFT as well. */
	for (unsigned b = 0; b < AAC_SYNTH_SAMPLES; b += m)
		dct4(x + b, m, m == 1024 ? -1 : 2);
	for (unsigned slot = 0; slot < 4; slot++) {
		unsigned shape = slot & 1 ? (win >> 2) & 1 : (win >> 3) & 1;
		unsigned at = AAC_DSP_SHAPES + 2 * (2 * (slot >> 1) + shape);
		base[slot] = word(at);
		step[slot] = word(at + 1);
	}
	base[SLOT_ONE] = AAC_DSP_ONE;
	base[SLOT_ZERO] = AAC_DSP_ZERO;
	step[SLOT_ONE] = step[SLOT_ZERO] = 0;

	unsigned run = word(AAC_DSP_TPL + 2 * seq), runs = word(AAC_DSP_TPL + 2 * seq + 1);
	for (unsigned r = 0; r < runs; r++, run += 4) {
		uint16_t w0 = word(run), w1 = word(run + 1), w2 = word(run + 2);
		unsigned p = word(run + 3), slot = (w1 >> 11) & 7, count = w2 & 0x3ff;
		int ystep = w0 & 0x4000 ? -1 : 1, wstep = (int)step[slot] * (w1 & 0x4000 ? -1 : 1);
		int yp = w0 & 0x3ff;
		unsigned wp = base[slot] + (w1 & 0x7ff) * step[slot];
		for (unsigned done = 0; done < count; done += 64, p += 64) {
			int32_t *c = s->carry + (p & 127);
			int64_t round = p < 1024 ? PCM_ROUND : OV_ROUND;
			for (unsigned i = 0; i < 64; i++) {
				int64_t v = mac(0, x[yp], q15(wp));
				yp += ystep;
				wp = (unsigned)((int)wp + wstep);
				v = w0 & 0x8000 ? -v : v;
				if (w2 & 0x8000) {
					c[i] = wrap(v + round);
					continue;
				}
				v += w2 & 0x4000 ? c[i] : round;
				if (p < 1024)
					pcm[(p + i) * (unsigned)nch] =
					        sat16((v + (int64_t)ov[p + i] * (1 << (PCM_BITS + 1))) >> PCM_BITS);
				else
					ov[p - 1024 + i] = sat16(v >> (PCM_BITS + 1));
			}
		}
	}
}

int aac_synth_run(struct aac_synth *s, const uint16_t *job, size_t words, int16_t *pcm) {
	size_t need = aac_synth_job_words(job);
	if (!need || words < need)
		return -1;
	uint16_t flags = job[AAC_JOB_FLAGS];
	int channels = flags & AAC_JOB_STEREO ? 2 : 1;
	const uint16_t *p = job + AAC_JOB_HEADER, *filters[2] = {NULL, NULL};

	for (int ch = 0; ch < channels; ch++)
		if ((job[AAC_JOB_WIN0 + ch] & 3) > 3 || job[AAC_JOB_WIN0 + ch] > 15)
			return -1;
	if (flags & AAC_JOB_RESET)
		memset(s->ov, 0, sizeof(s->ov));
	for (int ch = 0; ch < channels; ch++) {
		p = load(s->x[ch], job, ch, p, &filters[ch]);
		if (!p)
			return -1;
	}
	if (channels == 2 && !stereo(s->x[0], s->x[1], p, job[AAC_JOB_STEREO_BANDS]))
		return -1;
	for (int ch = 0; ch < channels; ch++)
		if (filters[ch] && !tns(s->x[ch], filters[ch], filters[ch] + job[AAC_JOB_TNS0 + ch]))
			return -1;
	for (int ch = 0; ch < channels; ch++)
		transform(s, ch, job[AAC_JOB_WIN0 + ch], pcm + ch, channels);
	return 0;
}

int aac_synth_segment(uint16_t *seg, int first, int windows, int len, int gain, unsigned max) {
	if (max > AAC_VALUE_MAX || windows < 1 || windows > 8 || len < 0 || first < 0 ||
	        first >= AAC_SYNTH_SAMPLES || gain < AAC_SYNTH_GAIN_MIN)
		return -1;
	int sh = gain_shift(gain);
	if (sh > 0 && shift(mac(0, p43(max), frac(gain)), sh) > INT32_MAX)
		return -1;
	seg[0] = (uint16_t)(first | (windows - 1) << AAC_SEG_WINDOWS_SHIFT);
	seg[1] = (uint16_t)len;
	seg[2] = (uint16_t)gain;
	return 0;
}

/* floor(cbrt(v)) of a 64-bit value. */
static uint64_t icbrt(uint64_t v) {
	uint64_t r = 0;
	for (int s = 63; s >= 0; s -= 3) {
		r <<= 1;
		uint64_t b = 3 * r * (r + 1) + 1;
		if ((v >> s) >= b) {
			v -= b << s;
			r++;
		}
	}
	return r;
}

int32_t aac_synth_big(unsigned q, int gain, bool negative) {
	/* q^(4/3) * 2^19 = q * cbrt(q * 2^48) * 2^3, as P43 for the small ones */
	uint64_t pq = (uint64_t)q * icbrt((uint64_t)q << 48) << 3;
	int64_t v = shift((int64_t)((pq * (uint64_t)frac(gain)) >> 16), gain_shift(gain));
	if (v > INT32_MAX || v < 0)
		v = INT32_MAX;
	return negative ? (int32_t)-v : (int32_t)v;
}

size_t aac_synth_tns(uint16_t *w, int start, int len, bool down, int order, const int *lpc) {
	int32_t big = 0;
	int e = 0;

	if (order < 1 || order > AAC_TNS_MAX_ORDER)
		return 0;
	for (int j = 0; j < order; j++) {
		int32_t a = lpc[j] < 0 ? -lpc[j] : lpc[j];
		big = a > big ? a : big;
	}
	while (((int64_t)big + (16LL << e)) >> (5 + e) > 32767)
		e++;
	w[0] = (uint16_t)(down ? start + len - 1 : start);
	w[1] = (uint16_t)len;
	w[2] = (uint16_t)(order | (down ? AAC_TNS_DOWN : 0));
	w[3] = (uint16_t)(e + 1);
	for (int j = 0; j < order; j++) {
		int64_t a = lpc[j];
		w[AAC_TNS_WORDS + j] = (uint16_t)(int16_t)((a + (16LL << e)) >> (5 + e));
	}
	return AAC_TNS_WORDS + (size_t)order;
}

void aac_synth_intensity(int sf, bool negative, uint16_t *factor, uint16_t *shift_out) {
	int is = -sf;
	int16_t f = frac(is);
	*factor = (uint16_t)(negative ? -f : f);
	*shift_out = (uint16_t)((is >> 2) + 2);
}
