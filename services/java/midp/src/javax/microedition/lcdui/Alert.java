/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.io.IOException;
import fw89.midp.Keys;

/* A screen with a message, shown until a key or its timeout; then its next screen. */
public class Alert extends Screen {
	public static final int FOREVER = -1;
	public static final Command DISMISS_COMMAND = new Command("", Command.OK, 0);
	String text;
	Image image;
	AlertType type;
	int timeout = FOREVER;
	Displayable nextDisplayable;
	long shownAt;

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
	}

	public int getDefaultTimeout() {
		return FOREVER;
	}

	public int getTimeout() {
		return timeout;
	}


	public void setString(String str) {
		text = str;
		repaintChrome();
	}

	public String getString() {
		return text;
	}

	public void setImage(Image img) {
		image = img;
		repaintChrome();
	}

	public Image getImage() {
		return image;
	}

	public void setIndicator(Gauge indicator) {
	}

	public Gauge getIndicator() {
		return null;
	}

	void keyEvent(int type, int keyCode) {
		if (type == 1 && timeout != FOREVER)
			dismiss();
		else if (type == 1 && (keyCode == Keys.softLeft() || keyCode == Keys.softRight() ||
		        Keys.gameAction(keyCode) == Canvas.FIRE))
			dismiss();
	}

	/* Without a listener a command of the MIDlet's only dismisses it (MIDP 2.0). */
	void fireCommand(Command c) {
		if (listener == null)
			dismiss();
		else
			super.fireCommand(c);
	}

	void dismiss() {
		Display d = display;
		if (d != null)
			d.setCurrent(nextDisplayable);
	}

	int paintContent(Graphics g, int y, int h) {
		int yy = y;
		if (image != null && image.getWidth() <= getWidth()) {
			g.drawImage(image, getWidth() / 2, yy, Graphics.HCENTER | Graphics.TOP);
			yy += image.getHeight() + 4;
		}
		if (text != null)
			yy = drawWrapped(g, text, 2, yy, getWidth() - 4, y + h - yy);
		return yy;
	}

	boolean commands() {
		return false;
	}
}
