/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Light extends Node {
	public static final int AMBIENT = 128;
	public static final int DIRECTIONAL = 129;
	public static final int OMNI = 130;
	public static final int SPOT = 131;
	public Light() {}
	public void setIntensity(float a0) { }
	public float getIntensity() { return 0; }
	public void setColor(int a0) { }
	public int getColor() { return 0; }
	public void setMode(int a0) { }
	public int getMode() { return 0; }
	public void setSpotAngle(float a0) { }
	public float getSpotAngle() { return 0; }
	public void setSpotExponent(float a0) { }
	public float getSpotExponent() { return 0; }
	public void setAttenuation(float a0, float a1, float a2) { }
	public float getConstantAttenuation() { return 0; }
	public float getLinearAttenuation() { return 0; }
	public float getQuadraticAttenuation() { return 0; }
}
