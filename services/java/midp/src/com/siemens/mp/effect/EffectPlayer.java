/* SPDX-License-Identifier: MIT */
package com.siemens.mp.effect;

import javax.microedition.media.Player;

/* A light or vibration effect, played as a Player (the stock apps start it as one). */
public interface EffectPlayer extends Player {
	void setMaxPlayTime(int ms);
}
