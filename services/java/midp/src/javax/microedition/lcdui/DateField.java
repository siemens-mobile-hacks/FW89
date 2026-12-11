/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Calendar;
import java.util.Date;
import java.util.TimeZone;

/* MIDP's date and time item; FW89 shows its value and does not edit it. */
public class DateField extends Item {
	public static final int DATE = 1;
	public static final int TIME = 2;
	public static final int DATE_TIME = 3;

	private int mode;
	private Date date;
	private final TimeZone zone;

	public DateField(String label, int mode) {
		this(label, mode, null);
	}

	public DateField(String label, int mode, TimeZone timeZone) {
		setInputMode(mode);
		this.label = label;
		zone = timeZone != null ? timeZone : TimeZone.getDefault();
	}

	public Date getDate() {
		return date;
	}

	public void setDate(Date date) {
		this.date = date;
		repaint();
	}

	public int getInputMode() {
		return mode;
	}

	public void setInputMode(int mode) {
		if (mode != DATE && mode != TIME && mode != DATE_TIME)
			throw new IllegalArgumentException();
		this.mode = mode;
		repaint();
	}

	private static String two(int v) {
		return v < 10 ? "0" + v : String.valueOf(v);
	}

	String text() {
		if (date == null)
			return "-";
		Calendar c = Calendar.getInstance(zone);
		c.setTime(date);
		String d = two(c.get(Calendar.DAY_OF_MONTH)) + "." + two(c.get(Calendar.MONTH) + 1) + "." +
		        c.get(Calendar.YEAR);
		String t = two(c.get(Calendar.HOUR_OF_DAY)) + ":" + two(c.get(Calendar.MINUTE));
		return mode == DATE ? d : mode == TIME ? t : d + " " + t;
	}

	int height(Form form, int w) {
		return labelHeight(form, w) + Screen.drawWrapped(Item.dummyGraphics(), text(), 0, 0, w - 4,
		        Integer.MAX_VALUE) + 2;
	}

	void paint(Form form, Graphics g, int x, int y, int w, boolean focused) {
		if (label != null)
			y = Screen.drawWrapped(g, label, x, y, w, Integer.MAX_VALUE);
		g.setColor(0);
		Screen.drawWrapped(g, text(), x + 4, y, w - 4, Integer.MAX_VALUE);
	}
}
