/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.util.Vector;

public class World extends Group {
	Camera camera;
	Background background;

	public World() {
	}

	Object3D dup() {
		World w = new World();
		copyGroup(w);
		w.background = background;
		/* The active camera is the duplicate of the original's, when it is in the tree. */
		if (camera != null) {
			int[] path = pathTo(this, camera);
			w.camera = path == null ? null : (Camera) follow(w, path);
		}
		return w;
	}

	private static int[] pathTo(Group root, Node target) {
		Vector steps = new Vector();
		for (Node n = target; n != root; n = n.parent) {
			if (n == null || n.parent == null || !(n.parent instanceof Group))
				return null;
			steps.insertElementAt(new Integer(((Group) n.parent).children.indexOf(n)), 0);
		}
		int[] r = new int[steps.size()];
		for (int i = 0; i < r.length; i++)
			r[i] = ((Integer) steps.elementAt(i)).intValue();
		return r;
	}

	private static Node follow(Group root, int[] path) {
		Node n = root;
		for (int i = 0; i < path.length; i++)
			n = ((Group) n).getChild(path[i]);
		return n;
	}

	int references(Object3D[] out) {
		int n = super.references(out);
		n = ref(out, n, background);
		return n;
	}

	public void setActiveCamera(Camera camera) {
		if (camera == null)
			throw new NullPointerException();
		this.camera = camera;
	}

	public Camera getActiveCamera() {
		return camera;
	}

	public void setBackground(Background background) {
		this.background = background;
	}

	public Background getBackground() {
		return background;
	}
}
