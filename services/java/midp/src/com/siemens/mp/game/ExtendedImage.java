/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Image;

/*
 * The Siemens API's bitmap view of an Image: 1 bit per pixel (0 white, 1 black), or 2 for an
 * image with transparency (0 transparent, 1 white, 2 and 3 black), bits MSB first, line by line.
 * FW89's images are colour: a pixel reads as black when it is dark.
 */
public class ExtendedImage {
	static final int WHITE = 0xffffffff, BLACK = 0xff000000;
	private final Image img;
	private final boolean two; /* 2 bits per pixel */

	public ExtendedImage(Image image) {
		if (image.getWidth() % 8 != 0)
			throw new IllegalArgumentException("width");
		img = image;
		two = image.alpha;
	}

	static int color(int v, boolean two) {
		if (two)
			return v == 0 ? 0 : v == 1 ? WHITE : BLACK;
		return (v & 1) != 0 ? BLACK : WHITE;
	}

	static boolean dark(int argb) {
		return ((argb >> 16 & 255) * 76 + (argb >> 8 & 255) * 150 + (argb & 255) * 30) >> 8 < 128;
	}

	static int value(int argb, boolean two) {
		if (two)
			return (argb >>> 24) < 128 ? 0 : dark(argb) ? 2 : 1;
		return dark(argb) ? 1 : 0;
	}

	public void setPixel(int x, int y, byte color) {
		if (x < 0 || y < 0 || x >= img.w || y >= img.h)
			return;
		img.px[y * img.w + x] = color(color & 3, two);
	}

	public int getPixel(int x, int y) {
		if (x < 0 || y < 0 || x >= img.w || y >= img.h)
			return 0;
		return value(img.px[y * img.w + x], two);
	}

	public void setPixels(byte[] pixels, int x, int y, int width, int height) {
		int bits = two ? 2 : 1, mask = two ? 3 : 1, i = 0;
		for (int yy = y; yy < y + height; yy++) {
			for (int xx = x; xx < x + width; xx++, i += bits) {
				int v = pixels[i >> 3] >> (8 - bits - (i & 7)) & mask;
				if (xx >= 0 && yy >= 0 && xx < img.w && yy < img.h)
					img.px[yy * img.w + xx] = color(v, two);
			}
		}
	}

	public void getPixelBytes(byte[] pixels, int x, int y, int width, int height) {
		int bits = two ? 2 : 1, i = 0;
		for (int yy = y; yy < y + height; yy++) {
			for (int xx = x; xx < x + width; xx++, i += bits) {
				int v = getPixel(xx, yy);
				int shift = 8 - bits - (i & 7);
				pixels[i >> 3] = (byte)(pixels[i >> 3] & ~((two ? 3 : 1) << shift) | v << shift);
			}
		}
	}

	public void clear(byte color) {
		int c = color(color & 3, two);
		for (int i = 0; i < img.px.length; i++)
			img.px[i] = c;
	}

	public void blitToScreen(int x, int y) {
		Display d = Display.instance();
		if (d == null)
			return;
		int x0 = Math.max(x, 0), y0 = Math.max(y, 0);
		int x1 = Math.min(x + img.w, d.cw), y1 = Math.min(y + img.h, d.ch);
		if (x0 >= x1 || y0 >= y1)
			return;
		synchronized (d.lock) {
			if (x0 == 0 && y0 == 0)
				d.covered(x1, y1);
			d.blitToScreen(img, x0 - x, y0 - y, x1 - x0, y1 - y0, x0, y0);
			d.flushLocked(x0, y0, x1 - x0, y1 - y0);
		}
	}

	public Image getImage() {
		return img;
	}
}
