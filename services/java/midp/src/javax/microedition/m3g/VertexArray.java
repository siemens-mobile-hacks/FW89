/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class VertexArray extends Object3D {
	final int count, components, size;
	final byte[] b;
	final short[] s;
	Object boundsKey;

	public VertexArray(int numVertices, int numComponents, int componentSize) {
		if (numVertices < 1 || numVertices > 65535 || numComponents < 2 || numComponents > 4
				|| componentSize < 1 || componentSize > 2)
			throw new IllegalArgumentException();
		count = numVertices;
		components = numComponents;
		size = componentSize;
		if (size == 1) {
			b = new byte[count * components];
			s = null;
		} else {
			b = null;
			s = new short[count * components];
		}
	}

	Object3D dup() {
		VertexArray v = new VertexArray(count, components, size);
		copyTo(v);
		if (b != null)
			System.arraycopy(b, 0, v.b, 0, b.length);
		else
			System.arraycopy(s, 0, v.s, 0, s.length);
		return v;
	}

	/* The array the renderer reads (byte[] or short[]). */
	Object data() {
		return b != null ? (Object) b : (Object) s;
	}

	float value(int vertex, int comp) {
		int i = vertex * components + comp;
		return b != null ? (float) b[i] : (float) s[i];
	}

	public void set(int firstVertex, int numVertices, short[] values) {
		if (values == null)
			throw new NullPointerException();
		if (size != 2 || numVertices < 0 || values.length < numVertices * components)
			throw new IllegalArgumentException();
		if (firstVertex < 0 || firstVertex + numVertices > count)
			throw new IndexOutOfBoundsException();
		System.arraycopy(values, 0, s, firstVertex * components, numVertices * components);
		boundsKey = null;
	}

	public void set(int firstVertex, int numVertices, byte[] values) {
		if (values == null)
			throw new NullPointerException();
		if (size != 1 || numVertices < 0 || values.length < numVertices * components)
			throw new IllegalArgumentException();
		if (firstVertex < 0 || firstVertex + numVertices > count)
			throw new IndexOutOfBoundsException();
		System.arraycopy(values, 0, b, firstVertex * components, numVertices * components);
		boundsKey = null;
	}

	public void get(int firstVertex, int numVertices, short[] values) {
		if (values == null)
			throw new NullPointerException();
		if (size != 2 || numVertices < 0 || values.length < numVertices * components)
			throw new IllegalArgumentException();
		if (firstVertex < 0 || firstVertex + numVertices > count)
			throw new IndexOutOfBoundsException();
		System.arraycopy(s, firstVertex * components, values, 0, numVertices * components);
	}

	public void get(int firstVertex, int numVertices, byte[] values) {
		if (values == null)
			throw new NullPointerException();
		if (size != 1 || numVertices < 0 || values.length < numVertices * components)
			throw new IllegalArgumentException();
		if (firstVertex < 0 || firstVertex + numVertices > count)
			throw new IndexOutOfBoundsException();
		System.arraycopy(b, firstVertex * components, values, 0, numVertices * components);
	}

	public int getVertexCount() {
		return count;
	}

	public int getComponentCount() {
		return components;
	}

	public int getComponentType() {
		return size;
	}
}
