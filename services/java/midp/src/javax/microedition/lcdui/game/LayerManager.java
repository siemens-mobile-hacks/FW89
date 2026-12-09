/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

import java.util.Vector;

import javax.microedition.lcdui.Graphics;

public class LayerManager {
	Vector layers = new Vector();
	int viewX, viewY, viewW, viewH;

	public LayerManager() {
		viewW = Integer.MAX_VALUE;
		viewH = Integer.MAX_VALUE;
	}

	public void append(Layer l) {
		if (l == null)
			throw new NullPointerException();
		layers.removeElement(l);
		layers.insertElementAt(l, 0);
	}

	public void insert(Layer l, int index) {
		if (l == null)
			throw new NullPointerException();
		layers.removeElement(l);
		layers.insertElementAt(l, index);
	}

	public void remove(Layer l) {
		layers.removeElement(l);
	}

	public int getSize() {
		return layers.size();
	}

	public Layer getLayerAt(int index) {
		return (Layer)layers.elementAt(index);
	}

	public void paint(Graphics g, int x, int y) {
		int w = viewW == Integer.MAX_VALUE ? g.bw : viewW;
		int h = viewH == Integer.MAX_VALUE ? g.bh : viewH;
		g.setClip(x, y, w, h);
		g.clipRect(x, y, w, h);
		g.translate(x - viewX, y - viewY);
		for (int i = layers.size() - 1; i >= 0; i--) {
			Layer l = (Layer)layers.elementAt(i);
			if (l.visible && l.x + l.w > viewX && l.x < viewX + w && l.y + l.h > viewY &&
			        l.y < viewY + h)
				l.paint(g);
		}
		g.translate(-(x - viewX), -(y - viewY));
	}

	public void paint(Graphics g) {
		paint(g, 0, 0);
	}

	public void setViewWindow(int x, int y, int width, int height) {
		viewX = x;
		viewY = y;
		viewW = width;
		viewH = height;
	}
}
