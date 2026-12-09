/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Vector;


/*
 * FW89's items (doc/java.md): laid out by the Form, one below the other; an item paints itself
 * into the form's graphics and takes the keys when it is the form's focus.
 */
public abstract class Item {
	public static final int PLAIN = 0;
	public static final int HYPERLINK = 1;
	public static final int BUTTON = 2;

	String label;
	Form form; /* the form showing the item */
	Vector commands = new Vector();
	Command defaultCommand;
	ItemCommandListener commandListener;

	Item() {
	}

	public String getLabel() {
		return label;
	}

	public void setLabel(String label) {
		this.label = label;
		repaint();
	}

	public int getPreferredWidth() {
		return -1;
	}

	public int getPreferredHeight() {
		return -1;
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
		return getPreferredHeight() > 0 ? getPreferredHeight() : Font.getDefaultFont().getHeight();
	}

	/* Paints the item at (x, y) in the form's graphics; focused items may highlight. */
	void paint(Form form, Graphics g, int x, int y, int w, boolean focused) {
	}

	boolean focusable() {
		return false;
	}

	/* A key (press) for the focused item; true when it was used. */
	boolean key(Form form, int type, int keyCode, int game) {
		if (type == 1 && (game == Canvas.FIRE || keyCode == Display.KEY_SOFT_LEFT) &&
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
