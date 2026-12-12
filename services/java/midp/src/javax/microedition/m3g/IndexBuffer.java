/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public abstract class IndexBuffer extends Object3D {
	/* The strips as explicit indices and their lengths, what the renderer takes. */
	int[] indices;
	int[] lengths;
	int maxIndex;

	IndexBuffer() {
	}

	/* The triangle count of the strips. */
	int triangles() {
		int n = 0;
		for (int i = 0; i < lengths.length; i++)
			n += lengths[i] - 2;
		return n;
	}

	public int getIndexCount() {
		return triangles() * 3;
	}

	/* As a list of triangles, each in the strip's winding (every other one reversed). */
	public void getIndices(int[] out) {
		if (out == null)
			throw new NullPointerException();
		if (out.length < getIndexCount())
			throw new IllegalArgumentException();
		int o = 0, p = 0;
		for (int s = 0; s < lengths.length; s++) {
			for (int i = 0; i < lengths[s] - 2; i++) {
				int a = indices[p + i], b = indices[p + i + 1], c = indices[p + i + 2];
				if ((i & 1) == 0) {
					out[o++] = a;
					out[o++] = b;
				} else {
					out[o++] = b;
					out[o++] = a;
				}
				out[o++] = c;
			}
			p += lengths[s];
		}
	}
}
