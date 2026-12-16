/* SPDX-License-Identifier: MIT */
package javax.microedition.media.control;

public interface FramePositioningControl extends javax.microedition.media.Control {
	int seek(int frame);

	int skip(int frames);

	long mapFrameToTime(int frame);

	int mapTimeToFrame(long time);
}
