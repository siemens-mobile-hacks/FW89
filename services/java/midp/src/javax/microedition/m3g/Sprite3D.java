/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

public class Sprite3D extends Node {
	final boolean scaled;
	Image2D image;
	Appearance appearance;
	int cropX, cropY, cropW, cropH;

	public Sprite3D(boolean scaled, Image2D image, Appearance appearance) {
		this.scaled = scaled;
		setImage(image);
		this.appearance = appearance;
	}

	Object3D dup() {
		Sprite3D s = new Sprite3D(scaled, image, appearance);
		copyTo(s);
		s.cropX = cropX;
		s.cropY = cropY;
		s.cropW = cropW;
		s.cropH = cropH;
		return s;
	}

	int references(Object3D[] out) {
		int n = super.references(out);
		n = ref(out, n, image);
		n = ref(out, n, appearance);
		return n;
	}

	boolean animatable(int property) {
		return property == AnimationTrack.CROP || super.animatable(property);
	}

	void applyAnimation(int property, float[] v, int comps) {
		if (property == AnimationTrack.CROP) {
			cropX = (int) v[0];
			cropY = (int) v[1];
			if (comps == 4) {
				cropW = (int) v[2];
				cropH = (int) v[3];
			}
		} else {
			super.applyAnimation(property, v, comps);
		}
	}

	public boolean isScaled() {
		return scaled;
	}

	public void setAppearance(Appearance appearance) {
		this.appearance = appearance;
	}

	public Appearance getAppearance() {
		return appearance;
	}

	public void setImage(Image2D image) {
		if (image == null)
			throw new NullPointerException();
		this.image = image;
		cropX = 0;
		cropY = 0;
		cropW = image.width;
		cropH = image.height;
	}

	public Image2D getImage() {
		return image;
	}

	public void setCrop(int cropX, int cropY, int width, int height) {
		int max = Graphics3D.MAX_TEXTURE;
		if (width > max || width < -max || height > max || height < -max)
			throw new IllegalArgumentException();
		this.cropX = cropX;
		this.cropY = cropY;
		cropW = width;
		cropH = height;
	}

	public int getCropX() {
		return cropX;
	}

	public int getCropY() {
		return cropY;
	}

	public int getCropWidth() {
		return cropW;
	}

	public int getCropHeight() {
		return cropH;
	}
}
