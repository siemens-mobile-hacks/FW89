/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.util.Vector;

public class Appearance extends Object3D {
	static final int UNITS = 2;

	int layer;
	CompositingMode compositing;
	Fog fog;
	PolygonMode polygon;
	Material material;
	final Texture2D[] textures = new Texture2D[UNITS];

	public Appearance() {
	}

	Object3D dup() {
		Appearance a = new Appearance();
		copyTo(a);
		a.layer = layer;
		a.compositing = compositing;
		a.fog = fog;
		a.polygon = polygon;
		a.material = material;
		System.arraycopy(textures, 0, a.textures, 0, UNITS);
		return a;
	}

	void references(Vector out) {
		super.references(out);
		ref(out, compositing);
		ref(out, fog);
		ref(out, polygon);
		ref(out, material);
		for (int i = 0; i < UNITS; i++)
			ref(out, textures[i]);
	}

	public void setLayer(int layer) {
		if (layer < -63 || layer > 63)
			throw new IndexOutOfBoundsException();
		this.layer = layer;
	}

	public int getLayer() {
		return layer;
	}

	public void setFog(Fog fog) {
		this.fog = fog;
	}

	public Fog getFog() {
		return fog;
	}

	public void setPolygonMode(PolygonMode polygonMode) {
		polygon = polygonMode;
	}

	public PolygonMode getPolygonMode() {
		return polygon;
	}

	public void setCompositingMode(CompositingMode compositingMode) {
		compositing = compositingMode;
	}

	public CompositingMode getCompositingMode() {
		return compositing;
	}

	public void setTexture(int index, Texture2D texture) {
		if (index < 0 || index >= UNITS)
			throw new IndexOutOfBoundsException();
		textures[index] = texture;
	}

	public Texture2D getTexture(int index) {
		if (index < 0 || index >= UNITS)
			throw new IndexOutOfBoundsException();
		return textures[index];
	}

	public void setMaterial(Material material) {
		this.material = material;
	}

	public Material getMaterial() {
		return material;
	}
}
