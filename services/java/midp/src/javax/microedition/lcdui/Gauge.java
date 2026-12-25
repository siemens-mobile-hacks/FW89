/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public class Gauge extends Item {
	public static final int INDEFINITE = -1;
	public static final int CONTINUOUS_RUNNING = 1;
	public static final int INCREMENTAL_RUNNING = 2;
	public static final int CONTINUOUS_IDLE = 3;
	public static final int INCREMENTAL_IDLE = 4;

	boolean interactive;
	int value, max;
	Alert alert; /* the alert whose indicator it is, or null */

	public Gauge(String label, boolean interactive, int maxValue, int initialValue) {
		this.label = label;
		this.interactive = interactive;
		if (maxValue == INDEFINITE && interactive)
			throw new IllegalArgumentException();
		if (maxValue <= 0 && maxValue != INDEFINITE)
			throw new IllegalArgumentException();
		max = maxValue;
		setValue(initialValue);
	}

	public boolean isInteractive() {
		return interactive;
	}

	public int getMaxValue() {
		return max;
	}

	public void setMaxValue(int maxValue) {
		if (maxValue <= 0 && (maxValue != INDEFINITE || interactive))
			throw new IllegalArgumentException();
		if (maxValue == INDEFINITE && max != INDEFINITE)
			value = CONTINUOUS_IDLE;
		else if (maxValue != INDEFINITE)
			value = max == INDEFINITE ? 0 : Math.min(value, maxValue);
		max = maxValue;
		repaint();
	}

	public int getValue() {
		return value;
	}

	public void setValue(int value) {
		if (max == INDEFINITE) {
			if (value < CONTINUOUS_RUNNING || value > INCREMENTAL_IDLE)
				throw new IllegalArgumentException();
		} else {
			value = Math.max(0, Math.min(value, max));
		}
		this.value = value;
		repaint();
	}

	boolean focusable() {
		return interactive || super.focusable();
	}

	int height(Form form, int w) {
		return labelHeight(form, w) + 10;
	}

	void paint(Form form, Graphics g, int x, int y, int w, boolean focused) {
		if (label != null)
			y = Screen.drawWrapped(g, label, x, y, w, Integer.MAX_VALUE);
		if (max == INDEFINITE) {
			g.setColor(0x3050c0);
			g.fillRect(x + 2, y + 2, w - 4, 6);
			return;
		}
		g.setColor(0x808080);
		g.drawRect(x + 2, y + 1, w - 7, 7);
		g.setColor(focused ? 0x3050c0 : 0);
		g.fillRect(x + 3, y + 2, (int)((long)(w - 7) * value / max), 6);
	}

	boolean key(Form form, int type, int keyCode, int game) {
		if (type != 1)
			return false;
		if (interactive && game == Canvas.LEFT) {
			if (value > 0)
				setValue(value - 1);
			notifyChanged();
			return true;
		}
		if (interactive && game == Canvas.RIGHT) {
			if (value < max)
				setValue(value + 1);
			notifyChanged();
			return true;
		}
		return super.key(form, type, keyCode, game);
	}
}
