/* SPDX-License-Identifier: MIT */
package com.siemens.mp.color_game;

/* The Siemens API's game canvas: MIDP 2.0's, whose key bits are the same. */
public abstract class GameCanvas extends javax.microedition.lcdui.game.GameCanvas {
	protected GameCanvas(boolean suppressKeyEvents) {
		super(suppressKeyEvents);
	}
}
