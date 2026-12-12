/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class TriangleStripArray extends IndexBuffer {
	public TriangleStripArray(int firstIndex, int[] stripLengths) {
		int total = check(stripLengths);
		if (firstIndex < 0 || firstIndex + total > 65536)
			throw new IllegalArgumentException();
		indices = new int[total];
		for (int i = 0; i < total; i++)
			indices[i] = firstIndex + i;
		maxIndex = firstIndex + total - 1;
		lengths = copy(stripLengths);
	}

	public TriangleStripArray(int[] indices, int[] stripLengths) {
		if (indices == null)
			throw new NullPointerException();
		int total = check(stripLengths);
		if (indices.length < total)
			throw new IllegalArgumentException();
		this.indices = new int[total];
		for (int i = 0; i < total; i++) {
			int v = indices[i];
			if (v < 0 || v > 65535)
				throw new IllegalArgumentException();
			this.indices[i] = v;
			if (v > maxIndex)
				maxIndex = v;
		}
		lengths = copy(stripLengths);
	}

	private TriangleStripArray() {
	}

	Object3D dup() {
		TriangleStripArray t = new TriangleStripArray();
		copyTo(t);
		t.indices = indices;
		t.lengths = lengths;
		t.maxIndex = maxIndex;
		return t;
	}

	private static int check(int[] lengths) {
		if (lengths == null)
			throw new NullPointerException();
		if (lengths.length == 0)
			throw new IllegalArgumentException();
		int total = 0;
		for (int i = 0; i < lengths.length; i++) {
			if (lengths[i] < 3)
				throw new IllegalArgumentException();
			total += lengths[i];
		}
		return total;
	}

	private static int[] copy(int[] a) {
		int[] r = new int[a.length];
		System.arraycopy(a, 0, r, 0, a.length);
		return r;
	}
}
