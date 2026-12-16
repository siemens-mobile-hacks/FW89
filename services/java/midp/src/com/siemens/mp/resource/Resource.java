/* SPDX-License-Identifier: MIT */
package com.siemens.mp.resource;

/*
 * The Siemens API's theme resources. FW89 has none of the stock phone's icon font: the icons and
 * special characters are 0 (nothing is drawn for them). The colours are inferred from the stock
 * apps' use (0 background, 1 text, 2 highlight; doc/java-siemens-api.md); others are black.
 */
public class Resource {
	private static final int[] COLORS = {0xffffff, 0x000000, 0x3050c0};

	public Resource() {
	}

	/* With no firmware language catalogue, keep the application's label. */
	public static String getLocalizedText(String label) {
		return label;
	}

	public static String getMenuText(String label) {
		return getLocalizedText(label);
	}

	public static javax.microedition.lcdui.Image getBitmap(String name) {
		try {
			return javax.microedition.lcdui.Image.createImage(name);
		} catch (java.io.IOException missing) {
			return null;
		}
	}

	/* A static suite image supplies one frame. No firmware theme art is bundled. */
	public static javax.microedition.lcdui.Image[] getAnimation(String name) {
		javax.microedition.lcdui.Image image = getBitmap(name);
		return image == null ? null : new javax.microedition.lcdui.Image[] {image};
	}

	public static javax.microedition.lcdui.Image getBackgroundImage(int id) {
		return null;
	}

	public static char getCenterKeyIcon(int id) {
		return 0;
	}

	public static char getSpecialCharacter(int id) {
		return 0;
	}

	public static int getColor(int id) {
		return id >= 0 && id < COLORS.length ? COLORS[id] : 0;
	}
}
