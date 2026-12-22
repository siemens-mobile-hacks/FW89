/* SPDX-License-Identifier: MIT */
package javax.microedition.rms;

import java.util.Vector;

import fw89.midp.Native;

/*
 * The files of the suite's record stores (doc/java.md "Record stores"). The file system folds
 * case and refuses some characters; store names differ in case and may hold any character. A name
 * that needs neither is its file's, "name.db". Another is written in small letters, with the
 * characters no file name takes as #xx and the capitals' places as a hexadecimal mask behind a
 * %: "Save/1" is "save#2f1%1.dbe". Older versions called every file "name.db"; tidy() renames
 * those once a run.
 */
final class StoreFiles {
	static final String BACKUP = ".bak", NEW = ".tmp";
	private static final String PLAIN = ".db", CODED = ".dbe";
	private static final String SPECIAL = "\\/:*?\"<>|#%";
	/* The longest path the natives take (midp.c, param_path). */
	private static final int PATH_BYTES = 127;

	private static String tidied; /* the directory tidy() saw to */
	/* The old files it could not rename (a full flash): they stay in use under their names. */
	private static final Vector stuck = new Vector();

	private StoreFiles() {
	}

	private static char lower(char c) {
		if (c >= 'A' && c <= 'Z' || c >= 0xc0 && c <= 0xde && c != 0xd7 || c >= 0x410 && c <= 0x42f)
			return (char)(c + 0x20);
		return c >= 0x400 && c <= 0x40f ? (char)(c + 0x50) : c;
	}

	static String fileName(String name) {
		StringBuffer b = new StringBuffer();
		int capitals = 0;
		boolean plain = true;
		for (int i = 0; i < name.length(); i++) {
			char c = name.charAt(i), l = lower(c);
			if (l != c)
				capitals |= 1 << i;
			/* A leading dot would hide the file from Native.list(). */
			if (c < ' ' || SPECIAL.indexOf(c) >= 0 || c == '.' && i == 0) {
				b.append('#').append(Integer.toHexString(0x100 | c).substring(1));
				plain = false;
			} else {
				b.append(l);
			}
		}
		if (plain && capitals == 0)
			return name + PLAIN;
		if (capitals != 0)
			b.append('%').append(Integer.toHexString(capitals));
		String coded = b.append(CODED).toString();
		return bytes(Native.rmsDir() + coded + BACKUP) > PATH_BYTES ? name + PLAIN : coded;
	}

	private static int bytes(String s) {
		int n = 0;
		for (int i = 0; i < s.length(); i++) {
			char c = s.charAt(i);
			n += c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
		}
		return n;
	}

	/* The store a file is of, or null. */
	static String storeName(String file) {
		if (file.endsWith(PLAIN))
			return file.substring(0, file.length() - PLAIN.length());
		if (!file.endsWith(CODED))
			return null;
		int end = file.length() - CODED.length(), mark = file.lastIndexOf('%');
		StringBuffer b = new StringBuffer();
		try {
			int capitals = mark < 0 ? 0 : (int)Long.parseLong(file.substring(mark + 1, end), 16);
			for (int i = 0; i < (mark < 0 ? end : mark); i++) {
				char c = file.charAt(i);
				if (c == '#') {
					c = (char)Integer.parseInt(file.substring(i + 1, i + 3), 16);
					i += 2;
				}
				if ((capitals & 1 << b.length()) != 0)
					c -= c >= 0x450 && c <= 0x45f ? 0x50 : 0x20;
				b.append(c);
			}
		} catch (RuntimeException e) {
			return null;
		}
		return b.toString();
	}

	private static boolean has(String[] files, String file) {
		for (int i = 0; i < files.length; i++) {
			if (files[i].equals(file))
				return true;
		}
		return false;
	}

	/* Once a run: finishes what a power cut left of a compaction, and gives the files of older
	   versions their names. */
	private static void tidy() {
		String dir = Native.rmsDir();
		if (dir.equals(tidied))
			return;
		tidied = dir;
		stuck.removeAllElements();
		String[] files = Native.list(dir);
		if (files == null)
			return;
		for (int i = 0; i < files.length; i++) {
			String file = files[i];
			if (file.endsWith(NEW)) {
				Native.remove(dir + file);
			} else if (file.endsWith(BACKUP)) {
				/* The store's own file is there once the compacted one was put in place. */
				String store = file.substring(0, file.length() - BACKUP.length());
				if (storeName(store) == null)
					continue;
				if (has(files, store))
					Native.remove(dir + file);
				else if (Native.rename(dir + file, dir + store) == 0)
					adopt(dir, store);
				else if (store.endsWith(PLAIN))
					stuck.addElement(storeName(store));
			} else {
				adopt(dir, file);
			}
		}
	}

	private static void adopt(String dir, String file) {
		if (!file.endsWith(PLAIN))
			return;
		String name = storeName(file), now = fileName(name);
		if (!now.equals(file) && Native.rename(dir + file, dir + now) < 0)
			stuck.addElement(name);
	}

	static String path(String name) throws RecordStoreException {
		tidy();
		String dir = Native.rmsDir();
		for (int i = 0; i < stuck.size(); i++) {
			String old = (String)stuck.elementAt(i);
			if (old.equals(name))
				return dir + name + PLAIN;
			/* The file system would give this store the other one's file. */
			if (old.equalsIgnoreCase(name))
				throw new RecordStoreException("name taken by " + old);
		}
		String file = fileName(name);
		/* Native.list() does not show tidy() a file whose name starts with a dot. */
		if (name.startsWith(".") && Native.exists(dir + file) != 1 &&
		        Native.exists(dir + name + PLAIN) == 1 &&
		        Native.rename(dir + name + PLAIN, dir + file) < 0)
			return dir + name + PLAIN;
		return dir + file;
	}

	static String[] names() {
		tidy();
		String[] files = Native.list(Native.rmsDir());
		Vector names = new Vector();
		for (int i = 0; files != null && i < files.length; i++) {
			String name = storeName(files[i]);
			if (name != null)
				names.addElement(name);
		}
		if (names.isEmpty())
			return null;
		String[] r = new String[names.size()];
		names.copyInto(r);
		return r;
	}
}
