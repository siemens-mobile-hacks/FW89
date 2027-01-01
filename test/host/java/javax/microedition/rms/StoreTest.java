/* SPDX-License-Identifier: MIT */
package javax.microedition.rms;

import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.lang.reflect.Field;
import java.util.Arrays;
import java.util.Vector;

import fw89.midp.Native;

/*
 * The record stores against power cuts and a full flash (the faults of the host's Native), old
 * files, store names, openers and enumerations. Prints "ok" and "FAIL" lines as MidpTest does.
 */
public final class StoreTest {
	private static int failures, dirs;
	private static String tmp, dir;

	private static void check(String name, boolean ok, String detail) {
		System.out.println((ok ? "ok " : "FAIL ") + name + (ok ? "" : ": " + detail));
		if (!ok)
			failures++;
	}

	/* A run of the VM on the files that are there. */
	private static void restart() throws Exception {
		Native.budget = -1;
		Native.powerCut = Native.closeFails = Native.renameFails = false;
		Field open = RecordStore.class.getDeclaredField("OPEN");
		open.setAccessible(true);
		((Vector)open.get(null)).removeAllElements();
		try {
			Field tidied = Class.forName("javax.microedition.rms.StoreFiles").getDeclaredField("tidied");
			tidied.setAccessible(true);
			tidied.set(null, null);
		} catch (ClassNotFoundException e) {
		}
	}

	private static void fresh() throws Exception {
		restart();
		dir = tmp + "/stores/" + dirs++;
		new File(dir).mkdirs();
		System.setProperty("fw89.rms", dir);
	}

	private static byte[] bytes(int seed, int n) {
		byte[] b = new byte[n];
		for (int i = 0; i < n; i++)
			b[i] = (byte)(seed * 31 + i);
		return b;
	}

	private static void file(String name, byte[] data) throws IOException {
		FileOutputStream f = new FileOutputStream(dir + "/" + name);
		f.write(data);
		f.close();
	}

	private static byte[] entries(int nextId, Object[] idsAndData) throws IOException {
		ByteArrayOutputStream b = new ByteArrayOutputStream();
		DataOutputStream out = new DataOutputStream(b);
		out.writeInt(0x52534442);
		out.writeInt(1);
		out.writeInt(nextId);
		for (int i = 0; i < idsAndData.length; i += 2) {
			byte[] data = (byte[])idsAndData[i + 1];
			out.writeInt(((Integer)idsAndData[i]).intValue());
			out.writeInt(data.length);
			out.write(data);
		}
		return b.toByteArray();
	}

	private static Integer n(int i) {
		return new Integer(i);
	}

	/* What the older versions left: record 2 replaced by a longer one (its first entry negated in
	   place), 4 deleted. */
	private static byte[] oldFile() throws IOException {
		return entries(6, new Object[] {n(1), bytes(1, 20), n(-2), bytes(2, 9), n(3), bytes(3, 40),
		        n(-4), bytes(4, 5), n(2), bytes(22, 13), n(5), bytes(5, 1)});
	}

	private static String contents(RecordStore rs) throws Exception {
		int[] ids = rs.getRecordIDs();
		Arrays.sort(ids);
		StringBuffer s = new StringBuffer();
		for (int i = 0; i < ids.length; i++) {
			byte[] d = rs.getRecordSize(ids[i]) == 0 ? new byte[0] : rs.getRecord(ids[i]);
			s.append(ids[i]).append('=').append(d.length).append('/').append(Arrays.toString(d).hashCode())
			        .append(' ');
		}
		return s.append("next ").append(rs.getNextRecordID()).toString();
	}

	private static String reopened() throws Exception {
		restart();
		RecordStore rs = RecordStore.openRecordStore("game", false);
		String s = contents(rs);
		rs.closeRecordStore();
		return s;
	}

	private static final int ADD = 0, SET_SAME = 1, SET_LONGER = 2, SET_SHORTER = 3, DELETE = 4,
	        COMPACT = 5;
	private static final String[] OPS = {"add", "set, same length", "set, longer", "set, shorter",
	        "delete", "close and compact"};

	private static void change(RecordStore rs, int op) throws Exception {
		if (op == ADD)
			rs.addRecord(bytes(60, 30), 0, 30);
		else if (op == SET_SAME)
			rs.setRecord(3, bytes(61, 40), 0, 40);
		else if (op == SET_LONGER)
			rs.setRecord(3, bytes(62, 70), 0, 70);
		else if (op == SET_SHORTER)
			rs.setRecord(3, bytes(63, 7), 0, 7);
		else if (op == DELETE)
			rs.deleteRecord(3);
		else
			rs.closeRecordStore();
	}

	/* The store a change starts from; for COMPACT, with more replaced bytes than live ones. */
	private static RecordStore before(int op) throws Exception {
		fresh();
		file("game.db", oldFile());
		RecordStore rs = RecordStore.openRecordStore("game", false);
		if (op == COMPACT)
			for (int i = 0; i < 4; i++)
				rs.setRecord(3, bytes(70 + i, 41 + i), 0, 41 + i);
		return rs;
	}

	private static void cuts(int op) throws Exception {
		RecordStore rs = before(op);
		String old = contents(rs);
		change(rs, op);
		String changed = op == COMPACT ? old : contents(rs);
		String bad = null;
		int cuts = 0, olds = 0;
		for (boolean cut = true; cut && bad == null; cuts++) {
			rs = before(op);
			Native.powerCut = true;
			Native.budget = cuts;
			try {
				change(rs, op);
				cut = Native.budget == 0;
			} catch (Native.PowerCut e) {
			}
			String got;
			try {
				got = reopened();
				if (got.equals(old))
					olds++;
				if (!got.equals(old) && !got.equals(changed))
					bad = "cut " + cuts + " gave " + got;
				/* The store takes changes afterwards, whatever the cut left behind it. */
				restart();
				rs = RecordStore.openRecordStore("game", false);
				int id = rs.addRecord(bytes(9, 3), 0, 3);
				got = contents(rs);
				if (!reopened().equals(got) || !new File(dir + "/game.db").exists() ||
				        new File(dir).list().length != 1)
					bad = "cut " + cuts + ", then an add: " + got + " but " + reopened() + " in " +
					        Arrays.asList(new File(dir).list());
			} catch (Exception e) {
				bad = "cut " + cuts + ": " + e;
			}
		}
		check("power cut in " + OPS[op], bad == null && cuts > 5 && olds > 0, bad + " cuts " + cuts);
	}

	private static void full(int op) throws Exception {
		RecordStore rs = before(op);
		change(rs, op);
		String changed = op == COMPACT ? null : contents(rs), bad = null;
		for (int room = 0; room < 90 && bad == null; room++) {
			rs = before(op);
			String old = contents(rs);
			Native.budget = room;
			boolean refused = false;
			try {
				change(rs, op);
			} catch (RecordStoreException e) {
				refused = true;
			}
			Native.budget = -1;
			try {
				if (op == COMPACT) {
					if (refused)
						bad = "room " + room + ": the close failed";
				} else {
					if (!contents(rs).equals(refused ? old : changed))
						bad = "room " + room + ": " + contents(rs);
					rs.addRecord(bytes(8, 4), 0, 4);
					old = contents(rs);
					rs.closeRecordStore();
				}
				if (!reopened().equals(old))
					bad = "room " + room + ", reopened: " + reopened();
			} catch (Exception e) {
				bad = "room " + room + ": " + e;
			}
		}
		check("full flash in " + OPS[op], bad == null, bad);
	}

	private static void faults() throws Exception {
		for (int op = ADD; op <= COMPACT; op++) {
			cuts(op);
			full(op);
		}
		/* sieffs may tell of the full flash at the new file's close only. */
		RecordStore rs = before(COMPACT);
		String old = contents(rs);
		Native.closeFails = true;
		try {
			rs.closeRecordStore();
		} catch (RecordStoreException e) {
		}
		check("compaction refused at the close keeps the old file", reopened().equals(old), old);

		rs = before(ADD);
		old = contents(rs);
		boolean threw = false;
		try {
			rs.setRecord(1, new byte[4], 0, 6);
		} catch (ArrayIndexOutOfBoundsException e) {
			threw = true;
		}
		check("a bad range leaves the record", threw && contents(rs).equals(old), "threw " + threw);

		fresh();
		file("game.db", new byte[] {0x52, 0x53, 0x44});
		check("a store cut while it was made is empty", reopened().equals("next 1"), "");
	}

	/* A store kept open and set again and again does not fill the phone. */
	private static void growth() throws Exception {
		fresh();
		RecordStore rs = RecordStore.openRecordStore("game", true);
		int id = rs.addRecord(bytes(1, 1000), 0, 1000);
		int keep = rs.addRecord(bytes(2, 50), 0, 50), version = rs.getVersion();
		for (int i = 0; i < 500; i++)
			rs.setRecord(id, bytes(i, 1000 - (i & 7)), 0, 1000 - (i & 7));
		long length = new File(dir + "/game.db").length();
		check("an open store is compacted", length < 50000 && rs.getSize() == length, "" + length);
		check("compaction keeps the records and the version rising", Arrays.equals(rs.getRecord(keep),
		        bytes(2, 50)) && Arrays.equals(rs.getRecord(id), bytes(499, 997)) &&
		        rs.getVersion() == version + 500, "" + rs.getVersion());
		String now = contents(rs);
		check("the compacted store reopens", reopened().equals(now), now);
	}

	private static void openers() throws Exception {
		fresh();
		final RecordStore rs = RecordStore.openRecordStore("game", true);
		RecordStore second = RecordStore.openRecordStore("game", true);
		second.closeRecordStore();
		boolean open = true;
		try {
			rs.addRecord(new byte[1], 0, 1);
		} catch (RecordStoreException e) {
			open = false;
		}
		check("a store stays open for its other opener", open, "");
		rs.closeRecordStore();
		boolean closed = false;
		try {
			rs.addRecord(new byte[1], 0, 1);
		} catch (RecordStoreNotOpenException e) {
			closed = true;
		}
		check("the last close closes it", closed, "");
		int refused = 0;
		for (int i = 0; i < 9; i++) {
			try {
				if (i == 0)
					rs.closeRecordStore();
				else if (i == 1)
					rs.getName();
				else if (i == 2)
					rs.getVersion();
				else if (i == 3)
					rs.getNumRecords();
				else if (i == 4)
					rs.getSize();
				else if (i == 5)
					rs.getSizeAvailable();
				else if (i == 6)
					rs.getLastModified();
				else if (i == 7)
					rs.getNextRecordID();
				else
					rs.enumerateRecords(null, null, false);
			} catch (RecordStoreNotOpenException e) {
				refused++;
			}
		}
		check("a closed store is closed to every call", refused == 9, "" + refused);

		fresh();
		final RecordStore[] got = new RecordStore[8];
		Thread[] threads = new Thread[got.length];
		for (int i = 0; i < got.length; i++) {
			final int k = i;
			threads[i] = new Thread() {
				public void run() {
					try {
						got[k] = RecordStore.openRecordStore("game", true);
					} catch (RecordStoreException e) {
					}
				}
			};
		}
		for (int i = 0; i < got.length; i++)
			threads[i].start();
		boolean one = true;
		for (int i = 0; i < got.length; i++) {
			threads[i].join();
			one &= got[i] != null && got[i] == got[0];
		}
		check("threads opening one store get one", one, "");
	}

	private static void empties() throws Exception {
		fresh();
		RecordStore rs = RecordStore.openRecordStore("game", true);
		int a = rs.addRecord(null, 0, 0), b = rs.addRecord(new byte[0], 0, 0);
		check("empty records", rs.getRecord(a) == null && rs.getRecord(b) == null &&
		        rs.getRecordSize(a) == 0 && rs.getRecord(a, new byte[1], 0) == 0, "");
		rs.setRecord(a, bytes(1, 5), 0, 5);
		rs.setRecord(a, null, 0, 0);
		String now = contents(rs);
		rs.closeRecordStore();
		check("empty records outlast a compaction", reopened().equals(now), now);
		restart();
		rs = RecordStore.openRecordStore("game", false);
		int room = rs.getSizeAvailable();
		check("size available", room >= 0 && room <= Native.space(dir, true), "" + room);
	}

	private static void enumerations() throws Exception {
		fresh();
		RecordStore rs = RecordStore.openRecordStore("game", true);
		for (int i = 1; i <= 5; i++)
			rs.addRecord(bytes(i, 4), 0, 4);
		RecordEnumeration e = rs.enumerateRecords(null, null, true);
		StringBuffer seen = new StringBuffer();
		for (int i = 0; e.hasNextElement() && i < 20; i++) {
			int id = e.nextRecordId();
			seen.append(id);
			rs.setRecord(id, bytes(id, 6), 0, 6);
		}
		check("a kept-updated loop that writes ends", seen.toString().equals("12345"), seen.toString());
		e.reset();
		seen.setLength(0);
		while (e.hasPreviousElement())
			seen.append(e.previousRecordId());
		check("backwards from the last record", seen.toString().equals("54321"), seen.toString());
		e.reset();
		e.nextRecordId();
		e.nextRecordId();
		rs.deleteRecord(2);
		check("around a deleted record", e.nextRecordId() == 3 && e.previousRecordId() == 1, "");
		e.reset();
		seen.setLength(0);
		for (int i = 0; e.hasPreviousElement() && i < 20; i++) {
			int id = e.previousRecordId();
			seen.append(id);
			rs.deleteRecord(id);
		}
		check("a kept-updated loop deletes backwards", seen.toString().equals("5431") &&
		        rs.getNumRecords() == 0, seen.toString());
		int version = rs.getVersion();
		int id = rs.addRecord(bytes(1, 4), 0, 4), added = rs.getVersion();
		rs.setRecord(id, bytes(2, 4), 0, 4);
		int set = rs.getVersion();
		rs.deleteRecord(id);
		check("the version rises with every change", added > version && set > added &&
		        rs.getVersion() > set, "");
	}

	private static void put(String name, int seed) throws Exception {
		RecordStore rs = RecordStore.openRecordStore(name, true);
		rs.addRecord(bytes(seed, 8), 0, 8);
		rs.closeRecordStore();
	}

	private static boolean holds(String name, int seed) throws Exception {
		RecordStore rs = RecordStore.openRecordStore(name, false);
		boolean ok = Arrays.equals(rs.getRecord(1), bytes(seed, 8));
		rs.closeRecordStore();
		return ok;
	}

	private static void names() throws Exception {
		fresh();
		check("no stores, no list", RecordStore.listRecordStores() == null, "");
		String all32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ012345";
		String[] names = {"save", "Save", "SAVE", "a/b", "../up", ".hidden", "50% #1?", all32,
		        "\u041f\u0440\u0438\u0432\u0435\u0442", "\u043f\u0440\u0438\u0432\u0435\u0442", "x.db", "score%1"};
		for (int i = 0; i < names.length; i++)
			put(names[i], i);
		restart();
		boolean ok = true;
		for (int i = 0; i < names.length; i++)
			ok &= holds(names[i], i);
		check("stores with awkward names", ok, "");
		String[] list = RecordStore.listRecordStores();
		String[] want = (String[])names.clone();
		Arrays.sort(want);
		Arrays.sort(list);
		check("stores listed by name", Arrays.equals(list, want), Arrays.asList(list).toString());
		String[] files = new File(dir).list();
		ok = files.length == names.length;
		for (int i = 0; i < files.length; i++)
			for (int j = 0; j < i; j++)
				ok &= !files[i].equalsIgnoreCase(files[j]);
		check("no two files differ in case alone", ok, Arrays.asList(files).toString());
		for (int i = 0; i < names.length; i++)
			RecordStore.deleteRecordStore(names[i]);
		check("stores deleted", new File(dir).list().length == 0, "");

		/* Files the older versions named, one of them left by a cut compaction. */
		String[] old = {"Save", "score%1", "plain", "HiScores", ".Dot"};
		for (int mode = 0; mode < 2; mode++) {
			fresh();
			for (int i = 0; i < old.length; i++)
				file(old[i] + (i == 3 ? ".db.bak" : ".db"), entries(2, new Object[] {n(1), bytes(i, 8)}));
			file("HiScores.tmp", new byte[7]);
			/* A flash too full to rename: the files stay in use as they are. */
			Native.renameFails = mode == 1;
			ok = true;
			for (int i = 0; i < old.length; i++) {
				if (mode == 1 && i == 3)
					continue;
				ok &= holds(old[i], i);
			}
			boolean kept = false;
			try {
				RecordStore.openRecordStore("HiScores", true).closeRecordStore();
			} catch (RecordStoreException e) {
				kept = true;
			}
			check("old store files open, mode " + mode, ok && kept == (mode == 1), "");
			restart();
			ok = true;
			for (int i = 0; i < old.length; i++)
				ok &= holds(old[i], i);
			check("and in the next run, mode " + mode, ok && RecordStore.listRecordStores().length ==
			        old.length, Arrays.asList(new File(dir).list()).toString());
		}
		/* The longest names, alike up to their last characters, one with a file of an old version. */
		fresh();
		String[] longest = new String[4];
		char[] fill = {'\u4e2d', '\u042f', '/', 'Z'};
		int most = 0;
		for (int i = 0; i < longest.length; i++) {
			longest[i] = "";
			while (longest[i].length() < 32)
				longest[i] += fill[i];
			most = Math.max(most, StoreFiles.fileName(longest[i]).getBytes("UTF-8").length);
		}
		String other = longest[1].substring(1) + "\u042e";
		file(longest[1] + ".db", entries(2, new Object[] {n(1), bytes(1, 8)}));
		put(other, 9);
		ok = holds(longest[1], 1) && holds(other, 9);
		for (int i = 0; i < longest.length; i++)
			if (i != 1)
				put(longest[i], i);
		restart();
		for (int i = 0; i < longest.length; i++)
			ok &= holds(longest[i], i);
		/* 63 bytes of "/data/fw89var/java/rms/<39>/", 4 of ".bak"; midp.c takes 255. */
		check("the longest store names", ok && 63 + most + 4 <= 255, "" + most);
		fresh();
		file("Save.db", entries(2, new Object[] {n(1), bytes(7, 8)}));
		put("save", 8);
		check("a new store beside an old file of the same letters", holds("Save", 7) && holds("save", 8), "");
	}

	private static void deletions() throws Exception {
		fresh();
		put("a", 1);
		RecordStore one = RecordStore.openRecordStore("a", false), two = RecordStore.openRecordStore("a", false);
		String refused = "";
		for (int i = 0; i < 2; i++) {
			try {
				RecordStore.deleteRecordStore("a");
			} catch (RecordStoreNotFoundException e) {
				refused += "missing ";
			} catch (RecordStoreException e) {
				refused += "open ";
			}
			check("an open store keeps its records, " + i, two.getNumRecords() == 1 &&
			        Arrays.equals(two.getRecord(1), bytes(1, 8)), "");
			(i == 0 ? one : two).closeRecordStore();
		}
		RecordStore.deleteRecordStore("a");
		check("deleteRecordStore() takes only a store that is closed", refused.equals("open open ") &&
		        new File(dir).list().length == 0, refused);
	}

	private static void oldVersion() throws Exception {
		fresh();
		file("game.db", oldFile());
		RecordStore rs = RecordStore.openRecordStore("game", false);
		check("an older version's file", rs.getNumRecords() == 4 && rs.getNextRecordID() == 6 &&
		        Arrays.equals(rs.getRecord(2), bytes(22, 13)) && Arrays.equals(rs.getRecord(5),
		        bytes(5, 1)), contents(rs));
	}

	private static void section(int i) throws Exception {
		if (i == 0)
			oldVersion();
		else if (i == 1)
			faults();
		else if (i == 2)
			growth();
		else if (i == 3)
			openers();
		else if (i == 4)
			empties();
		else if (i == 5)
			enumerations();
		else if (i == 6)
			deletions();
		else
			names();
	}

	public static int run(String tmpDir) throws Exception {
		tmp = tmpDir;
		String rms = System.getProperty("fw89.rms");
		try {
			for (int i = 0; i < 8; i++) {
				try {
					section(i);
				} catch (Exception e) {
					check("section " + i, false, e.toString());
				}
			}
		} finally {
			restart();
			System.setProperty("fw89.rms", rms);
		}
		return failures;
	}

	public static void main(String[] args) throws Exception {
		System.setProperty("fw89.rms", args[0]);
		System.exit(run(args[0]) == 0 ? 0 : 1);
	}
}
