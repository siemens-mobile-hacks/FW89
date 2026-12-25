/* SPDX-License-Identifier: MIT */
package javax.microedition.rms;

import java.util.Vector;

import fw89.midp.Native;

/*
 * FW89's record stores (doc/java.md "Record stores"): one file per store in the suite's
 * directory (StoreFiles names it), a header (magic, format, the lowest next id) and then a log
 * of entries: an id, a length and the record's bytes. The last entry of an id is the record; one
 * with a negative id deletes it. Every change is one append, so a file cut anywhere holds the
 * store before the change or after it, and what an entry cut short left at the end is dropped.
 * Files of older versions, which negated the id of a deleted entry in place, read the same way.
 * Replaced entries go when the file is compacted.
 */
public class RecordStore {
	static final int MAGIC = 0x52534442; /* "RSDB" */
	private static final int HEADER = 12, ENTRY = 8;
	/* The replaced bytes a store may hold beyond its live ones before it is compacted while it
	   is open; a close compacts from as many as the live ones. */
	private static final int SLACK = 32 * 1024;
	/* The open stores. Locked before a store, never while one is locked. */
	private static final Vector OPEN = new Vector();

	private final String name, path;
	private int fd;
	private int opens = 1;
	private int nextId = 1, version = 1;
	/* The live records, by ascending id: their bytes' place in the file and their length. */
	private int[] ids = new int[16], offsets = new int[16], lengths = new int[16];
	private int count;
	private int size; /* the file's length, without a cut entry */
	private int live; /* the live entries' bytes */
	private boolean tail; /* the file is longer than size */
	private final Vector listeners = new Vector();

	public static final int AUTHMODE_PRIVATE = 0;
	public static final int AUTHMODE_ANY = 1;

	private RecordStore(String name, String path, int fd) {
		this.name = name;
		this.path = path;
		this.fd = fd;
	}

	public static RecordStore openRecordStore(String recordStoreName, boolean createIfNecessary)
	        throws RecordStoreNotFoundException, RecordStoreFullException, RecordStoreException {
		return openRecordStore(recordStoreName, createIfNecessary, 0, true);
	}

	/* Another suite's shared store: FW89's suites share nothing, so only a store of this
	   suite's is found. */
	public static RecordStore openRecordStore(String recordStoreName, String vendorName,
	        String suiteName) throws RecordStoreNotFoundException, RecordStoreException {
		if (vendorName == null || suiteName == null)
			throw new IllegalArgumentException();
		return openRecordStore(recordStoreName, false);
	}

	private static RecordStore findOpen(String name) {
		for (int i = 0; i < OPEN.size(); i++) {
			RecordStore rs = (RecordStore)OPEN.elementAt(i);
			if (rs.name.equals(name))
				return rs;
		}
		return null;
	}

	public static RecordStore openRecordStore(String recordStoreName, boolean createIfNecessary,
	        int authmode, boolean writable) throws RecordStoreNotFoundException,
	        RecordStoreFullException, RecordStoreException {
		if (recordStoreName == null)
			throw new NullPointerException();
		if (recordStoreName.length() > 32)
			throw new IllegalArgumentException();
		synchronized (OPEN) {
			RecordStore rs = findOpen(recordStoreName);
			if (rs != null) {
				rs.opens++;
				return rs;
			}
			String path = StoreFiles.path(recordStoreName);
			boolean exists = Native.exists(path) == 1;
			if (!exists) {
				/* Making the store anew would give up the records in the backup. */
				if (Native.exists(path + StoreFiles.BACKUP) == 1)
					throw new RecordStoreException("compact recovery");
				if (!createIfNecessary)
					throw new RecordStoreNotFoundException(recordStoreName);
				/* /data/fw89var/java/rms itself may be missing too (a new /data). */
				fw89.midp.FileConn.mkdirs(Native.rmsDir());
			}
			int fd = Native.open(path, Native.READ_WRITE);
			if (fd < 0)
				throw new RecordStoreFullException("open: " + -fd);
			rs = new RecordStore(recordStoreName, path, fd);
			boolean loaded = false;
			try {
				rs.load();
				loaded = true;
			} finally {
				if (!loaded) {
					Native.close(fd);
					if (!exists)
						Native.remove(path);
				}
			}
			OPEN.addElement(rs);
			return rs;
		}
	}

	public static void deleteRecordStore(String recordStoreName) throws RecordStoreNotFoundException,
	        RecordStoreException {
		if (recordStoreName == null)
			throw new NullPointerException();
		synchronized (OPEN) {
			RecordStore rs = findOpen(recordStoreName);
			if (rs != null) {
				OPEN.removeElement(rs);
				synchronized (rs) {
					rs.opens = 0;
					if (rs.fd >= 0)
						Native.close(rs.fd);
					rs.fd = -1;
				}
			}
			String path = StoreFiles.path(recordStoreName);
			/* The backup first: alone, it would bring the store back. */
			int backup = Native.exists(path + StoreFiles.BACKUP) == 1 ?
			        Native.remove(path + StoreFiles.BACKUP) : 0;
			if (Native.exists(path) != 1)
				throw new RecordStoreNotFoundException(recordStoreName);
			if (backup < 0 || Native.remove(path) < 0)
				throw new RecordStoreException("delete");
		}
	}

	/* The names of the suite's stores, or null when it has none. */
	public static String[] listRecordStores() {
		synchronized (OPEN) {
			return StoreFiles.names();
		}
	}

	private static int readInt(byte[] b, int i) {
		return b[i] << 24 | (b[i + 1] & 255) << 16 | (b[i + 2] & 255) << 8 | b[i + 3] & 255;
	}

	private static void writeInt(byte[] b, int i, int v) {
		b[i] = (byte)(v >> 24);
		b[i + 1] = (byte)(v >> 16);
		b[i + 2] = (byte)(v >> 8);
		b[i + 3] = (byte)v;
	}

	private static byte[] header(int nextId) {
		byte[] h = new byte[HEADER];
		writeInt(h, 0, MAGIC);
		writeInt(h, 4, 1);
		writeInt(h, 8, nextId);
		return h;
	}

	private void load() throws RecordStoreException {
		int len = Native.length(fd);
		if (len < 0)
			throw new RecordStoreException("length: " + -len);
		size = HEADER;
		if (len < HEADER) {
			/* New, or cut while it was made: it holds no record. */
			if (Native.seek(fd, 0) < 0 || Native.write(fd, header(1), 0, HEADER) != HEADER)
				throw new RecordStoreFullException("header");
			return;
		}
		byte[] h = new byte[HEADER];
		if (Native.seek(fd, 0) < 0 || Native.read(fd, h, 0, HEADER) != HEADER)
			throw new RecordStoreException("header");
		if (readInt(h, 0) != MAGIC || readInt(h, 4) != 1)
			throw new RecordStoreException("corrupt: bad magic");
		nextId = version = Math.max(readInt(h, 8), 1);
		while (len - size >= ENTRY) {
			if (Native.seek(fd, size) < 0 || Native.read(fd, h, 0, ENTRY) != ENTRY)
				throw new RecordStoreException("read");
			int id = readInt(h, 0), l = readInt(h, 4);
			if (id == 0 || id == Integer.MIN_VALUE || l < 0 || l > len - size - ENTRY)
				break;
			index(id, l);
		}
		tail = size != len;
	}

	/* Takes in the entry at the end of the file read or written so far. */
	private void index(int id, int l) {
		int key = id < 0 ? -id : id;
		int i = find(key);
		if (i >= 0)
			live -= ENTRY + lengths[i];
		if (id < 0) {
			if (i >= 0) {
				count--;
				System.arraycopy(ids, i + 1, ids, i, count - i);
				System.arraycopy(offsets, i + 1, offsets, i, count - i);
				System.arraycopy(lengths, i + 1, lengths, i, count - i);
			}
		} else {
			if (i < 0) {
				i = -1 - i;
				ids = insert(ids, i);
				offsets = insert(offsets, i);
				lengths = insert(lengths, i);
				count++;
				ids[i] = id;
			}
			offsets[i] = size + ENTRY;
			lengths[i] = l;
			live += ENTRY + l;
		}
		if (key >= nextId)
			nextId = key + 1;
		size += ENTRY + l;
		version++;
	}

	private int[] insert(int[] a, int i) {
		int[] b = count < a.length ? a : new int[count * 2];
		if (b != a)
			System.arraycopy(a, 0, b, 0, i);
		System.arraycopy(a, i, b, i + 1, count - i);
		return b;
	}

	/* The live record's index, or -1 - the index it would have. */
	private int find(int id) {
		int lo = 0, hi = count - 1;
		while (lo <= hi) {
			int mid = (lo + hi) >> 1;
			if (ids[mid] == id)
				return mid;
			if (ids[mid] < id)
				lo = mid + 1;
			else
				hi = mid - 1;
		}
		return -1 - lo;
	}

	private int slot(int recordId) throws RecordStoreNotOpenException, InvalidRecordIDException {
		checkOpen();
		int i = find(recordId);
		if (i < 0)
			throw new InvalidRecordIDException();
		return i;
	}

	private void checkOpen() throws RecordStoreNotOpenException {
		if (fd < 0)
			throw new RecordStoreNotOpenException("closed");
	}

	private static void checkRange(byte[] data, int offset, int numBytes) {
		if (data == null && numBytes != 0)
			throw new NullPointerException();
		if (numBytes < 0 || data != null && (offset < 0 || offset > data.length - numBytes))
			throw new ArrayIndexOutOfBoundsException();
	}

	private void append(int id, byte[] data, int offset, int numBytes) throws RecordStoreException {
		byte[] rec = new byte[ENTRY + numBytes];
		writeInt(rec, 0, id);
		writeInt(rec, 4, numBytes);
		if (numBytes > 0)
			System.arraycopy(data, offset, rec, ENTRY, numBytes);
		/* What a failed write left would be read as entries behind this one. */
		if (tail && Native.truncate(fd, size) < 0)
			throw new RecordStoreFullException("truncate");
		tail = true;
		if (Native.seek(fd, size) < 0 || Native.write(fd, rec, 0, rec.length) != rec.length) {
			tail = Native.truncate(fd, size) < 0;
			throw new RecordStoreFullException("write");
		}
		index(id, numBytes);
		tail = false;
		if (size - HEADER - live > live + SLACK)
			compact();
	}

	/* FW89 keeps each suite's RMS private, including stores opened for writing. */
	public void setMode(int authmode, boolean writable) throws RecordStoreException {
		checkOpen();
		if (authmode != AUTHMODE_PRIVATE && authmode != AUTHMODE_ANY)
			throw new IllegalArgumentException();
		if (authmode == AUTHMODE_ANY)
			throw new SecurityException("shared RMS unavailable");
	}

	/* The store closes with as many calls as it was opened with. */
	public void closeRecordStore() throws RecordStoreException {
		synchronized (OPEN) {
			synchronized (this) {
				if (opens == 0)
					throw new RecordStoreNotOpenException("closed");
				if (--opens > 0)
					return;
				OPEN.removeElement(this);
				if (fd < 0)
					return;
				int dead = size - HEADER - live;
				if (dead > 0 && dead >= live)
					compact();
				int r = fd < 0 ? 0 : Native.close(fd);
				fd = -1;
				if (r < 0)
					throw new RecordStoreException("close");
			}
		}
	}

	public synchronized int getNumRecords() throws RecordStoreNotOpenException {
		checkOpen();
		return count;
	}

	public synchronized int getSize() throws RecordStoreNotOpenException {
		checkOpen();
		return size;
	}

	/* What the phone has free, as far as a MIDlet may count on it. */
	public synchronized int getSizeAvailable() throws RecordStoreNotOpenException {
		checkOpen();
		return (int)Math.max(0, Math.min(1024 * 1024, Native.space(Native.rmsDir(), true)));
	}

	/* Rises with every change. */
	public synchronized int getVersion() throws RecordStoreNotOpenException {
		checkOpen();
		return version;
	}

	public synchronized String getName() throws RecordStoreNotOpenException {
		checkOpen();
		return name;
	}

	public synchronized int getNextRecordID() throws RecordStoreNotOpenException {
		checkOpen();
		return nextId;
	}

	/* The time of the store's file's last change, as System.currentTimeMillis(). */
	public synchronized long getLastModified() throws RecordStoreNotOpenException {
		checkOpen();
		long[] st = new long[3];
		return Native.stat(path, st) == 0 ? st[1] : 0;
	}

	/* The record's bytes, null when it has none (MIDP 2.0). */
	public synchronized byte[] getRecord(int recordId) throws InvalidRecordIDException,
	        RecordStoreException {
		int i = slot(recordId), l = lengths[i];
		if (l == 0)
			return null;
		byte[] data = new byte[l];
		if (Native.seek(fd, offsets[i]) < 0 || Native.read(fd, data, 0, l) != l)
			throw new RecordStoreException("read");
		return data;
	}

	public int getRecord(int recordId, byte[] buffer, int offset) throws InvalidRecordIDException,
	        RecordStoreException {
		byte[] data = getRecord(recordId);
		if (data == null)
			return 0;
		System.arraycopy(data, 0, buffer, offset, data.length);
		return data.length;
	}

	public synchronized int getRecordSize(int recordId) throws InvalidRecordIDException,
	        RecordStoreException {
		return lengths[slot(recordId)];
	}

	public int addRecord(byte[] data, int offset, int numBytes) throws RecordStoreException {
		checkRange(data, offset, numBytes);
		int id;
		synchronized (this) {
			checkOpen();
			id = nextId;
			append(id, data, offset, numBytes);
		}
		notify(0, id);
		return id;
	}

	public void setRecord(int recordId, byte[] newData, int offset, int numBytes)
	        throws RecordStoreException {
		checkRange(newData, offset, numBytes);
		synchronized (this) {
			slot(recordId);
			append(recordId, newData, offset, numBytes);
		}
		notify(1, recordId);
	}

	public void deleteRecord(int recordId) throws InvalidRecordIDException, RecordStoreException {
		synchronized (this) {
			slot(recordId);
			append(-recordId, null, 0, 0);
		}
		notify(2, recordId);
	}

	/* Writes the live entries to a new file and puts it in the old one's place. Without it the
	   store is only larger, so a failure is not the caller's: the old file stays in use. */
	private void compact() {
		String tmp = path + StoreFiles.NEW, backup = path + StoreFiles.BACKUP;
		int to = Native.open(tmp, Native.WRITE);
		if (to < 0)
			return;
		boolean ok = copyLive(to);
		/* The file system may report a full flash only at a close or a truncate; the old file
		   is brought to the flash too before it is let go. */
		ok &= Native.close(to) == 0;
		if (!ok || Native.truncate(fd, size) < 0) {
			Native.remove(tmp);
			return;
		}
		Native.close(fd);
		fd = -1;
		boolean moved = Native.rename(path, backup) == 0;
		boolean installed = moved && Native.rename(tmp, path) == 0;
		if (installed) {
			Native.remove(backup);
		} else {
			if (moved)
				Native.rename(backup, path);
			Native.remove(tmp);
		}
		/* Opening a missing file would make an empty store beside the backup. */
		if (Native.exists(path) == 1)
			fd = Native.open(path, Native.READ_WRITE);
		if (fd < 0 || !installed)
			return;
		size = HEADER;
		for (int i = 0; i < count; i++) {
			offsets[i] = size + ENTRY;
			size += ENTRY + lengths[i];
		}
		tail = false;
	}

	private boolean copyLive(int to) {
		if (Native.write(to, header(nextId), 0, HEADER) != HEADER)
			return false;
		byte[] buf = new byte[2048];
		int used = 0;
		for (int i = 0; i < count; i++) {
			for (int done = 0, all = ENTRY + lengths[i]; done < all;) {
				int n = Math.min(buf.length - used, all - done);
				if (Native.seek(fd, offsets[i] - ENTRY + done) < 0 ||
				        Native.read(fd, buf, used, n) != n)
					return false;
				done += n;
				used += n;
				if (used == buf.length) {
					if (Native.write(to, buf, 0, used) != used)
						return false;
					used = 0;
				}
			}
		}
		return used == 0 || Native.write(to, buf, 0, used) == used;
	}

	public synchronized int[] getRecordIDs() {
		int[] r = new int[count];
		System.arraycopy(ids, 0, r, 0, count);
		return r;
	}

	public RecordEnumeration enumerateRecords(RecordFilter filter, RecordComparator comparator,
	        boolean keepUpdated) throws RecordStoreNotOpenException {
		synchronized (this) {
			checkOpen();
		}
		return new Enumeration(filter, comparator, keepUpdated);
	}

	public void addRecordListener(RecordListener listener) {
		if (listener != null && !listeners.contains(listener))
			listeners.addElement(listener);
	}

	public void removeRecordListener(RecordListener listener) {
		listeners.removeElement(listener);
	}

	private void notify(int kind, int id) {
		for (int i = 0; i < listeners.size(); i++) {
			RecordListener l = (RecordListener)listeners.elementAt(i);
			if (kind == 0)
				l.recordAdded(this, id);
			else if (kind == 1)
				l.recordChanged(this, id);
			else
				l.recordDeleted(this, id);
		}
	}

	/* The enumeration: the ids in the store's order (or the comparator's), the filter
	   applied; kept-updated ones rebuild on a change through a listener. */
	private class Enumeration implements RecordEnumeration, RecordListener {
		int[] list = new int[0];
		/* The record given last (0: none since the reset) and the places in list of the ones
		   nextRecordId() and previousRecordId() give now. */
		private int current, next, previous;
		RecordFilter filter;
		RecordComparator comparator;
		boolean keep;

		Enumeration(RecordFilter f, RecordComparator c, boolean k) {
			filter = f;
			comparator = c;
			keep = k;
			rebuild();
			if (k)
				addRecordListener(this);
		}

		private int place(int[] in, int id) {
			for (int i = 0; i < in.length; i++) {
				if (in[i] == id)
					return i;
			}
			return -1;
		}

		/* The enumeration goes on from the record given last, or from where it was when that
		   one is gone. */
		public void rebuild() {
			int[] old = list;
			build();
			if (current == 0) {
				reset();
				return;
			}
			int at = place(list, current);
			if (at >= 0) {
				next = at + 1;
				previous = at - 1;
				return;
			}
			int after = next;
			for (next = -1; next < 0 && after < old.length; after++)
				next = place(list, old[after]);
			if (next < 0)
				next = list.length;
			previous = next - 1;
		}

		private void build() {
			int[] idsList = getRecordIDs();
			int n = 0;
			for (int i = 0; i < idsList.length; i++) {
				try {
					if (filter == null || filter.matches(getRecord(idsList[i])))
						idsList[n++] = idsList[i];
				} catch (RecordStoreException e) {
				}
			}
			int[] list = new int[n];
			System.arraycopy(idsList, 0, list, 0, n);
			if (comparator != null) {
				try {
					for (int i = 1; i < n; i++) {
						int id = list[i];
						int j = i - 1;
						while (j >= 0 && comparator.compare(getRecord(list[j]), getRecord(id)) ==
						        RecordComparator.FOLLOWS) {
							list[j + 1] = list[j];
							j--;
						}
						list[j + 1] = id;
					}
				} catch (RecordStoreException e) {
				}
			}
			this.list = list;
		}

		public boolean hasNextElement() {
			return next < list.length;
		}

		public boolean hasPreviousElement() {
			return previous >= 0;
		}

		private int give(int i) throws InvalidRecordIDException {
			if (i < 0 || i >= list.length)
				throw new InvalidRecordIDException();
			next = i + 1;
			previous = i - 1;
			return current = list[i];
		}

		public int nextRecordId() throws InvalidRecordIDException {
			return give(next);
		}

		public int previousRecordId() throws InvalidRecordIDException {
			return give(previous);
		}

		public byte[] nextRecord() throws RecordStoreException {
			return getRecord(nextRecordId());
		}

		public byte[] previousRecord() throws RecordStoreException {
			return getRecord(previousRecordId());
		}

		public int numRecords() {
			return list.length;
		}

		/* Before the first record and, for previousRecordId(), behind the last. */
		public void reset() {
			current = next = 0;
			previous = list.length - 1;
		}

		public void keepUpdated(boolean keepUpdated) {
			if (keepUpdated && !keep)
				addRecordListener(this);
			else if (!keepUpdated && keep)
				removeRecordListener(this);
			keep = keepUpdated;
		}

		public boolean isKeptUpdated() {
			return keep;
		}

		public void destroy() {
			removeRecordListener(this);
			list = new int[0];
			reset();
		}

		public void recordAdded(RecordStore rs, int id) {
			rebuild();
		}

		public void recordChanged(RecordStore rs, int id) {
			rebuild();
		}

		public void recordDeleted(RecordStore rs, int id) {
			rebuild();
		}
	}
}
