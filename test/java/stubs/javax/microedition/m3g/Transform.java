/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Transform {
	public Transform() {}
	public Transform(Transform a0) {}
	public void setIdentity() { }
	public void set(Transform a0) { }
	public void set(float[] a0) { }
	public void get(float[] a0) { }
	public void invert() { }
	public void transpose() { }
	public void postMultiply(Transform a0) { }
	public void postScale(float a0, float a1, float a2) { }
	public void postRotate(float a0, float a1, float a2, float a3) { }
	public void postRotateQuat(float a0, float a1, float a2, float a3) { }
	public void postTranslate(float a0, float a1, float a2) { }
	public void transform(float[] a0) { }
	public void transform(VertexArray a0, float[] a1, boolean a2) { }
}
