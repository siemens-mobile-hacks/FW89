/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

import javax.microedition.lcdui.Font;
import javax.microedition.lcdui.Graphics;

/* The Siemens API's "please wait" screen: its title and text in the middle of the screen. */
public class PleaseWait extends javax.microedition.lcdui.Canvas {
	private final String text;

	public PleaseWait(String title, String text) {
		setTitle(title);
		this.text = text;
	}

	protected void paint(Graphics g) {
		int w = getWidth(), h = getHeight();
		g.setColor(0xffffff);
		g.fillRect(0, 0, w, h);
		g.setColor(0);
		Font f = g.getFont();
		int y = h / 2 - f.getHeight();
		if (getTitle() != null)
			g.drawString(getTitle(), w / 2, y, Graphics.TOP | Graphics.HCENTER);
		if (text != null)
			g.drawString(text, w / 2, y + f.getHeight(), Graphics.TOP | Graphics.HCENTER);
	}
}
