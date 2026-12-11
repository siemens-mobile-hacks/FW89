/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

import java.io.IOException;

import fw89.midp.Bitmaps;
import fw89.midp.FileConn;

/*
 * The Siemens API's image files and pixels (doc/java-siemens-api.md). Files are named as on the
 * stock phones ("0:/x.png", "4:\\x.png"); FW89 reads PNG only and writes BMP only.
 */
public class Image extends com.siemens.mp.ui.Image {
	public static final int FILE_BMP = 1;
	public static final int FILE_JPG = 2;

	protected Image() {
	}

	static String path(String name) throws IOException {
		String p = name.startsWith("/") ? name : FileConn.hostPath(name);
		if (p == null)
			throw new IOException("no such root: " + name);
		return p;
	}

	public static javax.microedition.lcdui.Image createImageFromFile(String filename,
	        boolean ScaleToFullScreen) throws IOException {
		byte[] b = Bitmaps.readFile(path(filename));
		javax.microedition.lcdui.Image img = javax.microedition.lcdui.Image.createImage(b, 0, b.length);
		if (!ScaleToFullScreen)
			return img;
		javax.microedition.lcdui.Display d = javax.microedition.lcdui.Display.instance();
		if (d == null || (img.w <= d.sw && img.h <= d.sh))
			return img;
		/* Down to the screen, the aspect kept. */
		int w = d.sw, h = img.h * d.sw / img.w;
		if (h > d.sh) {
			h = d.sh;
			w = img.w * d.sh / img.h;
		}
		return Bitmaps.scale(img, 0, 0, img.w, img.h, Math.max(w, 1), Math.max(h, 1));
	}

	public static javax.microedition.lcdui.Image createImageFromFile(String filename,
	        int ScaleToWidth, int ScaleToHeight) throws IOException {
		byte[] b = Bitmaps.readFile(path(filename));
		javax.microedition.lcdui.Image img = javax.microedition.lcdui.Image.createImage(b, 0, b.length);
		if (ScaleToWidth <= 0 && ScaleToHeight <= 0)
			return img;
		int w = ScaleToWidth > 0 ? ScaleToWidth : img.w * ScaleToHeight / img.h;
		int h = ScaleToHeight > 0 ? ScaleToHeight : img.h * ScaleToWidth / img.w;
		return Bitmaps.scale(img, 0, 0, img.w, img.h, Math.max(w, 1), Math.max(h, 1));
	}

	/* Arguments as the stock apps pass them: the region (x, y, width, height) of the image and
	   the size it is scaled to (inferred from PhotoEditor's calls; no documentation). */
	public static javax.microedition.lcdui.Image clipAndScaleImage(javax.microedition.lcdui.Image image,
	        int x, int y, int width, int height, int scaleWidth, int scaleHeight) {
		return Bitmaps.scale(image, x, y, width, height, scaleWidth, scaleHeight);
	}

	public static int getPixelColor(javax.microedition.lcdui.Image image, int x, int y) {
		if (x < 0 || y < 0 || x >= image.w || y >= image.h)
			throw new IllegalArgumentException();
		return image.px[y * image.w + x];
	}

	public static void setPixelColor(javax.microedition.lcdui.Image image, int x, int y, int color) {
		if (x < 0 || y < 0 || x >= image.w || y >= image.h)
			throw new IllegalArgumentException();
		image.px[y * image.w + x] = color;
		if ((color >>> 24) != 255)
			image.alpha = true;
	}

	public static void writeBmpToFile(javax.microedition.lcdui.Image image, String filename)
	        throws IOException {
		Bitmaps.writeBmp(image, path(filename));
	}

	/* type 1 BMP, 2 JPEG (as the stock apps use it); FW89 has no JPEG encoder. */
	public static void writeImageToFile(javax.microedition.lcdui.Image image, String filename,
	        int type) throws IOException {
		if (type != FILE_BMP)
			throw new IOException("no encoder for file type " + type);
		writeBmpToFile(image, filename);
	}
}
