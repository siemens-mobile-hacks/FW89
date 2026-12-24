/* SPDX-License-Identifier: MIT */
package fw89.midp;

import javax.microedition.lcdui.Image;

/* Siemens bitmaps as images (com.siemens.mp): 1 bit per pixel (1 black, 0 white) or, with
   transparency, 2 (0 transparent, 1 white, 2 and 3 black); MSB first, rows padded to bytes. */
public final class Bitmaps {
	private Bitmaps() {
	}

	public static Image bw(byte[] bytes, int width, int height, boolean transparent) {
		if (width <= 0 || height <= 0)
			throw new IllegalArgumentException();
		int bits = transparent ? 2 : 1;
		int stride = (width * bits + 7) / 8;
		if (bytes.length < stride * height)
			throw new ArrayIndexOutOfBoundsException();
		Image img = Image.fw89Blank(width, height);
		for (int y = 0; y < height; y++) {
			for (int x = 0; x < width; x++) {
				int i = x * bits;
				int v = bytes[y * stride + (i >> 3)] >> (8 - bits - (i & 7)) & (transparent ? 3 : 1);
				int c;
				if (transparent)
					c = v == 0 ? 0 : v == 1 ? 0xffffffff : 0xff000000;
				else
					c = v != 0 ? 0xff000000 : 0xffffffff;
				img.px[y * width + x] = c;
			}
		}
		img.alpha = transparent;
		return img;
	}

	/* The image scaled to w x h, nearest pixel. */
	public static Image scale(Image src, int sx, int sy, int sw, int sh, int w, int h) {
		if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0 || sx < 0 || sy < 0 || sx + sw > src.w ||
		        sy + sh > src.h)
			throw new IllegalArgumentException();
		Image img = Image.fw89Blank(w, h);
		for (int y = 0; y < h; y++) {
			int row = (sy + y * sh / h) * src.w + sx;
			for (int x = 0; x < w; x++)
				img.px[y * w + x] = src.px[row + x * sw / w];
		}
		img.alpha = src.alpha;
		return img;
	}

	/* A whole file of the phone, or IOException. */
	public static byte[] readFile(String path) throws java.io.IOException {
		int fd = Native.open(path, Native.READ);
		if (fd < 0)
			throw new java.io.IOException("open " + path + ": " + fd);
		try {
			int n = Native.length(fd);
			byte[] b = new byte[n < 0 ? 0 : n];
			int off = 0;
			while (off < b.length) {
				int r = Native.read(fd, b, off, b.length - off);
				if (r <= 0)
					throw new java.io.IOException("read " + path);
				off += r;
			}
			return b;
		} finally {
			Native.close(fd);
		}
	}

	/* The image as a 24-bit BMP file (bottom-up rows, padded to 4 bytes). */
	public static void writeBmp(Image img, String path) throws java.io.IOException {
		int w = img.w, h = img.h, stride = (w * 3 + 3) & ~3;
		byte[] b = new byte[54 + stride * h];
		b[0] = 'B';
		b[1] = 'M';
		le(b, 2, b.length);
		le(b, 10, 54);
		le(b, 14, 40);
		le(b, 18, w);
		le(b, 22, h);
		b[26] = 1;
		b[28] = 24;
		le(b, 34, stride * h);
		for (int y = 0; y < h; y++) {
			int o = 54 + (h - 1 - y) * stride;
			for (int x = 0; x < w; x++, o += 3) {
				int p = img.px[y * w + x];
				b[o] = (byte)p;
				b[o + 1] = (byte)(p >> 8);
				b[o + 2] = (byte)(p >> 16);
			}
		}
		int fd = Native.open(path, Native.WRITE);
		if (fd < 0)
			throw new java.io.IOException("create " + path + ": " + fd);
		int n = Native.write(fd, b, 0, b.length);
		/* A full flash may show only here. */
		if (Native.close(fd) != 0 || n != b.length)
			throw new java.io.IOException("write " + path);
	}

	private static void le(byte[] b, int o, int v) {
		b[o] = (byte)v;
		b[o + 1] = (byte)(v >> 8);
		b[o + 2] = (byte)(v >> 16);
		b[o + 3] = (byte)(v >> 24);
	}
}
