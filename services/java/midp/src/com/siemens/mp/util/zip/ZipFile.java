/* SPDX-License-Identifier: MIT */
package com.siemens.mp.util.zip;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Enumeration;
import java.util.Vector;

import fw89.midp.FileConn;
import fw89.midp.Jar;

/* The Siemens API's zip reader, on FW89's jar reader (stored and deflated entries). The file is
   named as on the stock phones ("0:/x.zip", or "file:///0:/x.zip"); the whole file is read. */
public class ZipFile {
	private Jar jar;
	private final String name;

	public ZipFile(String name) throws IOException {
		this.name = name;
		String p = name.startsWith("/") ? name : FileConn.hostPath(name);
		if (p == null)
			throw new ZipException("no such root: " + name);
		try {
			jar = new Jar(p, name);
		} catch (IOException e) {
			throw new ZipException(e.getMessage());
		}
	}

	private Jar jar() throws IOException {
		if (jar == null)
			throw new IllegalStateException("closed");
		return jar;
	}

	private static ZipEntry entry(Jar jar, int i) {
		ZipEntry entry = new ZipEntry(jar.name(i));
		entry.setSize(jar.entrySize(i) & 0xffffffffL);
		entry.setCompressedSize(jar.compressedSize(i) & 0xffffffffL);
		entry.setCrc(jar.entryCrc(i));
		int method = jar.entryMethod(i);
		if (method == ZipEntry.STORED || method == ZipEntry.DEFLATED)
			entry.setMethod(method);
		return entry;
	}

	public Enumeration entries() throws IOException {
		Jar j = jar();
		Vector v = new Vector();
		for (int i = 0; i < j.size(); i++)
			v.addElement(entry(j, i));
		return v.elements();
	}

	public ZipEntry getEntry(String name) throws IOException {
		Jar j = jar();
		for (int i = 0; i < j.size(); i++) {
			if (j.name(i).equals(name))
				return entry(j, i);
		}
		return null;
	}

	public InputStream getInputStream(ZipEntry entry) throws IOException {
		return new ByteArrayInputStream(jar().read(entry.name));
	}

	public String getName() {
		return name;
	}

	public int size() throws IOException {
		return jar().size();
	}

	public void close() {
		jar = null;
	}
}
