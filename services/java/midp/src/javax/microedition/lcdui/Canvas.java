/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import fw89.midp.Keys;

/*
 * FW89's Canvas (doc/java.md): it paints straight into the screen's buffer; the event loop
 * flushes what was repainted. The key codes of the soft keys and the joystick are the suite's
 * set (fw89.midp.Keys); the game actions are the joystick's and the digits 2, 4, 6, 8, 5 (1, 3,
 * 7, 9 for A to D).
 */
public abstract class Canvas extends Displayable {
	public static final int UP = 1;
	public static final int DOWN = 6;
	public static final int LEFT = 2;
	public static final int RIGHT = 5;
	public static final int FIRE = 8;
	public static final int GAME_A = 9;
	public static final int GAME_B = 10;
	public static final int GAME_C = 11;
	public static final int GAME_D = 12;
	public static final int KEY_NUM0 = 48;
	public static final int KEY_NUM1 = 49;
	public static final int KEY_NUM2 = 50;
	public static final int KEY_NUM3 = 51;
	public static final int KEY_NUM4 = 52;
	public static final int KEY_NUM5 = 53;
	public static final int KEY_NUM6 = 54;
	public static final int KEY_NUM7 = 55;
	public static final int KEY_NUM8 = 56;
	public static final int KEY_NUM9 = 57;
	public static final int KEY_STAR = 42;
	public static final int KEY_POUND = 35;

	protected Canvas() {
	}

	protected abstract void paint(Graphics g);

	protected void keyPressed(int keyCode) {
	}

	protected void keyReleased(int keyCode) {
	}

	protected void keyRepeated(int keyCode) {
	}

	protected void pointerPressed(int x, int y) {
	}

	protected void pointerReleased(int x, int y) {
	}

	protected void pointerDragged(int x, int y) {
	}

	public int getGameAction(int keyCode) {
		return Keys.gameAction(keyCode);
	}

	public int getKeyCode(int gameAction) {
		return Keys.keyCode(gameAction);
	}

	public String getKeyName(int keyCode) {
		return Keys.name(keyCode);
	}

	public boolean hasPointerEvents() {
		return false;
	}

	public boolean hasPointerMotionEvents() {
		return false;
	}

	public boolean hasRepeatEvents() {
		return true;
	}

	/* The screen's size, or the size the suite's "Centre on screen" option gives (D74): what
	   paint's Graphics covers, what sizeChanged reports, a GameCanvas' buffer. */
	public int getWidth() {
		Display d = Display.instance();
		return d == null ? super.getWidth() : d.cw;
	}

	public int getHeight() {
		Display d = Display.instance();
		return d == null ? super.getHeight() : d.ch;
	}

	public void repaint() {
		repaint(0, 0, getWidth(), getHeight());
	}

	public void repaint(int x, int y, int width, int height) {
		Display d = display;
		if (d != null)
			d.requestRepaint(this, x, y, width, height);
	}

	public final void serviceRepaints() {
		Display.serviceRepaints(this);
	}

	private boolean fullScreen;

	public void setFullScreenMode(boolean mode) {
		/* The canvas has the same size in both modes (D74): nothing changes but the MIDlet is
		   told, by the event loop before the next paint. */
		if (mode == fullScreen)
			return;
		fullScreen = mode;
		resized = true;
		fw89.midp.Native.wake();
	}

	public boolean isDoubleBuffered() {
		return true;
	}

	public void copyArea(int sx, int sy, int width, int height, int ax, int ay, int anchor) {
		Display d = display;
		if (d == null)
			throw new IllegalStateException();
		d.copyArea(sx, sy, width, height, ax, ay, anchor);
	}

	protected void showNotify() {
	}

	protected void hideNotify() {
	}

	/* The event loop (Display): a key for this canvas; GameCanvas may take them silently. */
	public void keyEvent(int type, int keyCode) {
		if (type == 1)
			keyPressed(keyCode);
		else if (type == 2)
			keyReleased(keyCode);
		else if (type == 3)
			keyRepeated(keyCode);
	}

	/* Painted into the screen's buffer, flushed by the caller. */
	void paintInto(Graphics g) {
		paint(g);
	}
}
