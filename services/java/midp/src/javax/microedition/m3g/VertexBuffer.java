/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class VertexBuffer extends Object3D {
	VertexArray positions, normals, colors;
	float posScale = 1f;
	final float[] posBias = new float[3];
	final VertexArray[] texcoords = new VertexArray[Appearance.UNITS];
	final float[] tcScale = new float[Appearance.UNITS];
	final float[] tcBias = new float[3 * Appearance.UNITS];
	int defaultColor = 0xffffffff;

	/* A plain mesh reads the same attribute arrays until a binding changes.
	   VertexArray.set edits those arrays in place. Deforming meshes instead
	   build a private Geom before replacing their position and normal data. */
	private Geom cached;

	final Geom geometry() {
		if (cached == null)
			cached = Geom.of(this);
		return cached;
	}

	public VertexBuffer() {
	}

	Object3D dup() {
		VertexBuffer v = new VertexBuffer();
		copyTo(v);
		v.positions = positions;
		v.normals = normals;
		v.colors = colors;
		v.posScale = posScale;
		System.arraycopy(posBias, 0, v.posBias, 0, 3);
		System.arraycopy(texcoords, 0, v.texcoords, 0, texcoords.length);
		System.arraycopy(tcScale, 0, v.tcScale, 0, tcScale.length);
		System.arraycopy(tcBias, 0, v.tcBias, 0, tcBias.length);
		v.defaultColor = defaultColor;
		return v;
	}

	int references(Object3D[] out) {
		int n = super.references(out);
		n = ref(out, n, positions);
		n = ref(out, n, normals);
		n = ref(out, n, colors);
		for (int i = 0; i < texcoords.length; i++)
			n = ref(out, n, texcoords[i]);
		return n;
	}

	boolean animatable(int property) {
		return property == AnimationTrack.ALPHA || property == AnimationTrack.COLOR
				|| super.animatable(property);
	}

	boolean componentsFit(int prop, int comps) {
		if (prop == AnimationTrack.COLOR)
			return comps == 3;
		return super.componentsFit(prop, comps);
	}

	void applyAnimation(int property, float[] v, int comps) {
		cached = null;
		if (property == AnimationTrack.ALPHA)
			defaultColor = (defaultColor & 0xffffff) | (Mat.colorByte(v[0]) << 24);
		else if (property == AnimationTrack.COLOR)
			defaultColor = (defaultColor & 0xff000000) | rgb(v);
		else
			super.applyAnimation(property, v, comps);
	}

	public int getVertexCount() {
		if (positions != null)
			return positions.count;
		if (normals != null)
			return normals.count;
		if (colors != null)
			return colors.count;
		for (int i = 0; i < texcoords.length; i++) {
			if (texcoords[i] != null)
				return texcoords[i].count;
		}
		return 0;
	}

	/* A new array must have the vertex count of those already set (other than the one replaced). */
	private void checkCount(VertexArray a, VertexArray replaced) {
		if (a == null)
			return;
		int n = -1;
		if (positions != null && positions != replaced)
			n = positions.count;
		else if (normals != null && normals != replaced)
			n = normals.count;
		else if (colors != null && colors != replaced)
			n = colors.count;
		for (int i = 0; n < 0 && i < texcoords.length; i++) {
			if (texcoords[i] != null && texcoords[i] != replaced)
				n = texcoords[i].count;
		}
		if (n >= 0 && n != a.count)
			throw new IllegalArgumentException();
	}

	public void setPositions(VertexArray positions, float scale, float[] bias) {
		cached = null;
		if (positions != null && positions.components != 3)
			throw new IllegalArgumentException();
		checkCount(positions, this.positions);
		this.positions = positions;
		posScale = scale;
		posBias[0] = posBias[1] = posBias[2] = 0f;
		if (bias != null) {
			if (bias.length < 3)
				throw new IllegalArgumentException();
			System.arraycopy(bias, 0, posBias, 0, 3);
		}
	}

	public VertexArray getPositions(float[] scaleBias) {
		if (scaleBias != null && positions != null) {
			if (scaleBias.length < 4)
				throw new IllegalArgumentException();
			scaleBias[0] = posScale;
			System.arraycopy(posBias, 0, scaleBias, 1, 3);
		}
		return positions;
	}

	public void setTexCoords(int index, VertexArray texCoords, float scale, float[] bias) {
		cached = null;
		if (index < 0 || index >= texcoords.length)
			throw new IndexOutOfBoundsException();
		if (texCoords != null && texCoords.components != 2 && texCoords.components != 3)
			throw new IllegalArgumentException();
		checkCount(texCoords, texcoords[index]);
		texcoords[index] = texCoords;
		tcScale[index] = scale;
		tcBias[index * 3] = tcBias[index * 3 + 1] = tcBias[index * 3 + 2] = 0f;
		if (bias != null) {
			if (texCoords != null && bias.length < texCoords.components)
				throw new IllegalArgumentException();
			for (int i = 0; i < 3 && i < bias.length; i++)
				tcBias[index * 3 + i] = bias[i];
		}
	}

	public VertexArray getTexCoords(int index, float[] scaleBias) {
		if (index < 0 || index >= texcoords.length)
			throw new IndexOutOfBoundsException();
		VertexArray a = texcoords[index];
		if (scaleBias != null && a != null) {
			if (scaleBias.length < a.components + 1)
				throw new IllegalArgumentException();
			scaleBias[0] = tcScale[index];
			for (int i = 0; i < a.components; i++)
				scaleBias[i + 1] = tcBias[index * 3 + i];
		}
		return a;
	}

	public void setNormals(VertexArray normals) {
		cached = null;
		if (normals != null && normals.components != 3)
			throw new IllegalArgumentException();
		checkCount(normals, this.normals);
		this.normals = normals;
	}

	public VertexArray getNormals() {
		return normals;
	}

	public void setColors(VertexArray colors) {
		cached = null;
		if (colors != null && (colors.size != 1 || colors.components < 3))
			throw new IllegalArgumentException();
		checkCount(colors, this.colors);
		this.colors = colors;
	}

	public VertexArray getColors() {
		return colors;
	}

	public void setDefaultColor(int ARGB) {
		cached = null;
		defaultColor = ARGB;
	}

	public int getDefaultColor() {
		return defaultColor;
	}
}
