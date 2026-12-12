/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Camera extends Node {
	public static final int GENERIC = 48;
	public static final int PARALLEL = 49;
	public static final int PERSPECTIVE = 50;
	public Camera() {}
	public void setParallel(float a0, float a1, float a2, float a3) { }
	public void setPerspective(float a0, float a1, float a2, float a3) { }
	public void setGeneric(Transform a0) { }
	public int getProjection(Transform a0) { return 0; }
	public int getProjection(float[] a0) { return 0; }
}
