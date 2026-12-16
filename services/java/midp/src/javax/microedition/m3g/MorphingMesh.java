/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import fw89.m3g.Render;

public class MorphingMesh extends Mesh {
	VertexBuffer[] targets;
	float[] weights;

	public MorphingMesh(VertexBuffer base, VertexBuffer[] targets, IndexBuffer[] submeshes,
			Appearance[] appearances) {
		super(base, submeshes, appearances);
		setTargets(targets);
	}

	public MorphingMesh(VertexBuffer base, VertexBuffer[] targets, IndexBuffer submesh,
			Appearance appearance) {
		super(base, submesh, appearance);
		setTargets(targets);
	}

	private void setTargets(VertexBuffer[] targets) {
		if (targets == null)
			throw new NullPointerException();
		for (int i = 0; i < targets.length; i++) {
			if (targets[i] == null)
				throw new NullPointerException();
		}
		this.targets = new VertexBuffer[targets.length];
		System.arraycopy(targets, 0, this.targets, 0, targets.length);
		weights = new float[targets.length];
	}

	Object3D dup() {
		MorphingMesh m = new MorphingMesh(vertices, targets, submeshes, appearances);
		copyTo(m);
		System.arraycopy(weights, 0, m.weights, 0, weights.length);
		return m;
	}

	int references(Object3D[] out) {
		int n = super.references(out);
		for (int i = 0; i < targets.length; i++)
			n = ref(out, n, targets[i]);
		return n;
	}

	boolean animatable(int property) {
		return property == AnimationTrack.MORPH_WEIGHTS || super.animatable(property);
	}

	void applyAnimation(int property, float[] v, int comps) {
		if (property == AnimationTrack.MORPH_WEIGHTS) {
			for (int i = 0; i < weights.length; i++)
				weights[i] = i < comps ? v[i] : 0f;
		} else {
			super.applyAnimation(property, v, comps);
		}
	}

	public VertexBuffer getMorphTarget(int index) {
		if (index < 0 || index >= targets.length)
			throw new IndexOutOfBoundsException();
		return targets[index];
	}

	public int getMorphTargetCount() {
		return targets.length;
	}

	public void setWeights(float[] weights) {
		if (weights == null)
			throw new NullPointerException();
		if (weights.length < targets.length)
			throw new IllegalArgumentException();
		System.arraycopy(weights, 0, this.weights, 0, targets.length);
	}

	public void getWeights(float[] weights) {
		if (weights == null)
			throw new NullPointerException();
		if (weights.length < this.weights.length)
			throw new IllegalArgumentException();
		System.arraycopy(this.weights, 0, weights, 0, this.weights.length);
	}

	/* B + sum w_i (T_i - B) = B (1 - sum w_i) + sum w_i T_i, per attribute the base has; a
	   target without it adds the base's. The result is in 256ths of the base's units. */
	private int[] morph(VertexArray base, int which, int unit) {
		int n = base.count * base.components;
		int[] out = new int[n];
		float rest = 1f;
		for (int i = 0; i < targets.length; i++)
			rest -= weights[i];
		int u = which == 2 ? 16 : 0;
		Render.morph(out, base.data(), base.size | u, n, (int) (rest * 65536f), true);
		for (int i = 0; i < targets.length; i++) {
			if (weights[i] == 0f)
				continue;
			VertexArray t = array(targets[i], which, unit);
			if (t == null || t.count * t.components != n)
				t = base;
			Render.morph(out, t.data(), t.size | u, n, (int) (weights[i] * 65536f), false);
		}
		return out;
	}

	private static VertexArray array(VertexBuffer vb, int which, int unit) {
		switch (which) {
		case 0:
			return vb.positions;
		case 1:
			return vb.normals;
		case 2:
			return vb.colors;
		}
		return vb.texcoords[unit];
	}

	Geom geometry() {
		Geom g = Geom.of(vertices);
		boolean any = false;
		for (int i = 0; i < weights.length; i++)
			any |= weights[i] != 0f;
		if (!any)
			return g;
		if (vertices.positions != null) {
			g.pos = morph(vertices.positions, 0, 0);
			g.posType = 4;
			g.posScale = vertices.posScale / 256f;
		}
		if (vertices.normals != null) {
			g.nrm = morph(vertices.normals, 1, 0);
			g.nrmType = 4;
		}
		if (vertices.colors != null) {
			g.col = morph(vertices.colors, 2, 0);
			g.colType = 4;
		}
		for (int u = 0; u < Appearance.UNITS; u++) {
			if (vertices.texcoords[u] != null) {
				g.tc[u] = morph(vertices.texcoords[u], 3, u);
				g.tcType[u] = 4;
				g.tcScale[u] = vertices.tcScale[u] / 256f;
			}
		}
		return g;
	}
}
