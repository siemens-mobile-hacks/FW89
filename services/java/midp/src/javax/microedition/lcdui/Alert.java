/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.io.IOException;
import fw89.midp.Keys;
import fw89.midp.Native;

/*
 * A screen with a message, shown until a key or its timeout. Its one command (DISMISS_COMMAND when
 * the MIDlet adds none) then goes to the listener, or without one the next screen comes. With two
 * commands or more, or a message to scroll, it stays until a key (MIDP 2.0).
 */
public class Alert extends Screen {
	public static final int FOREVER = -2;
	public static final Command DISMISS_COMMAND = new Command("", Command.OK, 0);
	String text;
	Image image;
	AlertType type;
	int timeout = FOREVER;
	Displayable nextDisplayable;
	long shownAt;
	private Gauge indicator;
	private int messageHeight = -1; /* the image's and the text's, -1: not measured */
	private int scrollY;

	public Alert(String title) {
		setTitle(title);
	}

	public Alert(String title, String alertText, Image alertImage, AlertType alertType) {
		setTitle(title);
		text = alertText;
		image = alertImage;
		type = alertType;
	}

	public AlertType getType() {
		return type;
	}

	public void setType(AlertType type) {
		this.type = type;
	}

	public void setTimeout(int time) {
		timeout = time < 0 ? FOREVER : time;
		Native.wake();
	}

	public int getDefaultTimeout() {
		return FOREVER;
	}

	public int getTimeout() {
		return timeout;
	}


	public void setString(String str) {
		text = str;
		messageHeight = -1;
		repaintChrome();
	}

	public String getString() {
		return text;
	}

	public void setImage(Image img) {
		image = img;
		messageHeight = -1;
		repaintChrome();
	}

	public Image getImage() {
		return image;
	}

	/* A gauge fit for an alert has nothing of a form's item: no owner, label, commands or layout. */
	public void setIndicator(Gauge g) {
		if (g != null && (g.interactive || g.form != null || g.alert != null && g.alert != this ||
		        g.label != null || g.commands.size() > 0 || g.commandListener != null ||
		        g.layout != Item.LAYOUT_DEFAULT || g.prefW != -1 || g.prefH != -1))
			throw new IllegalArgumentException();
		if (indicator != null)
			indicator.alert = null;
		indicator = g;
		if (g != null)
			g.alert = this;
		repaintChrome();
	}

	public Gauge getIndicator() {
		return indicator;
	}

	public void addCommand(Command cmd) {
		if (cmd != DISMISS_COMMAND)
			super.addCommand(cmd);
	}

	private int totalHeight() {
		if (messageHeight < 0)
			messageHeight = drawMessage(Item.dummyGraphics(), 0);
		return messageHeight + (indicator == null ? 0 : indicator.height(null, getWidth() - 4));
	}

	private boolean scrolls() {
		return totalHeight() > contentHeight();
	}

	/* Whether the timeout counts. */
	boolean timed() {
		return timeout != FOREVER && commands.size() < 2 && !scrolls();
	}

	void keyEvent(int type, int keyCode) {
		if (type != 1 && type != 3)
			return;
		int game = Keys.gameAction(keyCode);
		if ((game == Canvas.UP || game == Canvas.DOWN) && scrolls()) {
			int line = Font.getDefaultFont().getHeight(), most = totalHeight() - contentHeight();
			scrollY = game == Canvas.UP ? Math.max(0, scrollY - line) : Math.min(most, scrollY + line);
			repaintChrome();
		} else if (type == 1 && commands.size() < 2 &&
		        (game == Canvas.FIRE || Keys.isSoft(keyCode) || timed())) {
			dismiss();
		}
	}

	/* Without a listener any command only brings the next screen. */
	void fireCommand(Command c) {
		if (listener != null)
			super.fireCommand(c);
		else if (display != null)
			display.setCurrent(nextDisplayable);
	}

	/* A key or the timeout: the alert's only command. */
	void dismiss() {
		fireCommand(commands.size() == 0 ? DISMISS_COMMAND : (Command)commands.elementAt(0));
	}

	private int drawMessage(Graphics g, int y) {
		if (image != null && image.getWidth() <= getWidth()) {
			g.drawImage(image, getWidth() / 2, y, Graphics.HCENTER | Graphics.TOP);
			y += image.getHeight() + 4;
		}
		return text == null ? y : drawWrapped(g, text, 2, y, getWidth() - 4, Integer.MAX_VALUE);
	}

	int paintContent(Graphics g, int y, int h) {
		scrollY = Math.max(0, Math.min(scrollY, totalHeight() - h));
		g.clipRect(0, y, getWidth(), h);
		int yy = drawMessage(g, y - scrollY);
		if (indicator != null) {
			indicator.paint(null, g, 2, yy, getWidth() - 4, false);
			yy += indicator.height(null, getWidth() - 4);
		}
		return yy;
	}
}
