/* SPDX-License-Identifier: MIT */
package javax.microedition.rms;

public interface RecordFilter {
	boolean matches(byte[] candidate);
}
