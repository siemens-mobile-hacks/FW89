/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Material extends Object3D {
	public static final int AMBIENT = 1024;
	public static final int DIFFUSE = 2048;
	public static final int EMISSIVE = 4096;
	public static final int SPECULAR = 8192;

	int ambient = 0x333333, diffuse = 0xffcccccc, emissive, specular;
	float shininess;
	boolean tracking;

	public Material() {
	}

	Object3D dup() {
		Material m = new Material();
		copyTo(m);
		m.ambient = ambient;
		m.diffuse = diffuse;
		m.emissive = emissive;
		m.specular = specular;
		m.shininess = shininess;
		m.tracking = tracking;
		return m;
	}

	boolean animatable(int property) {
		return property == AnimationTrack.ALPHA || property == AnimationTrack.AMBIENT_COLOR
				|| property == AnimationTrack.DIFFUSE_COLOR || property == AnimationTrack.EMISSIVE_COLOR
				|| property == AnimationTrack.SHININESS || property == AnimationTrack.SPECULAR_COLOR
				|| super.animatable(property);
	}

	void applyAnimation(int property, float[] v, int comps) {
		switch (property) {
		case AnimationTrack.ALPHA:
			diffuse = (diffuse & 0xffffff) | (Mat.colorByte(v[0]) << 24);
			break;
		case AnimationTrack.AMBIENT_COLOR:
			ambient = rgb(v);
			break;
		case AnimationTrack.DIFFUSE_COLOR:
			diffuse = (diffuse & 0xff000000) | rgb(v);
			break;
		case AnimationTrack.EMISSIVE_COLOR:
			emissive = rgb(v);
			break;
		case AnimationTrack.SHININESS:
			shininess = v[0] < 0f ? 0f : v[0] > 128f ? 128f : v[0];
			break;
		case AnimationTrack.SPECULAR_COLOR:
			specular = rgb(v);
			break;
		default:
			super.applyAnimation(property, v, comps);
		}
	}

	public void setColor(int target, int ARGB) {
		if (target == 0 || (target & ~(AMBIENT | DIFFUSE | EMISSIVE | SPECULAR)) != 0)
			throw new IllegalArgumentException();
		if ((target & AMBIENT) != 0)
			ambient = ARGB & 0xffffff;
		if ((target & DIFFUSE) != 0)
			diffuse = ARGB;
		if ((target & EMISSIVE) != 0)
			emissive = ARGB & 0xffffff;
		if ((target & SPECULAR) != 0)
			specular = ARGB & 0xffffff;
	}

	public int getColor(int target) {
		switch (target) {
		case AMBIENT:
			return ambient;
		case DIFFUSE:
			return diffuse;
		case EMISSIVE:
			return emissive;
		case SPECULAR:
			return specular;
		}
		throw new IllegalArgumentException();
	}

	public void setShininess(float shininess) {
		if (shininess < 0f || shininess > 128f)
			throw new IllegalArgumentException();
		this.shininess = shininess;
	}

	public float getShininess() {
		return shininess;
	}

	public void setVertexColorTrackingEnable(boolean enable) {
		tracking = enable;
	}

	public boolean isVertexColorTrackingEnabled() {
		return tracking;
	}
}
