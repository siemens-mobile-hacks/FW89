/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class CompositingMode extends Object3D {
	public static final int ALPHA = 64;
	public static final int ALPHA_ADD = 65;
	public static final int MODULATE = 66;
	public static final int MODULATE_X2 = 67;
	public static final int REPLACE = 68;
	public CompositingMode() {}
	public void setBlending(int a0) { }
	public int getBlending() { return 0; }
	public void setAlphaThreshold(float a0) { }
	public float getAlphaThreshold() { return 0; }
	public void setAlphaWriteEnable(boolean a0) { }
	public boolean isAlphaWriteEnabled() { return false; }
	public void setColorWriteEnable(boolean a0) { }
	public boolean isColorWriteEnabled() { return false; }
	public void setDepthWriteEnable(boolean a0) { }
	public boolean isDepthWriteEnabled() { return false; }
	public void setDepthTestEnable(boolean a0) { }
	public boolean isDepthTestEnabled() { return false; }
	public void setDepthOffset(float a0, float a1) { }
	public float getDepthOffsetFactor() { return 0; }
	public float getDepthOffsetUnits() { return 0; }
}
