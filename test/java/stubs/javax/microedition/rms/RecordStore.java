/* SPDX-License-Identifier: MIT */
package javax.microedition.rms;

public class RecordStore {
	public static final String AUTHMODE_PRIVATE = "private";
	public static final String AUTHMODE_ANY = "any";
	private RecordStore() {}
	public static RecordStore openRecordStore(String recordStoreName, boolean createIfNecessary) throws RecordStoreException, RecordStoreFullException, RecordStoreNotFoundException { return null; }
	public static RecordStore openRecordStore(String recordStoreName, boolean createIfNecessary, int authmode, boolean writable) throws RecordStoreException, RecordStoreFullException, RecordStoreNotFoundException { return null; }
	public static RecordStore openRecordStore(String newName, String origName) throws RecordStoreException, RecordStoreNotFoundException { return null; }
	public static void deleteRecordStore(String recordStoreName) throws RecordStoreException, RecordStoreNotFoundException {}
	public static String[] listRecordStores() { return null; }
	public void closeRecordStore() throws RecordStoreException {}
	public void addRecordListener(RecordListener listener) {}
	public void removeRecordListener(RecordListener listener) {}
	public int getNextRecordID() throws RecordStoreException { return 0; }
	public int getNumRecords() throws RecordStoreException { return 0; }
	public int getSize() throws RecordStoreException { return 0; }
	public long getLastModified() throws RecordStoreException { return 0; }
	public int getVersion() throws RecordStoreException { return 0; }
	public int addRecord(byte[] data, int offset, int numBytes) throws RecordStoreException, RecordStoreFullException { return 0; }
	public void deleteRecord(int recordId) throws RecordStoreException, InvalidRecordIDException {}
	public int getRecordSize(int recordId) throws RecordStoreException, InvalidRecordIDException { return 0; }
	public int getRecord(int recordId, byte[] buffer, int offset) throws RecordStoreException, InvalidRecordIDException { return 0; }
	public byte[] getRecord(int recordId) throws RecordStoreException, InvalidRecordIDException { return null; }
	public void setRecord(int recordId, byte[] newData, int offset, int numBytes) throws RecordStoreException, RecordStoreFullException, InvalidRecordIDException {}
	public RecordEnumeration enumerateRecords(RecordFilter filter, RecordComparator comparator, boolean keepUpdated) { return null; }
	public RecordEnumeration enumerateRecords(RecordFilter filter, RecordComparator comparator, boolean keepUpdated, boolean exclusive) { return null; }
	public String getName() { return null; }
	public long getSizeAvailable() { return 0; }
}
