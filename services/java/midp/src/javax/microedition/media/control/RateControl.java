/* SPDX-License-Identifier: MIT */
package javax.microedition.media.control;

public interface RateControl extends javax.microedition.media.Control {
	int setRate(int value);

	int getRate();

	int getMaxRate();

	int getMinRate();
}
