/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.io.IOException;

/* A screen with a message, shown until a key or its timeout; then its next screen. */
public class Alert extends Screen {
	public static final int FOREVER = -1;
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

	public int getType() {
		return type == null ? -1 : type == AlertType.INFO ? 1 : type == AlertType.WARNING ? 2 :
		        type == AlertType.ERROR ? 3 : type == AlertType.ALARM ? 4 : type == AlertType.CONFIRMATION ? 5 : -1;
	}

	public void setTimeout(int time) {
		timeout = time < 0 ? FOREVER : time;
	}

	public int getTimeout() {
		return timeout;
	}

	public AlertType getAlertType() {
		return type;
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
		else if (type == 1 && (keyCode == Display.KEY_SOFT_LEFT || keyCode == Display.KEY_SOFT_RIGHT ||
		        keyCode == Canvas.KEY_NUM5))
			dismiss();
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
			g.drawString(text, 2, yy, Graphics.TOP | Graphics.LEFT);
		return yy;
	}

	boolean commands() {
		return false;
	}
}
