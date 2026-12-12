/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class KeyframeSequence extends Object3D {
	KeyframeSequence() {}
	public static final int CONSTANT = 192;
	public static final int LOOP = 193;
	public static final int LINEAR = 176;
	public static final int SLERP = 177;
	public static final int SPLINE = 178;
	public static final int SQUAD = 179;
	public static final int STEP = 180;
	public KeyframeSequence(int a0, int a1, int a2) {}
	public void setKeyframe(int a0, int a1, float[] a2) { }
	public int getKeyframe(int a0, float[] a1) { return 0; }
	public void setValidRange(int a0, int a1) { }
	public int getValidRangeFirst() { return 0; }
	public int getValidRangeLast() { return 0; }
	public void setDuration(int a0) { }
	public int getDuration() { return 0; }
	public void setRepeatMode(int a0) { }
	public int getRepeatMode() { return 0; }
	public int getComponentCount() { return 0; }
	public int getKeyframeCount() { return 0; }
	public int getInterpolationType() { return 0; }
}
