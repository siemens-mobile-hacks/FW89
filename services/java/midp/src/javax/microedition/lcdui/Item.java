/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Vector;
import fw89.midp.Keys;


/*
 * FW89's items (doc/java.md): laid out by the Form, one below the other; an item paints itself
 * into the form's graphics and takes the keys when it is the form's focus.
 */
public abstract class Item {
	public static final int PLAIN = 0;
	public static final int HYPERLINK = 1;
	public static final int BUTTON = 2;
	public static final int LAYOUT_DEFAULT = 0;
	public static final int LAYOUT_LEFT = 1;
	public static final int LAYOUT_RIGHT = 2;
	public static final int LAYOUT_CENTER = 3;
	public static final int LAYOUT_TOP = 0x10;
	public static final int LAYOUT_BOTTOM = 0x20;
	public static final int LAYOUT_VCENTER = 0x30;
	public static final int LAYOUT_NEWLINE_BEFORE = 0x100;
	public static final int LAYOUT_NEWLINE_AFTER = 0x200;
	public static final int LAYOUT_SHRINK = 0x400;
	public static final int LAYOUT_EXPAND = 0x800;
	public static final int LAYOUT_VSHRINK = 0x1000;
	public static final int LAYOUT_VEXPAND = 0x2000;
	public static final int LAYOUT_2 = 0x4000;

	String label;
	Form form; /* the form showing the item */
	Vector commands = new Vector();
	Command defaultCommand;
	ItemCommandListener commandListener;
	int layout;
	int prefW = -1, prefH = -1; /* the MIDlet's preferred size, -1: none */

	Item() {
	}

	public String getLabel() {
		return label;
	}

	public void setLabel(String label) {
		this.label = label;
		repaint();
	}

	/* The items are laid out one below the other (doc/java.md): the layout is kept and
	   ImageItem follows its horizontal part. */
	public int getLayout() {
		return layout;
	}

	public void setLayout(int layout) {
		this.layout = layout;
		repaint();
	}

	public int getPreferredWidth() {
		return prefW >= 0 ? prefW : naturalWidth();
	}

	public int getPreferredHeight() {
		return prefH >= 0 ? prefH : naturalHeight();
	}

	/* The size the item wants when the MIDlet locks none. */
	int naturalWidth() {
		return 0;
	}

	int naturalHeight() {
		return Font.getDefaultFont().getHeight();
	}

	public void setPreferredSize(int width, int height) {
		if (width < -1 || height < -1)
			throw new IllegalArgumentException();
		prefW = width;
		prefH = height;
		repaint();
	}

	public int getMinimumWidth() {
		return 0;
	}

	public int getMinimumHeight() {
		return 0;
	}

	public void notifyStateChanged() {
		notifyChanged();
	}

	public void addCommand(Command cmd) {
		if (cmd == null)
			throw new NullPointerException();
		if (!commands.contains(cmd)) {
			int i = 0;
			while (i < commands.size() && ((Command)commands.elementAt(i)).priority <= cmd.priority)
				i++;
			commands.insertElementAt(cmd, i);
		}
		if (form != null)
			form.itemFocusable(this);
		repaint();
	}

	public void removeCommand(Command cmd) {
		commands.removeElement(cmd);
		if (defaultCommand == cmd)
			defaultCommand = null;
		repaint();
	}

	public void setDefaultCommand(Command cmd) {
		if (cmd != null && !commands.contains(cmd))
			addCommand(cmd);
		defaultCommand = cmd;
	}

	public void setItemCommandListener(ItemCommandListener l) {
		commandListener = l;
	}

	void repaint() {
		Display d = Display.instance();
		if (d != null)
			d.requestRepaint(d.getCurrent(), 0, 0, d.sw, d.sh);
	}

	/* The height of the item when painted at width w. */
	int height(Form form, int w) {
		return prefH > 0 ? prefH : Font.getDefaultFont().getHeight();
	}

	/* Paints the item at (x, y) in the form's graphics; focused items may highlight. */
	void paint(Form form, Graphics g, int x, int y, int w, boolean focused) {
	}

	/* Its commands are offered while it has the focus. */
	boolean focusable() {
		return commands.size() > 0;
	}

	static void highlight(Graphics g, int x, int y, int w, int h) {
		int c = g.getColor();
		g.setColor(0xd0e0ff);
		g.fillRect(x, y, w, h);
		g.setColor(c);
	}

	/* A key (press) for the focused item; true when it was used. */
	boolean key(Form form, int type, int keyCode, int game) {
		if (type == 1 && (game == Canvas.FIRE || keyCode == Keys.softLeft()) &&
		        defaultCommand != null && commandListener != null) {
			commandListener.commandAction(defaultCommand, this);
			return true;
		}
		return false;
	}

	int labelHeight(Form form, int w) {
		if (label == null)
			return 0;
		return Screen.drawWrapped(dummyGraphics(), label, 0, 0, w, Integer.MAX_VALUE);
	}

	private static Graphics dummy;

	static Graphics dummyGraphics() {
		if (dummy == null)
			dummy = new Graphics(new int[1], 1, 1, 1);
		return dummy;
	}

	void notifyChanged() {
		Display d = Display.instance();
		if (d != null && d.getCurrent() instanceof Form)
			((Form)d.getCurrent()).itemChanged(this);
	}
}
