/* SPDX-License-Identifier: MIT */
package com.siemens.mp.io;

import java.io.IOException;

import fw89.midp.FileConn;
import fw89.midp.Native;

/*
 * The Siemens API's files (doc/java-siemens-api.md). A plain name is in the suite's own storage
 * directory (FW89: "files" in its record stores' directory); "a:/x" is the phone's file system
 * (/data), as are "0:/x" and "4:/x" (the card) of the later phones. open creates a missing file.
 * Calls return what the natives return: a descriptor or a count, else IOException.
 */
public class File {
	public static final int INSIDE_STORAGE_PATH = 1;
	public static final int OUTSIDE_STORAGE_PATH = 0;
	public static final String STORAGE_DRIVE = "a:";

	public File() {
	}

	public static String buildPath(String fileName) {
		String n = fileName.replace('\\', '/');
		if (n.startsWith("a:/") || n.startsWith("A:/"))
			n = "0:/" + n.substring(3);
		String p = FileConn.hostPath(n);
		if (p != null)
			return p;
		if (n.indexOf(':') >= 0 || n.indexOf("..") >= 0)
			throw new IllegalArgumentException(fileName);
		String dir = Native.rmsDir() + "files";
		FileConn.mkdirs(dir);
		return dir + "/" + n;
	}

	public static int checkFileName(String fileName) {
		String n = fileName.replace('\\', '/');
		return n.indexOf(':') >= 0 ? OUTSIDE_STORAGE_PATH : INSIDE_STORAGE_PATH;
	}

	/* The descriptors open() gave out. The natives also take those of FW89's own classes, such as
	   the record stores' files, which are none of a program's here. */
	private static final int[] opened = new int[32];
	private static int count;

	private static synchronized int add(String path) throws IOException {
		if (count == opened.length)
			throw new IOException("too many open files");
		int fd = check(Native.open(path, Native.READ_WRITE));
		opened[count++] = fd;
		return fd;
	}

	private static synchronized void remove(int fd) throws IOException {
		int i = find(fd);
		opened[i] = opened[--count];
	}

	private static synchronized int find(int fd) throws IOException {
		for (int i = 0; i < count; i++) {
			if (opened[i] == fd)
				return i;
		}
		throw new IOException("not open: " + fd);
	}

	private static int check(int r) throws IOException {
		if (r < 0)
			throw new IOException("error " + r);
		return r;
	}

	public static int debugWrite(String fileName, String infoString) {
		try {
			int fd = check(Native.open(buildPath(fileName), Native.READ_WRITE));
			Native.seek(fd, Native.length(fd));
			byte[] b = infoString.getBytes();
			Native.write(fd, b, 0, b.length);
			Native.close(fd);
			return b.length;
		} catch (IOException e) {
			return -1;
		}
	}

	public int open(String fileName) throws IOException {
		return add(buildPath(fileName));
	}

	public static int exists(String fileName) {
		return Native.exists(buildPath(fileName)) == 1 ? 1 : -1;
	}

	public int seek(int fileDescriptor, int seekpos) throws IOException {
		find(fileDescriptor);
		check(Native.seek(fileDescriptor, seekpos));
		return seekpos;
	}

	public int length(int fileDescriptor) throws IOException {
		find(fileDescriptor);
		return check(Native.length(fileDescriptor));
	}

	public int close(int fileDescriptor) throws IOException {
		remove(fileDescriptor);
		return check(Native.close(fileDescriptor));
	}

	public int write(int fileDescriptor, byte[] buf, int offset, int numBytes) throws IOException {
		find(fileDescriptor);
		return check(Native.write(fileDescriptor, buf, offset, numBytes));
	}

	public int read(int fileDescriptor, byte[] buf, int offset, int numBytes) throws IOException {
		find(fileDescriptor);
		int n = check(Native.read(fileDescriptor, buf, offset, numBytes));
		return n == 0 && numBytes > 0 ? -1 : n;
	}

	public static int delete(String fileName) throws IOException {
		check(Native.remove(buildPath(fileName)));
		return 1;
	}

	public static int spaceAvailable() throws IOException {
		long n = Native.space("/data", true);
		check((int)Math.max(n, -1));
		return (int)Math.min(n, Integer.MAX_VALUE);
	}

	public static int rename(String source, String dest) throws IOException {
		check(Native.rename(buildPath(source), buildPath(dest)));
		return 1;
	}

	/* What a failed copy wrote is removed. */
	public static int copy(String source, String dest) throws IOException {
		String from = buildPath(source), to = buildPath(dest);
		int in = check(Native.open(from, Native.READ));
		try {
			/* Opening it for writing would empty the source; the file systems fold case. */
			if (from.equalsIgnoreCase(to))
				return 1;
			int out = check(Native.open(to, Native.WRITE));
			boolean done = false;
			try {
				byte[] b = new byte[1024];
				int n;
				while ((n = check(Native.read(in, b, 0, b.length))) > 0) {
					for (int off = 0, k; off < n; off += k) {
						k = check(Native.write(out, b, off, n - off));
						if (k == 0)
							throw new IOException("short write");
					}
				}
				done = true;
			} finally {
				int r = Native.close(out);
				if (!done || r < 0)
					Native.remove(to);
				if (done)
					check(r);
			}
		} finally {
			Native.close(in);
		}
		return 1;
	}

	public static boolean isDirectory(String pathName) throws IOException {
		long[] st = new long[3];
		return Native.stat(buildPath(pathName), st) == 0 && (st[2] & Native.STAT_DIR) != 0;
	}

	public static String[] list(String pathName) throws IOException {
		String[] names = Native.list(buildPath(pathName));
		if (names == null)
			throw new IOException("not a directory: " + pathName);
		return names;
	}

	public static void truncate(int fileDescriptor, int size) throws IOException {
		find(fileDescriptor);
		check(Native.truncate(fileDescriptor, size));
	}
}
