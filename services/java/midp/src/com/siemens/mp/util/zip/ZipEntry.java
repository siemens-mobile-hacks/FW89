/* SPDX-License-Identifier: MIT */
package com.siemens.mp.util.zip;

/* An entry of a ZipFile. */
public class ZipEntry {
	final String name;
	final long size;

	ZipEntry(String name, long size) {
		this.name = name;
		this.size = size;
	}

	public String getName() {
		return name;
	}

	public long getSize() {
		return size;
	}

	public boolean isDirectory() {
		return name.endsWith("/");
	}

	public String toString() {
		return name;
	}
}
