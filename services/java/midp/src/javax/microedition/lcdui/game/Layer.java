/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Graphics;

public abstract class Layer {
	int x, y, w, h;
	boolean visible = true;

	protected Layer(int width, int height) {
		w = width;
		h = height;
	}

	public int getWidth() {
		return w;
	}

	public int getHeight() {
		return h;
	}

	public void move(int dx, int dy) {
		x += dx;
		y += dy;
	}

	public int getX() {
		return x;
	}

	public int getY() {
		return y;
	}

	public void setPosition(int nx, int ny) {
		x = nx;
		y = ny;
	}

	public void setVisible(boolean visible) {
		this.visible = visible;
	}

	public boolean isVisible() {
		return visible;
	}

	public void paint(Graphics g) {
	}
}
