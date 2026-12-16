/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.DataInputStream;
import java.io.IOException;
import java.io.InputStream;

/*
 * A 1-bit bitmap font resource (tools/java/build_midp.py writes them from FW89's Ark Pixel
 * BDFs): "FNV1", the pixel size, the ascent, the first code point, the glyph count, then per
 * glyph {advance, width, height, x offset, y offset (the bitmap's bottom above the baseline),
 * a spare byte, the offset of the rows in the pool} and the pool: each glyph's rows, the top
 * row first, a byte per 8 pixels, MSB left.
 */
public final class BitmapFont {
	public final int size, ascent, first, count;
	public final byte[] table;
	/* The glyphs' rows (offset() gives where each starts), for the native drawing. */
	public byte[] pool;

	private static int word(byte[] h, int off) {
		return (h[off] & 255) << 24 | (h[off + 1] & 255) << 16 | (h[off + 2] & 255) << 8 |
		        (h[off + 3] & 255);
	}

	private BitmapFont(DataInputStream in) throws IOException {
		/* The bundled fonts are stored JAR entries. Read their five words
		   together, then read directly into the two retained arrays. The
		   resource stream reports exactly how many pool bytes remain. */
		byte[] header = new byte[20];
		in.readFully(header);
		if (word(header, 0) != 0x464e5631)
			throw new IOException("not a font");
		size = word(header, 4);
		ascent = word(header, 8);
		first = word(header, 12);
		count = word(header, 16);
		table = new byte[count * 8];
		in.readFully(table);
		pool = new byte[in.available()];
		in.readFully(pool);
	}

	public static BitmapFont load(String resource) {
		try {
			/* No class literal (javac's class$ needs NoClassDefFoundError.initCause, which CLDC
			   lacks): forName with our own loader finds the jar's resources. */
			InputStream in = Class.forName("fw89.midp.Midp").getResourceAsStream(resource);
			if (in == null)
				return null;
			try {
				return new BitmapFont(new DataInputStream(in));
			} finally {
				in.close();
			}
		} catch (IOException e) {
			return null;
		} catch (ClassNotFoundException e) {
			return null;
		}
	}

	public int descent() {
		return size - ascent;
	}

	/* The glyph of a code point, -1 when the font has none. */
	public int glyph(int cp) {
		int i = cp - first;
		return i >= 0 && i < count ? i : -1;
	}

	public int advance(int g) {
		return table[g * 8] & 255;
	}

	public int width(int g) {
		return table[g * 8 + 1] & 255;
	}

	public int height(int g) {
		return table[g * 8 + 2] & 255;
	}

	public int xoff(int g) {
		return table[g * 8 + 3];
	}

	public int yoff(int g) {
		return table[g * 8 + 4];
	}

	public int offset(int g) {
		return (table[g * 8 + 6] & 255) << 8 | table[g * 8 + 7] & 255;
	}

	public boolean ink(int g, int row, int col) {
		int rowBytes = (width(g) + 7) >> 3;
		return (pool[offset(g) + row * rowBytes + (col >> 3)] & 0x80 >> (col & 7)) != 0;
	}
}
