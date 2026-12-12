/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Light extends Node {
	public static final int AMBIENT = 128;
	public static final int DIRECTIONAL = 129;
	public static final int OMNI = 130;
	public static final int SPOT = 131;

	int mode = DIRECTIONAL;
	int color = 0xffffff;
	float intensity = 1f;
	float constant = 1f, linear, quadratic;
	float spotAngle = 45f, spotExponent;

	public Light() {
	}

	Object3D dup() {
		Light l = new Light();
		copyTo(l);
		l.mode = mode;
		l.color = color;
		l.intensity = intensity;
		l.constant = constant;
		l.linear = linear;
		l.quadratic = quadratic;
		l.spotAngle = spotAngle;
		l.spotExponent = spotExponent;
		return l;
	}

	boolean animatable(int property) {
		return property == AnimationTrack.COLOR || property == AnimationTrack.INTENSITY
				|| property == AnimationTrack.SPOT_ANGLE || property == AnimationTrack.SPOT_EXPONENT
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
		case AnimationTrack.INTENSITY:
			intensity = v[0];
			break;
		case AnimationTrack.SPOT_ANGLE:
			spotAngle = v[0] < 0f ? 0f : v[0] > 90f ? 90f : v[0];
			break;
		case AnimationTrack.SPOT_EXPONENT:
			spotExponent = v[0] < 0f ? 0f : v[0] > 128f ? 128f : v[0];
			break;
		default:
			super.applyAnimation(property, v, comps);
		}
	}

	public void setIntensity(float intensity) {
		this.intensity = intensity;
	}

	public float getIntensity() {
		return intensity;
	}

	public void setColor(int RGB) {
		color = RGB & 0xffffff;
	}

	public int getColor() {
		return color;
	}

	public void setMode(int mode) {
		if (mode < AMBIENT || mode > SPOT)
			throw new IllegalArgumentException();
		this.mode = mode;
	}

	public int getMode() {
		return mode;
	}

	public void setSpotAngle(float angle) {
		if (angle < 0f || angle > 90f)
			throw new IllegalArgumentException();
		spotAngle = angle;
	}

	public float getSpotAngle() {
		return spotAngle;
	}

	public void setSpotExponent(float exponent) {
		if (exponent < 0f || exponent > 128f)
			throw new IllegalArgumentException();
		spotExponent = exponent;
	}

	public float getSpotExponent() {
		return spotExponent;
	}

	public void setAttenuation(float constant, float linear, float quadratic) {
		if (constant < 0f || linear < 0f || quadratic < 0f
				|| (constant == 0f && linear == 0f && quadratic == 0f))
			throw new IllegalArgumentException();
		this.constant = constant;
		this.linear = linear;
		this.quadratic = quadratic;
	}

	public float getConstantAttenuation() {
		return constant;
	}

	public float getLinearAttenuation() {
		return linear;
	}

	public float getQuadraticAttenuation() {
		return quadratic;
	}
}
