/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class GraphChecks {
	private static class Link extends Group {
		Group target;
		int visits;

		public int getReferences(Object3D[] out) {
			if (out != null) {
				visits++;
				out[0] = target;
			}
			return 1;
		}
	}

	public static void check() {
		Group root = new Group();
		Link cycle = new Link();
		cycle.target = root;
		root.addChild(cycle);
		for (int i = 0; i < 40; i++)
			root.addChild(new Camera());
		Camera last = new Camera();
		last.setUserID(8);
		root.addChild(last);
		if (root.find(8) != last || root.find(9) != null || cycle.visits != 2)
			throw new AssertionError("search");
		root.animate(0);
		if (cycle.visits != 3)
			throw new AssertionError("animation");
		Object3D[] refs = new Object3D[43];
		refs[42] = root;
		if (root.getReferences(null) != 42 || root.getReferences(refs) != 42 ||
				refs[0] != cycle || refs[41] != last || refs[42] != root)
			throw new AssertionError("reference order");
		Object3D[] small = {root};
		try {
			root.getReferences(small);
			throw new AssertionError("short array accepted");
		} catch (IllegalArgumentException expected) {
			if (small[0] != root)
				throw new AssertionError("partial write");
		}
	}
}
