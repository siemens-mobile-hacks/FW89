/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public class Command {
	public static final int SCREEN = 1;
	public static final int BACK = 2;
	public static final int CANCEL = 3;
	public static final int OK = 4;
	public static final int HELP = 5;
	public static final int STOP = 6;
	public static final int EXIT = 7;
	public static final int ITEM = 8;

	String label, longLabel;
	int type, priority;

	public Command(String label, int commandType, int priority) {
		this(label, null, commandType, priority);
	}

	public Command(String shortLabel, String longLabel, int commandType, int priority) {
		if (shortLabel == null)
			throw new NullPointerException();
		if (commandType < SCREEN || commandType > ITEM)
			throw new IllegalArgumentException();
		label = shortLabel;
		this.longLabel = longLabel;
		type = commandType;
		this.priority = priority;
	}

	public String getLongLabel() {
		return longLabel;
	}

	public int getCommandType() {
		return type;
	}

	public String getLabel() {
		return label;
	}

	public int getPriority() {
		return priority;
	}
}
