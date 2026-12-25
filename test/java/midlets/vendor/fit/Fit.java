/* SPDX-License-Identifier: MIT */
package fit;

import javax.microedition.lcdui.game.GameCanvas;

public abstract class Fit extends GameCanvas {
	protected Fit() {
		super(false);
		setFullScreenMode(true);
	}

	public static String fitted() {
		return "the jar's";
	}
}
