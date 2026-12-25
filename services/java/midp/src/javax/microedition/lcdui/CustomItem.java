/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import fw89.midp.Keys;

/*
 * MIDP 2.0's item that paints itself (doc/java.md): the form gives it its preferred height at
 * the form's width and hands it the keys while it has the focus; up and down leave it when its
 * traverse() says so. No pointer.
 */
public abstract class CustomItem extends Item {
	protected static final int NONE = 0;
	protected static final int TRAVERSE_HORIZONTAL = 1;
	protected static final int TRAVERSE_VERTICAL = 2;
	protected static final int KEY_PRESS = 4;
	protected static final int KEY_RELEASE = 8;
	protected static final int KEY_REPEAT = 0x10;
	protected static final int POINTER_PRESS = 0x20;
	protected static final int POINTER_RELEASE = 0x40;
	protected static final int POINTER_DRAG = 0x80;

	private int lastW = -1, lastH = -1;
	private boolean inside;
	private boolean visible;
	private int pressed; /* the key keyPressed() heard last, whose release is due; 0: none */

	protected CustomItem(String label) {
		this.label = label;
	}

	public int getGameAction(int keyCode) {
		return Keys.gameAction(keyCode);
	}

	protected final int getInteractionModes() {
		return TRAVERSE_VERTICAL | KEY_PRESS | KEY_RELEASE | KEY_REPEAT;
	}

	protected abstract int getMinContentWidth();

	protected abstract int getMinContentHeight();

	protected abstract int getPrefContentWidth(int height);

	protected abstract int getPrefContentHeight(int width);

	protected void sizeChanged(int w, int h) {
	}

	protected final void invalidate() {
		super.repaint();
	}

	protected abstract void paint(Graphics g, int w, int h);

	protected final void repaint() {
		super.repaint();
	}

	protected final void repaint(int x, int y, int w, int h) {
		super.repaint();
	}

	protected boolean traverse(int dir, int viewportWidth, int viewportHeight, int[] visRect_inout) {
		return false;
	}

	protected void traverseOut() {
	}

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

	protected void showNotify() {
	}

	protected void hideNotify() {
	}

	/* The form's: the item came into view, or left it. */
	void visible(boolean on) {
		if (on == visible)
			return;
		visible = on;
		if (on)
			showNotify();
		else
			hideNotify();
	}

	private int contentHeight(int w) {
		int h = prefH > 0 ? prefH : getPrefContentHeight(w);
		return Math.max(h, getMinContentHeight());
	}

	int naturalWidth() {
		return Math.max(getPrefContentWidth(prefH), getMinContentWidth());
	}

	int naturalHeight() {
		return Math.max(getPrefContentHeight(prefW), getMinContentHeight());
	}

	int height(Form form, int w) {
		return labelHeight(form, w) + contentHeight(w);
	}

	void paint(Form form, Graphics g, int x, int y, int w, boolean focused) {
		int lh = labelHeight(form, w);
		if (label != null) {
			g.setColor(0);
			Screen.drawWrapped(g, label, x, y, w, Integer.MAX_VALUE);
		}
		int h = contentHeight(w);
		if (w != lastW || h != lastH) {
			lastW = w;
			lastH = h;
			sizeChanged(w, h);
		}
		int cx = g.getClipX(), cy = g.getClipY(), cw = g.getClipWidth(), ch = g.getClipHeight();
		int tx = g.getTranslateX(), ty = g.getTranslateY();
		g.clipRect(x, y + lh, w, h);
		g.translate(x, y + lh);
		Font f = g.getFont();
		int c = g.getColor();
		paint(g, w, h);
		g.setFont(f);
		g.setColor(c);
		g.setStrokeStyle(Graphics.SOLID);
		g.translate(tx - g.getTranslateX(), ty - g.getTranslateY());
		g.setClip(cx, cy, cw, ch);
		if (focused) {
			g.setColor(0x3050c0);
			g.drawRect(x, y + lh, w - 1, h - 1);
			g.setColor(c);
		}
	}

	boolean focusable() {
		return true;
	}

	/* The focus comes to the item, or moves in it, by Canvas.UP or DOWN (NONE: not by a key). */
	void enter(Form form, int dir) {
		int w = form.width();
		inside = traverse(dir, w, form.contentHeight(), new int[] {0, 0, w, contentHeight(w)});
	}

	boolean key(Form form, int type, int keyCode, int game) {
		if (game == Canvas.UP || game == Canvas.DOWN) {
			if (type != 1 && type != 3)
				return inside;
			enter(form, game);
			return inside;
		}
		if (super.key(form, type, keyCode, game))
			return true;
		if (type == 1) {
			pressed = keyCode;
			keyPressed(keyCode);
		} else if (type == 2 && keyCode == pressed) {
			pressed = 0;
			keyReleased(keyCode);
		} else if (type == 3)
			keyRepeated(keyCode);
		return true;
	}
}
