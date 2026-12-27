/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.util.Vector;

import fw89.m3g.Render;

public class SkinnedMesh extends Mesh {
	Group skeleton;
	/* Custom bone classes can override getTransformTo. */
	private boolean groupBones = true;
	/* Per addTransform(): the bone, its weight, its vertices, and the inverse of the bone's
	   transform to this mesh when it was added (its rest pose). */
	final Vector bones = new Vector();

	static final class Bone {
		final Node node;
		final int weight, first, count, reuse;
		final float[] restInv;

		Bone(Node node, int weight, int first, int count, float[] restInv, int reuse) {
			this.node = node;
			this.weight = weight;
			this.first = first;
			this.count = count;
			this.restInv = restInv;
			this.reuse = reuse;
		}
	}

	public SkinnedMesh(VertexBuffer vertices, IndexBuffer[] submeshes, Appearance[] appearances,
			Group skeleton) {
		super(vertices, submeshes, appearances);
		setSkeleton(skeleton);
	}

	public SkinnedMesh(VertexBuffer vertices, IndexBuffer submesh, Appearance appearance,
			Group skeleton) {
		super(vertices, submesh, appearance);
		setSkeleton(skeleton);
	}

	private void setSkeleton(Group skeleton) {
		if (skeleton == null)
			throw new NullPointerException();
		if (skeleton.parent != null || skeleton instanceof World)
			throw new IllegalArgumentException();
		this.skeleton = skeleton;
		skeleton.parent = this;
	}

	Object3D dup() {
		Group sk = (Group) skeleton.dup();
		SkinnedMesh m = new SkinnedMesh(vertices, submeshes, appearances, sk);
		copyTo(m);
		m.groupBones = groupBones;
		for (int i = 0; i < bones.size(); i++) {
			Bone b = (Bone) bones.elementAt(i);
			m.bones.addElement(new Bone(find(sk, skeleton, b.node), b.weight, b.first, b.count,
			        b.restInv, b.reuse));
		}
		return m;
	}

	/* The node of the copy at the place of node in the original. */
	private static Node find(Node copy, Node orig, Node node) {
		if (orig == node)
			return copy;
		if (orig instanceof Group) {
			Group go = (Group) orig, gc = (Group) copy;
			for (int i = 0; i < go.children.size(); i++) {
				Node f = find((Node) gc.children.elementAt(i), (Node) go.children.elementAt(i), node);
				if (f != null)
					return f;
			}
		}
		return null;
	}

	int references(Object3D[] out) {
		int n = super.references(out);
		n = ref(out, n, skeleton);
		return n;
	}

	void alignTree(Node reference) {
		super.alignTree(reference);
		skeleton.alignTree(reference);
	}

	public Group getSkeleton() {
		return skeleton;
	}

	private boolean inSkeleton(Node n) {
		for (Node p = n; p != null; p = p.parent) {
			if (p == skeleton)
				return true;
		}
		return false;
	}

	public void addTransform(Node bone, int weight, int firstVertex, int numVertices) {
		if (bone == null)
			throw new NullPointerException();
		if (!inSkeleton(bone) || weight <= 0 || numVertices <= 0)
			throw new IllegalArgumentException();
		if (firstVertex < 0 || firstVertex > 65535 - numVertices)
			throw new IndexOutOfBoundsException();
		Transform t = new Transform();
		bone.getTransformTo(this, t);
		float[] rest = new float[16];
		if (!Mat.invert(rest, t.m))
			Mat.identity(rest);
		if (!"javax.microedition.m3g.Group".equals(bone.getClass().getName()))
			groupBones = false;
		int reuse = groupBones ? matchingBone(bone, rest) : -1;
		if (reuse >= 0)
			rest = ((Bone) bones.elementAt(reuse)).restInv;
		bones.addElement(new Bone(bone, weight, firstVertex, numVertices, rest, reuse));
	}

	/* Separate vertex ranges can have the same binding. Limit the search
	 * at load time, and check the rest pose too, including signed zeros. */
	private int matchingBone(Node node, float[] rest) {
		int n = bones.size();
		next: for (int i = n - 1; i >= 0 && i >= n - 64; i--) {
			Bone b = (Bone) bones.elementAt(i);
			if (b.node != node)
				continue;
			for (int j = 0; j < 16; j++) {
				if (Float.floatToIntBits(b.restInv[j]) != Float.floatToIntBits(rest[j]))
					continue next;
			}
			return i;
		}
		return -1;
	}

	public void getBoneTransform(Node bone, Transform transform) {
		if (bone == null || transform == null)
			throw new NullPointerException();
		if (!inSkeleton(bone))
			throw new IllegalArgumentException();
		for (int i = 0; i < bones.size(); i++) {
			Bone b = (Bone) bones.elementAt(i);
			if (b.node == bone) {
				Mat.invert(transform.m, b.restInv);
				return;
			}
		}
		Mat.identity(transform.m);
	}

	public int getBoneVertices(Node bone, int[] indices, float[] weights) {
		if (bone == null)
			throw new NullPointerException();
		if (!inSkeleton(bone))
			throw new IllegalArgumentException();
		int n = vertices.getVertexCount();
		long[] total = new long[n];
		long[] mine = new long[n];
		for (int i = 0; i < bones.size(); i++) {
			Bone b = (Bone) bones.elementAt(i);
			for (int v = b.first; v < b.first + b.count && v < n; v++) {
				total[v] += b.weight;
				if (b.node == bone)
					mine[v] += b.weight;
			}
		}
		int count = 0;
		for (int v = 0; v < n; v++) {
			if (mine[v] > 0)
				count++;
		}
		if (indices != null && weights != null) {
			if (indices.length < count || weights.length < count)
				throw new IllegalArgumentException();
			int k = 0;
			for (int v = 0; v < n; v++) {
				if (mine[v] > 0) {
					indices[k] = v;
					weights[k++] = (float) mine[v] / (float) total[v];
				}
			}
		}
		return count;
	}

	/* A pose lives for one geometry call. Keep one local transform per
	 * hierarchy depth, so adjacent bones can reuse common ancestors.
	 * Multiplying from the bone upwards retains Node.toRoot's rounding. */
	private final class Pose {
		private final Node root;
		private float[] inverse;
		private Node[] path = new Node[16];
		private float[][] local = new float[16][];
		private final float[] first = new float[16];
		private final float[] second = new float[16];

		Pose() {
			Node n = SkinnedMesh.this;
			while (n.parent != null)
				n = n.parent;
			root = n;
		}

		void relative(Node bone, float[] out) {
			int depth = 0;
			Node top = bone;
			while (top.parent != null) {
				top = top.parent;
				depth++;
			}
			if (top != root) {
				Mat.identity(out);
				return;
			}
			if (inverse == null) {
				inverse = new float[16];
				toRoot(inverse);
				if (!Mat.invert(inverse, inverse))
					throw new ArithmeticException();
			}
			if (depth >= path.length) {
				path = new Node[depth + 1];
				local = new float[depth + 1][];
			}
			float[] current = null;
			for (Node n = bone; n != null; n = n.parent, depth--) {
				if (path[depth] != n) {
					path[depth] = n;
					if (local[depth] == null)
						local[depth] = new float[16];
					n.composite(local[depth]);
				}
				if (current == null) {
					current = local[depth];
				} else {
					float[] next = current == first ? second : first;
					Mat.mul(next, local[depth], current);
					current = next;
				}
			}
			Mat.mul(out, inverse, current);
		}
	}

	/* Each bone's matrix, applied to the raw positions: (256 / scale) B (scale p + bias),
	   B = the bone's transform to this mesh now times its inverse at rest. */
	Geom geometry() {
		Geom g = Geom.of(vertices);
		if (bones.size() == 0 || g.pos == null)
			return g;
		int nb = bones.size();
		Pose pose = groupBones && nb > 1 ? new Pose() : null;
		float[] mats = new float[(nb + 1) * 12];
		int[] ranges = new int[nb * 3];
		Transform t = new Transform();
		float[] b = new float[16], s = new float[16];
		Mat.identity(s);
		float sc = g.posScale;
		s[0] = s[5] = s[10] = sc;
		s[3] = g.posBias[0];
		s[7] = g.posBias[1];
		s[11] = g.posBias[2];
		float k = sc != 0f ? 256f / sc : 0f;
		for (int i = 0; i < nb; i++) {
			Bone bone = (Bone) bones.elementAt(i);
			if (groupBones && bone.reuse >= 0) {
				System.arraycopy(mats, bone.reuse * 12, mats, i * 12, 12);
			} else {
				if (pose != null)
					pose.relative(bone.node, t.m);
				else if (!bone.node.getTransformTo(this, t))
					Mat.identity(t.m);
				Mat.mul(b, t.m, bone.restInv);
				Mat.mul(b, b, s);
				for (int j = 0; j < 12; j++)
					mats[i * 12 + j] = b[j] * k;
			}
			ranges[i * 3] = bone.first;
			ranges[i * 3 + 1] = bone.count;
			ranges[i * 3 + 2] = bone.weight;
		}
		/* Vertices no bone moves keep their place. */
		for (int j = 0; j < 12; j++)
			mats[nb * 12 + j] = s[j] * k;
		int n = g.count;
		int[] pos = new int[n * 3];
		int[] nrm = g.nrm != null ? new int[n * 3] : null;
		Render.skin(pos, nrm, g.pos, g.posType, g.nrm, g.nrmType, n, mats, ranges, nb, new int[2 * n]);
		g.pos = pos;
		g.posType = 4;
		g.posScale = sc / 256f;
		g.posBias[0] = g.posBias[1] = g.posBias[2] = 0f;
		if (nrm != null) {
			g.nrm = nrm;
			g.nrmType = 4;
		}
		return g;
	}
}
