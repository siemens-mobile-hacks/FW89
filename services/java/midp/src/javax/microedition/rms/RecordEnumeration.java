/* SPDX-License-Identifier: MIT */
package javax.microedition.rms;

public interface RecordEnumeration {
	boolean hasNextElement();

	boolean hasPreviousElement();

	/* Both move the enumeration, as nextRecord() and previousRecord() do: a loop of
	   hasNextElement() and nextRecordId() ends (MIDP 2.0). */
	int nextRecordId() throws InvalidRecordIDException;

	int previousRecordId() throws InvalidRecordIDException;

	byte[] nextRecord() throws RecordStoreException;

	byte[] previousRecord() throws RecordStoreException;

	int numRecords();

	void reset();

	void rebuild();

	void keepUpdated(boolean keepUpdated);

	boolean isKeptUpdated();

	void destroy();
}
