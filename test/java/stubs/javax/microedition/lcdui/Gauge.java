/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public class Gauge extends Item {
	public static final int INDEFINITE = -1;
	public static final int CONTINUOUS_RUNNING = 1;
	public static final int INCREMENTAL_UPDATING = 2;
	public static final int INCREMENTAL_IDLE = 3;
	public Gauge(String label, boolean interactive, int maxValue, int initialValue) {}
	public void setValue(int value) {}
	public int getValue() { return 0; }
	public void setMaxValue(int maxValue) {}
	public int getMaxValue() { return 0; }
	public boolean isInteractive() { return false; }
}
