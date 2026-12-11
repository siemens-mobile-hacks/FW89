/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

import javax.microedition.lcdui.Canvas;
import fw89.midp.Keys;

/* The Siemens API's form: MIDP's, with a dispatcher that sees the key presses first. */
public class Form extends javax.microedition.lcdui.Form {
	public Form() {
		super(null);
	}

	public Form(String title) {
		super(title);
	}

	/* An item that takes no focus; FW89's form lays it out as any other. */
	public int appendStaticItem(javax.microedition.lcdui.Item item) {
		return append(item);
	}

	public void setKeyDispatcher(KeyDispatcher dispatcher) {
		fw89KeyDispatcher(dispatcher);
	}

	/* The game action of a key, as Canvas.getGameAction. */
	public int getKeyAction(int keyCode) {
		return Keys.gameAction(keyCode);
	}
}
