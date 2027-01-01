/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.zip.Adler32;

public class GraphChecks {
	private static void put(ByteArrayOutputStream out, int value) {
		for (int i = 0; i < 4; i++)
			out.write(value >>> (i * 8));
	}

	private static void section(ByteArrayOutputStream file, ByteArrayOutputStream body) {
		ByteArrayOutputStream s = new ByteArrayOutputStream();
		s.write(0);
		put(s, body.size() + 13);
		put(s, body.size());
		s.write(body.toByteArray(), 0, body.size());
		Adler32 crc = new Adler32();
		crc.update(s.toByteArray());
		file.write(s.toByteArray(), 0, s.size());
		put(file, (int) crc.getValue());
		body.reset();
	}

	/* One material in its own section. Forty appearances share it and
	   force the object index to grow twice. */
	private static byte[] model(int index, int trackCount) {
		ByteArrayOutputStream file = new ByteArrayOutputStream();
		byte[] magic = {(byte) 0xab, 74, 83, 82, 49, 56, 52, (byte) 0xbb, 13, 10, 26, 10};
		file.write(magic, 0, magic.length);
		ByteArrayOutputStream b = new ByteArrayOutputStream();
		int size = magic.length + 3 * 13 + 17 + 35 + 40 * 38;
		b.write(0);
		put(b, 12);
		b.write(1);
		b.write(0);
		b.write(0);
		put(b, size);
		put(b, size);
		b.write(0);
		section(file, b);
		b.write(13);
		put(b, 30);
		b.write(new byte[30], 0, 30);
		section(file, b);
		for (int i = 0; i < 40; i++) {
			b.write(3);
			put(b, 33);
			put(b, 10 + i);
			put(b, i == 0 ? trackCount : 0);
			b.write(new byte[17], 0, 17);
			put(b, i == 39 ? index : 2);
			put(b, 0);
		}
		section(file, b);
		return file.toByteArray();
	}

	private static void load() throws IOException {
		Object3D[] roots = Loader.load(model(2, 0), 0);
		if (roots.length != 40)
			throw new AssertionError("wrong roots");
		Material material = ((Appearance) roots[0]).getMaterial();
		for (int i = 0; i < roots.length; i++) {
			if (roots[i].getUserID() != i + 10 || material == null ||
					((Appearance) roots[i]).getMaterial() != material)
				throw new AssertionError("reference order or identity");
		}
		if (((Appearance) Loader.load(model(0, 0), 0)[39]).getMaterial() != null)
			throw new AssertionError("null reference");
		try {
			Loader.load(model(2, 64), 0);
			throw new AssertionError("truncated animation tracks accepted");
		} catch (IOException expected) {
			// The number of animation references exceeds the record length.
		}
		/* A file inside a larger array, with other data around it. */
		byte[] one = model(2, 0), packed = new byte[one.length * 3];
		System.arraycopy(one, 0, packed, one.length, one.length);
		if (Loader.load(packed, one.length).length != 40)
			throw new AssertionError("a file at an offset loses objects");
		int[] bad = {-1, 1, 3, 42, 43};
		for (int j = 0; j < bad.length; j++) {
			int i = bad[j];
			try {
				Loader.load(model(i, 0), 0);
				throw new AssertionError("bad reference accepted " + i);
			} catch (IOException expected) {
				// Negative, header, wrong type, self and forward references.
			}
		}
	}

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

	private static class Collision extends Link {
		private final int key;

		Collision(int key, Group root) {
			this.key = key;
			target = root;
		}

		public boolean equals(Object other) {
			return other instanceof Collision && ((Collision) other).key == key;
		}

		public int hashCode() {
			return -1;
		}
	}

	private static class Nested extends Group {
		boolean busy;

		public int getReferences(Object3D[] out) {
			if (!busy) {
				busy = true;
				if (find(77) == null)
					throw new AssertionError("nested search");
				busy = false;
			}
			return super.getReferences(out);
		}
	}

	private static void search() {
		Group root = new Group();
		for (int i = 0; i < 64; i++)
			root.addChild(new Collision(i, root));
		Collision duplicate = new Collision(3, root);
		root.addChild(duplicate);
		Nested nested = new Nested();
		Group target = new Group();
		target.setUserID(77);
		nested.addChild(target);
		root.addChild(nested);
		if (root.find(77) != target || root.find(-1) != null || duplicate.visits != 0)
			throw new AssertionError("collisions or duplicate references");
	}

	/* A copy of a branch aligns itself to the copy's nodes, and to the same ones outside it. */
	private static void alignment() {
		World world = new World();
		Group root = new Group(), target = new Group(), skeleton = new Group(), bone = new Group();
		Camera outside = new Camera();
		skeleton.addChild(bone);
		VertexBuffer vb = new VertexBuffer();
		VertexArray va = new VertexArray(3, 3, 1);
		vb.setPositions(va, 1f, null);
		SkinnedMesh skin = new SkinnedMesh(vb, new TriangleStripArray(0, new int[] {3}), null, skeleton);
		world.addChild(outside);
		world.addChild(root);
		root.addChild(target);
		root.addChild(skin);
		target.setAlignment(bone, Node.Z_AXIS, outside, Node.Y_AXIS);
		bone.setAlignment(target, Node.ORIGIN, null, Node.NONE);
		root.setAlignment(root.getChild(0), Node.ORIGIN, null, Node.NONE);

		Group copy = (Group) root.duplicate();
		Group target2 = (Group) copy.getChild(0);
		Node bone2 = ((SkinnedMesh) copy.getChild(1)).getSkeleton().getChild(0);
		if (target2.zRef != bone2 || target2.yRef != outside || bone2.zRef != target2 || bone2.yRef != null ||
				copy.zRef != target2 || target.zRef != bone || bone.zRef != target || root.zRef != target)
			throw new AssertionError("alignment of a copied branch");
		World world2 = (World) world.duplicate();
		if (((Group) ((Group) world2.getChild(1)).getChild(0)).yRef != world2.getChild(0))
			throw new AssertionError("alignment of a copied world");
		if (((Camera) outside.duplicate()).zRef != null)
			throw new AssertionError("alignment from nowhere");
	}

	public static void check() throws IOException {
		load();
		search();
		alignment();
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
