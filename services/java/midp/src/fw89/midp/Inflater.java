/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.IOException;

/* RFC 1951: the bits of the stream, LSB first. The output waits in a window: the bytes
   before winPos are the history the back-references read, those up to winLen are not
   read yet. */
final class Inflater {
	byte[] d;
	int pos, bitBuf, bitCnt;
	boolean done;
	byte[] win = new byte[65536];
	int winPos, winLen;

	Inflater(byte[] d) {
		this(d, 0);
	}

	Inflater(byte[] d, int start) {
		this.d = d;
		pos = start;
	}

	int bits(int n) throws IOException {
		while (bitCnt < n) {
			if (pos >= d.length)
			throw new IOException("inflate: end of stream");
			bitBuf |= (d[pos++] & 255) << bitCnt;
			bitCnt += 8;
		}
		int v = bitBuf & ((1 << n) - 1);
		bitBuf >>>= n;
		bitCnt -= n;
		return v;
	}

	int readByte() throws IOException {
		if (winPos == winLen)
		ensure();
		return win[winPos++] & 255;
	}

	void readBytes(byte[] out, int len) throws IOException {
		int got = 0;
		while (got < len) {
			if (winPos == winLen)
			ensure();
			int n = Math.min(len - got, winLen - winPos);
			System.arraycopy(win, winPos, out, got, n);
			winPos += n;
			got += n;
		}
	}

	void ensure() throws IOException {
		while (winPos == winLen) {
			if (done)
			throw new IOException("inflate: end of stream");
			block();
		}
	}

	void room(int n) {
		if (winLen + n <= win.length)
		return;
		/* Keep the newest 32 KiB of history; back-references reach that far. */
		int keep = Math.min(winPos, 32768);
		System.arraycopy(win, winPos - keep, win, 0, winLen - (winPos - keep));
		winLen -= winPos - keep;
		winPos = keep;
		if (winLen + n > win.length) {
			byte[] bigger = new byte[win.length * 2];
			System.arraycopy(win, 0, bigger, 0, winLen);
			win = bigger;
		}
	}

	void output(byte[] src, int off, int len) {
		room(len);
		System.arraycopy(src, off, win, winLen, len);
		winLen += len;
	}

	void block() throws IOException {
	int bfinal = bits(1), btype = bits(2);
	if (btype == 0) {
		/* A stored block starts at the next byte boundary: whole bytes still in the bit
		buffer were not consumed. */
		pos -= bitCnt / 8;
		bitBuf = 0;
		bitCnt = 0;
		if (pos + 4 > d.length)
		throw new IOException("inflate: stored");
		int len = d[pos] & 255 | (d[pos + 1] & 255) << 8;
		pos += 4;
		if (pos + len > d.length)
		throw new IOException("inflate: stored");
		output(d, pos, len);
		pos += len;
		} else if (btype == 1 || btype == 2) {
		int[] litLen, distLen;
		if (btype == 1) {
			litLen = new int[288];
			distLen = new int[30];
			for (int i = 0; i < 144; i++)
			litLen[i] = 8;
			for (int i = 144; i < 256; i++)
			litLen[i] = 9;
			for (int i = 256; i < 280; i++)
			litLen[i] = 7;
			for (int i = 280; i < 288; i++)
			litLen[i] = 8;
			for (int i = 0; i < 30; i++)
			distLen[i] = 5;
			} else {
			int hlit = bits(5) + 257, hdist = bits(5) + 1, hclen = bits(4) + 4;
			int[] order = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
			int[] codeLen = new int[19];
			for (int i = 0; i < hclen; i++)
			codeLen[order[i]] = bits(3);
			Huffman cl = new Huffman(codeLen);
			int[] lengths = new int[hlit + hdist];
			int i = 0;
			while (i < lengths.length) {
				int sym = cl.decode(this);
				if (sym < 16) {
					lengths[i++] = sym;
					} else if (sym == 16) {
					int prev = i > 0 ? lengths[i - 1] : 0, n = 3 + bits(2);
					while (n-- > 0 && i < lengths.length)
					lengths[i++] = prev;
					} else if (sym == 17) {
					i += 3 + bits(3);
					} else {
					i += 11 + bits(7);
				}
			}
			litLen = new int[hlit];
			distLen = new int[hdist];
			System.arraycopy(lengths, 0, litLen, 0, hlit);
			System.arraycopy(lengths, hlit, distLen, 0, hdist);
		}
		Huffman lit = new Huffman(litLen), dist = new Huffman(distLen);
		for (;;) {
			int sym = lit.decode(this);
			if (sym == 256)
			break;
			if (sym < 256) {
				room(1);
				win[winLen++] = (byte)sym;
				continue;
			}
			sym -= 257;
			if (sym >= LENGTH_BASE.length)
				throw new IOException("inflate: reserved length");
			int length = LENGTH_BASE[sym] + bits(LENGTH_EXTRA[sym]);
			int ds = dist.decode(this);
			if (ds >= 30)
			throw new IOException("inflate: distance");
			int distance = DIST_BASE[ds] + bits(DIST_EXTRA[ds]);
			if (distance > winLen)
			throw new IOException("inflate: distance too far");
			room(length);
			for (int i = 0; i < length; i++) {
				win[winLen] = win[winLen - distance];
				winLen++;
			}
		}
		} else {
		throw new IOException("inflate: block type");
	}
	if (bfinal != 0)
	done = true;
	}

	static final int[] LENGTH_BASE = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23,
		27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
	static final int[] LENGTH_EXTRA = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
		3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
	static final int[] DIST_BASE = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97,
		129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289,
		16385, 24577};
	static final int[] DIST_EXTRA = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7,
		7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
	/* A canonical Huffman code: the symbols by length, decoded bit by bit. */
	static final class Huffman {
		private short[] count = new short[16];
		private short[] symbol;

		Huffman(int[] lengths) throws IOException {
			symbol = new short[lengths.length];
			for (int i = 0; i < lengths.length; i++)
				count[lengths[i]]++;
			count[0] = 0;
			short[] offs = new short[16];
			for (int i = 1; i < 16; i++)
				offs[i] = (short)(offs[i - 1] + count[i - 1]);
			for (int i = 0; i < lengths.length; i++)
				if (lengths[i] != 0)
					symbol[offs[lengths[i]]++] = (short)i;
		}

		int decode(Inflater z) throws IOException {
			int code = 0, first = 0, index = 0;
			for (int len = 1; len < 16; len++) {
				code |= z.bits(1);
				int c = count[len];
				if (code - first < c)
					return symbol[index + (code - first)];
				index += c;
				first += c;
				first <<= 1;
				code <<= 1;
			}
			throw new IOException("inflate: code");
		}
	}
}
