/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

public abstract class GameCanvas extends Canvas {
	public static final int UP_PRESSED = 1 << 0;
	public static final int DOWN_PRESSED = 1 << 1;
	public static final int LEFT_PRESSED = 1 << 2;
	public static final int RIGHT_PRESSED = 1 << 3;
	public static final int FIRE_PRESSED = 1 << 4;
	public static final int GAME_A_PRESSED = 1 << 5;
	public static final int GAME_B_PRESSED = 1 << 6;
	public static final int GAME_C_PRESSED = 1 << 7;
	public static final int GAME_D_PRESSED = 1 << 8;
	protected GameCanvas(boolean suppressKeyEvents) {}
	protected Graphics getGraphics() { return null; }
	public void flushGraphics() {}
	public void flushGraphics(int x, int y, int width, int height) {}
	public int getKeyStates() { return 0; }
}
