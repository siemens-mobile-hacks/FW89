/* SPDX-License-Identifier: MIT */
package com.siemens.mp.ui;

import java.io.IOException;

import fw89.midp.Bitmaps;

/*
 * The Siemens API's image helpers (doc/java-siemens-api.md): Siemens bitmaps (1 bit per pixel,
 * 1 black; or 2 with transparency: 0 transparent, 1 white, 2 and 3 black, MSB first) and 8-bit
 * colour (RRRGGGBB, 0xC0 transparent) as MIDP images. An instance wraps a MIDP image.
 */
public class Image {
	public static final int COLOR_BMP_8BIT = 5;

	protected javax.microedition.lcdui.Image img;

	public static byte[] GetByteArrayFromStream(java.io.InputStream stream) throws IOException {
		return fw89.midp.MidiSound.readAll(stream);
	}

	public static byte[] GetByteArrayFromFile(String name) throws IOException {
		return fw89.midp.Jar.readFile(com.siemens.mp.io.File.buildPath(name));
	}

	public Image() {
	}

	public Image(int imageWidth, int imageHeight) {
		img = javax.microedition.lcdui.Image.createImage(imageWidth, imageHeight);
	}

	public Image(Image image) {
		img = javax.microedition.lcdui.Image.createImage(image.img);
	}

	public Image(Image src, int x, int y, int width, int height, int transform) {
		img = javax.microedition.lcdui.Image.createImage(src.img, x, y, width, height, transform);
	}

	public Image(int[] rgb, int width, int height, boolean alpha) {
		img = javax.microedition.lcdui.Image.createRGBImage(rgb, width, height, alpha);
	}

	public static void getRGB32(javax.microedition.lcdui.Image source, int[] out, int offset,
	        int scan, int x, int y, int width, int height) {
		source.getRGB(out, offset, scan, x, y, width, height);
	}

	public static boolean IsJarFileRessource(String name) {
		if (name == null || name.length() == 0)
			return false;
		try {
			String path = name.startsWith("/") ? name : "/" + name;
			java.io.InputStream in = Class.forName("fw89.midp.Midp").getResourceAsStream(path);
			if (in == null)
				return false;
			in.close();
			return true;
		} catch (ClassNotFoundException e) {
			return false;
		} catch (IOException e) {
			return false;
		}
	}

	/* Firmware-only artwork is unavailable. */
	public static javax.microedition.lcdui.Image createImageFromBitmapID(int id) {
		return null;
	}

	public static javax.microedition.lcdui.Image getMenuBackgroundImage() {
		return null;
	}

	public static javax.microedition.lcdui.Image createImageFromInternalData(String name) {
		return com.siemens.mp.resource.Resource.getBitmap(name);
	}

	public static javax.microedition.lcdui.Image[] createAnimationFromInternalData(String name) {
		return com.siemens.mp.resource.Resource.getAnimation(name);
	}

	public Image(byte[] bytes, int imageWidth, int imageHeight) {
		img = Bitmaps.bw(bytes, imageWidth, imageHeight, false);
	}

	public Image(byte[] bytes, int imageWidth, int imageHeight, boolean transparent) {
		img = Bitmaps.bw(bytes, imageWidth, imageHeight, transparent);
	}

	public Image(String name, boolean doScale) throws IOException {
		img = javax.microedition.lcdui.Image.createImage(name);
	}

	public Image(byte[] imageData) {
		try {
			img = javax.microedition.lcdui.Image.createImage(imageData, 0, imageData.length);
		} catch (IOException e) {
			throw new IllegalArgumentException(e.getMessage());
		}
	}

	public Image(byte[] bytes, int imageWidth, int imageHeight, int BitmapType) throws IOException {
		img = createRGBImage(bytes, imageWidth, imageHeight, BitmapType);
	}

	public int getHeight() {
		return img.getHeight();
	}

	public int getWidth() {
		return img.getWidth();
	}

	/* FW89 does not scale: the image is clipped by the screen where it is drawn. */
	public static javax.microedition.lcdui.Image createImageWithScaling(String name) throws IOException {
		return javax.microedition.lcdui.Image.createImage(name);
	}

	public static javax.microedition.lcdui.Image createImageWithoutScaling(String name)
	        throws IOException {
		return javax.microedition.lcdui.Image.createImage(name);
	}

	public static javax.microedition.lcdui.Image createImageFromBitmap(byte[] imageData,
	        int imageWidth, int imageHeight) {
		return Bitmaps.bw(imageData, imageWidth, imageHeight, false);
	}

	public static javax.microedition.lcdui.Image createTransparentImageFromBitmap(byte[] bytes,
	        int width, int height) {
		return Bitmaps.bw(bytes, width, height, true);
	}

	public static javax.microedition.lcdui.Image createRGBImage(byte[] imageData, int imageWidth,
	        int imageHeight, int BitmapType) throws IOException {
		if (BitmapType != COLOR_BMP_8BIT)
			throw new IOException("bitmap type " + BitmapType);
		if (imageData.length < imageWidth * imageHeight)
			throw new ArrayIndexOutOfBoundsException();
		javax.microedition.lcdui.Image out = javax.microedition.lcdui.Image.fw89Blank(imageWidth, imageHeight);
		for (int i = 0; i < imageWidth * imageHeight; i++) {
			int b = imageData[i] & 255;
			if (b == 0xc0) {
				out.alpha = true;
				continue;
			}
			int r = (b >> 5) * 255 / 7, g = (b >> 2 & 7) * 255 / 7, bl = (b & 3) * 255 / 3;
			out.px[i] = 0xff000000 | r << 16 | g << 8 | bl;
		}
		return out;
	}

	/* In place, though the image may be immutable: the Siemens API's. */
	public static void mirrorImageHorizontally(javax.microedition.lcdui.Image image) {
		int w = image.w, h = image.h;
		int[] row = new int[w];
		for (int y = 0; y < h / 2; y++) {
			System.arraycopy(image.px, y * w, row, 0, w);
			System.arraycopy(image.px, (h - 1 - y) * w, image.px, y * w, w);
			System.arraycopy(row, 0, image.px, (h - 1 - y) * w, w);
		}
	}

	public static void mirrorImageVertically(javax.microedition.lcdui.Image image) {
		int w = image.w;
		for (int y = 0; y < image.h; y++) {
			for (int a = y * w, b = a + w - 1; a < b; a++, b--) {
				int t = image.px[a];
				image.px[a] = image.px[b];
				image.px[b] = t;
			}
		}
	}

	protected static void setNativeImage(javax.microedition.lcdui.Image img, Image simg) {
		simg.img = img;
	}

	public static Image getNativeImage(javax.microedition.lcdui.Image img) {
		Image s = new Image();
		s.img = img;
		return s;
	}
}
