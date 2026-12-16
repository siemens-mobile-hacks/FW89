/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

import fw89.midp.Keys;

/*
 * FW89's GameCanvas (doc/java.md): an off-screen image the size of the canvas that the game
 * draws into and flushes itself; the key states are polled from the display.
 */
public abstract class GameCanvas extends Canvas {
	public static final int UP_PRESSED = 1 << Canvas.UP;
	public static final int DOWN_PRESSED = 1 << Canvas.DOWN;
	public static final int LEFT_PRESSED = 1 << Canvas.LEFT;
	public static final int RIGHT_PRESSED = 1 << Canvas.RIGHT;
	public static final int FIRE_PRESSED = 1 << Canvas.FIRE;
	public static final int GAME_A_PRESSED = 1 << Canvas.GAME_A;
	public static final int GAME_B_PRESSED = 1 << Canvas.GAME_B;
	public static final int GAME_C_PRESSED = 1 << Canvas.GAME_C;
	public static final int GAME_D_PRESSED = 1 << Canvas.GAME_D;

	private Image buffer;
	private Graphics graphics;
	private boolean suppress;

	protected GameCanvas(boolean suppressKeyEvents) {
		suppress = suppressKeyEvents;
	}

	/* The bit of the key states for a key code, 0 when it is no game key. */
	public static int bitFor(int keyCode) {
		int game = Keys.gameAction(keyCode);
		return game == 0 ? 0 : 1 << game;
	}

	public Graphics getGraphics() {
		if (graphics == null) {
			buffer = Image.createImage(getWidth(), getHeight());
			graphics = buffer.getGraphics();
			Display d = Display.instance();
			if (d != null)
				d.track(graphics);
		}
		return graphics;
	}

	public void flushGraphics() {
		flushGraphics(0, 0, getWidth(), getHeight());
	}

	public void flushGraphics(int x, int y, int width, int height) {
		if (graphics == null)
			return;
		Display d = display;
		if (d == null)
			return;
		synchronized (d.lock) {
			if (d.getCurrent() != this)
				return;
			if (x == 0 && y == 0 && width == buffer.w && height == buffer.h && d.flushGame(buffer))
				return;
			d.blitToScreen(buffer, x, y, width, height, x, y);
			d.flushLocked(x, y, width, height);
		}
	}

	public int getKeyStates() {
		Display d = display;
		return d == null ? 0 : d.getKeyStates();
	}

	public void shown(javax.microedition.lcdui.Display d) {
		super.shown(d);
		d.clearKeyStates();
	}

	/* The stock Siemens phones suppress nothing: the S68's own Chess Master makes a
	   GameCanvas(true) and reads every key, the joystick too, from keyPressed alone. Other sets
	   get MIDP 2.0's rule, the game keys only; a soft key is none, whatever its game action. */
	public void keyEvent(int type, int keyCode) {
		if (!suppress || Keys.set() == Keys.SIEMENS || Keys.gameAction(keyCode) == 0 ||
		        Keys.isSoft(keyCode))
			super.keyEvent(type, keyCode);
	}

	/* MIDP 2.0: the off-screen buffer at (0, 0); a subclass's paint may call it. */
	public void paint(Graphics g) {
		if (buffer != null)
			g.drawImage(buffer, 0, 0, Graphics.TOP | Graphics.LEFT);
	}

	/* The event loop does not paint a game canvas: it shows the game's buffer as it is
	   (the game flushes it itself). */
	void paintInto(Graphics g) {
		if (graphics != null && display != null)
			display.blitToScreen(buffer, 0, 0, getWidth(), getHeight(), 0, 0);
	}
}
