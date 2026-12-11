/* SPDX-License-Identifier: MIT */
package com.siemens.mp.io.file;

import java.util.Enumeration;

/* The Siemens API's name for JSR-75's registry. */
public class FileSystemRegistry {
	private FileSystemRegistry() {
	}

	public static Enumeration listRoots() {
		return javax.microedition.io.file.FileSystemRegistry.listRoots();
	}

	public static boolean addFileSystemListener(javax.microedition.io.file.FileSystemListener l) {
		return javax.microedition.io.file.FileSystemRegistry.addFileSystemListener(l);
	}

	public static boolean removeFileSystemListener(javax.microedition.io.file.FileSystemListener l) {
		return javax.microedition.io.file.FileSystemRegistry.removeFileSystemListener(l);
	}
}
