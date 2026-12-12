/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class CompositingMode extends Object3D {
	public static final int ALPHA = 64;
	public static final int ALPHA_ADD = 65;
	public static final int MODULATE = 66;
	public static final int MODULATE_X2 = 67;
	public static final int REPLACE = 68;

	int blending = REPLACE;
	float threshold;
	float offsetFactor, offsetUnits;
	boolean depthTest = true, depthWrite = true, colorWrite = true, alphaWrite = true;

	public CompositingMode() {
	}

	Object3D dup() {
		CompositingMode c = new CompositingMode();
		copyTo(c);
		c.blending = blending;
		c.threshold = threshold;
		c.offsetFactor = offsetFactor;
		c.offsetUnits = offsetUnits;
		c.depthTest = depthTest;
		c.depthWrite = depthWrite;
		c.colorWrite = colorWrite;
		c.alphaWrite = alphaWrite;
		return c;
	}

	public void setBlending(int mode) {
		if (mode < ALPHA || mode > REPLACE)
			throw new IllegalArgumentException();
		blending = mode;
	}

	public int getBlending() {
		return blending;
	}

	public void setAlphaThreshold(float threshold) {
		if (threshold < 0f || threshold > 1f)
			throw new IllegalArgumentException();
		this.threshold = threshold;
	}

	public float getAlphaThreshold() {
		return threshold;
	}

	public void setAlphaWriteEnable(boolean enable) {
		alphaWrite = enable;
	}

	public boolean isAlphaWriteEnabled() {
		return alphaWrite;
	}

	public void setColorWriteEnable(boolean enable) {
		colorWrite = enable;
	}

	public boolean isColorWriteEnabled() {
		return colorWrite;
	}

	public void setDepthWriteEnable(boolean enable) {
		depthWrite = enable;
	}

	public boolean isDepthWriteEnabled() {
		return depthWrite;
	}

	public void setDepthTestEnable(boolean enable) {
		depthTest = enable;
	}

	public boolean isDepthTestEnabled() {
		return depthTest;
	}

	public void setDepthOffset(float factor, float units) {
		offsetFactor = factor;
		offsetUnits = units;
	}

	public float getDepthOffsetFactor() {
		return offsetFactor;
	}

	public float getDepthOffsetUnits() {
		return offsetUnits;
	}
}
