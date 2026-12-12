/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class SkinnedMesh extends Mesh {
	SkinnedMesh() {}
	public SkinnedMesh(VertexBuffer a0, IndexBuffer[] a1, Appearance[] a2, Group a3) {}
	public SkinnedMesh(VertexBuffer a0, IndexBuffer a1, Appearance a2, Group a3) {}
	public Group getSkeleton() { return null; }
	public void addTransform(Node a0, int a1, int a2, int a3) { }
	public void getBoneTransform(Node a0, Transform a1) { }
	public int getBoneVertices(Node a0, int[] a1, float[] a2) { return 0; }
}
