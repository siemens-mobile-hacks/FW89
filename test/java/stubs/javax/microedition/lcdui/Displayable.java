/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public abstract class Displayable {
	public void addCommand(Command cmd) {}
	public void removeCommand(Command cmd) {}
	public void setCommandListener(CommandListener l) {}
	public int getWidth() { return 0; }
	public int getHeight() { return 0; }
	public boolean isShown() { return false; }
	public String getTitle() { return null; }
	public void setTitle(String s) {}
	public Ticker getTicker() { return null; }
	public void setTicker(Ticker ticker) {}
	protected void sizeChanged(int w, int h) {}
}
