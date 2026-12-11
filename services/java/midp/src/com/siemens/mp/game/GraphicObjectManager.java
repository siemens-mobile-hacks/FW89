/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

import java.util.Vector;

import javax.microedition.lcdui.Image;

/* The Siemens API's list of graphic objects, drawn first to last onto an image from (x, y). */
public class GraphicObjectManager {
	private final Vector objects = new Vector();

	public GraphicObjectManager() {
	}

	public void addObject(GraphicObject gobject) {
		objects.addElement(gobject);
	}

	public void insertObject(GraphicObject gobject, int position) {
		objects.insertElementAt(gobject, position);
	}

	public int getObjectPosition(GraphicObject gobject) {
		return objects.indexOf(gobject);
	}

	public GraphicObject getObjectAt(int index) {
		return (GraphicObject)objects.elementAt(index);
	}

	public void deleteObject(GraphicObject gobject) {
		objects.removeElement(gobject);
	}

	public void deleteObject(int position) {
		objects.removeElementAt(position);
	}

	public void paint(Image image, int x, int y) {
		if (image == null)
			throw new IllegalArgumentException();
		int x0 = Math.max(x, 0), y0 = Math.max(y, 0);
		for (int i = 0; i < objects.size(); i++) {
			GraphicObject o = (GraphicObject)objects.elementAt(i);
			if (o.visible)
				o.draw(image.px, image.w, x0, y0, image.w, image.h, x, y);
		}
	}

	public void paint(ExtendedImage eimage, int x, int y) {
		paint(eimage.getImage(), x, y);
	}

	/* One byte per pixel (0 or not) to one bit, MSB first. */
	public static byte[] createTextureBits(int width, int height, byte[] texture) {
		byte[] out = new byte[(width * height + 7) / 8];
		for (int i = 0; i < width * height; i++) {
			if (texture[i] != 0)
				out[i >> 3] |= (byte)(0x80 >> (i & 7));
		}
		return out;
	}
}
