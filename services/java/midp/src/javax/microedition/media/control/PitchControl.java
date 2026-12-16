/* SPDX-License-Identifier: MIT */
package javax.microedition.media.control;

public interface PitchControl extends javax.microedition.media.Control {
	int setPitch(int value);

	int getPitch();

	int getMaxPitch();

	int getMinPitch();
}
