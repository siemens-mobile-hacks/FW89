/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import fw89.midp.Native;

/* A line of text at the top of a Screen (drawn by the screen). One wider than the screen runs
   to the left and comes round again. */
public class Ticker {
	private static final int STEP_MS = 250, STEP = 8, GAP = 24;

	String text;
	private int offset;
	private boolean waiting; /* the next step is scheduled */

	public Ticker(String str) {
		if (str == null)
			throw new NullPointerException();
		text = str;
	}

	public void setString(String str) {
		if (str == null)
			throw new NullPointerException();
		text = str;
		offset = 0;
		repaint();
	}

	public String getString() {
		return text;
	}

	/* Asks for a paint of the ticker's line when the current screen has it. */
	private void repaint() {
		Display d = Display.instance();
		Displayable s = d == null ? null : d.getCurrent();
		if (s instanceof Screen && s.ticker == this)
			d.requestRepaint(s, 0, 0, s.getWidth(), ((Screen)s).tickerHeight());
	}

	/* The next paint asks for the step after it: a ticker that isn't painted stands still. */
	private final Runnable step = new Runnable() {
		public void run() {
			waiting = false;
			offset += STEP;
			repaint();
		}
	};

	void paint(Graphics g, int y, int w) {
		int width = g.getFont().stringWidth(text);
		if (width <= w - 4) {
			g.drawString(text, 2, y, Graphics.TOP | Graphics.LEFT);
			return;
		}
		if (offset >= width + GAP)
			offset = 0;
		g.drawString(text, 2 - offset, y, Graphics.TOP | Graphics.LEFT);
		g.drawString(text, 2 - offset + width + GAP, y, Graphics.TOP | Graphics.LEFT);
		Display d = Display.instance();
		if (!waiting && d != null) {
			waiting = true;
			d.schedule(step, Native.monotonicMs() + STEP_MS);
		}
	}
}
