/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public abstract class Transformable extends Object3D {
	Transformable() {}
	public void setOrientation(float a0, float a1, float a2, float a3) { }
	public void preRotate(float a0, float a1, float a2, float a3) { }
	public void postRotate(float a0, float a1, float a2, float a3) { }
	public void getOrientation(float[] a0) { }
	public void setScale(float a0, float a1, float a2) { }
	public void scale(float a0, float a1, float a2) { }
	public void getScale(float[] a0) { }
	public void setTranslation(float a0, float a1, float a2) { }
	public void translate(float a0, float a1, float a2) { }
	public void getTranslation(float[] a0) { }
	public void setTransform(Transform a0) { }
	public void getTransform(Transform a0) { }
	public void getCompositeTransform(Transform a0) { }
}
