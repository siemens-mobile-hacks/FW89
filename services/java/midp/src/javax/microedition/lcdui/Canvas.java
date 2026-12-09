/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

/*
 * FW89's Canvas (doc/java.md): it paints straight into the screen's buffer; the event loop
 * flushes what was repainted. The phone's keys are its digits and its joystick: the game
 * actions map to the digit keys 2, 4, 6, 8 and 5 (and 1, 3, 7, 9 for A to D), so a MIDlet
 * finds them whichever way it asks.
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

	/* GAME_KEYS[game action] is the key code of the action's key; KEY_GAMES[digit] the game
	   action of a digit key. */
	static final int[] GAME_KEYS = new int[13];
	public static final int[] KEY_GAMES = new int[10];

	static {
		GAME_KEYS[UP] = KEY_NUM2;
		GAME_KEYS[LEFT] = KEY_NUM4;
		GAME_KEYS[RIGHT] = KEY_NUM6;
		GAME_KEYS[DOWN] = KEY_NUM8;
		GAME_KEYS[FIRE] = KEY_NUM5;
		GAME_KEYS[GAME_A] = KEY_NUM1;
		GAME_KEYS[GAME_B] = KEY_NUM3;
		GAME_KEYS[GAME_C] = KEY_NUM7;
		GAME_KEYS[GAME_D] = KEY_NUM9;
		KEY_GAMES[1] = GAME_A;
		KEY_GAMES[2] = UP;
		KEY_GAMES[3] = GAME_B;
		KEY_GAMES[4] = LEFT;
		KEY_GAMES[5] = FIRE;
		KEY_GAMES[6] = RIGHT;
		KEY_GAMES[7] = GAME_C;
		KEY_GAMES[8] = DOWN;
		KEY_GAMES[9] = GAME_D;
	}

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
		if (keyCode >= KEY_NUM0 && keyCode <= KEY_NUM9)
			return KEY_GAMES[keyCode - 48];
		return 0;
	}

	public int getKeyCode(int gameAction) {
		if (gameAction < 0 || gameAction >= GAME_KEYS.length || GAME_KEYS[gameAction] == 0)
			throw new IllegalArgumentException();
		return GAME_KEYS[gameAction];
	}

	public String getKeyName(int keyCode) {
		switch (keyCode) {
			case KEY_STAR:
				return "*";
			case KEY_POUND:
				return "#";
			case Display.KEY_SOFT_LEFT:
				return "Soft 1";
			case Display.KEY_SOFT_RIGHT:
				return "Soft 2";
			default:
				if (keyCode >= KEY_NUM0 && keyCode <= KEY_NUM9)
					return String.valueOf(keyCode - 48);
				return String.valueOf(keyCode);
		}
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

	public void repaint() {
		repaint(0, 0, getWidth(), getHeight());
	}

	public void repaint(int x, int y, int width, int height) {
		Display d = display;
		if (d != null)
			d.requestRepaint(this, x, y, width, height);
	}

	public final void serviceRepaints() {
		Display.serviceRepaintsStatic();
	}

	public void setFullScreenMode(boolean mode) {
		/* Always the whole screen (doc/java.md): nothing changes but the MIDlet is told. */
		sizeChanged(getWidth(), getHeight());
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
