/* SPDX-License-Identifier: MIT */
package javax.microedition.rms;

import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Vector;

import fw89.midp.Native;

/*
 * FW89's record stores (doc/java.md): one file per store in the suite's directory,
 * <name>.db: a header (magic, version, next id) and then the records one after the other,
 * each with its id (negative once it is deleted: the length stays, so that a reader can skip
 * its bytes), its length and its bytes. A store is open in one place: openRecordStore
 * returns the open store. Deleted records are dropped when the file is compacted, which
 * happens when there are at least as many of them as live records.
 */
public class RecordStore {
	static final int MAGIC = 0x52534442; /* "RSDB" */
	private static final Vector OPEN = new Vector();

	String name;
	int fd;
	int nextId = 1;
	Vector ids = new Vector(), offsets = new Vector(), lengths = new Vector();
	Vector listeners = new Vector();
	int size; /* the file's length */

	public static final int AUTHMODE_PRIVATE = 0;
	public static final int AUTHMODE_ANY = 1;

	private RecordStore(String name, int fd) {
		this.name = name;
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

	public static RecordStore openRecordStore(String recordStoreName, boolean createIfNecessary,
	        int authmode, boolean writable) throws RecordStoreNotFoundException,
	        RecordStoreFullException, RecordStoreException {
		if (recordStoreName == null)
			throw new NullPointerException();
		if (recordStoreName.length() > 32)
			throw new IllegalArgumentException();
		synchronized (OPEN) {
			for (int i = 0; i < OPEN.size(); i++) {
				RecordStore rs = (RecordStore)OPEN.elementAt(i);
				if (rs.name.equals(recordStoreName))
					return rs;
			}
		}
		String dir = Native.rmsDir();
		/* /data/fw89var/java/rms itself may be missing too (a new /data). */
		fw89.midp.FileConn.mkdirs(dir);
		String path = dir + "/" + recordStoreName + ".db";
		recover(path);
		if (!createIfNecessary && Native.exists(path) == 0)
			throw new RecordStoreNotFoundException(recordStoreName);
		/* READ_WRITE creates the file when it is missing. */
		int fd = Native.open(path, Native.READ_WRITE);
		if (fd < 0)
			throw new RecordStoreFullException("open: " + -fd);
		RecordStore rs = new RecordStore(recordStoreName, fd);
		try {
			rs.load(false);
		} catch (IOException e) {
			Native.close(fd);
			throw new RecordStoreException("corrupt: " + e.getMessage());
		}
		synchronized (OPEN) {
			OPEN.addElement(rs);
		}
		return rs;
	}

	/* A power cut between the two renames leaves only the previous database.
	   If both exist the new database was installed before cleanup. */
	private static void recover(String path) throws RecordStoreException {
		String backup = path + ".bak";
		if (Native.exists(backup) != 1)
			return;
		int r = Native.exists(path) == 1 ? Native.remove(backup) : Native.rename(backup, path);
		if (r < 0)
			throw new RecordStoreException("compact recovery");
	}

	public static void deleteRecordStore(String recordStoreName) throws RecordStoreNotFoundException,
	        RecordStoreException {
		if (recordStoreName == null)
			throw new NullPointerException();
		synchronized (OPEN) {
			for (int i = 0; i < OPEN.size(); i++) {
				RecordStore rs = (RecordStore)OPEN.elementAt(i);
				if (rs.name.equals(recordStoreName)) {
					try {
						rs.closeRecordStore();
					} catch (RecordStoreException e) {
					}
					break;
				}
			}
		}
		String path = Native.rmsDir() + "/" + recordStoreName + ".db";
		recover(path);
		if (Native.remove(path) < 0)
			throw new RecordStoreNotFoundException(recordStoreName);
	}

	public static String[] listRecordStores() {
		return Native.list(Native.rmsDir());
	}

	private void load(boolean fresh) throws IOException, RecordStoreException {
		int len = Native.length(fd);
		if (len < 0)
			throw new RecordStoreException("length: " + -len);
		size = len;
		if (fresh || len == 0) {
			ByteArrayOutputStream b = new ByteArrayOutputStream(12);
			DataOutputStream out = new DataOutputStream(b);
			out.writeInt(MAGIC);
			out.writeInt(1);
			out.writeInt(1);
			byte[] h = b.toByteArray();
			if (Native.write(fd, h, 0, h.length) != h.length)
				throw new RecordStoreFullException("header");
			size = h.length;
			return;
		}
		if (len < 12)
			throw new IOException("short header");
		byte[] h = new byte[12];
		if (Native.read(fd, h, 0, 12) != 12)
			throw new IOException("header");
		DataInputStream in = new DataInputStream(new ByteArray(h));
		if (in.readInt() != MAGIC || in.readInt() != 1)
			throw new IOException("bad magic");
		nextId = in.readInt();
		byte[] rh = new byte[8];
		int pos = 12;
		while (pos + 8 <= len) {
			if (Native.seek(fd, pos) < 0 || Native.read(fd, rh, 0, 8) != 8)
				throw new IOException("record header at " + pos);
			DataInputStream r = new DataInputStream(new ByteArray(rh));
			int id = r.readInt(), l = r.readInt();
			if (l < 0)
				throw new IOException("bad length " + l + " at " + pos);
			ids.addElement(new Integer(id < 0 ? -id : id));
			offsets.addElement(new Integer(pos + 8));
			lengths.addElement(new Integer(id < 0 ? -1 : l));
			if (id >= nextId)
				nextId = id + 1;
			pos += 8 + l;
		}
		if (pos != len)
			throw new IOException("trailing bytes at " + pos);
	}

	private static class ByteArray extends InputStream {
		byte[] b;

		ByteArray(byte[] b) {
			this.b = b;
		}

		public int read() {
			return b[pos++] & 0xff;
		}

		int pos;

		public int read(byte[] dst, int off, int len) {
			if (pos >= b.length)
				return -1;
			int n = Math.min(len, b.length - pos);
			System.arraycopy(b, pos, dst, off, n);
			pos += n;
			return n;
		}
	}

	/* FW89 keeps each suite's RMS private, including stores opened for writing. */
	public void setMode(int authmode, boolean writable) throws RecordStoreException {
		if (fd < 0)
			throw new RecordStoreNotOpenException("closed");
		if (authmode != AUTHMODE_PRIVATE && authmode != AUTHMODE_ANY)
			throw new IllegalArgumentException();
		if (authmode == AUTHMODE_ANY)
			throw new SecurityException("shared RMS unavailable");
	}

	public void closeRecordStore() throws RecordStoreException {
		synchronized (OPEN) {
			OPEN.removeElement(this);
		}
		if (fd < 0)
			return;
		int deleted = 0;
		for (int i = 0; i < lengths.size(); i++) {
			if (((Integer)lengths.elementAt(i)).intValue() < 0)
				deleted++;
		}
		try {
			if (deleted > 0 && deleted >= lengths.size() - deleted)
				compact();
		} finally {
			if (fd >= 0)
				Native.close(fd);
			fd = -1;
		}
	}

	public int getNumRecords() {
		int n = 0;
		for (int i = 0; i < lengths.size(); i++) {
			if (((Integer)lengths.elementAt(i)).intValue() >= 0)
				n++;
		}
		return n;
	}

	public int getSize() {
		return size;
	}

	public int getSizeAvailable() {
		return 1024 * 1024;
	}

	public int getVersion() {
		return nextId;
	}

	public String getName() {
		return name;
	}

	public int getNextRecordID() {
		return nextId;
	}

	/* The time of the store's file's last change, as System.currentTimeMillis(). */
	public long getLastModified() {
		long[] st = new long[3];
		return Native.stat(Native.rmsDir() + "/" + name + ".db", st) == 0 ? st[1] : 0;
	}

	private int slot(int recordId) throws InvalidRecordIDException {
		for (int i = 0; i < ids.size(); i++) {
			if (((Integer)ids.elementAt(i)).intValue() == recordId &&
			        ((Integer)lengths.elementAt(i)).intValue() >= 0)
				return i;
		}
		throw new InvalidRecordIDException();
	}

	public byte[] getRecord(int recordId) throws InvalidRecordIDException, RecordStoreException {
		synchronized (this) {
			int i = slot(recordId);
			int l = ((Integer)lengths.elementAt(i)).intValue();
			byte[] data = new byte[l];
			if (Native.seek(fd, ((Integer)offsets.elementAt(i)).intValue()) < 0 ||
			        Native.read(fd, data, 0, l) != l)
				throw new RecordStoreException("read");
			return data;
		}
	}

	public int getRecord(int recordId, byte[] buffer, int offset) throws InvalidRecordIDException,
	        RecordStoreException {
		byte[] data = getRecord(recordId);
		System.arraycopy(data, 0, buffer, offset, data.length);
		return data.length;
	}

	public int getRecordSize(int recordId) throws InvalidRecordIDException, RecordStoreException {
		return ((Integer)lengths.elementAt(slot(recordId))).intValue();
	}

	public int addRecord(byte[] data, int offset, int numBytes) throws RecordStoreException {
		if (data == null)
			throw new NullPointerException();
		if (offset + numBytes > data.length || numBytes < 0)
			throw new ArrayIndexOutOfBoundsException();
		synchronized (this) {
			if (fd < 0)
				throw new RecordStoreException("closed");
			ByteArrayOutputStream b = new ByteArrayOutputStream(8 + numBytes);
			DataOutputStream out = new DataOutputStream(b);
			try {
				out.writeInt(nextId);
				out.writeInt(numBytes);
				out.write(data, offset, numBytes);
			} catch (IOException e) {
				throw new RecordStoreException("encode");
			}
			byte[] rec = b.toByteArray();
			int id = nextId++;
			if (Native.seek(fd, size) < 0 || Native.write(fd, rec, 0, rec.length) != rec.length) {
				nextId--;
				throw new RecordStoreFullException("write");
			}
			ids.addElement(new Integer(id));
			offsets.addElement(new Integer(size + 8));
			lengths.addElement(new Integer(numBytes));
			size += rec.length;
			/* The next id is kept in the header. */
			byte[] h = new byte[4];
			writeInt(h, nextId);
			Native.seek(fd, 8);
			Native.write(fd, h, 0, 4);
			notify(0, id);
			return id;
		}
	}

	private static void writeInt(byte[] b, int v) {
		b[0] = (byte)(v >> 24);
		b[1] = (byte)(v >> 16);
		b[2] = (byte)(v >> 8);
		b[3] = (byte)v;
	}

	public void setRecord(int recordId, byte[] newData, int offset, int numBytes)
	        throws RecordStoreException {
		if (newData == null)
			throw new NullPointerException();
		synchronized (this) {
			int i = slot(recordId);
			if (((Integer)lengths.elementAt(i)).intValue() == numBytes) {
				if (Native.seek(fd, ((Integer)offsets.elementAt(i)).intValue()) < 0 ||
				        Native.write(fd, newData, offset, numBytes) != numBytes)
					throw new RecordStoreException("write");
			} else {
				markDeleted(i);
				ByteArrayOutputStream b = new ByteArrayOutputStream(8 + numBytes);
				DataOutputStream out = new DataOutputStream(b);
				try {
					out.writeInt(recordId);
					out.writeInt(numBytes);
					out.write(newData, offset, numBytes);
				} catch (IOException e) {
					throw new RecordStoreException("encode");
				}
				byte[] rec = b.toByteArray();
				if (Native.seek(fd, size) < 0 || Native.write(fd, rec, 0, rec.length) != rec.length)
					throw new RecordStoreFullException("write");
				ids.addElement(new Integer(recordId));
				offsets.addElement(new Integer(size + 8));
				lengths.addElement(new Integer(numBytes));
				size += rec.length;
			}
			notify(1, recordId);
		}
	}

	private void markDeleted(int i) throws RecordStoreException {
		byte[] h = new byte[4];
		writeInt(h, -((Integer)ids.elementAt(i)).intValue());
		if (Native.seek(fd, ((Integer)offsets.elementAt(i)).intValue() - 8) < 0 ||
		        Native.write(fd, h, 0, 4) != 4)
			throw new RecordStoreException("delete");
		lengths.setElementAt(new Integer(-1), i);
	}

	public void deleteRecord(int recordId) throws InvalidRecordIDException, RecordStoreException {
		synchronized (this) {
			markDeleted(slot(recordId));
		}
		notify(2, recordId);
	}

	/* Rewrites the file without the deleted records. */
	private void compact() throws RecordStoreException {
		ByteArrayOutputStream b = new ByteArrayOutputStream();
		DataOutputStream out = new DataOutputStream(b);
		try {
			out.writeInt(MAGIC);
			out.writeInt(1);
			out.writeInt(nextId);
			for (int i = 0; i < ids.size(); i++) {
				int l = ((Integer)lengths.elementAt(i)).intValue();
				if (l < 0)
					continue;
				int id = ((Integer)ids.elementAt(i)).intValue();
				byte[] data = new byte[l];
				if (Native.seek(fd, ((Integer)offsets.elementAt(i)).intValue()) < 0 ||
				        Native.read(fd, data, 0, l) != l)
					throw new RecordStoreException("read");
				out.writeInt(id);
				out.writeInt(l);
				out.write(data);
			}
		} catch (IOException e) {
			throw new RecordStoreException("compact");
		}
		byte[] all = b.toByteArray();
		String tmp = Native.rmsDir() + "/" + name + ".tmp";
		int tfd = Native.open(tmp, Native.WRITE);
		if (tfd < 0 || Native.write(tfd, all, 0, all.length) != all.length) {
			if (tfd >= 0)
				Native.close(tfd);
			Native.remove(tmp);
			throw new RecordStoreException("compact write");
		}
		Native.close(tfd);
		Native.close(fd);
		fd = -1;
		String path = Native.rmsDir() + "/" + name + ".db";
		String backup = path + ".bak";
		if (Native.rename(path, backup) < 0) {
			Native.remove(tmp);
			throw new RecordStoreException("compact backup");
		}
		if (Native.rename(tmp, path) < 0) {
			Native.rename(backup, path);
			Native.remove(tmp);
			throw new RecordStoreException("compact rename");
		}
		Native.remove(backup);
	}

	public int[] getRecordIDs() {
		int n = getNumRecords();
		int[] r = new int[n];
		int k = 0;
		for (int i = 0; i < ids.size(); i++) {
			if (((Integer)lengths.elementAt(i)).intValue() >= 0)
				r[k++] = ((Integer)ids.elementAt(i)).intValue();
		}
		return r;
	}

	public RecordEnumeration enumerateRecords(RecordFilter filter, RecordComparator comparator,
	        boolean keepUpdated) {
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
		int[] list;
		int index = -1;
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

		public void rebuild() {
			int[] idsList = getRecordIDs();
			int n = 0;
			for (int i = 0; i < idsList.length; i++) {
				try {
					if (filter == null || filter.matches(getRecord(idsList[i])))
						idsList[n++] = idsList[i];
				} catch (RecordStoreException e) {
				}
			}
			list = new int[n];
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
			index = -1;
		}

		public boolean hasNextElement() {
			return index + 1 < list.length;
		}

		public boolean hasPreviousElement() {
			return index > 0 && list.length > 0;
		}

		public int nextRecordId() throws InvalidRecordIDException {
			if (!hasNextElement())
				throw new InvalidRecordIDException();
			index++;
			return list[index];
		}

		public int previousRecordId() throws InvalidRecordIDException {
			if (!hasPreviousElement())
				throw new InvalidRecordIDException();
			index--;
			return list[index];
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

		public void reset() {
			index = -1;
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
