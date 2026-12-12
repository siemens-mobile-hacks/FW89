/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class RayIntersection {
	Node node;
	float distance;
	int submesh;
	final float[] s = new float[Appearance.UNITS], t = new float[Appearance.UNITS];
	final float[] normal = {0f, 0f, 1f};
	final float[] ray = {0f, 0f, 0f, 0f, 0f, 1f};

	public RayIntersection() {
	}

	public Node getIntersected() {
		return node;
	}

	public float getDistance() {
		return distance;
	}

	public int getSubmeshIndex() {
		return submesh;
	}

	public float getTextureS(int index) {
		if (index < 0 || index >= s.length)
			throw new IndexOutOfBoundsException();
		return s[index];
	}

	public float getTextureT(int index) {
		if (index < 0 || index >= t.length)
			throw new IndexOutOfBoundsException();
		return t[index];
	}

	public float getNormalX() {
		return normal[0];
	}

	public float getNormalY() {
		return normal[1];
	}

	public float getNormalZ() {
		return normal[2];
	}

	public void getRay(float[] ray) {
		if (ray == null)
			throw new NullPointerException();
		if (ray.length < 6)
			throw new IllegalArgumentException();
		System.arraycopy(this.ray, 0, ray, 0, 6);
	}
}
