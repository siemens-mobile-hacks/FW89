/* SPDX-License-Identifier: MIT */
package com.nokia.mid.ui;

import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Command;
import javax.microedition.lcdui.CommandListener;

/*
 * Nokia's full-screen Canvas (Nokia UI API 1.1, doc/java-vendor-api.md). FW89's canvases have
 * no title or soft key bar anyway (their size: D74); the soft keys are this canvas's keys.
 * Nokia's throws on commands; FW89 ignores them, since games written for several phones add
 * them unconditionally.
 */
public abstract class FullCanvas extends Canvas {
	public static final int KEY_SOFTKEY1 = -6;
	public static final int KEY_SOFTKEY2 = -7;
	public static final int KEY_SOFTKEY3 = -5;
	public static final int KEY_SEND = -10;
	public static final int KEY_END = -11;
	public static final int KEY_UP_ARROW = -1;
	public static final int KEY_DOWN_ARROW = -2;
	public static final int KEY_LEFT_ARROW = -3;
	public static final int KEY_RIGHT_ARROW = -4;

	protected FullCanvas() {
	}

	public void addCommand(Command cmd) {
	}

	public void setCommandListener(CommandListener l) {
	}
}
