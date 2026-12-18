/* SPDX-License-Identifier: MIT */
package fw89.midp;

/*
 * UTF-8 bytes as a String, for the manifest and the jar's names. CLDC's String would look the
 * reader up as a class of com.sun.cldc.i18n.j2me (the ROM has ISO8859_1, UTF8 and UTF_8 readers
 * and writers) and decode through its stream; this decodes the bytes in place. What is
 * malformed becomes U+FFFD, as a reader would give it.
 */
final class Utf8 {
	private Utf8() {
	}

	static String decode(byte[] b) {
		return decode(b, 0, b.length);
	}

	static String decode(byte[] b, int off, int len) {
		char[] out = new char[len];
		int n = 0;
		int end = off + len;
		for (int i = off; i < end;) {
			int c = b[i++] & 0xff;
			if (c < 0x80) {
				out[n++] = (char)c;
				continue;
			}
			int need, cp;
			if ((c & 0xe0) == 0xc0) {
				need = 1;
				cp = c & 0x1f;
			} else if ((c & 0xf0) == 0xe0) {
				need = 2;
				cp = c & 0x0f;
			} else if ((c & 0xf8) == 0xf0) {
				need = 3;
				cp = c & 0x07;
			} else {
				out[n++] = '\ufffd';
				continue;
			}
			boolean bad = false;
			for (int k = 0; k < need; k++) {
				if (i == end || (b[i] & 0xc0) != 0x80) {
					bad = true;
					break;
				}
				cp = cp << 6 | b[i++] & 0x3f;
			}
			if (bad)
				out[n++] = '\ufffd';
			else if (cp < 0x10000)
				out[n++] = (char)cp;
			else {
				out[n++] = (char)(0xd800 + (cp - 0x10000 >> 10));
				out[n++] = (char)(0xdc00 + (cp & 0x3ff));
			}
		}
		return new String(out, 0, n);
	}
}
