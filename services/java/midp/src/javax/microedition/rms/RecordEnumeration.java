/* SPDX-License-Identifier: MIT */
package javax.microedition.rms;

public interface RecordEnumeration {
	boolean hasNextElement();

	boolean hasPreviousElement();

	int nextRecordId();

	int previousRecordId();

	byte[] nextRecord() throws RecordStoreException;

	byte[] previousRecord() throws RecordStoreException;

	int numRecords();

	void reset();

	void rebuild();

	void keepUpdated(boolean keepUpdated);

	boolean isKeptUpdated();

	void destroy();
}
