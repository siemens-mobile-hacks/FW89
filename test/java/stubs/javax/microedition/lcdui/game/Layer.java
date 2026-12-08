/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

public abstract class Layer {
	public int getWidth() { return 0; }
	public int getHeight() { return 0; }
	public int getX() { return 0; }
	public int getY() { return 0; }
	public void setPosition(int x, int y) {}
	public void setVisible(boolean visible) {}
	public boolean isVisible() { return false; }
	public void paint(javax.microedition.lcdui.Graphics g) {}
}
