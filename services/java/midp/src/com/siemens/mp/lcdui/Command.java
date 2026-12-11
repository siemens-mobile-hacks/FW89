/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

/* The Siemens API's command: MIDP's, with an icon for the centre key that FW89 does not show. */
public class Command extends javax.microedition.lcdui.Command {
	private final char icon;

	public Command(String label, int commandType, int priority) {
		this(label, null, commandType, priority, (char)0);
	}

	public Command(String label, int commandType, int priority, char icon) {
		this(label, null, commandType, priority, icon);
	}

	public Command(String shortLabel, String longLabel, int commandType, int priority) {
		this(shortLabel, longLabel, commandType, priority, (char)0);
	}

	public Command(String shortLabel, String longLabel, int commandType, int priority, char icon) {
		super(shortLabel, longLabel, commandType, priority);
		this.icon = icon;
	}

	public char getCenterKeyIcon() {
		return icon;
	}
}
