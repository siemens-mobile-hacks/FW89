/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Fog extends Object3D {
	public static final int EXPONENTIAL = 80;
	public static final int LINEAR = 81;

	int mode = LINEAR;
	int color;
	float density = 1f, near, far = 1f;

	public Fog() {
	}

	Object3D dup() {
		Fog f = new Fog();
		copyTo(f);
		f.mode = mode;
		f.color = color;
		f.density = density;
		f.near = near;
		f.far = far;
		return f;
	}

	boolean animatable(int property) {
		return property == AnimationTrack.COLOR || property == AnimationTrack.DENSITY
				|| property == AnimationTrack.FAR_DISTANCE || property == AnimationTrack.NEAR_DISTANCE
				|| super.animatable(property);
	}

	boolean componentsFit(int prop, int comps) {
		if (prop == AnimationTrack.COLOR)
			return comps == 3;
		return super.componentsFit(prop, comps);
	}

	void applyAnimation(int property, float[] v, int comps) {
		switch (property) {
		case AnimationTrack.COLOR:
			color = rgb(v);
			break;
		case AnimationTrack.DENSITY:
			density = v[0] < 0f ? 0f : v[0];
			break;
		case AnimationTrack.FAR_DISTANCE:
			far = v[0];
			break;
		case AnimationTrack.NEAR_DISTANCE:
			near = v[0];
			break;
		default:
			super.applyAnimation(property, v, comps);
		}
	}

	public void setMode(int mode) {
		if (mode != EXPONENTIAL && mode != LINEAR)
			throw new IllegalArgumentException();
		this.mode = mode;
	}

	public int getMode() {
		return mode;
	}

	public void setLinear(float near, float far) {
		this.near = near;
		this.far = far;
	}

	public float getNearDistance() {
		return near;
	}

	public float getFarDistance() {
		return far;
	}

	public void setDensity(float density) {
		if (density < 0f)
			throw new IllegalArgumentException();
		this.density = density;
	}

	public float getDensity() {
		return density;
	}

	public void setColor(int RGB) {
		color = RGB & 0xffffff;
	}

	public int getColor() {
		return color;
	}
}
