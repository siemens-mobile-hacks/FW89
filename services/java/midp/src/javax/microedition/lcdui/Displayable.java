/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Vector;

import fw89.midp.Native;
import fw89.midp.Keys;

/*
 * What the display shows (doc/java.md): its commands in priority order, shown on the two soft
 * keys (the right one takes the first command that goes back or ends, the left one opens the
 * menu of all of them when there is more than one).
 */
public abstract class Displayable {
	Vector commands = new Vector();
	CommandListener listener;
	String title;
	Ticker ticker;
	boolean shown;
	boolean resized; /* sizeChanged() is due (Display.runWork) */
	public Display display; /* public for the game package (doc/java.md) */

	/* MIDP throws for null; games written for Siemens and Motorola phones add a null command
	   at their start (doc/java.md, "Games"), so it is ignored. */
	public void addCommand(Command cmd) {
		if (cmd == null)
			return;
		synchronized (commands) {
			if (!commands.contains(cmd)) {
				int i = 0;
				while (i < commands.size() &&
				        ((Command)commands.elementAt(i)).priority <= cmd.priority)
					i++;
				commands.insertElementAt(cmd, i);
			}
		}
		repaintChrome();
	}

	public void removeCommand(Command cmd) {
		if (cmd == null)
			return;
		commands.removeElement(cmd);
		repaintChrome();
	}

	public void setCommandListener(CommandListener l) {
		listener = l;
		repaintChrome();
	}

	public boolean isShown() {
		return shown || display != null && display.firstScreen(this);
	}

	public String getTitle() {
		return title;
	}

	public void setTitle(String s) {
		title = s;
		repaintChrome();
	}

	public Ticker getTicker() {
		return ticker;
	}

	public void setTicker(Ticker ticker) {
		this.ticker = ticker;
		repaintChrome();
	}

	public int getWidth() {
		return Native.screenWidth();
	}

	public int getHeight() {
		return Native.screenHeight();
	}

	protected void sizeChanged(int w, int h) {
	}

	void repaintChrome() {
		if (display != null && shown)
			display.requestRepaint(this, 0, 0, getWidth(), getHeight());
	}

	public void shown(Display d) {
		display = d;
		shown = true;
	}

	void hidden() {
		shown = false;
	}

	void showNotify() {
	}

	void hideNotify() {
	}

	/* A key for this screen: the display's chrome took the soft keys already. */
	void keyEvent(int type, int keyCode) {
	}

	/* Paints the screen into the display's buffer; the flush is the display's. */
	abstract void paintInto(Graphics g);

	/* The commands the soft keys and their menu offer. */
	Vector softCommands() {
		return commands;
	}

	/* The first command of a kind that leaves a screen, for the right soft key. */
	Command rightCommand() {
		Vector commands = softCommands();
		for (int i = 0; i < commands.size(); i++) {
			Command c = (Command)commands.elementAt(i);
			if (c.type == Command.BACK || c.type == Command.EXIT || c.type == Command.CANCEL ||
			        c.type == Command.STOP)
				return c;
		}
		return null;
	}

	/* The left soft key's label, with commands to offer. */
	String leftLabel() {
		Vector commands = softCommands();
		return commands.size() == 1 ? ((Command)commands.elementAt(0)).label : word("Menu", "Меню");
	}

	/* The right soft key's label, or null. */
	String rightLabel() {
		Command c = softCommands().size() > 1 ? rightCommand() : null;
		return c == null ? null : c.label;
	}

	/* A word of the library's own in the phone's language. */
	static String word(String english, String russian) {
		return "ru".equals(System.getProperty("com.siemens.language")) ? russian : english;
	}

	/* A soft key: the right one runs the leaving command, the left one opens the menu; with
	   one command the left key runs it. */
	boolean softKey(int key, int type) {
		Vector commands = softCommands();
		/* Without commands the keys are the screen's (a game's canvas reads them). */
		if (commands.size() == 0)
			return false;
		if (type != 1)
			return true;
		Command run = null;
		if (key == Keys.softRight() && commands.size() > 1)
			run = rightCommand();
		if (run == null && commands.size() == 1)
			run = (Command)commands.elementAt(0);
		if (run != null) {
			fireCommand(run);
			return true;
		}
		Display.instance().openMenu(this);
		return true;
	}

	void fireCommand(Command c) {
		CommandListener l = listener;
		if (l != null)
			l.commandAction(c, this);
	}
}
