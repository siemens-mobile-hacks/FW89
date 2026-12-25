/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Vector;
import fw89.midp.Keys;

/*
 * FW89's form (doc/java.md): its items one below the other. Up and down move the focus to the
 * next item that takes one when it is in view, else they scroll by a line; the focused item takes
 * the other keys, and its commands join the form's.
 */
public class Form extends Screen {
	Vector items = new Vector();
	ItemStateListener stateListener;
	int focus = -1; /* the focused item, -1: none */
	int scrollY;
	private Item entered; /* the item whose focus tellFocus() told */
	private int way; /* how the focus came to its item: Canvas.UP, DOWN or CustomItem.NONE */
	private boolean follow; /* the next paint scrolls the focused item into view */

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
		if (item == null)
			throw new NullPointerException();
		items.addElement(item);
		item.form = this;
		itemFocusable(item);
		repaintChrome();
		return items.size() - 1;
	}

	/* The first item that takes the focus gets it. The form still opens at its top, with the text
	   above that item. */
	void itemFocusable(Item item) {
		if (focus < 0 && item.focusable())
			focus = items.indexOf(item);
	}

	void setFocus(int i) {
		focus = i;
		follow = true;
	}

	/* The focused item's commands come first; they go to its own listener. */
	Vector softCommands() {
		Item item = focus >= 0 && focus < items.size() ? (Item)items.elementAt(focus) : null;
		if (item == null || item.commands.size() == 0)
			return commands;
		Vector all = new Vector();
		for (int i = 0; i < item.commands.size(); i++)
			all.addElement(item.commands.elementAt(i));
		for (int i = 0; i < commands.size(); i++) {
			if (!all.contains(commands.elementAt(i)))
				all.addElement(commands.elementAt(i));
		}
		return all;
	}

	void fireCommand(Command c) {
		Item item = focus >= 0 && focus < items.size() ? (Item)items.elementAt(focus) : null;
		if (item == null || !item.commands.contains(c))
			super.fireCommand(c);
		else if (item.commandListener != null)
			item.commandListener.commandAction(c, item);
	}

	public int append(String str) {
		return append(new StringItem(null, str));
	}

	public int append(Image img) {
		return append(new ImageItem(null, img, ImageItem.LAYOUT_DEFAULT, null));
	}

	public void insert(int itemNum, Item item) {
		if (item == null)
			throw new NullPointerException();
		items.insertElementAt(item, itemNum);
		item.form = this;
		if (focus >= itemNum)
			focus++;
		itemFocusable(item);
		repaintChrome();
	}

	private void leave(Item item) {
		item.form = null;
		if (item instanceof CustomItem)
			((CustomItem)item).visible(false);
	}

	void hideNotify() {
		for (int i = 0; i < items.size(); i++)
			if (items.elementAt(i) instanceof CustomItem)
				((CustomItem)items.elementAt(i)).visible(false);
	}

	public void delete(int itemNum) {
		leave(get(itemNum));
		items.removeElementAt(itemNum);
		if (focus == itemNum)
			focus = -1;
		else if (focus > itemNum)
			focus--;
		repaintChrome();
	}

	public void deleteAll() {
		for (int i = 0; i < items.size(); i++)
			leave(get(i));
		items.removeAllElements();
		focus = -1;
		scrollY = 0;
		repaintChrome();
	}

	public void set(int itemNum, Item item) {
		if (item == null)
			throw new NullPointerException();
		leave(get(itemNum));
		items.setElementAt(item, itemNum);
		item.form = this;
		if (focus == itemNum && !item.focusable())
			focus = -1;
		itemFocusable(item);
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

	/* The first item from FROM on, or back, that takes the focus, or -1. */
	private int focusable(int from, boolean down) {
		int n = items.size();
		for (int i = 0; i < n; i++) {
			int idx = (from + n + (down ? i : -i)) % n;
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
		tellFocus();
		int game = Keys.gameAction(keyCode);
		int n = items.size();
		if (n == 0)
			return;
		/* Only a CustomItem hears a release. */
		if (type == 2 && focus >= 0 && focus < n && items.elementAt(focus) instanceof CustomItem)
			((Item)items.elementAt(focus)).key(this, type, keyCode, game);
		if (type != 1 && type != 3)
			return;
		/* A CustomItem may traverse inside itself, and a group's mark move, before the focus
		   moves on. */
		if ((game == Canvas.UP || game == Canvas.DOWN) && focus >= 0 && focus < n) {
			Item item = (Item)items.elementAt(focus);
			boolean group = item instanceof ChoiceGroup && markInView((ChoiceGroup)item);
			if ((group || item instanceof CustomItem) && item.key(this, type, keyCode, game)) {
				follow |= group;
				repaintChrome();
				return;
			}
		}
		if (game == Canvas.UP || game == Canvas.DOWN) {
			move(game == Canvas.DOWN);
			repaintChrome();
			return;
		}
		if (focus >= 0 && focus < n) {
			Item item = (Item)items.elementAt(focus);
			if (item.key(this, type, keyCode, game)) {
				follow |= !inView(focus, places());
				repaintChrome();
				return;
			}
		}
		/* The fire key on a form goes to the first item that takes the focus. */
		if (game == Canvas.FIRE) {
			int f = focusable(focus < 0 ? 0 : focus, true);
			if (f >= 0) {
				setFocus(f);
				((Item)items.elementAt(f)).key(this, type, keyCode, game);
				repaintChrome();
			}
		}
	}

	/* The items' places from the form's top, then the end of the last. */
	private int[] places() {
		int n = items.size(), w = width();
		int[] ys = new int[n + 1];
		for (int i = 0; i < n; i++)
			ys[i + 1] = ys[i] + ((Item)items.elementAt(i)).height(this, w);
		return ys;
	}

	private boolean inView(int i, int[] ys) {
		return ys[i] < scrollY + contentHeight() && ys[i + 1] > scrollY;
	}

	/* Whether the focused group's marked choice is on the screen; else the keys scroll first. */
	private boolean markInView(ChoiceGroup c) {
		if (c.size() == 0)
			return false;
		int i = c.marked(), w = width(), top = places()[focus] + c.rowTop(i, w);
		return top < scrollY + contentHeight() && top + c.rowHeight(i, w) > scrollY;
	}

	/* A CustomItem hears that it got the focus or lost it, whatever moved it. */
	private void tellFocus() {
		Item now = focus >= 0 && focus < items.size() ? (Item)items.elementAt(focus) : null;
		Item before = entered;
		int dir = way;
		way = CustomItem.NONE;
		if (now == before)
			return;
		entered = now;
		if (before instanceof CustomItem)
			((CustomItem)before).traverseOut();
		if (now instanceof CustomItem)
			((CustomItem)now).enter(this, dir);
	}

	/* The focus reaches item i from above (down) or below. */
	private void enter(int i, boolean down) {
		setFocus(i);
		if (items.elementAt(i) instanceof ChoiceGroup) {
			ChoiceGroup c = (ChoiceGroup)items.elementAt(i);
			c.choice = down ? 0 : c.size() - 1;
		}
		way = down ? Canvas.DOWN : Canvas.UP;
	}

	/* Up or down: the next item that takes the focus when it starts in view or at its edge, so
	   that no text between is skipped; else a line of the form; at its end the other end's
	   item. */
	private void move(boolean down) {
		int n = items.size(), h = contentHeight(), next = down ? focus + 1 : (focus < 0 ? n : focus) - 1;
		int[] ys = places();
		int most = Math.max(0, ys[n] - h);
		/* The focused item itself, while it is still further on. */
		if (down && focus >= 0 && focus < n && ys[focus] >= scrollY + h)
			next = focus;
		while (next >= 0 && next < n && !((Item)items.elementAt(next)).focusable())
			next += down ? 1 : -1;
		if (next >= 0 && next < n && (down ? ys[next] <= scrollY + h : ys[next + 1] >= scrollY)) {
			enter(next, down);
		} else if (down ? scrollY < most : scrollY > 0) {
			int line = Font.getDefaultFont().getHeight();
			scrollY = down ? Math.min(most, scrollY + line) : Math.max(0, scrollY - line);
			follow = false;
		} else {
			next = focusable(down ? 0 : -1, down);
			if (next >= 0)
				enter(next, down);
		}
	}

	int paintContent(Graphics g, int y, int h) {
		tellFocus();
		int w = width();
		int n = items.size();
		int[] ys = places();
		int total = ys[n];
		if (follow && focus >= 0 && focus < n) {
			int fy = ys[focus], fh = ys[focus + 1] - fy;
			if (fh > h && items.elementAt(focus) instanceof ChoiceGroup) {
				ChoiceGroup c = (ChoiceGroup)items.elementAt(focus);
				int i = c.marked();
				if (c.size() > 0) {
					fh = c.rowTop(i, w) + c.rowHeight(i, w);
					if (i > 0) { /* the first one's label comes with it */
						fy += c.rowTop(i, w);
						fh = c.rowHeight(i, w);
					}
				}
			}
			if (scrollY + h < fy + fh)
				scrollY = fy + fh - h;
			if (scrollY > fy)
				scrollY = fy;
			follow = false;
		}
		int top = scrollY = Math.max(0, Math.min(scrollY, total - h));
		g.setClip(0, y, getWidth(), h);
		for (int i = 0; i < n; i++) {
			Item item = (Item)items.elementAt(i);
			int iy = y + ys[i] - top;
			if (item instanceof CustomItem)
				((CustomItem)item).visible(iy < y + h && iy + (ys[i + 1] - ys[i]) > y);
			if (iy + (ys[i + 1] - ys[i]) < y || iy > y + h)
				continue;
			g.translate(2, iy);
			g.setClip(-2, y - iy, getWidth(), h);
			g.clipRect(-2, 0, getWidth(), ys[i + 1] - ys[i] + 1);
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
