/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public abstract class Item {
	public static final int PLAIN = 0;
	public static final int HYPERLINK = 1;
	public static final int BUTTON = 2;
	public void setLabel(String label) {}
	public String getLabel() { return null; }
	public void setLayout(int layout) {}
	public int getLayout() { return 0; }
	public void addCommand(Command cmd) {}
	public void removeCommand(Command cmd) {}
	public void setDefaultCommand(Command cmd) {}
	public void setItemCommandListener(ItemCommandListener l) {}
	public int getPreferredWidth() { return 0; }
	public int getPreferredHeight() { return 0; }
	public void setPreferredSize(int width, int height) {}
}
