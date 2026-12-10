/* SPDX-License-Identifier: MIT */
package javax.microedition.media;

public interface VolumeControl extends Control {
	void setMute(boolean mute);

	boolean isMute();

	int setLevel(int level);

	int getLevel();
}
