/* SPDX-License-Identifier: MIT */
package javax.microedition.rms;

public interface RecordComparator {
	int EQUIVALENT = 0;
	int PRECEDES = 1;
	int FOLLOWS = 2;

	int compare(byte[] rec1, byte[] rec2);
}
