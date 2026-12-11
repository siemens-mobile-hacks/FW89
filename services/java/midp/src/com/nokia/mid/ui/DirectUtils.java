/* SPDX-License-Identifier: MIT */
package com.nokia.mid.ui;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

import fw89.midp.NokiaGraphics;

/* Nokia UI API 1.1: mutable images that may be transparent, and DirectGraphics. */
public class DirectUtils {
	public static DirectGraphics getDirectGraphics(Graphics g) {
		if (g == null)
			throw new NullPointerException();
		return new NokiaGraphics(g);
	}

	public static Image createImage(byte[] imageData, int imageOffset, int imageLength) {
		Image img;
		try {
			img = Image.createImage(imageData, imageOffset, imageLength);
		} catch (java.io.IOException e) {
			throw new IllegalArgumentException(e.getMessage());
		}
		return Image.fw89MutableCopy(img);
	}

	public static Image createImage(int width, int height, int argb) {
		if (width <= 0 || height <= 0)
			throw new IllegalArgumentException();
		return Image.fw89Mutable(width, height, argb);
	}
}
