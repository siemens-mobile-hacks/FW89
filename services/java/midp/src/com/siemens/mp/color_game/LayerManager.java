/* SPDX-License-Identifier: MIT */
package com.siemens.mp.color_game;

import java.util.Vector;

import javax.microedition.lcdui.Graphics;

/* The Siemens API's layer manager: index 0 is drawn last (nearest), through the view window. */
public class LayerManager {
	private final Vector layers = new Vector();
	private int vx, vy, vw = 1 << 20, vh = 1 << 20;

	public LayerManager() {
	}

	public void append(Layer l) {
		if (l == null)
			throw new NullPointerException();
		layers.removeElement(l);
		layers.addElement(l);
	}

	public Layer getLayerAt(int index) {
		return (Layer)layers.elementAt(index);
	}

	public int getSize() {
		return layers.size();
	}

	public void insert(Layer l, int index) {
		if (l == null)
			throw new NullPointerException();
		layers.removeElement(l);
		layers.insertElementAt(l, index);
	}

	public void remove(Layer l) {
		if (l == null)
			throw new NullPointerException();
		layers.removeElement(l);
	}

	public void setViewWindow(int x, int y, int width, int height) {
		if (width < 0 || height < 0)
			throw new IllegalArgumentException();
		vx = x;
		vy = y;
		vw = width;
		vh = height;
	}

	public void paint(Graphics g, int x, int y) {
		int cx = g.getClipX(), cy = g.getClipY(), cw = g.getClipWidth(), ch = g.getClipHeight();
		g.clipRect(x, y, vw, vh);
		g.translate(x - vx, y - vy);
		for (int i = layers.size() - 1; i >= 0; i--) {
			Layer l = (Layer)layers.elementAt(i);
			if (l.visible)
				l.paint(g);
		}
		g.translate(vx - x, vy - y);
		g.setClip(cx, cy, cw, ch);
	}
}
