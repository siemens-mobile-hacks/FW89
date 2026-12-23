/* SPDX-License-Identifier: MIT */
package com.siemens.mp.effect;

import fw89.midp.Native;
import fw89.midp.SilentPlayer;

/*
 * The Siemens API's effects (doc/java-siemens-api.md): the effect numbers are not documented
 * and FW89 drives no illumination effects, so each one lights the screen when it is started
 * (the backlight request) and otherwise behaves as a SilentPlayer, which ends after a second.
 */
public class EffectManager {
	private EffectManager() {
	}

	public static EffectPlayer createPlayer(int effect) {
		return new Effect(effect);
	}

	static final class Effect extends SilentPlayer implements EffectPlayer {
		final int effect;
		int maxMs;

		Effect(int effect) {
			super("effect/" + effect);
			this.effect = effect;
		}

		public void setMaxPlayTime(int ms) {
			maxMs = ms;
		}

		public void start() throws javax.microedition.media.MediaException {
			Native.backlight(maxMs);
			super.start();
		}
	}
}
