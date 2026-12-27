/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public abstract class Transformable extends Object3D {
	float tx, ty, tz;
	float sx = 1f, sy = 1f, sz = 1f;
	final float[] q = {0f, 0f, 0f, 1f};
	float[] matrix; /* the general transform M, null for the identity */

	/* Read-only local transform, shared until a transform component changes. */
	float[] localMatrix;

	final float[] localTransform() {
		if (localMatrix == null) {
			float[] m = new float[16];
			composite(m);
			localMatrix = Mat.isIdentity(m) ? Mat.IDENTITY : m;
		}
		return localMatrix;
	}

	Transformable() {
	}

	void copyTo(Object3D o) {
		super.copyTo(o);
		Transformable t = (Transformable) o;
		t.localMatrix = null;
		t.tx = tx;
		t.ty = ty;
		t.tz = tz;
		t.sx = sx;
		t.sy = sy;
		t.sz = sz;
		System.arraycopy(q, 0, t.q, 0, 4);
		t.matrix = matrix == null ? null : (float[]) copy(matrix);
	}

	/* The transform only (the Loader reads it before the object can be made). */
	void copyTransformTo(Transformable t) {
		t.localMatrix = null;
		t.tx = tx;
		t.ty = ty;
		t.tz = tz;
		t.sx = sx;
		t.sy = sy;
		t.sz = sz;
		System.arraycopy(q, 0, t.q, 0, 4);
		t.matrix = matrix;
	}

	static float[] copy(float[] a) {
		float[] r = new float[a.length];
		System.arraycopy(a, 0, r, 0, a.length);
		return r;
	}

	boolean animatable(int property) {
		return property == AnimationTrack.ORIENTATION || property == AnimationTrack.SCALE
				|| property == AnimationTrack.TRANSLATION || super.animatable(property);
	}

	void applyAnimation(int property, float[] v, int comps) {
		localMatrix = null;
		switch (property) {
		case AnimationTrack.ORIENTATION:
			System.arraycopy(v, 0, q, 0, 4);
			Mat.quatNormalize(q);
			break;
		case AnimationTrack.SCALE:
			if (comps == 1) {
				sx = sy = sz = v[0];
			} else {
				sx = v[0];
				sy = v[1];
				sz = v[2];
			}
			break;
		case AnimationTrack.TRANSLATION:
			tx = v[0];
			ty = v[1];
			tz = v[2];
			break;
		default:
			super.applyAnimation(property, v, comps);
		}
	}

	public void setOrientation(float angle, float ax, float ay, float az) {
		localMatrix = null;
		if (angle != 0f && ax == 0f && ay == 0f && az == 0f)
			throw new IllegalArgumentException();
		Mat.quatFromAxisAngle(q, angle, ax, ay, az);
	}

	public void preRotate(float angle, float ax, float ay, float az) {
		localMatrix = null;
		if (angle != 0f && ax == 0f && ay == 0f && az == 0f)
			throw new IllegalArgumentException();
		float[] r = new float[4];
		Mat.quatFromAxisAngle(r, angle, ax, ay, az);
		Mat.quatMul(q, r, q);
		Mat.quatNormalize(q);
	}

	public void postRotate(float angle, float ax, float ay, float az) {
		localMatrix = null;
		if (angle != 0f && ax == 0f && ay == 0f && az == 0f)
			throw new IllegalArgumentException();
		float[] r = new float[4];
		Mat.quatFromAxisAngle(r, angle, ax, ay, az);
		Mat.quatMul(q, q, r);
		Mat.quatNormalize(q);
	}

	public void getOrientation(float[] angleAxis) {
		if (angleAxis == null)
			throw new NullPointerException();
		if (angleAxis.length < 4)
			throw new IllegalArgumentException();
		Mat.quatToAxisAngle(q, angleAxis);
	}

	public void setScale(float sx, float sy, float sz) {
		localMatrix = null;
		this.sx = sx;
		this.sy = sy;
		this.sz = sz;
	}

	public void scale(float sx, float sy, float sz) {
		localMatrix = null;
		this.sx *= sx;
		this.sy *= sy;
		this.sz *= sz;
	}

	public void getScale(float[] xyz) {
		if (xyz == null)
			throw new NullPointerException();
		if (xyz.length < 3)
			throw new IllegalArgumentException();
		xyz[0] = sx;
		xyz[1] = sy;
		xyz[2] = sz;
	}

	public void setTranslation(float tx, float ty, float tz) {
		localMatrix = null;
		this.tx = tx;
		this.ty = ty;
		this.tz = tz;
	}

	public void translate(float tx, float ty, float tz) {
		localMatrix = null;
		this.tx += tx;
		this.ty += ty;
		this.tz += tz;
	}

	public void getTranslation(float[] xyz) {
		if (xyz == null)
			throw new NullPointerException();
		if (xyz.length < 3)
			throw new IllegalArgumentException();
		xyz[0] = tx;
		xyz[1] = ty;
		xyz[2] = tz;
	}

	public void setTransform(Transform transform) {
		localMatrix = null;
		if (transform == null || Mat.isIdentity(transform.m)) {
			matrix = null;
			return;
		}
		checkTransform(transform.m);
		if (matrix == null)
			matrix = new float[16];
		System.arraycopy(transform.m, 0, matrix, 0, 16);
	}

	/* Nodes take only affine transforms (their bottom row must be 0 0 0 1). */
	void checkTransform(float[] m) {
	}

	public void getTransform(Transform transform) {
		if (transform == null)
			throw new NullPointerException();
		if (matrix == null)
			Mat.identity(transform.m);
		else
			System.arraycopy(matrix, 0, transform.m, 0, 16);
	}

	public void getCompositeTransform(Transform transform) {
		if (transform == null)
			throw new NullPointerException();
		composite(transform.m);
	}

	/* T R S M into out. */
	void composite(float[] out) {
		Mat.fromQuat(out, q);
		if (sx != 1f || sy != 1f || sz != 1f) {
			for (int i = 0; i < 3; i++) {
				out[i * 4] *= sx;
				out[i * 4 + 1] *= sy;
				out[i * 4 + 2] *= sz;
			}
		}
		out[3] = tx;
		out[7] = ty;
		out[11] = tz;
		if (matrix != null)
			Mat.mul(out, out, matrix);
	}
}
