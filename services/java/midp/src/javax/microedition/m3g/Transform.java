/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Transform {
	final float[] m = new float[16];

	public Transform() {
		Mat.identity(m);
	}

	public Transform(Transform transform) {
		set(transform);
	}

	public void setIdentity() {
		Mat.identity(m);
	}

	public void set(Transform transform) {
		if (transform == null)
			throw new NullPointerException();
		System.arraycopy(transform.m, 0, m, 0, 16);
	}

	public void set(float[] matrix) {
		if (matrix == null)
			throw new NullPointerException();
		if (matrix.length < 16)
			throw new IllegalArgumentException();
		System.arraycopy(matrix, 0, m, 0, 16);
	}

	public void get(float[] matrix) {
		if (matrix == null)
			throw new NullPointerException();
		if (matrix.length < 16)
			throw new IllegalArgumentException();
		System.arraycopy(m, 0, matrix, 0, 16);
	}

	public void invert() {
		if (!Mat.invert(m, m))
			throw new ArithmeticException();
	}

	public void transpose() {
		Mat.transpose(m);
	}

	public void postMultiply(Transform transform) {
		if (transform == null)
			throw new NullPointerException();
		Mat.mul(m, m, transform.m);
	}

	public void postScale(float sx, float sy, float sz) {
		for (int i = 0; i < 4; i++) {
			m[i * 4] *= sx;
			m[i * 4 + 1] *= sy;
			m[i * 4 + 2] *= sz;
		}
	}

	public void postRotate(float angle, float ax, float ay, float az) {
		if (angle == 0f)
			return;
		if (ax == 0f && ay == 0f && az == 0f)
			throw new IllegalArgumentException();
		float[] r = new float[16];
		Mat.rotation(r, angle, ax, ay, az);
		Mat.mul(m, m, r);
	}

	public void postRotateQuat(float qx, float qy, float qz, float qw) {
		if (qx == 0f && qy == 0f && qz == 0f && qw == 0f)
			throw new IllegalArgumentException();
		float[] q = {qx, qy, qz, qw};
		Mat.quatNormalize(q);
		float[] r = new float[16];
		Mat.fromQuat(r, q);
		Mat.mul(m, m, r);
	}

	public void postTranslate(float tx, float ty, float tz) {
		for (int i = 0; i < 4; i++)
			m[i * 4 + 3] += m[i * 4] * tx + m[i * 4 + 1] * ty + m[i * 4 + 2] * tz;
	}

	public void transform(float[] vectors) {
		if (vectors == null)
			throw new NullPointerException();
		if ((vectors.length & 3) != 0)
			throw new IllegalArgumentException();
		for (int i = 0; i < vectors.length; i += 4)
			Mat.transform4(m, vectors, i);
	}

	public void transform(VertexArray in, float[] out, boolean W) {
		if (in == null || out == null)
			throw new NullPointerException();
		int n = in.getVertexCount(), c = in.getComponentCount();
		if (c == 4 || out.length < n * 4)
			throw new IllegalArgumentException();
		for (int v = 0; v < n; v++) {
			int o = v * 4;
			out[o] = in.value(v, 0);
			out[o + 1] = c > 1 ? in.value(v, 1) : 0f;
			out[o + 2] = c > 2 ? in.value(v, 2) : 0f;
			out[o + 3] = W ? 1f : 0f;
			Mat.transform4(m, out, o);
		}
	}
}
