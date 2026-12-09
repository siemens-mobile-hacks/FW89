/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public class Spacer extends Item {
	int w, h;

	public Spacer(int width, int height) {
		if (width < 0 || height < 0)
			throw new IllegalArgumentException();
		w = width;
		h = height;
	}

	public void setMinimumSize(int minWidth, int minHeight) {
		if (minWidth < 0 || minHeight < 0)
			throw new IllegalArgumentException();
		w = minWidth;
		h = minHeight;
	}

	int height(Form form, int width) {
		return h;
	}
}
