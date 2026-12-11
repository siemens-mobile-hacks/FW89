/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

import javax.microedition.lcdui.Canvas;

/* The Siemens API's form: MIDP's, with a dispatcher that sees the key presses first. */
public class Form extends javax.microedition.lcdui.Form {
	public Form() {
		super(null);
	}

	public Form(String title) {
		super(title);
	}

	public void setKeyDispatcher(KeyDispatcher dispatcher) {
		fw89KeyDispatcher(dispatcher);
	}

	/* The game action of a key, as Canvas.getGameAction. */
	public int getKeyAction(int keyCode) {
		return keyCode >= Canvas.KEY_NUM0 && keyCode <= Canvas.KEY_NUM9 ? Canvas.KEY_GAMES[keyCode - 48] : 0;
	}
}
