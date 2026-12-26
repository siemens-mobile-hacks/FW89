/* SPDX-License-Identifier: MIT */
/* A compile-time stub (tools/java/build_midlets.py). */
package com.siemens.mp.io;

import java.io.IOException;

public class File {
	public static int exists(String fileName) {
		return 0;
	}
	public static int delete(String fileName) throws IOException {
		return 0;
	}
	public int open(String fileName) throws IOException {
		return 0;
	}
	public int write(int fd, byte[] buf, int offset, int numBytes) throws IOException {
		return 0;
	}
	public int close(int fd) throws IOException {
		return 0;
	}
}
