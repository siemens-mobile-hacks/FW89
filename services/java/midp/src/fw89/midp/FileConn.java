/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Enumeration;
import java.util.Vector;

import javax.microedition.io.Connector;
import javax.microedition.io.file.ConnectionClosedException;
import javax.microedition.io.file.IllegalModeException;

/*
 * JSR-75's file connection on FW89's files (doc/java-siemens-api.md), also the Siemens API's
 * com.siemens.mp.io.file.FileConnection. URLs are "file:///<root><path>", the roots those of
 * the stock phones: "0:/" is /data, "4:/" the card (/card). The natives refuse and don't list
 * FW89's own folder on either (path_rule.h). setHidden, setReadable and setWritable change nothing.
 */
public class FileConn implements com.siemens.mp.io.file.FileConnection {
	private static final String[] ROOTS = {"0:/", "4:/"};
	private static final String[] DIRS = {"/data", "/card"};

	private final int mode;
	private String root, path; /* "0:/", "Games/x.jar" (a directory ends in "/") */
	private boolean open = true;

	/* name: what follows "file:", "///0:/Games/x.jar". */
	public FileConn(String name, int mode) throws IOException {
		if (!name.startsWith("///"))
			throw new IllegalArgumentException("not file:///: " + name);
		String rest = name.substring(3);
		for (int i = 0; i < ROOTS.length; i++) {
			if (rest.startsWith(ROOTS[i])) {
				root = ROOTS[i];
				path = rest.substring(root.length());
			}
		}
		if (root == null)
			throw new javax.microedition.io.ConnectionNotFoundException("no root: " + name);
		this.mode = mode;
	}

	/* The roots there are now: the card's only with a card in. */
	public static Vector roots() {
		Vector v = new Vector();
		for (int i = 0; i < ROOTS.length; i++) {
			long[] st = new long[3];
			if (Native.stat(dir(i), st) == 0 && (st[2] & Native.STAT_DIR) != 0 && Native.list(dir(i)) != null)
				v.addElement(ROOTS[i]);
		}
		return v;
	}

	/* Makes the directory and those above it that are missing. */
	public static void mkdirs(String path) {
		for (int i = path.indexOf('/', 1); i >= 0; i = path.indexOf('/', i + 1))
			Native.mkdir(path.substring(0, i));
		Native.mkdir(path);
	}

	/* The phone's directory of a root (System property fw89.rootN on the host). */
	private static String dir(int i) {
		String p = System.getProperty("fw89.root" + i);
		return p != null ? p : DIRS[i];
	}

	/* A Siemens path ("0:/x", "0:\x", "file:///4:/x") as the phone's, or null. */
	public static String hostPath(String name) {
		if (name.startsWith("file:///"))
			name = name.substring(8);
		name = name.replace('\\', '/');
		for (int i = 0; i < ROOTS.length; i++) {
			if (name.startsWith(ROOTS[i]))
				return dir(i) + "/" + name.substring(ROOTS[i].length());
		}
		return null;
	}

	private String host() {
		String p = hostPath(root + path);
		return p.endsWith("/") && p.length() > 1 ? p.substring(0, p.length() - 1) : p;
	}

	private void checkOpen() {
		if (!open)
			throw new ConnectionClosedException();
	}

	private void need(int bit) {
		checkOpen();
		if ((mode & bit) == 0)
			throw new IllegalModeException();
	}

	private long[] stat() {
		long[] st = new long[3];
		return Native.stat(host(), st) == 0 ? st : null;
	}

	public boolean isOpen() {
		return open;
	}

	public void close() {
		open = false;
	}

	public InputStream openInputStream() throws IOException {
		need(Connector.READ);
		long[] st = stat();
		if (st == null || (st[2] & Native.STAT_DIR) != 0)
			throw new IOException("not a file: " + getURL());
		int fd = Native.open(host(), Native.READ);
		if (fd < 0)
			throw new IOException("open " + fd);
		return new In(fd);
	}

	public DataInputStream openDataInputStream() throws IOException {
		return new DataInputStream(openInputStream());
	}

	public OutputStream openOutputStream() throws IOException {
		return openOutputStream(0);
	}

	public DataOutputStream openDataOutputStream() throws IOException {
		return new DataOutputStream(openOutputStream());
	}

	public OutputStream openOutputStream(long byteOffset) throws IOException {
		need(Connector.WRITE);
		if (byteOffset < 0)
			throw new IllegalArgumentException();
		long[] st = stat();
		if (st == null || (st[2] & Native.STAT_DIR) != 0)
			throw new IOException("not a file: " + getURL());
		int fd = Native.open(host(), Native.READ_WRITE);
		if (fd < 0)
			throw new IOException("open " + fd);
		Native.seek(fd, Math.min(byteOffset, st[0]));
		return new Out(fd);
	}

	public long totalSize() {
		checkOpen();
		long n = Native.space(dir(root.equals(ROOTS[0]) ? 0 : 1), false);
		return n < 0 ? -1 : n;
	}

	public long availableSize() {
		checkOpen();
		long n = Native.space(dir(root.equals(ROOTS[0]) ? 0 : 1), true);
		return n < 0 ? -1 : n;
	}

	public long usedSize() {
		long t = totalSize(), a = availableSize();
		return t < 0 || a < 0 ? -1 : t - a;
	}

	public long directorySize(boolean includeSubDirs) throws IOException {
		need(Connector.READ);
		if (!isDirectory())
			throw new IOException("not a directory");
		return size(host(), includeSubDirs);
	}

	private static long size(String dir, boolean deep) {
		String[] names = Native.list(dir);
		long sum = 0;
		long[] st = new long[3];
		for (int i = 0; names != null && i < names.length; i++) {
			String p = dir + "/" + names[i];
			if (Native.stat(p, st) != 0)
				continue;
			if ((st[2] & Native.STAT_DIR) == 0)
				sum += st[0];
			else if (deep)
				sum += size(p, true);
		}
		return sum;
	}

	public long fileSize() throws IOException {
		need(Connector.READ);
		long[] st = stat();
		if (st != null && (st[2] & Native.STAT_DIR) != 0)
			throw new IOException("a directory");
		return st == null ? -1 : st[0];
	}

	public boolean canRead() {
		checkOpen();
		return stat() != null;
	}

	public boolean canWrite() {
		checkOpen();
		long[] st = stat();
		return st != null && (st[2] & Native.STAT_WRITABLE) != 0;
	}

	public boolean isHidden() {
		checkOpen();
		return false;
	}

	public void setReadable(boolean readable) throws IOException {
		need(Connector.WRITE);
	}

	public void setWritable(boolean writable) throws IOException {
		need(Connector.WRITE);
	}

	public void setHidden(boolean hidden) throws IOException {
		need(Connector.WRITE);
	}

	public Enumeration list() throws IOException {
		return list("*", false);
	}

	public Enumeration list(String filter, boolean includeHidden) throws IOException {
		need(Connector.READ);
		/* DOS's way to ask for everything, as the file managers for these phones do. */
		if (filter.equals("*.*"))
			filter = "*";
		String[] names = isDirectory() ? Native.list(host()) : null;
		if (names == null)
			throw new IOException("not a directory: " + getURL());
		Vector v = new Vector();
		long[] st = new long[3];
		for (int i = 0; i < names.length; i++) {
			if (!matches(filter, 0, names[i], 0))
				continue;
			boolean d = Native.stat(host() + "/" + names[i], st) == 0 && (st[2] & Native.STAT_DIR) != 0;
			v.addElement(d ? names[i] + "/" : names[i]);
		}
		return v.elements();
	}

	/* "*" matches any run of characters, the rest itself (case ignored, as FAT names). */
	static boolean matches(String f, int fi, String s, int si) {
		if (fi == f.length())
			return si == s.length();
		if (f.charAt(fi) == '*') {
			for (int k = si; k <= s.length(); k++) {
				if (matches(f, fi + 1, s, k))
					return true;
			}
			return false;
		}
		return si < s.length() && Character.toLowerCase(f.charAt(fi)) == Character.toLowerCase(s.charAt(si)) &&
		        matches(f, fi + 1, s, si + 1);
	}

	public void create() throws IOException {
		need(Connector.WRITE);
		if (path.endsWith("/") || stat() != null)
			throw new IOException("exists or is a directory: " + getURL());
		int fd = Native.open(host(), Native.WRITE);
		if (fd < 0)
			throw new IOException("create " + fd);
		Native.close(fd);
	}

	public void mkdir() throws IOException {
		need(Connector.WRITE);
		if (stat() != null)
			throw new IOException("exists: " + getURL());
		int r = Native.mkdir(host());
		if (r < 0)
			throw new IOException("mkdir " + r);
	}

	public boolean exists() {
		checkOpen();
		return stat() != null;
	}

	public boolean isDirectory() {
		checkOpen();
		long[] st = stat();
		return st != null && (st[2] & Native.STAT_DIR) != 0;
	}

	public void delete() throws IOException {
		need(Connector.WRITE);
		int r = Native.remove(host());
		if (r < 0)
			throw new IOException("delete " + r);
	}

	public void rename(String newName) throws IOException {
		need(Connector.WRITE);
		if (newName == null)
			throw new NullPointerException();
		if (newName.indexOf('/') >= 0 && newName.indexOf('/') != newName.length() - 1)
			throw new IllegalArgumentException(newName);
		String dir = parent(path);
		String to = dir + newName;
		String target = hostPath(root + to);
		if (target.endsWith("/"))
			target = target.substring(0, target.length() - 1);
		int r = Native.rename(host(), target);
		if (r < 0)
			throw new IOException("rename " + r);
		path = to.endsWith("/") || !path.endsWith("/") ? to : to + "/";
	}

	/* "a/b/c" or "a/b/c/": "a/b/". */
	private static String parent(String p) {
		int end = p.endsWith("/") ? p.length() - 1 : p.length();
		int i = p.lastIndexOf('/', end - 1);
		return i < 0 ? "" : p.substring(0, i + 1);
	}

	public void truncate(long byteOffset) throws IOException {
		need(Connector.WRITE);
		if (byteOffset < 0)
			throw new IllegalArgumentException();
		long[] st = stat();
		if (st == null || (st[2] & Native.STAT_DIR) != 0)
			throw new IOException("not a file: " + getURL());
		if (byteOffset >= st[0])
			return;
		int fd = Native.open(host(), Native.READ_WRITE);
		if (fd < 0)
			throw new IOException("open " + fd);
		int r = Native.truncate(fd, byteOffset);
		Native.close(fd);
		if (r < 0)
			throw new IOException("truncate " + r);
	}

	public void setFileConnection(String fileName) throws IOException {
		checkOpen();
		if (fileName == null)
			throw new NullPointerException();
		if (!isDirectory())
			throw new IOException("not a directory: " + getURL());
		if (fileName.equals("..")) {
			if (path.length() == 0)
				throw new IOException("at the root");
			path = parent(path);
			return;
		}
		String p = path + fileName;
		long[] st = new long[3];
		String h = hostPath(root + p);
		if (h.endsWith("/"))
			h = h.substring(0, h.length() - 1);
		if (Native.stat(h, st) != 0)
			throw new IllegalArgumentException("no " + fileName);
		path = (st[2] & Native.STAT_DIR) != 0 && !p.endsWith("/") ? p + "/" : p;
	}

	/* A directory's name ends in a slash (JSR-75), however it was opened. */
	public String getName() {
		String name = path.substring(parent(path).length());
		long[] st = name.length() == 0 || name.endsWith("/") ? null : stat();
		return st != null && (st[2] & Native.STAT_DIR) != 0 ? name + "/" : name;
	}

	public String getPath() {
		return "/" + root + parent(path);
	}

	public String getURL() {
		return "file:///" + root + path;
	}

	public long lastModified() {
		checkOpen();
		long[] st = stat();
		return st == null ? 0 : st[1];
	}

	static final class In extends InputStream {
		private int fd;
		private final byte[] one = new byte[1];

		In(int fd) {
			this.fd = fd;
		}

		public int read() throws IOException {
			return read(one, 0, 1) == 1 ? one[0] & 255 : -1;
		}

		public int read(byte[] b, int off, int len) throws IOException {
			if (fd < 0)
				throw new IOException("closed");
			if (len == 0)
				return 0;
			int n = Native.read(fd, b, off, len);
			if (n < 0)
				throw new IOException("read " + n);
			return n == 0 ? -1 : n;
		}

		public void close() {
			if (fd >= 0)
				Native.close(fd);
			fd = -1;
		}
	}

	static final class Out extends OutputStream {
		private int fd;

		Out(int fd) {
			this.fd = fd;
		}

		public void write(int b) throws IOException {
			write(new byte[] {(byte)b}, 0, 1);
		}

		public void write(byte[] b, int off, int len) throws IOException {
			if (fd < 0)
				throw new IOException("closed");
			while (len > 0) {
				int n = Native.write(fd, b, off, len);
				if (n <= 0)
					throw new IOException("write " + n);
				off += n;
				len -= n;
			}
		}

		/* A full flash may show only here. */
		public void close() throws IOException {
			int r = fd < 0 ? 0 : Native.close(fd);
			fd = -1;
			if (r < 0)
				throw new IOException("close " + r);
		}
	}
}
