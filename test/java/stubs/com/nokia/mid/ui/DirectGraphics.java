/* SPDX-License-Identifier: MIT */
package com.nokia.mid.ui;

import javax.microedition.lcdui.Image;

public interface DirectGraphics {
	int FLIP_HORIZONTAL = 0x2000;
	int FLIP_VERTICAL = 0x4000;
	int ROTATE_90 = 90;
	int ROTATE_180 = 180;
	int ROTATE_270 = 270;
	int TYPE_USHORT_4444_ARGB = 4444;
	int TYPE_USHORT_565_RGB = 565;
	void drawImage(Image img, int x, int y, int anchor, int manipulation);
	void fillTriangle(int x1, int y1, int x2, int y2, int x3, int y3, int argbColor);
	void setARGBColor(int argbColor);
	void drawPixels(short[] pixels, boolean transparency, int offset, int scanlength, int x, int y, int width, int height, int manipulation, int format);
	void getPixels(short[] pixels, int offset, int scanlength, int x, int y, int width, int height, int format);
	int getNativePixelFormat();
}
