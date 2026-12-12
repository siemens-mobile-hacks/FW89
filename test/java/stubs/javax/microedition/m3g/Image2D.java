/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Image2D extends Object3D {
	Image2D() {}
	public static final int ALPHA = 96;
	public static final int LUMINANCE = 97;
	public static final int LUMINANCE_ALPHA = 98;
	public static final int RGB = 99;
	public static final int RGBA = 100;
	public Image2D(int a0, Object a1) {}
	public Image2D(int a0, int a1, int a2) {}
	public Image2D(int a0, int a1, int a2, byte[] a3) {}
	public Image2D(int a0, int a1, int a2, byte[] a3, byte[] a4) {}
	public void set(int a0, int a1, int a2, int a3, byte[] a4) { }
	public boolean isMutable() { return false; }
	public int getFormat() { return 0; }
	public int getWidth() { return 0; }
	public int getHeight() { return 0; }
}
