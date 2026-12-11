/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

/* What a GraphicObjectManager draws, first to last. */
public abstract class GraphicObject {
	boolean visible = true;

	protected GraphicObject() {
	}

	public void setVisible(boolean visible) {
		this.visible = visible;
	}

	public boolean getVisible() {
		return visible;
	}

	/* Draws the object into px (scan per line) within (x0, y0, x1, y1), its origin at (ox, oy). */
	abstract void draw(int[] px, int scan, int x0, int y0, int x1, int y1, int ox, int oy);
}
