/* SPDX-License-Identifier: MIT */
package fw89.midp;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

import com.nokia.mid.ui.DirectGraphics;

/*
 * Nokia's DirectGraphics on a Graphics (doc/java-vendor-api.md): it shares the Graphics'
 * colour, clip and translation. Pixels in the 16-bit formats, 888/8888 ints and 1-bit, 8-bit
 * grey and 332 bytes are converted to ARGB and drawn as an RGB image; manipulations are MIDP
 * 2.0's transforms. The native format is 4444, the Series 40 phones' most games target.
 */
public final class NokiaGraphics implements DirectGraphics {
	private final Graphics g;

	public NokiaGraphics(Graphics g) {
		this.g = g;
	}

	public void setARGBColor(int argbColor) {
		g.fw89SetArgb(argbColor);
	}

	public int getAlphaComponent() {
		return g.fw89Argb() >>> 24;
	}

	public int getNativePixelFormat() {
		return TYPE_USHORT_4444_ARGB;
	}

	/* MIDP's transform for a Nokia manipulation: the rotation (counter-clockwise) comes first,
	   then the flips. -1 when it is none. */
	public static int transform(int manipulation) {
		boolean fh = (manipulation & FLIP_HORIZONTAL) != 0, fv = (manipulation & FLIP_VERTICAL) != 0;
		int rot = manipulation & ~(FLIP_HORIZONTAL | FLIP_VERTICAL);
		if (rot != 0 && rot != ROTATE_90 && rot != ROTATE_180 && rot != ROTATE_270)
			return -1;
		/* As R(k) after an optional mirror, k clockwise. */
		int k;
		boolean mirror = fh != fv;
		if (fh && fv)
			k = 180 - rot;
		else if (fh)
			k = rot;
		else if (fv)
			k = rot + 180;
		else
			k = -rot;
		k = ((k % 360) + 360) % 360;
		if (!mirror)
			return k == 0 ? Image.TRANS_NONE : k == 90 ? Image.TRANS_ROT90 : k == 180 ?
			        Image.TRANS_ROT180 : Image.TRANS_ROT270;
		return k == 0 ? Image.TRANS_MIRROR : k == 90 ? Image.TRANS_MIRROR_ROT90 : k == 180 ?
		        Image.TRANS_MIRROR_ROT180 : Image.TRANS_MIRROR_ROT270;
	}

	private static int checkedTransform(int manipulation) {
		int t = transform(manipulation);
		if (t < 0)
			throw new IllegalArgumentException("manipulation " + manipulation);
		return t;
	}

	public void drawImage(Image img, int x, int y, int anchor, int manipulation) {
		if (img == null)
			throw new NullPointerException();
		int t = checkedTransform(manipulation);
		if (anchor == 0)
			anchor = Graphics.TOP | Graphics.LEFT;
		if (t == Image.TRANS_NONE)
			g.drawImage(img, x, y, anchor);
		else
			g.drawRegion(img, 0, 0, img.getWidth(), img.getHeight(), t, x, y, anchor);
	}

	/* --- Polygons ------------------------------------------------------------------------- */

	public void drawTriangle(int x1, int y1, int x2, int y2, int x3, int y3, int argbColor) {
		drawPolygon(new int[] {x1, x2, x3}, 0, new int[] {y1, y2, y3}, 0, 3, argbColor);
	}

	public void fillTriangle(int x1, int y1, int x2, int y2, int x3, int y3, int argbColor) {
		fillPolygon(new int[] {x1, x2, x3}, 0, new int[] {y1, y2, y3}, 0, 3, argbColor);
	}

	public void drawPolygon(int[] xPoints, int xOffset, int[] yPoints, int yOffset, int nPoints,
	        int argbColor) {
		checkPoints(xPoints, xOffset, yPoints, yOffset, nPoints);
		int saved = g.fw89Argb();
		g.fw89SetArgb(argbColor);
		for (int i = 0; i < nPoints; i++) {
			int j = (i + 1) % nPoints;
			g.drawLine(xPoints[xOffset + i], yPoints[yOffset + i], xPoints[xOffset + j],
			        yPoints[yOffset + j]);
		}
		g.fw89SetArgb(saved);
	}

	/* Even-odd scanlines through the pixel centres. */
	public void fillPolygon(int[] xPoints, int xOffset, int[] yPoints, int yOffset, int nPoints,
	        int argbColor) {
		checkPoints(xPoints, xOffset, yPoints, yOffset, nPoints);
		if (nPoints < 3)
			return;
		int saved = g.fw89Argb();
		g.fw89SetArgb(argbColor);
		int ymin = Integer.MAX_VALUE, ymax = Integer.MIN_VALUE;
		for (int i = 0; i < nPoints; i++) {
			ymin = Math.min(ymin, yPoints[yOffset + i]);
			ymax = Math.max(ymax, yPoints[yOffset + i]);
		}
		int clipY = g.getClipY(), clipB = clipY + g.getClipHeight();
		ymin = Math.max(ymin, clipY);
		ymax = Math.min(ymax, clipB - 1);
		int[] xs = new int[nPoints];
		for (int y = ymin; y <= ymax; y++) {
			int n = 0;
			/* In units of 1/2 pixel: the row's centre is 2y + 1. */
			int yc = 2 * y + 1;
			for (int i = 0; i < nPoints; i++) {
				int j = (i + 1) % nPoints;
				int ay = 2 * yPoints[yOffset + i], by = 2 * yPoints[yOffset + j];
				if (ay == by || yc < Math.min(ay, by) || yc >= Math.max(ay, by))
					continue;
				int ax = 2 * xPoints[xOffset + i], bx = 2 * xPoints[xOffset + j];
				xs[n++] = ax + (yc - ay) * (bx - ax) / (by - ay);
			}
			for (int a = 1; a < n; a++) {
				int v = xs[a], b = a - 1;
				for (; b >= 0 && xs[b] > v; b--)
					xs[b + 1] = xs[b];
				xs[b + 1] = v;
			}
			for (int a = 0; a + 1 < n; a += 2) {
				/* The pixels whose centres 2x + 1 lie in [xs[a], xs[a+1]). */
				int x0 = (xs[a] + 1) >> 1, x1 = (xs[a + 1] + 1) >> 1;
				if (x1 > x0)
					g.fillRect(x0, y, x1 - x0, 1);
			}
		}
		g.fw89SetArgb(saved);
	}

	private static void checkPoints(int[] xp, int xo, int[] yp, int yo, int n) {
		if (xp == null || yp == null)
			throw new NullPointerException();
		if (n < 0 || xo < 0 || yo < 0 || xo + n > xp.length || yo + n > yp.length)
			throw new ArrayIndexOutOfBoundsException();
	}

	/* --- Pixels --------------------------------------------------------------------------- */

	private static int expand4(int v) {
		return v * 17;
	}

	private static int expand5(int v) {
		return v << 3 | v >> 2;
	}

	public static int toArgb(int p, int format) {
		switch (format) {
			case TYPE_USHORT_4444_ARGB:
				return expand4(p >> 12 & 15) << 24 | expand4(p >> 8 & 15) << 16 |
				        expand4(p >> 4 & 15) << 8 | expand4(p & 15);
			case TYPE_USHORT_444_RGB:
				return 0xff000000 | expand4(p >> 8 & 15) << 16 | expand4(p >> 4 & 15) << 8 |
				        expand4(p & 15);
			case TYPE_USHORT_555_RGB:
				return 0xff000000 | expand5(p >> 10 & 31) << 16 | expand5(p >> 5 & 31) << 8 |
				        expand5(p & 31);
			case TYPE_USHORT_1555_ARGB:
				return ((p & 0x8000) != 0 ? 0xff000000 : 0) | expand5(p >> 10 & 31) << 16 |
				        expand5(p >> 5 & 31) << 8 | expand5(p & 31);
			case TYPE_USHORT_565_RGB: {
				int gg = p >> 5 & 63;
				return 0xff000000 | expand5(p >> 11 & 31) << 16 | (gg << 2 | gg >> 4) << 8 |
				        expand5(p & 31);
			}
			case TYPE_INT_888_RGB:
				return 0xff000000 | p;
			case TYPE_INT_8888_ARGB:
				return p;
			case TYPE_BYTE_8_GRAY: {
				int v = p & 255;
				return 0xff000000 | v << 16 | v << 8 | v;
			}
			case TYPE_BYTE_332_RGB: {
				int r = p >> 5 & 7, gg = p >> 2 & 7, b = p & 3;
				return 0xff000000 | (r * 255 / 7) << 16 | (gg * 255 / 7) << 8 | b * 85;
			}
			default:
				throw new IllegalArgumentException("format " + format);
		}
	}

	public static int fromArgb(int c, int format) {
		int a = c >>> 24, r = c >> 16 & 255, gg = c >> 8 & 255, b = c & 255;
		switch (format) {
			case TYPE_USHORT_4444_ARGB:
				return (a >> 4) << 12 | (r >> 4) << 8 | (gg >> 4) << 4 | b >> 4;
			case TYPE_USHORT_444_RGB:
				return (r >> 4) << 8 | (gg >> 4) << 4 | b >> 4;
			case TYPE_USHORT_555_RGB:
				return (r >> 3) << 10 | (gg >> 3) << 5 | b >> 3;
			case TYPE_USHORT_1555_ARGB:
				return (a >= 128 ? 0x8000 : 0) | (r >> 3) << 10 | (gg >> 3) << 5 | b >> 3;
			case TYPE_USHORT_565_RGB:
				return (r >> 3) << 11 | (gg >> 2) << 5 | b >> 3;
			case TYPE_INT_888_RGB:
				return c & 0xffffff;
			case TYPE_INT_8888_ARGB:
				return c;
			case TYPE_BYTE_8_GRAY:
				return (r * 76 + gg * 150 + b * 30) >> 8;
			case TYPE_BYTE_332_RGB:
				return (r >> 5) << 5 | (gg >> 5) << 2 | b >> 6;
			default:
				throw new IllegalArgumentException("format " + format);
		}
	}

	private static boolean shortFormat(int f) {
		return f == TYPE_USHORT_4444_ARGB || f == TYPE_USHORT_444_RGB || f == TYPE_USHORT_555_RGB
		        || f == TYPE_USHORT_1555_ARGB || f == TYPE_USHORT_565_RGB;
	}

	/* Draws width x height ARGB pixels at (x, y) with a manipulation. */
	private void put(int[] argb, boolean alpha, int x, int y, int width, int height,
	        int manipulation) {
		int t = checkedTransform(manipulation);
		if (t == Image.TRANS_NONE) {
			g.drawRGB(argb, 0, width, x, y, width, height, alpha);
			return;
		}
		Image img = Image.createRGBImage(argb, width, height, alpha);
		g.drawRegion(img, 0, 0, width, height, t, x, y, Graphics.TOP | Graphics.LEFT);
	}

	private static void checkArea(int length, int offset, int scanlength, int width, int height) {
		if (width < 0 || height < 0)
			throw new IllegalArgumentException();
		if (width == 0 || height == 0)
			return;
		long last = offset + (long)(height - 1) * scanlength;
		if (offset < 0 || last < 0 || offset > length - width || last > length - width)
			throw new ArrayIndexOutOfBoundsException();
	}

	public void drawPixels(int[] pixels, boolean transparency, int offset, int scanlength, int x,
	        int y, int width, int height, int manipulation, int format) {
		if (pixels == null)
			throw new NullPointerException();
		if (format != TYPE_INT_888_RGB && format != TYPE_INT_8888_ARGB)
			throw new IllegalArgumentException("format " + format);
		checkArea(pixels.length, offset, scanlength, width, height);
		if (width == 0 || height == 0)
			return;
		boolean alpha = transparency && format == TYPE_INT_8888_ARGB;
		if (pixels != g.fw89ReadPixels()) {
			g.fw89DrawPixels(pixels, null, offset, scanlength, width, height,
			        checkedTransform(manipulation), x, y, alpha ? 1 : 0);
			return;
		}
		/* An overlapping draw must take a snapshot before writing. */
		int[] argb = new int[width * height];
		for (int r = 0; r < height; r++) {
			int s = offset + r * scanlength, d = r * width;
			for (int c = 0; c < width; c++)
				argb[d + c] = alpha ? pixels[s + c] : 0xff000000 | pixels[s + c];
		}
		put(argb, alpha, x, y, width, height, manipulation);
	}

	public void drawPixels(short[] pixels, boolean transparency, int offset, int scanlength,
	        int x, int y, int width, int height, int manipulation, int format) {
		if (pixels == null)
			throw new NullPointerException();
		if (!shortFormat(format))
			throw new IllegalArgumentException("format " + format);
		checkArea(pixels.length, offset, scanlength, width, height);
		if (width == 0 || height == 0)
			return;
		if (!transparency) {
			if (format == TYPE_USHORT_4444_ARGB)
				format = TYPE_USHORT_444_RGB;
			else if (format == TYPE_USHORT_1555_ARGB)
				format = TYPE_USHORT_555_RGB;
		}
		g.fw89DrawPixels(null, pixels, offset, scanlength, width, height,
		        checkedTransform(manipulation), x, y, format);
	}

	/* 1-bit grey: a set bit is black; the mask's set bit is opaque. 8-bit grey and 332 RGB have
	   one byte per pixel. */
	public void drawPixels(byte[] pixels, byte[] transparencyMask, int offset, int scanlength,
	        int x, int y, int width, int height, int manipulation, int format) {
		if (pixels == null)
			throw new NullPointerException();
		if (width < 0 || height < 0)
			throw new IllegalArgumentException();
		if (width == 0 || height == 0)
			return;
		int[] argb = new int[width * height];
		boolean alpha = transparencyMask != null;
		for (int r = 0; r < height; r++) {
			for (int c = 0; c < width; c++) {
				int v;
				boolean opaque = true;
				if (format == TYPE_BYTE_1_GRAY || format == TYPE_BYTE_1_GRAY_VERTICAL) {
					/* Rows of bits, the first pixel in the high bit; vertical: a byte is 8 rows of
					   a column, the top one in the low bit. */
					int i, sh;
					if (format == TYPE_BYTE_1_GRAY) {
						int bit = offset * 8 + r * scanlength + c;
						i = bit >> 3;
						sh = 7 - (bit & 7);
					} else {
						i = offset + (r >> 3) * scanlength + c;
						sh = r & 7;
					}
					v = (pixels[i] >> sh & 1) != 0 ? 0xff000000 : 0xffffffff;
					if (alpha)
						opaque = (transparencyMask[i] >> sh & 1) != 0;
				} else if (format == TYPE_BYTE_8_GRAY || format == TYPE_BYTE_332_RGB) {
					int i = offset + r * scanlength + c;
					v = toArgb(pixels[i] & 255, format);
					if (alpha)
						opaque = transparencyMask[i] != 0;
				} else {
					throw new IllegalArgumentException("format " + format);
				}
				argb[r * width + c] = opaque ? v : 0;
			}
		}
		put(argb, alpha, x, y, width, height, manipulation);
	}

	/* The pixels of the target in device coordinates, -1 outside. */
	private int pixel(int x, int y) {
		x += g.getTranslateX();
		y += g.getTranslateY();
		if (x < 0 || y < 0 || x >= g.bw || y >= g.bh)
			throw new IllegalArgumentException("outside");
		return g.fw89ReadPixels()[y * g.fw89Scan() + x];
	}

	public void getPixels(int[] pixels, int offset, int scanlength, int x, int y, int width,
	        int height, int format) {
		if (pixels == null)
			throw new NullPointerException();
		if (format != TYPE_INT_888_RGB && format != TYPE_INT_8888_ARGB)
			throw new IllegalArgumentException("format " + format);
		checkArea(pixels.length, offset, scanlength, width, height);
		for (int r = 0; r < height; r++)
			for (int c = 0; c < width; c++)
				pixels[offset + r * scanlength + c] = fromArgb(pixel(x + c, y + r), format);
	}

	public void getPixels(short[] pixels, int offset, int scanlength, int x, int y, int width,
	        int height, int format) {
		if (pixels == null)
			throw new NullPointerException();
		if (!shortFormat(format))
			throw new IllegalArgumentException("format " + format);
		checkArea(pixels.length, offset, scanlength, width, height);
		for (int r = 0; r < height; r++)
			for (int c = 0; c < width; c++)
				pixels[offset + r * scanlength + c] = (short)fromArgb(pixel(x + c, y + r), format);
	}

	public void getPixels(byte[] pixels, byte[] transparencyMask, int offset, int scanlength,
	        int x, int y, int width, int height, int format) {
		if (pixels == null)
			throw new NullPointerException();
		for (int r = 0; r < height; r++) {
			for (int c = 0; c < width; c++) {
				int p = pixel(x + c, y + r);
				if (format == TYPE_BYTE_1_GRAY) {
					int bit = offset * 8 + r * scanlength + c, i = bit >> 3, m = 0x80 >> (bit & 7);
					boolean dark = fromArgb(p, TYPE_BYTE_8_GRAY) < 128;
					pixels[i] = (byte)(dark ? pixels[i] | m : pixels[i] & ~m);
					if (transparencyMask != null)
						transparencyMask[i] = (byte)((p >>> 24) >= 128 ? transparencyMask[i] | m :
						        transparencyMask[i] & ~m);
				} else if (format == TYPE_BYTE_8_GRAY || format == TYPE_BYTE_332_RGB) {
					int i = offset + r * scanlength + c;
					pixels[i] = (byte)fromArgb(p, format);
					if (transparencyMask != null)
						transparencyMask[i] = (byte)(p >>> 24);
				} else {
					throw new IllegalArgumentException("format " + format);
				}
			}
		}
	}
}
