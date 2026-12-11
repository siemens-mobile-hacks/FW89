/* SPDX-License-Identifier: MIT */
package javax.microedition.io.file;

import java.util.Enumeration;
import java.util.Vector;

import fw89.midp.FileConn;

/* The roots as the stock phones name them: "0:/" the phone's file system (/data), "4:/" the
   memory card (/card) when there is one. Listeners are kept but never called: FW89 tells Java
   nothing of a card going in or out. */
public class FileSystemRegistry {
	private static final Vector listeners = new Vector();

	private FileSystemRegistry() {
	}

	public static boolean addFileSystemListener(FileSystemListener listener) {
		if (listener == null)
			throw new NullPointerException();
		listeners.addElement(listener);
		return true;
	}

	public static boolean removeFileSystemListener(FileSystemListener listener) {
		if (listener == null)
			throw new NullPointerException();
		return listeners.removeElement(listener);
	}

	public static Enumeration listRoots() {
		return FileConn.roots().elements();
	}
}
