/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.util.Vector;

import fw89.m3g.Render;

public class SkinnedMesh extends Mesh {
	Group skeleton;
	/* Per addTransform(): the bone, its weight, its vertices, and the inverse of the bone's
	   transform to this mesh when it was added (its rest pose). */
	final Vector bones = new Vector();

	static final class Bone {
		Node node;
		int weight, first, count;
		final float[] restInv = new float[16];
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
		for (int i = 0; i < bones.size(); i++) {
			Bone b = (Bone) bones.elementAt(i);
			Bone c = new Bone();
			c.node = find(sk, skeleton, b.node);
			c.weight = b.weight;
			c.first = b.first;
			c.count = b.count;
			System.arraycopy(b.restInv, 0, c.restInv, 0, 16);
			m.bones.addElement(c);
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

	void references(Vector out) {
		super.references(out);
		ref(out, skeleton);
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
		if (firstVertex < 0 || firstVertex + numVertices > 65535)
			throw new IndexOutOfBoundsException();
		Bone b = new Bone();
		b.node = bone;
		b.weight = weight;
		b.first = firstVertex;
		b.count = numVertices;
		Transform t = new Transform();
		bone.getTransformTo(this, t);
		if (!Mat.invert(b.restInv, t.m))
			Mat.identity(b.restInv);
		bones.addElement(b);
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
		int[] total = new int[n];
		int[] mine = new int[n];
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

	/* Each bone's matrix, applied to the raw positions: (256 / scale) B (scale p + bias),
	   B = the bone's transform to this mesh now times its inverse at rest. */
	Geom geometry() {
		Geom g = super.geometry();
		if (bones.size() == 0 || g.pos == null)
			return g;
		int nb = bones.size();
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
			if (!bone.node.getTransformTo(this, t))
				Mat.identity(t.m);
			Mat.mul(b, t.m, bone.restInv);
			Mat.mul(b, b, s);
			for (int j = 0; j < 12; j++)
				mats[i * 12 + j] = b[j] * k;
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
		Render.skin(pos, nrm, g.pos, g.posType, g.nrm, g.nrmType, n, mats, ranges, nb, new int[n]);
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
