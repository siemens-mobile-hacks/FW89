/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.util.Vector;

public class Group extends Node {
	final Vector children = new Vector();

	public Group() {
	}

	Object3D dup() {
		Group g = new Group();
		copyGroup(g);
		return g;
	}

	/* The children are duplicated too (JSR-184, Object3D.duplicate). */
	void copyGroup(Group g) {
		copyTo(g);
		for (int i = 0; i < children.size(); i++)
			g.addChild((Node) ((Node) children.elementAt(i)).dup());
	}

	int references(Object3D[] out) {
		int n = super.references(out);
		int count = children.size();
		if (out != null) {
			for (int i = 0; i < count; i++)
				out[n + i] = (Object3D) children.elementAt(i);
		}
		n += count;
		return n;
	}

	void alignTree(Node reference) {
		alignSelf(reference);
		for (int i = 0; i < children.size(); i++)
			((Node) children.elementAt(i)).alignTree(reference);
	}

	public void addChild(Node child) {
		if (child == null)
			throw new NullPointerException();
		if (child == this || child instanceof World)
			throw new IllegalArgumentException();
		if (child.parent != null && child.parent != this)
			throw new IllegalArgumentException();
		for (Node n = this; n != null; n = n.parent) {
			if (n == child)
				throw new IllegalArgumentException();
		}
		if (child.parent == this)
			return;
		child.parent = this;
		children.addElement(child);
	}

	public void removeChild(Node child) {
		if (child == null || child.parent != this)
			return;
		children.removeElement(child);
		child.parent = null;
	}

	public int getChildCount() {
		return children.size();
	}

	public Node getChild(int index) {
		if (index < 0 || index >= children.size())
			throw new IndexOutOfBoundsException();
		return (Node) children.elementAt(index);
	}

	public boolean pick(int scope, float ox, float oy, float oz, float dx, float dy, float dz,
			RayIntersection ri) {
		if (dx == 0f && dy == 0f && dz == 0f)
			throw new IllegalArgumentException();
		float[] org = {ox, oy, oz, 1f}, dir = {dx, dy, dz, 0f};
		return Pick.pick(this, scope, org, dir, ri, null);
	}

	public boolean pick(int scope, float x, float y, Camera camera, RayIntersection ri) {
		if (camera == null)
			throw new NullPointerException();
		Transform t = new Transform();
		if (!camera.getTransformTo(this, t))
			throw new IllegalStateException();
		/* The ray from the near to the far plane through (x, y) of the viewport. */
		float[] p = new float[16];
		camera.projection(p);
		float[] inv = new float[16];
		if (!Mat.invert(inv, p))
			throw new ArithmeticException();
		float nx = 2f * x - 1f, ny = 1f - 2f * y;
		float[] a = {nx, ny, -1f, 1f}, b = {nx, ny, 1f, 1f};
		Mat.transform4(inv, a, 0);
		Mat.transform4(inv, b, 0);
		for (int i = 0; i < 3; i++) {
			a[i] /= a[3];
			b[i] /= b[3];
		}
		a[3] = 1f;
		b[3] = 1f;
		Mat.transform4(t.m, a, 0);
		Mat.transform4(t.m, b, 0);
		float[] dir = {b[0] - a[0], b[1] - a[1], b[2] - a[2], 0f};
		return Pick.pick(this, scope, a, dir, ri, camera);
	}
}
