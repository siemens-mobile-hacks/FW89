/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import javax.microedition.midlet.MIDlet;

public class Display {
	public static final int COLOR_BACKGROUND = 0;
	public static final int COLOR_FOREGROUND = 1;
	public static final int COLOR_HIGHLIGHTED_BACKGROUND = 2;
	public static final int COLOR_HIGHLIGHTED_FOREGROUND = 3;
	public static final int COLOR_BORDER = 4;
	public static final int COLOR_HIGHLIGHTED_BORDER = 5;
	public static Display getDisplay(MIDlet m) { return null; }
	public void setCurrent(Displayable nextDisplayable) {}
	public void setCurrent(Alert alert, Displayable nextDisplayable) {}
	public Displayable getCurrent() { return null; }
	public void callSerially(Runnable r) {}
	public void callScreenActivity(int eventType) {}
	public boolean isColor() { return false; }
	public int numColors() { return 0; }
	public int numAlphaLevels() { return 0; }
	public int getColor(int colorSpecifier) { return 0; }
	public void setColor(int colorSpecifier, int rgb) {}
	public boolean flashBacklight(int duration) { return false; }
	public boolean vibrate(int duration) { return false; }
}
