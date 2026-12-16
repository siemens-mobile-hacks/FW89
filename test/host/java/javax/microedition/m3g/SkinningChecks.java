/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

/* Compare a skeleton of plain groups with a bone that must be dispatched
 * through the public API. Exercise common ancestors and the path resize. */
public class SkinningChecks {
	private static class Bone extends Group {
		int calls;

		public boolean getTransformTo(Node target, Transform transform) {
			calls++;
			return super.getTransformTo(target, transform);
		}
	}

	private final Group parent, left, right;
	private final SkinnedMesh mesh;

	private SkinningChecks(boolean custom) {
		Group root = new Group(), p = root;
		for (int i = 0; i < 17; i++) {
			Group next = new Group();
			next.setTranslation(i, 1, -i);
			next.setOrientation(i, 1, 2, 3);
			p.addChild(next);
			p = next;
		}
		parent = p;
		left = custom ? new Bone() : new Group();
		right = new Group();
		parent.addChild(left);
		parent.addChild(right);
		VertexArray positions = new VertexArray(3, 3, 2);
		positions.set(0, 3, new short[] {3, 5, 1, 12, 8, 4, -8, 2, 1});
		VertexBuffer vertices = new VertexBuffer();
		vertices.setPositions(positions, 0.5f, new float[] {1, -3, 5});
		mesh = new SkinnedMesh(vertices, new TriangleStripArray(0, new int[] {3}), null, root);
		mesh.addTransform(left, 5, 0, 2);
		mesh.addTransform(right, 3, 1, 2);
		mesh.addTransform(left, 7, 2, 1);
		left.setTranslation(1, 0, 0);
		mesh.addTransform(left, 6, 0, 1);
	}

	private int[] pose(int i) {
		parent.setOrientation(20 * i, 1, -1, 0);
		left.setTranslation(3, i, 2);
		right.setScale(1, 1, 2 + i);
		if (i == 2)
			parent.removeChild(left);
		return (int[]) mesh.geometry().pos;
	}

	public static void check() {
		SkinningChecks ordinary = new SkinningChecks(false), custom = new SkinningChecks(true);
		Bone b = (Bone) custom.left;
		for (int i = 0; i < 3; i++) {
			b.calls = 0;
			int[] result = ordinary.pose(i);
			if (!java.util.Arrays.equals(result, custom.pose(i)) || b.calls != 3)
				throw new AssertionError("bone transforms at pose " + i);
			if (i == 1) {
				SkinnedMesh copy = (SkinnedMesh) ordinary.mesh.duplicate();
				if (!java.util.Arrays.equals(result, (int[]) copy.geometry().pos))
					throw new AssertionError("duplicated skeleton");
			}
		}
		ordinary.mesh.setScale(0, 1, 1);
		try {
			ordinary.mesh.geometry();
			throw new AssertionError("singular mesh");
		} catch (ArithmeticException expected) {
			// At least one bone is still connected.
		}
	}
}
