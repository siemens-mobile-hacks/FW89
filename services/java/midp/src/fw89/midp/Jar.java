/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Vector;

/*
 * A jar's entries read through its central directory (the VM reads the classes itself;
 * this is for the MIDlet launcher and for a suite's resources when a MIDlet asks for a
 * file by name).
 */
public final class Jar {
	String name;
	private byte[] data;
	private Vector names = new Vector(), offsets = new Vector(), sizes = new Vector(),
	        csizes = new Vector(), headers = new Vector();

	public Jar(String path, String name) throws IOException {
		this.name = name;
		data = readFile(path);
		parse();
	}

	public static byte[] readFile(String path) throws IOException {
		int fd = Native.open(path, Native.READ);
		if (fd < 0)
			throw new IOException("open " + path + ": " + -fd);
		try {
			int len = Native.length(fd);
			if (len < 0)
				throw new IOException("length: " + -len);
			byte[] all = new byte[len];
			int got = 0;
			while (got < len) {
				int n = Native.read(fd, all, got, len - got);
				if (n <= 0)
					throw new IOException("short read");
				got += n;
			}
			return all;
		} finally {
			Native.close(fd);
		}
	}

	private int u16(int p) {
		return (data[p] & 255) | (data[p + 1] & 255) << 8;
	}

	private int u32(int p) {
		return u16(p) | u16(p + 2) << 16;
	}

	/* The central directory ends with its end record: found from the end of the file. */
	private void parse() throws IOException {
		int end = -1;
		for (int p = data.length - 22; p >= 0 && p >= data.length - 22 - 65536; p--) {
			if (u32(p) == 0x06054b50) {
				end = p;
				break;
			}
		}
		if (end < 0)
			throw new IOException("no central directory");
		int count = u16(end + 10), off = u32(end + 16);
		for (int i = 0; i < count; i++) {
			if (u32(off) != 0x02014b50)
				throw new IOException("bad directory entry");
			/* Central directory header (the zip specification, 4.3.12): the method at 10,
			   the compressed size at 20, the uncompressed size at 24, the lengths of the
			   name, the extra field and the comment at 28, 30 and 32, the local header's
			   offset at 42. */
			int csize = u32(off + 20), size = u32(off + 24),
			        nameLen = u16(off + 28), extraLen = u16(off + 30),
			        commentLen = u16(off + 32), local = u32(off + 42);
			names.addElement(Utf8.decode(data, off + 46, nameLen));
			headers.addElement(new Integer(off));
			sizes.addElement(new Integer(size));
			csizes.addElement(new Integer(csize));
			offsets.addElement(new Integer(local + 30 + u16(local + 26) + u16(local + 28)));
			off += 46 + nameLen + extraLen + commentLen;
		}
	}

	public int size() {
		return names.size();
	}

	public String name(int i) {
		return (String)names.elementAt(i);
	}

	private int find(String entry) {
		for (int i = 0; i < names.size(); i++) {
			if (entry.equals(names.elementAt(i)))
				return i;
		}
		return -1;
	}

	boolean has(String entry) {
		return find(entry) >= 0;
	}

	/* Keep the directory position instead of caching only its method. */
	public int entryMethod(int i) {
		return u16(((Integer)headers.elementAt(i)).intValue() + 10);
	}

	public long entryCrc(int i) {
		return u32(((Integer)headers.elementAt(i)).intValue() + 16) & 0xffffffffL;
	}

	public int compressedSize(int i) {
		return ((Integer)csizes.elementAt(i)).intValue();
	}

	/* The uncompressed size of entry i (com.siemens.mp.util.zip). */
	public int entrySize(int i) {
		return ((Integer)sizes.elementAt(i)).intValue();
	}

	public byte[] read(String entry) throws IOException {
		int i = find(entry);
		if (i < 0)
			throw new IOException("no " + entry);
		int method = entryMethod(i);
		int size = ((Integer)sizes.elementAt(i)).intValue();
		int off = ((Integer)offsets.elementAt(i)).intValue();
		byte[] out = new byte[size];
		if (method == 0) {
			System.arraycopy(data, off, out, 0, size);
		} else if (method == 8) {
			/* The local header carries its own name and extra field lengths: the data
			   does not start where the central directory's would put it. */
			byte[] c = new byte[((Integer)csizes.elementAt(i)).intValue()];
			System.arraycopy(data, off, c, 0, c.length);
			Inflater z = new Inflater(c);
			z.readBytes(out, size);
		} else {
			throw new IOException("method " + method);
		}
		return out;
	}

	/* The stored or deflated bytes of every entry with the prefix, in directory order. */
	Vector list(String prefix) {
		Vector v = new Vector();
		for (int i = 0; i < names.size(); i++) {
			String n = (String)names.elementAt(i);
			if (n.startsWith(prefix) && !n.endsWith("/"))
				v.addElement(n);
		}
		return v;
	}

	static DataInputStream stream(byte[] b) {
		return new DataInputStream(new ByteArray(b));
	}

	static final class ByteArray extends InputStream {
		byte[] b;
		int pos;

		ByteArray(byte[] b) {
			this.b = b;
		}

		public int read() {
			return pos < b.length ? b[pos++] & 255 : -1;
		}

		public int read(byte[] dst, int off, int len) {
			if (pos >= b.length)
				return -1;
			int n = Math.min(len, b.length - pos);
			System.arraycopy(b, pos, dst, off, n);
			pos += n;
			return n;
		}

		public int available() {
			return b.length - pos;
		}
	}
}
