/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.IOException;
import javax.microedition.lcdui.Image;

/* Baseline JPEG images, decoded by javad (Native.jpegDecode, tjpgd). */
public final class Jpeg {
	private Jpeg() {
	}

	public static boolean is(byte[] d, int off, int len) {
		return len >= 4 && (d[off] & 0xFF) == 0xFF && (d[off + 1] & 0xFF) == 0xD8;
	}

	public static Image decode(byte[] d, int off, int len) throws IOException {
		int[] size = new int[2];
		if (Native.jpegDecode(d, off, len, null, size) != 0)
			throw new IOException("JPEG not decoded");
		int w = size[0], h = size[1];
		int[] px = new int[w * h];
		if (Native.jpegDecode(d, off, len, px, size) != 0)
			throw new IOException("JPEG not decoded");
		return Image.createImage(w, h, px, 0, w);
	}
}
