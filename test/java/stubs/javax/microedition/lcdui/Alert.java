/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public class Alert extends Screen {
	public static final int FOREVER = -2;
	public static final AlertType INFO = null;
	public static final AlertType WARNING = null;
	public static final AlertType ERROR = null;
	public static final AlertType ALARM = null;
	public static final AlertType CONFIRMATION = null;
	public Alert(String title) {}
	public Alert(String title, String alertText, Image alertImage, AlertType alertType) {}
	public int getDefaultTimeout() { return 0; }
	public int getTimeout() { return 0; }
	public void setTimeout(int time) {}
	public Image getImage() { return null; }
	public void setImage(Image img) {}
	public String getString() { return null; }
	public void setString(String str) {}
	public void setIndicator(Gauge indicator) {}
	public Gauge getIndicator() { return null; }
	public AlertType getType() { return null; }
	public void setType(AlertType type) {}
	public void setCommandListener(CommandListener listener) {}
}
