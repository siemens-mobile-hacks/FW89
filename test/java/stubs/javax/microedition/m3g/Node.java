/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public abstract class Node extends Transformable {
	Node() {}
	public static final int NONE = 144;
	public static final int ORIGIN = 145;
	public static final int X_AXIS = 146;
	public static final int Y_AXIS = 147;
	public static final int Z_AXIS = 148;
	public Node getParent() { return null; }
	public boolean getTransformTo(Node a0, Transform a1) { return false; }
	public void setAlignment(Node a0, int a1, Node a2, int a3) { }
	public Node getAlignmentReference(int a0) { return null; }
	public int getAlignmentTarget(int a0) { return 0; }
	public final void align(Node a0) { }
	public void setAlphaFactor(float a0) { }
	public float getAlphaFactor() { return 0; }
	public void setRenderingEnable(boolean a0) { }
	public boolean isRenderingEnabled() { return false; }
	public void setPickingEnable(boolean a0) { }
	public boolean isPickingEnabled() { return false; }
	public void setScope(int a0) { }
	public int getScope() { return 0; }
}
