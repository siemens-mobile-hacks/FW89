/* SPDX-License-Identifier: MIT */
package javax.microedition.media.control;

public interface StopTimeControl extends javax.microedition.media.Control {
	long RESET = Long.MAX_VALUE;

	long getStopTime();

	void setStopTime(long stopTime);
}
