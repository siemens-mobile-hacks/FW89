/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

import com.siemens.mp.game.Light;

/* The Siemens API's graphics extras. setAreaColor's arguments are inferred from the stock apps'
   calls (colour, then the rectangle; doc/java-siemens-api.md). */
public class Graphics {
	private Graphics() {
	}

	public static void setAreaColor(javax.microedition.lcdui.Graphics g, int color, int x, int y,
	        int width, int height) {
		int old = g.getColor();
		g.setColor(color);
		g.fillRect(x, y, width, height);
		g.setColor(old);
	}

	public static void setLightOn() {
		Light.setLightOn();
	}

	public static void setLightOff() {
		Light.setLightOff();
	}
}
