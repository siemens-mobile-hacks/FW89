/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import javax.microedition.lcdui.Image;

/*
 * The pixels are kept as ARGB ints whatever the format, the way the renderer reads them
 * (services/java/src/m3g.c): luminance in R, G and B, alpha 255 for formats without one,
 * white for ALPHA. The format tells the texture functions what the image has.
 */
public class Image2D extends Object3D {
	public static final int ALPHA = 96;
	public static final int LUMINANCE = 97;
	public static final int LUMINANCE_ALPHA = 98;
	public static final int RGB = 99;
	public static final int RGBA = 100;

	final int format, width, height;
	final boolean mutable;
	int[] px;

	private Image2D(int format, int width, int height, boolean mutable) {
		if (format < ALPHA || format > RGBA)
			throw new IllegalArgumentException();
		if (width <= 0 || height <= 0)
			throw new IllegalArgumentException();
		this.format = format;
		this.width = width;
		this.height = height;
		this.mutable = mutable;
	}

	public Image2D(int format, Object image) {
		this(format, imageWidth(image), imageHeight(image), false);
		Image im = (Image) image;
		px = new int[width * height];
		int[] src = im.px;
		for (int i = 0; i < px.length; i++) {
			int c = src[i];
			int a = c >>> 24, r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
			px[i] = pack(format, r, g, b, im.alpha ? a : 255);
		}
	}

	private static int imageWidth(Object image) {
		if (image == null)
			throw new NullPointerException();
		if (!(image instanceof Image))
			throw new IllegalArgumentException();
		return ((Image) image).getWidth();
	}

	private static int imageHeight(Object image) {
		return ((Image) image).getHeight();
	}

	public Image2D(int format, int width, int height) {
		this(format, width, height, true);
		px = new int[width * height];
		int white = pack(format, 255, 255, 255, 255);
		for (int i = 0; i < px.length; i++)
			px[i] = white;
	}

	public Image2D(int format, int width, int height, byte[] image) {
		this(format, width, height, false);
		if (image == null)
			throw new NullPointerException();
		int bpp = bytesPerPixel(format);
		if (image.length < width * height * bpp)
			throw new IllegalArgumentException();
		px = new int[width * height];
		for (int i = 0; i < px.length; i++)
			px[i] = unpack(format, image, i * bpp);
	}

	public Image2D(int format, int width, int height, byte[] image, byte[] palette) {
		this(format, width, height, false);
		if (image == null || palette == null)
			throw new NullPointerException();
		int bpp = bytesPerPixel(format);
		if (image.length < width * height || palette.length < bpp)
			throw new IllegalArgumentException();
		int entries = palette.length / bpp;
		if (entries > 256)
			entries = 256;
		int[] pal = new int[256];
		for (int i = 0; i < entries; i++)
			pal[i] = unpack(format, palette, i * bpp);
		px = new int[width * height];
		for (int i = 0; i < px.length; i++)
			px[i] = pal[image[i] & 255];
	}

	Object3D dup() {
		Image2D d = new Image2D(format, width, height, mutable);
		copyTo(d);
		d.px = new int[px.length];
		System.arraycopy(px, 0, d.px, 0, px.length);
		return d;
	}

	static int bytesPerPixel(int format) {
		switch (format) {
		case LUMINANCE_ALPHA:
			return 2;
		case RGB:
			return 3;
		case RGBA:
			return 4;
		}
		return 1;
	}

	static boolean hasAlpha(int format) {
		return format == ALPHA || format == LUMINANCE_ALPHA || format == RGBA;
	}

	static int pack(int format, int r, int g, int b, int a) {
		switch (format) {
		case ALPHA:
			return a << 24 | 0xffffff;
		case LUMINANCE:
		case LUMINANCE_ALPHA: {
			int l = (r * 77 + g * 151 + b * 28) >> 8;
			return (format == LUMINANCE ? 0xff000000 : a << 24) | l << 16 | l << 8 | l;
		}
		case RGB:
			return 0xff000000 | r << 16 | g << 8 | b;
		}
		return a << 24 | r << 16 | g << 8 | b;
	}

	static int unpack(int format, byte[] d, int o) {
		switch (format) {
		case ALPHA:
			return (d[o] & 255) << 24 | 0xffffff;
		case LUMINANCE: {
			int l = d[o] & 255;
			return 0xff000000 | l << 16 | l << 8 | l;
		}
		case LUMINANCE_ALPHA: {
			int l = d[o] & 255;
			return (d[o + 1] & 255) << 24 | l << 16 | l << 8 | l;
		}
		case RGB:
			return 0xff000000 | (d[o] & 255) << 16 | (d[o + 1] & 255) << 8 | (d[o + 2] & 255);
		}
		return (d[o + 3] & 255) << 24 | (d[o] & 255) << 16 | (d[o + 1] & 255) << 8 | (d[o + 2] & 255);
	}

	public void set(int x, int y, int width, int height, byte[] image) {
		if (image == null)
			throw new NullPointerException();
		if (!mutable)
			throw new IllegalStateException();
		if (x < 0 || y < 0 || width <= 0 || height <= 0 || x + width > this.width
				|| y + height > this.height)
			throw new IllegalArgumentException();
		int bpp = bytesPerPixel(format);
		if (image.length < width * height * bpp)
			throw new IllegalArgumentException();
		for (int j = 0; j < height; j++) {
			for (int i = 0; i < width; i++)
				px[(y + j) * this.width + x + i] = unpack(format, image, (j * width + i) * bpp);
		}
	}

	public boolean isMutable() {
		return mutable;
	}

	public int getFormat() {
		return format;
	}

	public int getWidth() {
		return width;
	}

	public int getHeight() {
		return height;
	}
}
