/* SPDX-License-Identifier: MIT */
package com.siemens.mp.media.control;

import com.siemens.mp.media.Control;

public interface VolumeControl extends Control {
	void setMute(boolean mute);

	boolean isMuted();

	int setLevel(int level);

	int getLevel();
}
