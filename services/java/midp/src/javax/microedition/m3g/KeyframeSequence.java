/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class KeyframeSequence extends Object3D {
	public static final int CONSTANT = 192;
	public static final int LOOP = 193;
	public static final int LINEAR = 176;
	public static final int SLERP = 177;
	public static final int SPLINE = 178;
	public static final int SQUAD = 179;
	public static final int STEP = 180;

	final int count, components, interpolation;
	final int[] times;
	final float[] values;
	int first, last, duration, repeat = CONSTANT;

	public KeyframeSequence(int numKeyframes, int numComponents, int interpolation) {
		if (numKeyframes < 1 || numComponents < 1)
			throw new IllegalArgumentException();
		if (interpolation < LINEAR || interpolation > STEP)
			throw new IllegalArgumentException();
		if ((interpolation == SLERP || interpolation == SQUAD) && numComponents != 4)
			throw new IllegalArgumentException();
		count = numKeyframes;
		components = numComponents;
		this.interpolation = interpolation;
		times = new int[numKeyframes];
		values = new float[numKeyframes * numComponents];
		last = numKeyframes - 1;
	}

	Object3D dup() {
		KeyframeSequence s = new KeyframeSequence(count, components, interpolation);
		copyTo(s);
		System.arraycopy(times, 0, s.times, 0, count);
		System.arraycopy(values, 0, s.values, 0, values.length);
		s.first = first;
		s.last = last;
		s.duration = duration;
		s.repeat = repeat;
		return s;
	}

	public void setKeyframe(int index, int time, float[] value) {
		if (value == null)
			throw new NullPointerException();
		if (index < 0 || index >= count)
			throw new IndexOutOfBoundsException();
		if (value.length < components || time < 0)
			throw new IllegalArgumentException();
		times[index] = time;
		System.arraycopy(value, 0, values, index * components, components);
		if (interpolation == SLERP || interpolation == SQUAD) {
			float[] q = new float[4];
			System.arraycopy(values, index * 4, q, 0, 4);
			Mat.quatNormalize(q);
			System.arraycopy(q, 0, values, index * 4, 4);
		}
	}

	public int getKeyframe(int index, float[] value) {
		if (index < 0 || index >= count)
			throw new IndexOutOfBoundsException();
		if (value != null) {
			if (value.length < components)
				throw new IllegalArgumentException();
			System.arraycopy(values, index * components, value, 0, components);
		}
		return times[index];
	}

	public void setValidRange(int first, int last) {
		if (first < 0 || first >= count || last < 0 || last >= count)
			throw new IndexOutOfBoundsException();
		this.first = first;
		this.last = last;
	}

	public int getValidRangeFirst() {
		return first;
	}

	public int getValidRangeLast() {
		return last;
	}

	public void setDuration(int duration) {
		if (duration <= 0)
			throw new IllegalArgumentException();
		this.duration = duration;
	}

	public int getDuration() {
		return duration;
	}

	public void setRepeatMode(int mode) {
		if (mode != CONSTANT && mode != LOOP)
			throw new IllegalArgumentException();
		repeat = mode;
	}

	public int getRepeatMode() {
		return repeat;
	}

	public int getComponentCount() {
		return components;
	}

	public int getKeyframeCount() {
		return count;
	}

	public int getInterpolationType() {
		return interpolation;
	}

	/* The valid keyframes in order: first..last, wrapping around the end. */
	private int validCount() {
		return last >= first ? last - first + 1 : count - first + last + 1;
	}

	private int key(int i) {
		return (first + i) % count;
	}

	/* The value at sequence time t into out; returns the time (ms) it stays valid. */
	int sample(float t, float[] out) {
		if (duration <= 0)
			throw new IllegalStateException();
		int n = validCount();
		int c = components;
		if (repeat == LOOP) {
			float d = duration;
			t = t - d * (float) Math.floor(t / d);
		}
		int t0 = times[key(0)], tn = times[key(n - 1)];
		if (n == 1 || (repeat == CONSTANT && t <= t0)) {
			System.arraycopy(values, key(0) * c, out, 0, c);
			return n == 1 ? Integer.MAX_VALUE : 0;
		}
		if (repeat == CONSTANT && t >= tn) {
			System.arraycopy(values, key(n - 1) * c, out, 0, c);
			return Integer.MAX_VALUE;
		}
		/* The segment i..i+1 holding t; in a loop, n-1..0 wraps over the duration. */
		int i;
		float ta, tb;
		if (repeat == LOOP && (t < t0 || t >= tn)) {
			i = n - 1;
			ta = tn;
			tb = t0 + duration;
			if (t < t0)
				t += duration;
		} else {
			i = 0;
			while (i < n - 2 && t >= times[key(i + 1)])
				i++;
			ta = times[key(i)];
			tb = times[key(i + 1)];
		}
		int a = key(i), b = key((i + 1) % n);
		float s = tb > ta ? (t - ta) / (tb - ta) : 0f;
		switch (interpolation) {
		case STEP:
			System.arraycopy(values, a * c, out, 0, c);
			return (int) (tb - t);
		case LINEAR:
			for (int k = 0; k < c; k++)
				out[k] = values[a * c + k] + s * (values[b * c + k] - values[a * c + k]);
			break;
		case SLERP: {
			float[] qa = new float[4], qb = new float[4];
			System.arraycopy(values, a * 4, qa, 0, 4);
			System.arraycopy(values, b * 4, qb, 0, 4);
			Mat.slerp(out, qa, qb, s);
			break;
		}
		case SPLINE:
			spline(i, n, s, ta, tb, out);
			break;
		case SQUAD:
			squad(i, n, s, ta, tb, out);
			break;
		}
		return 0;
	}

	/* The time between valid keys j and j+1 (wrapping over the duration in a loop). */
	private float span(int j, int n) {
		if (j < 0)
			j += n;
		if (j >= n - 1) {
			return repeat == LOOP ? (float) (times[key(0)] + duration - times[key(n - 1)]) : 0f;
		}
		return (float) (times[key(j + 1)] - times[key(j)]);
	}

	/* Keys i-1 and i+2, clamped at the ends of a CONSTANT sequence. */
	private int neighbour(int j, int n) {
		if (repeat == LOOP)
			return key(((j % n) + n) % n);
		return key(j < 0 ? 0 : j >= n ? n - 1 : j);
	}

	/* Catmull-Rom with the tangents scaled to the lengths of the segments (Kochanek-Bartels
	   with no tension, continuity or bias). */
	private void spline(int i, int n, float s, float ta, float tb, float[] out) {
		int c = components;
		int p0 = neighbour(i - 1, n), p1 = key(i), p2 = key((i + 1) % n), p3 = neighbour(i + 2, n);
		float d = tb - ta;
		float dPrev = span(i - 1, n), dNext = span(i + 1, n);
		boolean edgeA = repeat != LOOP && i == 0;
		boolean edgeB = repeat != LOOP && i + 1 >= n - 1;
		float s2 = s * s, s3 = s2 * s;
		float h1 = 2 * s3 - 3 * s2 + 1, h2 = -2 * s3 + 3 * s2, h3 = s3 - 2 * s2 + s, h4 = s3 - s2;
		float fa = edgeA || dPrev + d == 0f ? 0f : 2f * d / (dPrev + d);
		float fb = edgeB || d + dNext == 0f ? 0f : 2f * d / (d + dNext);
		for (int k = 0; k < c; k++) {
			float v0 = values[p0 * c + k], v1 = values[p1 * c + k];
			float v2 = values[p2 * c + k], v3 = values[p3 * c + k];
			float ta1 = fa * 0.5f * (v2 - v0);
			float tb2 = fb * 0.5f * (v3 - v1);
			out[k] = h1 * v1 + h2 * v2 + h3 * ta1 + h4 * tb2;
		}
	}

	private void quat(int k, float[] q) {
		System.arraycopy(values, k * 4, q, 0, 4);
	}

	/* The inner quadrangle point of key j: q_j exp(-(log(q_j^-1 q_j+1) + log(q_j^-1 q_j-1)) / 4),
	   with the incoming and outgoing segments weighted by their lengths. */
	private void inner(int j, int n, float[] out) {
		float[] q = new float[4], qp = new float[4], qn = new float[4];
		quat(neighbour(j, n), q);
		quat(neighbour(j - 1, n), qp);
		quat(neighbour(j + 1, n), qn);
		float[] inv = {-q[0], -q[1], -q[2], q[3]};
		float[] a = new float[4], b = new float[4];
		Mat.quatMul(a, inv, qn);
		Mat.quatMul(b, inv, qp);
		Mat.quatLog(a, a);
		Mat.quatLog(b, b);
		float dPrev = span(j - 1, n), dNext = span(j, n);
		float wa = 0.5f, wb = 0.5f;
		if (dPrev + dNext > 0f) {
			wa = 2f * dPrev / (dPrev + dNext) * 0.5f;
			wb = 2f * dNext / (dPrev + dNext) * 0.5f;
		}
		float[] e = new float[4];
		for (int k = 0; k < 3; k++)
			e[k] = -(a[k] * wa + b[k] * wb) * 0.5f;
		Mat.quatExp(e, e);
		Mat.quatMul(out, q, e);
		Mat.quatNormalize(out);
	}

	private void squad(int i, int n, float s, float ta, float tb, float[] out) {
		float[] q1 = new float[4], q2 = new float[4], a = new float[4], b = new float[4];
		quat(key(i), q1);
		quat(key((i + 1) % n), q2);
		inner(i, n, a);
		inner(i + 1, n, b);
		float[] x = new float[4], y = new float[4];
		Mat.slerp(x, q1, q2, s);
		Mat.slerp(y, a, b, s);
		Mat.slerp(out, x, y, 2f * s * (1f - s));
	}
}
