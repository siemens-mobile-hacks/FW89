/* SPDX-License-Identifier: MIT */
package javax.microedition.io;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/*
 * FW89's Generic Connection Framework (doc/java.md): the connections the phone does not
 * have yet end in an IOException; the interfaces are the specification's.
 */
public class Connector {
	public static final int READ = 1;
	public static final int WRITE = 2;
	public static final int READ_WRITE = 3;

	private Connector() {
	}

	public static Connection open(String name) throws IOException {
		return open(name, READ_WRITE, false);
	}

	public static Connection open(String name, int mode) throws IOException {
		return open(name, mode, false);
	}

	public static Connection open(String name, int mode, boolean timeouts) throws IOException {
		if (name == null)
			throw new IllegalArgumentException("no name");
		if (mode != READ && mode != WRITE && mode != READ_WRITE)
			throw new IllegalArgumentException("bad mode");
		int c = name.indexOf(':');
		if (c < 0)
			throw new IllegalArgumentException("no protocol");
		String protocol = name.substring(0, c);
		if (protocol.equals("file") && (mode & WRITE) == 0)
			return new FileConnection(name.substring(c + 1));
		throw new IOException("no " + protocol + " connections yet");
	}

	public static DataInputStream openDataInputStream(String name) throws IOException {
		return new DataInputStream(openInputStream(name));
	}

	public static DataOutputStream openDataOutputStream(String name) throws IOException {
		return new DataOutputStream(openOutputStream(name));
	}

	public static InputStream openInputStream(String name) throws IOException {
		return ((InputConnection)open(name, READ, false)).openInputStream();
	}

	public static OutputStream openOutputStream(String name) throws IOException {
		return ((OutputConnection)open(name, WRITE, false)).openOutputStream();
	}

	/* A file of the phone's flash, read only. */
	static class FileConnection implements ContentConnection {
		String path;
		private int fd = -1;

		FileConnection(String path) {
			this.path = path;
		}

		private void open() throws IOException {
			if (fd >= 0)
				return;
			fd = fw89.midp.Native.open(path, fw89.midp.Native.READ);
			if (fd < 0)
				throw new IOException("open " + path + ": " + -fd);
		}

		public InputStream openInputStream() throws IOException {
			open();
			return new InputStream() {
				public int read() throws IOException {
					byte[] b = new byte[1];
					return read(b, 0, 1) < 0 ? -1 : b[0] & 255;
				}

				public int read(byte[] b, int off, int len) throws IOException {
					int n = fw89.midp.Native.read(fd, b, off, len);
					if (n < 0)
						throw new IOException("read: " + -n);
					return n == 0 && len > 0 ? -1 : n;
				}

				public int available() throws IOException {
					int len = fd >= 0 ? fw89.midp.Native.length(fd) : -1;
					return len < 0 ? 0 : len;
				}

				public void close() throws IOException {
					FileConnection.this.close();
				}
			};
		}

		public DataInputStream openDataInputStream() throws IOException {
			return new DataInputStream(openInputStream());
		}

		public OutputStream openOutputStream() throws IOException {
			throw new IOException("read only");
		}

		public DataOutputStream openDataOutputStream() throws IOException {
			throw new IOException("read only");
		}

		public void close() throws IOException {
			if (fd >= 0) {
				fw89.midp.Native.close(fd);
				fd = -1;
			}
		}

		public String getType() {
			return "application/octet-stream";
		}

		public String getEncoding() {
			return null;
		}

		public long getLength() {
			int len = fd >= 0 ? fw89.midp.Native.length(fd) : -1;
			return len;
		}
	}
}
