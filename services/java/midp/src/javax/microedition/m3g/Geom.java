/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

/*
 * Vertex data as the renderer takes it: each attribute an array of bytes (type 1), shorts (2)
 * or ints (4; morphed and skinned vertices, 256 times their source's units), with its scale
 * and bias. Colours are unsigned.
 */
final class Geom {
	int count;
	Object pos, nrm, col;
	int posType, nrmType, colType, colComps;
	float posScale = 1f;
	final float[] posBias = new float[3];
	final Object[] tc = new Object[Appearance.UNITS];
	final int[] tcType = new int[Appearance.UNITS];
	final int[] tcComps = new int[Appearance.UNITS];
	final float[] tcScale = new float[Appearance.UNITS];
	final float[] tcBias = new float[3 * Appearance.UNITS];
	int defaultColor;

	static Geom of(VertexBuffer vb) {
		Geom g = new Geom();
		g.count = vb.getVertexCount();
		g.defaultColor = vb.defaultColor;
		if (vb.positions != null) {
			g.pos = vb.positions.data();
			g.posType = vb.positions.size;
			g.posScale = vb.posScale;
			System.arraycopy(vb.posBias, 0, g.posBias, 0, 3);
		}
		if (vb.normals != null) {
			g.nrm = vb.normals.data();
			g.nrmType = vb.normals.size;
		}
		if (vb.colors != null) {
			g.col = vb.colors.data();
			g.colType = 1;
			g.colComps = vb.colors.components;
		}
		for (int i = 0; i < Appearance.UNITS; i++) {
			VertexArray a = vb.texcoords[i];
			if (a != null) {
				g.tc[i] = a.data();
				g.tcType[i] = a.size;
				g.tcComps[i] = a.components;
				g.tcScale[i] = vb.tcScale[i];
				System.arraycopy(vb.tcBias, i * 3, g.tcBias, i * 3, 3);
			}
		}
		return g;
	}

	/* Vertex v, component c of an attribute array, as the renderer would read it. */
	static float read(Object a, int type, int comps, int v, int c) {
		int i = v * comps + c;
		if (type == 1)
			return ((byte[]) a)[i];
		if (type == 2)
			return ((short[]) a)[i];
		return ((int[]) a)[i];
	}

	float x(int v) {
		return read(pos, posType, 3, v, 0) * posScale + posBias[0];
	}

	float y(int v) {
		return read(pos, posType, 3, v, 1) * posScale + posBias[1];
	}

	float z(int v) {
		return read(pos, posType, 3, v, 2) * posScale + posBias[2];
	}
}
