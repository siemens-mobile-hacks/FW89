/* SPDX-License-Identifier: MIT */
package com.siemens.mp.color_game;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/* The Siemens API's MIDP 2.0-like game layer, for MIDP 1.0 phones (doc/java-siemens-api.md). */
public abstract class Layer {
	int x, y, w, h;
	boolean visible = true;
	private Image image;

	protected Layer(int width, int height) {
		if (width < 0 || height < 0)
			throw new IllegalArgumentException();
		w = width;
		h = height;
	}

	protected Layer(Image image) {
		this(image.getWidth(), image.getHeight());
		this.image = image;
	}

	protected Image getLayerImage() {
		return image;
	}

	protected void setLayerImage(Image image) {
		if (image == null)
			throw new NullPointerException();
		this.image = image;
	}

	protected void copyAllLayerVariables(Layer l) {
		l.x = x;
		l.y = y;
		l.w = w;
		l.h = h;
		l.visible = visible;
		l.image = image;
	}

	public final int getHeight() {
		return h;
	}

	public final int getWidth() {
		return w;
	}

	public final int getX() {
		return x;
	}

	public final int getY() {
		return y;
	}

	public final boolean isVisible() {
		return visible;
	}

	public void move(int dx, int dy) {
		x += dx;
		y += dy;
	}

	public abstract void paint(Graphics g);

	public void setHeight(int height) {
		if (height < 0)
			throw new IllegalArgumentException();
		h = height;
	}

	public void setWidth(int width) {
		if (width < 0)
			throw new IllegalArgumentException();
		w = width;
	}

	public void setPosition(int x, int y) {
		this.x = x;
		this.y = y;
	}

	public void setVisible(boolean visible) {
		this.visible = visible;
	}
}
