/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Vector;
import fw89.midp.Keys;

/*
 * FW89's form (doc/java.md): its items one below the other, scrolled so the focused one is in
 * view; up and down move the focus, the item takes the other keys.
 */
public class Form extends Screen {
	Vector items = new Vector();
	ItemStateListener stateListener;
	int focus = -1; /* the focused item, -1: none */
	int scrollY;

	public Form(String title) {
		setTitle(title);
	}

	public Form(String title, Item[] items) {
		setTitle(title);
		if (items != null) {
			for (int i = 0; i < items.length; i++) {
				if (items[i] == null)
					throw new NullPointerException();
				if (items[i].form != null)
					throw new IllegalStateException();
				append(items[i]);
			}
		}
	}

	public int append(Item item) {
		items.addElement(item);
		item.form = this;
		if (focus < 0 && item.focusable())
			focus = items.size() - 1;
		repaintChrome();
		return items.size() - 1;
	}

	public int append(String str) {
		return append(new StringItem(null, str));
	}

	public int append(Image img) {
		return append(new ImageItem(null, img, ImageItem.LAYOUT_DEFAULT, null));
	}

	public void insert(int itemNum, Item item) {
		items.insertElementAt(item, itemNum);
		item.form = this;
		if (focus >= itemNum)
			focus++;
		repaintChrome();
	}

	public void delete(int itemNum) {
		items.removeElementAt(itemNum);
		if (focus == itemNum)
			focus = -1;
		else if (focus > itemNum)
			focus--;
		repaintChrome();
	}

	public void deleteAll() {
		items.removeAllElements();
		focus = -1;
		repaintChrome();
	}

	public void set(int itemNum, Item item) {
		items.setElementAt(item, itemNum);
		item.form = this;
		repaintChrome();
	}

	public Item get(int itemNum) {
		return (Item)items.elementAt(itemNum);
	}

	public void setItemStateListener(ItemStateListener iListener) {
		stateListener = iListener;
	}

	public int size() {
		return items.size();
	}

	int width() {
		return getWidth() - 4;
	}

	/* The focused item's index if it can take the focus, else the first that can, else -1. */
	private int focusable(int from) {
		for (int i = 0; i < items.size(); i++) {
			int idx = (from + i + items.size()) % items.size();
			if (((Item)items.elementAt(idx)).focusable())
				return idx;
		}
		return -1;
	}

	void itemChanged(Item item) {
		if (stateListener != null)
			stateListener.itemStateChanged(item);
	}

	/* com.siemens.mp.lcdui.Form's: sees each key press before the form does. */
	com.siemens.mp.lcdui.KeyDispatcher dispatcher;

	public final void fw89KeyDispatcher(com.siemens.mp.lcdui.KeyDispatcher d) {
		dispatcher = d;
	}

	void keyEvent(int type, int keyCode) {
		if (type == 1 && dispatcher != null && dispatcher.keyEvent(keyCode)) {
			repaintChrome();
			return;
		}
		if (type != 1 && type != 3)
			return;
		int game = Keys.gameAction(keyCode);
		int n = items.size();
		if (n == 0)
			return;
		/* A CustomItem may traverse inside itself before the focus moves on. */
		if ((game == Canvas.UP || game == Canvas.DOWN) && focus >= 0 && focus < n &&
		        items.elementAt(focus) instanceof CustomItem &&
		        ((Item)items.elementAt(focus)).key(this, type, keyCode, game)) {
			repaintChrome();
			return;
		}
		if (game == Canvas.UP) {
			int f = focusable(focus - 1);
			if (f >= 0)
				focus = f;
			repaintChrome();
			return;
		}
		if (game == Canvas.DOWN) {
			int f = focusable(focus + 1);
			if (f >= 0)
				focus = f;
			repaintChrome();
			return;
		}
		if (focus >= 0 && focus < n) {
			Item item = (Item)items.elementAt(focus);
			if (item.key(this, type, keyCode, game)) {
				repaintChrome();
				return;
			}
		}
		/* The fire key on a form goes to the first item that takes the focus. */
		if (game == Canvas.FIRE) {
			int f = focusable(focus < 0 ? 0 : focus);
			if (f >= 0) {
				focus = f;
				((Item)items.elementAt(f)).key(this, type, keyCode, game);
				repaintChrome();
			}
		}
	}

	int paintContent(Graphics g, int y, int h) {
		int w = width();
		int n = items.size();
		int[] ys = new int[n + 1];
		int total = 0;
		for (int i = 0; i < n; i++) {
			ys[i] = total;
			total += ((Item)items.elementAt(i)).height(this, w);
		}
		ys[n] = total;
		/* Scroll so the focused item is in view. */
		int top = 0;
		if (focus >= 0 && focus < n) {
			int fy = ys[focus], fh = ys[focus + 1] - ys[focus];
			if (scrollY > fy)
				scrollY = fy;
			if (scrollY + h < fy + fh)
				scrollY = fy + fh - h;
			if (scrollY + h > total && total >= h)
				scrollY = total - h;
			top = scrollY;
		}
		if (total < h)
			top = 0;
		g.setClip(0, y, getWidth(), h);
		for (int i = 0; i < n; i++) {
			Item item = (Item)items.elementAt(i);
			int iy = y + ys[i] - top;
			if (iy + (ys[i + 1] - ys[i]) < y || iy > y + h)
				continue;
			g.translate(2, iy);
			g.setClip(-2, 0, getWidth(), ys[i + 1] - ys[i] + 1);
			g.setColor(0);
			item.paint(this, g, 0, 0, w, i == focus);
			g.translate(-2, -iy);
		}
		g.setClip(0, y, getWidth(), h);
		/* A scroll bar at the right. */
		if (total > h) {
			int bar = Math.max(8, h * h / total);
			int by = y + (h - bar) * top / (total - h);
			g.setColor(0x808080);
			g.fillRect(getWidth() - 2, by, 2, bar);
		}
		return y + h;
	}
}
