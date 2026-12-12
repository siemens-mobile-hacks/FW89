/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Material extends Object3D {
	public static final int AMBIENT = 1024;
	public static final int DIFFUSE = 2048;
	public static final int EMISSIVE = 4096;
	public static final int SPECULAR = 8192;
	public Material() {}
	public void setColor(int a0, int a1) { }
	public int getColor(int a0) { return 0; }
	public void setShininess(float a0) { }
	public float getShininess() { return 0; }
	public void setVertexColorTrackingEnable(boolean a0) { }
	public boolean isVertexColorTrackingEnabled() { return false; }
}
