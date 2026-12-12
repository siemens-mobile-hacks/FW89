/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class PolygonMode extends Object3D {
	public static final int CULL_BACK = 160;
	public static final int CULL_FRONT = 161;
	public static final int CULL_NONE = 162;
	public static final int SHADE_FLAT = 164;
	public static final int SHADE_SMOOTH = 165;
	public static final int WINDING_CCW = 168;
	public static final int WINDING_CW = 169;
	public PolygonMode() {}
	public void setCulling(int a0) { }
	public int getCulling() { return 0; }
	public void setWinding(int a0) { }
	public int getWinding() { return 0; }
	public void setShading(int a0) { }
	public int getShading() { return 0; }
	public void setTwoSidedLightingEnable(boolean a0) { }
	public boolean isTwoSidedLightingEnabled() { return false; }
	public void setLocalCameraLightingEnable(boolean a0) { }
	public boolean isLocalCameraLightingEnabled() { return false; }
	public void setPerspectiveCorrectionEnable(boolean a0) { }
	public boolean isPerspectiveCorrectionEnabled() { return false; }
}
