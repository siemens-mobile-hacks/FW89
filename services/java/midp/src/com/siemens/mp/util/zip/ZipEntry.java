/* SPDX-License-Identifier: MIT */
package com.siemens.mp.util.zip;

/* An entry of a ZipFile. */
public class ZipEntry {
	final String name;
	public static final int STORED = 0, DEFLATED = 8;
	private long size = -1, compressed = -1, crc = -1, time = -1;
	private int method = -1;
	private byte[] extra;
	private String comment;

	public ZipEntry(String name) {
		if (name.length() > 65535)
			throw new IllegalArgumentException();
		this.name = name;
	}

	public void setMethod(int value) {
		if (value != STORED && value != DEFLATED)
			throw new IllegalArgumentException();
		method = value;
	}

	public int getMethod() {
		return method;
	}

	public void setSize(long value) {
		if (value < 0 || value > 0xffffffffL)
			throw new IllegalArgumentException();
		size = value;
	}

	public void setCompressedSize(long value) {
		compressed = value;
	}

	public long getCompressedSize() {
		return compressed;
	}

	public void setCrc(long value) {
		if (value < 0 || value > 0xffffffffL)
			throw new IllegalArgumentException();
		crc = value;
	}

	public long getCrc() {
		return crc;
	}

	public void setTime(long value) {
		time = value;
	}

	public long getTime() {
		return time;
	}

	public void setExtra(byte[] value) {
		if (value != null && value.length > 65535)
			throw new IllegalArgumentException();
		extra = value;
	}

	public byte[] getExtra() {
		return extra;
	}

	public void setComment(String value) {
		if (value != null && value.length() > 65535)
			throw new IllegalArgumentException();
		comment = value;
	}

	public String getComment() {
		return comment;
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
