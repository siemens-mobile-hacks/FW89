/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Camera extends Node {
	public static final int GENERIC = 48;
	public static final int PARALLEL = 49;
	public static final int PERSPECTIVE = 50;

	int type = PARALLEL;
	float fovy = 2f, aspect = 1f, near = -1f, far = 1f;
	final float[] generic = new float[16];

	public Camera() {
		Mat.identity(generic);
	}

	Object3D dup() {
		Camera c = new Camera();
		copyTo(c);
		c.type = type;
		c.fovy = fovy;
		c.aspect = aspect;
		c.near = near;
		c.far = far;
		System.arraycopy(generic, 0, c.generic, 0, 16);
		return c;
	}

	boolean animatable(int property) {
		return property == AnimationTrack.FAR_DISTANCE || property == AnimationTrack.FIELD_OF_VIEW
				|| property == AnimationTrack.NEAR_DISTANCE || super.animatable(property);
	}

	void applyAnimation(int property, float[] v, int comps) {
		switch (property) {
		case AnimationTrack.FAR_DISTANCE:
			if (type != GENERIC)
				far = type == PERSPECTIVE && v[0] <= 0f ? far : v[0];
			break;
		case AnimationTrack.FIELD_OF_VIEW:
			if (type != GENERIC && v[0] > 0f && (type == PARALLEL || v[0] < 180f))
				fovy = v[0];
			break;
		case AnimationTrack.NEAR_DISTANCE:
			if (type != GENERIC)
				near = type == PERSPECTIVE && v[0] <= 0f ? near : v[0];
			break;
		default:
			super.applyAnimation(property, v, comps);
		}
	}

	public void setParallel(float fovy, float aspectRatio, float near, float far) {
		if (fovy <= 0f || aspectRatio <= 0f)
			throw new IllegalArgumentException();
		type = PARALLEL;
		this.fovy = fovy;
		aspect = aspectRatio;
		this.near = near;
		this.far = far;
	}

	public void setPerspective(float fovy, float aspectRatio, float near, float far) {
		if (fovy <= 0f || fovy >= 180f || aspectRatio <= 0f || near <= 0f || far <= 0f)
			throw new IllegalArgumentException();
		type = PERSPECTIVE;
		this.fovy = fovy;
		aspect = aspectRatio;
		this.near = near;
		this.far = far;
	}

	public void setGeneric(Transform transform) {
		if (transform == null)
			throw new NullPointerException();
		type = GENERIC;
		System.arraycopy(transform.m, 0, generic, 0, 16);
	}

	public int getProjection(Transform transform) {
		if (transform != null)
			projection(transform.m);
		return type;
	}

	public int getProjection(float[] params) {
		if (params != null) {
			if (params.length < 4)
				throw new IllegalArgumentException();
			if (type != GENERIC) {
				params[0] = fovy;
				params[1] = aspect;
				params[2] = near;
				params[3] = far;
			}
		}
		return type;
	}

	void projection(float[] m) {
		for (int i = 0; i < 16; i++)
			m[i] = 0f;
		float d = far - near;
		if (type == GENERIC) {
			System.arraycopy(generic, 0, m, 0, 16);
		} else if (type == PERSPECTIVE) {
			float h = (float) Math.tan(Math.toRadians(fovy) * 0.5);
			m[0] = 1f / (aspect * h);
			m[5] = 1f / h;
			if (d == 0f)
				d = 1e-6f;
			m[10] = -(far + near) / d;
			m[11] = -2f * far * near / d;
			m[14] = -1f;
		} else {
			m[0] = 2f / (aspect * fovy);
			m[5] = 2f / fovy;
			if (d == 0f)
				d = 1e-6f;
			m[10] = -2f / d;
			m[11] = -(far + near) / d;
			m[15] = 1f;
		}
	}
}
