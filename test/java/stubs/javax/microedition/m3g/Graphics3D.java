/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Graphics3D {
	Graphics3D() {}
	public static final int ANTIALIAS = 2;
	public static final int DITHER = 4;
	public static final int TRUE_COLOR = 8;
	public static final int OVERWRITE = 16;
	public static Graphics3D getInstance() { return null; }
	public static java.util.Hashtable getProperties() { return null; }
	public void bindTarget(Object a0) { }
	public void bindTarget(Object a0, boolean a1, int a2) { }
	public Object getTarget() { return null; }
	public void releaseTarget() { }
	public boolean isDepthBufferEnabled() { return false; }
	public int getHints() { return 0; }
	public void setViewport(int a0, int a1, int a2, int a3) { }
	public int getViewportX() { return 0; }
	public int getViewportY() { return 0; }
	public int getViewportWidth() { return 0; }
	public int getViewportHeight() { return 0; }
	public void setDepthRange(float a0, float a1) { }
	public float getDepthRangeNear() { return 0; }
	public float getDepthRangeFar() { return 0; }
	public void clear(Background a0) { }
	public int addLight(Light a0, Transform a1) { return 0; }
	public void setLight(int a0, Light a1, Transform a2) { }
	public void resetLights() { }
	public int getLightCount() { return 0; }
	public Light getLight(int a0, Transform a1) { return null; }
	public void setCamera(Camera a0, Transform a1) { }
	public Camera getCamera(Transform a0) { return null; }
	public void render(VertexBuffer a0, IndexBuffer a1, Appearance a2, Transform a3) { }
	public void render(VertexBuffer a0, IndexBuffer a1, Appearance a2, Transform a3, int a4) { }
	public void render(Node a0, Transform a1) { }
	public void render(World a0) { }
}
