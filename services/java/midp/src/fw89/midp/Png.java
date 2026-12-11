/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.IOException;

import javax.microedition.lcdui.Image;

/*
 * PNG decoding for Image (doc/java.md): bit depths 1, 2, 4, 8 and 16, every colour type, the
 * transparency chunk, Adam7 interlacing; the zlib stream is inflated here too (CLDC has no
 * java.util.zip). The pixels become ARGB ints, as the screen uses.
 */
public final class Png {
	private Png() {}

	public static Image decode(byte[] d, int off, int len) throws IOException {
		if (Jpeg.is(d, off, len))
			return Jpeg.decode(d, off, len);
		if (len < 8 || u32(d, off) != 0x89504e47 || u32(d, off + 4) != 0x0d0a1a0a)
			throw new IOException("not a PNG");
		int pos = off + 8, end = off + len;
		int w = 0, h = 0, depth = 0, color = 0, interlace = 0;
		int[] palette = null;
		int transColor = -1; /* -1: none; otherwise the RGB (or palette index) that is transparent */
		byte[] alphaTable = null;
		ByteStream idat = new ByteStream();
		boolean iend = false;
		while (pos + 8 <= end && !iend) {
			int length = u32(d, pos);
			int type = u32(d, pos + 4);
			int p = pos + 8;
			if (length < 0 || p + length + 4 > end)
				throw new IOException("bad chunk");
			switch (type) {
				case 0x49484452: /* IHDR */
					w = u32(d, p);
					h = u32(d, p + 4);
					depth = d[p + 8] & 255;
					color = d[p + 9] & 255;
					if ((d[p + 10] & 255) != 0 || (d[p + 11] & 255) != 0)
						throw new IOException("unsupported PNG");
					interlace = d[p + 12] & 255;
					break;
				case 0x504c5445: /* PLTE */
					palette = new int[length / 3];
					for (int i = 0; i < palette.length; i++)
						palette[i] = 0xff000000 | (d[p + i * 3] & 255) << 16 |
						        (d[p + i * 3 + 1] & 255) << 8 | (d[p + i * 3 + 2] & 255);
					break;
				case 0x74524e53: /* tRNS */
					if (color == 3) {
						alphaTable = new byte[length];
						System.arraycopy(d, p, alphaTable, 0, length);
					} else if (color == 0) {
						transColor = gray(((d[p] & 255) << 8) | (d[p + 1] & 255), depth);
					} else if (color == 2) {
						transColor = 0xff000000 | sampleAt(d, p, depth) << 16 |
						        sampleAt(d, p + 2 * (depth / 8), depth) << 8 |
						        sampleAt(d, p + 4 * (depth / 8), depth);
					}
					break;
				case 0x49444154: /* IDAT */
					idat.write(d, p, length);
					break;
				case 0x49454e44: /* IEND */
					iend = true;
					break;
				default:
					break;
			}
			pos = p + length + 4;
		}
		if (w <= 0 || h <= 0 || w > 4096 || h > 4096)
			throw new IOException("bad size");
		int[] px = new int[w * h];
		boolean[] alpha = new boolean[1];
		/* The zlib stream of the IDAT chunks: a 2-byte header, then the deflate blocks and an
		   Adler-32 that is not checked. */
		byte[] zdata = idat.toByteArray();
		if (zdata.length < 6 || (zdata[0] & 0x0f) != 8 || ((zdata[0] << 8) | zdata[1] & 255) % 31 != 0)
			throw new IOException("bad zlib");
		Inflater z = new Inflater(zdata, 2);
		int channels = color == 0 ? 1 : color == 2 ? 3 : color == 3 ? 1 : color == 4 ? 2 : 4;
		if (interlace == 0) {
			scanlines(z, px, w, h, w, 0, 0, 1, 1, depth, color, channels, palette, alphaTable,
			        transColor, alpha);
		} else if (interlace == 1) {
			int[] xs = {0, 4, 0, 2, 0, 1, 0}, ys = {0, 0, 4, 0, 2, 0, 1};
			int[] xd = {8, 8, 4, 4, 2, 2, 1}, yd = {8, 8, 8, 4, 4, 2, 2};
			for (int pass = 0; pass < 7; pass++) {
				int pw = (w - xs[pass] + xd[pass] - 1) / xd[pass];
				int ph = (h - ys[pass] + yd[pass] - 1) / yd[pass];
				if (pw > 0 && ph > 0)
					scanlines(z, px, w, h, pw, xs[pass], ys[pass], xd[pass], yd[pass], depth, color,
					        channels, palette, alphaTable, transColor, alpha);
			}
		} else {
			throw new IOException("bad interlace");
		}
		if (color == 4 || color == 6 || alphaTable != null || transColor >= 0)
			alpha[0] = true;
		Image img = Image.createImage(w, h, px, 0, w);
		if (alpha[0])
			img.alpha = true;
		return img;
	}

	private static int u32(byte[] d, int p) {
		return (d[p] & 255) << 24 | (d[p + 1] & 255) << 16 | (d[p + 2] & 255) << 8 | (d[p + 3] & 255);
	}

	private static int gray(int sample, int depth) {
		if (depth == 16)
			sample >>= 8;
		else if (depth < 8)
			sample = sample * 255 / ((1 << depth) - 1);
		return 0xff000000 | sample << 16 | sample << 8 | sample;
	}

	private static int sampleAt(byte[] d, int p, int depth) {
		int v = d[p] & 255;
		if (depth == 16)
			return v;
		if (depth < 8)
			return v * 255 / ((1 << depth) - 1);
		return v;
	}

	/* One sample of a packed row: depth bits per sample, index i. */
	private static int sample(byte[] row, int i, int depth) {
		if (depth == 8)
			return row[i] & 255;
		if (depth == 16)
			return row[i * 2] & 255;
		int perByte = 8 / depth, mask = (1 << depth) - 1;
		int shift = 8 - depth * ((i % perByte) + 1);
		return (row[i / perByte] >> shift) & mask;
	}

	/* The rows of one pass: count scanlines of rowWidth pixels, placed at (x0 + i*dx, y0 + j*dy). */
	private static void scanlines(Inflater z, int[] px, int w, int h, int rowWidth, int x0, int y0,
	        int dx, int dy, int depth, int color, int channels, int[] palette, byte[] alphaTable,
	        int transColor, boolean[] alpha) throws IOException {
		int bits = rowWidth * channels * depth;
		int rowBytes = (bits + 7) >> 3;
		int bpp = Math.max(1, channels * depth >> 3);
		byte[] prev = new byte[rowBytes], cur = new byte[rowBytes];
		for (int j = 0; (y0 + j * dy) < h; j++) {
			int filter = z.readByte();
			z.readBytes(cur, rowBytes);
			switch (filter) {
				case 1: /* Sub */
					for (int i = bpp; i < rowBytes; i++)
						cur[i] += cur[i - bpp];
					break;
				case 2: /* Up */
					for (int i = 0; i < rowBytes; i++)
						cur[i] += prev[i];
					break;
				case 3: /* Average */
					for (int i = 0; i < rowBytes; i++) {
						int left = i >= bpp ? cur[i - bpp] & 255 : 0;
						cur[i] += (left + (prev[i] & 255)) >> 1;
					}
					break;
				case 4: /* Paeth */
					for (int i = 0; i < rowBytes; i++) {
						int a = i >= bpp ? cur[i - bpp] & 255 : 0, b = prev[i] & 255;
						int c = i >= bpp ? prev[i - bpp] & 255 : 0;
						int pa = Math.abs(b - c), pb = Math.abs(a - c), pc = Math.abs(a + b - 2 * c);
						cur[i] += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
					}
					break;
				default:
					break;
			}
			int y = y0 + j * dy;
			int step = depth == 16 ? 2 : 1;
			for (int i = 0; (x0 + i * dx) < w; i++) {
				int p;
				int s = i * channels;
				if (color == 3) {
					int idx = sample(cur, s, depth);
					int a = alphaTable != null && idx < alphaTable.length ? alphaTable[idx] & 255 : 255;
					p = palette != null && idx < palette.length ? palette[idx] : 0xff000000;
					p = a << 24 | (p & 0xffffff);
					if (a != 255)
						alpha[0] = true;
				} else if (color == 0) {
					p = gray(sample(cur, s, depth), depth);
					if (p == transColor) {
						p = 0;
						alpha[0] = true;
					}
				} else if (color == 2) {
					p = 0xff000000 | sample(cur, s * step, depth) << 16 |
					        sample(cur, (s + 1) * step, depth) << 8 | sample(cur, (s + 2) * step, depth);
					if (p == transColor) {
						p = 0;
						alpha[0] = true;
					}
				} else if (color == 4) {
					int g = gray(sample(cur, s * step, depth), depth) & 0xffffff;
					int a = sample(cur, (s + 1) * step, depth);
					p = a << 24 | g;
					if (a != 255)
						alpha[0] = true;
				} else {
					p = sample(cur, s * step, depth) << 16 | sample(cur, (s + 1) * step, depth) << 8 |
					        sample(cur, (s + 2) * step, depth) | sample(cur, (s + 3) * step, depth) << 24;
					if ((p >>> 24) != 255)
						alpha[0] = true;
				}
				px[y * w + x0 + i * dx] = p;
			}
			byte[] t = prev;
			prev = cur;
			cur = t;
		}
	}

	/* A growing byte array. */
	static final class ByteStream {
		byte[] buf = new byte[4096];
		int size;

		void write(byte[] d, int off, int len) {
			if (size + len > buf.length) {
				byte[] n = new byte[Math.max(buf.length * 2, size + len)];
				System.arraycopy(buf, 0, n, 0, size);
				buf = n;
			}
			System.arraycopy(d, off, buf, size, len);
			size += len;
		}

		byte[] toByteArray() {
			byte[] out = new byte[size];
			System.arraycopy(buf, 0, out, 0, size);
			return out;
		}
	}


}
