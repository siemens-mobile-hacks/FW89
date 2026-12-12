/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

/*
 * FW89's M3G (doc/java.md "M3G"): 4x4 matrices as float[16], row by row, acting on column
 * vectors; quaternions as float[4] (x, y, z, w); the functions CLDC 1.1's Math lacks.
 */
final class Mat {
	private Mat() {
	}

	static final float PI = 3.14159265f;

	static void identity(float[] m) {
		for (int i = 0; i < 16; i++)
			m[i] = (i % 5) == 0 ? 1f : 0f;
	}

	static boolean isIdentity(float[] m) {
		for (int i = 0; i < 16; i++) {
			if (m[i] != ((i % 5) == 0 ? 1f : 0f))
				return false;
		}
		return true;
	}

	/* out = a * b; out may be a or b. */
	static void mul(float[] out, float[] a, float[] b) {
		float r0, r1, r2, r3;
		float[] t = (out == a || out == b) ? new float[16] : out;
		for (int i = 0; i < 4; i++) {
			r0 = a[i * 4];
			r1 = a[i * 4 + 1];
			r2 = a[i * 4 + 2];
			r3 = a[i * 4 + 3];
			for (int j = 0; j < 4; j++)
				t[i * 4 + j] = r0 * b[j] + r1 * b[4 + j] + r2 * b[8 + j] + r3 * b[12 + j];
		}
		if (t != out)
			System.arraycopy(t, 0, out, 0, 16);
	}

	/* out = inverse(m); false when m is singular (out unchanged). */
	static boolean invert(float[] out, float[] m) {
		float[] inv = new float[16];
		inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15]
				+ m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
		inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15]
				- m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
		inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15]
				+ m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
		inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14]
				- m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
		inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15]
				- m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
		inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15]
				+ m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
		inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15]
				- m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
		inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14]
				+ m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
		inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15]
				+ m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
		inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15]
				- m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
		inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15]
				+ m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
		inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14]
				- m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
		inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11]
				- m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
		inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11]
				+ m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
		inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11]
				- m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
		inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10]
				+ m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
		float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
		if (det == 0f || det != det)
			return false;
		det = 1f / det;
		for (int i = 0; i < 16; i++)
			out[i] = inv[i] * det;
		return true;
	}

	static void transpose(float[] m) {
		float t;
		for (int i = 0; i < 4; i++) {
			for (int j = i + 1; j < 4; j++) {
				t = m[i * 4 + j];
				m[i * 4 + j] = m[j * 4 + i];
				m[j * 4 + i] = t;
			}
		}
	}

	/* A rotation of angle degrees about the axis (normalised here). */
	static void rotation(float[] m, float angle, float ax, float ay, float az) {
		identity(m);
		if (angle == 0f)
			return;
		float len = (float) Math.sqrt(ax * ax + ay * ay + az * az);
		if (len == 0f)
			return;
		ax /= len;
		ay /= len;
		az /= len;
		float r = angle * 0.017453292f;
		float c = cos(r), s = sin(r), t = 1f - c;
		m[0] = t * ax * ax + c;
		m[1] = t * ax * ay - s * az;
		m[2] = t * ax * az + s * ay;
		m[4] = t * ax * ay + s * az;
		m[5] = t * ay * ay + c;
		m[6] = t * ay * az - s * ax;
		m[8] = t * ax * az - s * ay;
		m[9] = t * ay * az + s * ax;
		m[10] = t * az * az + c;
	}

	/* The rotation of a unit quaternion. */
	static void fromQuat(float[] m, float[] q) {
		float x = q[0], y = q[1], z = q[2], w = q[3];
		identity(m);
		m[0] = 1 - 2 * (y * y + z * z);
		m[1] = 2 * (x * y - z * w);
		m[2] = 2 * (x * z + y * w);
		m[4] = 2 * (x * y + z * w);
		m[5] = 1 - 2 * (x * x + z * z);
		m[6] = 2 * (y * z - x * w);
		m[8] = 2 * (x * z - y * w);
		m[9] = 2 * (y * z + x * w);
		m[10] = 1 - 2 * (x * x + y * y);
	}

	static void quatFromAxisAngle(float[] q, float angle, float ax, float ay, float az) {
		float len = (float) Math.sqrt(ax * ax + ay * ay + az * az);
		if (angle == 0f || len == 0f) {
			q[0] = q[1] = q[2] = 0f;
			q[3] = 1f;
			return;
		}
		float half = angle * 0.008726646f;
		float s = sin(half) / len;
		q[0] = ax * s;
		q[1] = ay * s;
		q[2] = az * s;
		q[3] = cos(half);
	}

	/* out = a * b (apply b, then a). */
	static void quatMul(float[] out, float[] a, float[] b) {
		float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
		float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
		float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
		float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
		out[0] = x;
		out[1] = y;
		out[2] = z;
		out[3] = w;
	}

	/* Normalises q; a zero quaternion becomes the identity. */
	static void quatNormalize(float[] q) {
		float len = (float) Math.sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
		if (len == 0f || len != len) {
			q[0] = q[1] = q[2] = 0f;
			q[3] = 1f;
			return;
		}
		for (int i = 0; i < 4; i++)
			q[i] /= len;
	}

	/* The angle (degrees) and axis of a unit quaternion, into out[0..3]. */
	static void quatToAxisAngle(float[] q, float[] out) {
		float w = q[3];
		if (w > 1f)
			w = 1f;
		else if (w < -1f)
			w = -1f;
		float s = (float) Math.sqrt(1f - w * w);
		if (s < 1e-6f) {
			out[0] = 0f;
			out[1] = 0f;
			out[2] = 0f;
			out[3] = 1f;
			return;
		}
		out[0] = (float) Math.toDegrees(2.0 * acos(w));
		out[1] = q[0] / s;
		out[2] = q[1] / s;
		out[3] = q[2] / s;
	}

	static void slerp(float[] out, float[] a, float[] b, float t) {
		float bx = b[0], by = b[1], bz = b[2], bw = b[3];
		float cos = a[0] * bx + a[1] * by + a[2] * bz + a[3] * bw;
		if (cos < 0f) {
			cos = -cos;
			bx = -bx;
			by = -by;
			bz = -bz;
			bw = -bw;
		}
		float k0, k1;
		if (cos > 0.9995f) {
			k0 = 1f - t;
			k1 = t;
		} else {
			float ang = (float) acos(cos);
			float s = sin(ang);
			k0 = sin((1f - t) * ang) / s;
			k1 = sin(t * ang) / s;
		}
		out[0] = k0 * a[0] + k1 * bx;
		out[1] = k0 * a[1] + k1 * by;
		out[2] = k0 * a[2] + k1 * bz;
		out[3] = k0 * a[3] + k1 * bw;
	}

	/* log of a unit quaternion (a pure quaternion, w = 0). */
	static void quatLog(float[] out, float[] q) {
		float s = (float) Math.sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
		float k = s > 1e-6f ? (float) atan2(s, q[3]) / s : 1f;
		out[0] = q[0] * k;
		out[1] = q[1] * k;
		out[2] = q[2] * k;
		out[3] = 0f;
	}

	static void quatExp(float[] out, float[] q) {
		float a = (float) Math.sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
		float k = a > 1e-6f ? sin(a) / a : 1f;
		out[0] = q[0] * k;
		out[1] = q[1] * k;
		out[2] = q[2] * k;
		out[3] = cos(a);
	}

	/* sin, cos and tan in float, not Math's: phoneME's double ones return garbage on FW89
	   (doc/java.md "M3G"), and float is the faster in software. Reduced to [-pi/4, pi/4]
	   by quadrant, then Taylor series to x^11 and x^10 (error below 1e-7). */
	static float sin(float x) {
		return sincos(x, 0);
	}

	static float cos(float x) {
		return sincos(x, 1);
	}

	static float tan(float x) {
		float c = cos(x);
		return c == 0f ? 1e30f : sin(x) / c;
	}

	private static float sincos(float x, int shift) {
		float k = x * 0.63661977f; /* 2 / pi */
		int q = (int) (k >= 0 ? k + 0.5f : k - 0.5f);
		float r = (x - q * 1.5703125f) - q * 4.8382679e-4f; /* pi / 2 in two parts */
		q += shift;
		float r2 = r * r;
		float v;
		if ((q & 1) == 0)
			v = r * (1f - r2 / 6f * (1f - r2 / 20f * (1f - r2 / 42f * (1f - r2 / 72f *
				(1f - r2 / 110f)))));
		else
			v = 1f - r2 / 2f * (1f - r2 / 12f * (1f - r2 / 30f * (1f - r2 / 56f *
				(1f - r2 / 90f))));
		return (q & 2) == 0 ? v : -v;
	}

	static double floor(double x) {
		long i = (long) x;
		return i > x ? i - 1 : i;
	}

	static double atan(double x) {
		boolean neg = x < 0;
		if (neg)
			x = -x;
		boolean inv = x > 1.0;
		if (inv)
			x = 1.0 / x;
		/* Reduce to |x| <= tan(pi/12), then the series. */
		boolean red = x > 0.2679491924311227;
		if (red)
			x = (x * 1.7320508075688772 - 1.0) / (x + 1.7320508075688772);
		double x2 = x * x;
		double r = x * (1.0 - x2 * (1.0 / 3 - x2 * (1.0 / 5 - x2 * (1.0 / 7 - x2 * (1.0 / 9
				- x2 * (1.0 / 11 - x2 / 13))))));
		if (red)
			r += Math.PI / 6;
		if (inv)
			r = Math.PI / 2 - r;
		return neg ? -r : r;
	}

	static double atan2(double y, double x) {
		if (x > 0)
			return atan(y / x);
		if (x < 0)
			return y >= 0 ? atan(y / x) + Math.PI : atan(y / x) - Math.PI;
		return y > 0 ? Math.PI / 2 : y < 0 ? -Math.PI / 2 : 0.0;
	}

	static double acos(double x) {
		if (x >= 1.0)
			return 0.0;
		if (x <= -1.0)
			return Math.PI;
		return atan2(Math.sqrt(1.0 - x * x), x);
	}

	static double exp(double x) {
		if (x > 700)
			return Double.POSITIVE_INFINITY;
		if (x < -700)
			return 0.0;
		/* e^x = 2^k * e^r, |r| <= ln2 / 2 */
		int k = (int) floor(x / 0.6931471805599453 + 0.5);
		double r = x - k * 0.6931471805599453;
		double s = 1.0, term = 1.0;
		for (int i = 1; i < 14; i++) {
			term *= r / i;
			s += term;
		}
		double p = 1.0;
		double b = k >= 0 ? 2.0 : 0.5;
		for (int n = k >= 0 ? k : -k; n > 0; n >>= 1) {
			if ((n & 1) != 0)
				p *= b;
			b *= b;
		}
		return s * p;
	}

	static double log(double x) {
		if (x <= 0)
			return Double.NEGATIVE_INFINITY;
		int k = 0;
		while (x > 2.0) {
			x *= 0.5;
			k++;
		}
		while (x < 1.0) {
			x *= 2.0;
			k--;
		}
		/* ln x = 2 atanh((x - 1) / (x + 1)) */
		double y = (x - 1) / (x + 1), y2 = y * y, s = 0, t = y;
		for (int i = 1; i < 40; i += 2) {
			s += t / i;
			t *= y2;
		}
		return 2 * s + k * 0.6931471805599453;
	}

	static double pow(double x, double y) {
		if (y == 0)
			return 1.0;
		if (x <= 0)
			return 0.0;
		return exp(y * log(x));
	}

	/* v[off..off+3] = m * v[off..off+3] */
	static void transform4(float[] m, float[] v, int off) {
		float x = v[off], y = v[off + 1], z = v[off + 2], w = v[off + 3];
		for (int i = 0; i < 4; i++)
			v[off + i] = m[i * 4] * x + m[i * 4 + 1] * y + m[i * 4 + 2] * z + m[i * 4 + 3] * w;
	}

	static float clamp01(float v) {
		return v < 0f ? 0f : v > 1f ? 1f : v;
	}

	static int colorByte(float v) {
		return (int) (clamp01(v) * 255f + 0.5f);
	}
}
