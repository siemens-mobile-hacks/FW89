/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Mesh extends Node {
	VertexBuffer vertices;
	Pick.Bounds pickBounds;
	Pick.Inverse pickInverse;
	IndexBuffer[] submeshes;
	Appearance[] appearances;

	public Mesh(VertexBuffer vertices, IndexBuffer[] submeshes, Appearance[] appearances) {
		if (vertices == null || submeshes == null)
			throw new NullPointerException();
		if (submeshes.length == 0 || (appearances != null && appearances.length < submeshes.length))
			throw new IllegalArgumentException();
		for (int i = 0; i < submeshes.length; i++) {
			if (submeshes[i] == null)
				throw new NullPointerException();
		}
		this.vertices = vertices;
		this.submeshes = new IndexBuffer[submeshes.length];
		System.arraycopy(submeshes, 0, this.submeshes, 0, submeshes.length);
		this.appearances = new Appearance[submeshes.length];
		if (appearances != null)
			System.arraycopy(appearances, 0, this.appearances, 0, submeshes.length);
	}

	public Mesh(VertexBuffer vertices, IndexBuffer submesh, Appearance appearance) {
		this(vertices, new IndexBuffer[] {submesh}, new Appearance[] {appearance});
	}

	Object3D dup() {
		Mesh m = new Mesh(vertices, submeshes, appearances);
		copyTo(m);
		return m;
	}

	int references(Object3D[] out) {
		int n = super.references(out);
		n = ref(out, n, vertices);
		for (int i = 0; i < submeshes.length; i++) {
			n = ref(out, n, submeshes[i]);
			n = ref(out, n, appearances[i]);
		}
		return n;
	}

	public Appearance getAppearance(int index) {
		if (index < 0 || index >= appearances.length)
			throw new IndexOutOfBoundsException();
		return appearances[index];
	}

	public void setAppearance(int index, Appearance appearance) {
		if (index < 0 || index >= appearances.length)
			throw new IndexOutOfBoundsException();
		appearances[index] = appearance;
	}

	public IndexBuffer getIndexBuffer(int index) {
		if (index < 0 || index >= submeshes.length)
			throw new IndexOutOfBoundsException();
		return submeshes[index];
	}

	public int getSubmeshCount() {
		return submeshes.length;
	}

	public VertexBuffer getVertexBuffer() {
		return vertices;
	}

	/* The vertices as drawn: the buffer's own, morphed or skinned by the subclasses. */
	Geom geometry() {
		return vertices.geometry();
	}
}
