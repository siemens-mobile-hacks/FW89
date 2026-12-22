/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

/*
 * FW89's high-level screens (doc/java.md): the ticker and the title above, the content, the
 * soft keys' labels below, all drawn into the display's buffer in Java.
 */
public abstract class Screen extends Displayable {
	Screen() {
	}

	/* The content, between y and the bottom of the area: returns its end. */
	abstract int paintContent(Graphics g, int y, int h);

	/* Whether the screen shows the soft key bar (an alert without commands does not). */
	boolean commands() {
		return true;
	}

	int tickerHeight() {
		return ticker != null ? Font.getDefaultFont().getHeight() + 2 : 0;
	}

	int titleHeight() {
		return title != null ? Font.getDefaultFont().getHeight() + 2 : 0;
	}

	int softkeyHeight() {
		return commands() && softCommands().size() > 0 ? Font.getDefaultFont().getHeight() : 0;
	}

	/* The y of the content and its height. */
	int contentTop() {
		return tickerHeight() + titleHeight();
	}

	int contentHeight() {
		return getHeight() - contentTop() - softkeyHeight();
	}

	void paintInto(Graphics g) {
		int w = getWidth();
		Font f = Font.getDefaultFont();
		int y = 0;
		g.setColor(0xffffff);
		g.fillRect(0, 0, w, getHeight());
		if (ticker != null) {
			g.setColor(0);
			g.fillRect(0, y, w, f.getHeight() + 1);
			g.setColor(0xffffff);
			g.drawString(clip(ticker.text, g.getFont(), w - 4), 2, y, Graphics.TOP | Graphics.LEFT);
			y += f.getHeight() + 2;
		}
		if (title != null) {
			g.setColor(0x3050c0);
			g.fillRect(0, y, w, f.getHeight() + 2);
			g.setColor(0xffffff);
			g.drawString(clip(title, g.getFont(), w - 4), 2, y + 1, Graphics.TOP | Graphics.LEFT);
			y += f.getHeight() + 2;
		}
		g.setColor(0);
		paintContent(g, y, contentHeight());
		if (softkeyHeight() > 0 && display != null)
			display.drawSoftkeys(g, this);
	}

	static String clip(String s, Font f, int w) {
		int end = 0, width = 0;
		while (end < s.length()) {
			width += f.charWidth(s.charAt(end));
			if (width > w)
				return s.substring(0, Math.max(1, end));
			end++;
		}
		return s;
	}

	/* Draws text in lines of at most w pixels from (x, y), as many as fit in h pixels; returns
	   the y after the last line. */
	static int drawWrapped(Graphics g, String s, int x, int y, int w, int h) {
		Font f = g.getFont();
		int start = 0, n = s.length(), lineHeight = f.getHeight();
		while (start < n && h >= lineHeight) {
			int end = start, width = 0, space = -1;
			while (end < n) {
				char c = s.charAt(end);
				if (c == '\n')
					break;
				width += f.charWidth(c);
				if (width > w)
					break;
				if (c == ' ')
					space = end;
				end++;
			}
			int lineEnd = end, next = end;
			if (end < n && s.charAt(end) == '\n') {
				next = end + 1;
			} else if (end < n) {
				if (end == start) {
					lineEnd = next = end + 1;
				} else if (space >= start && s.charAt(end) != ' ') {
					lineEnd = space;
					next = space + 1;
				}
				while (next < n && s.charAt(next) == ' ')
					next++;
			}
			g.drawSubstring(s, start, lineEnd - start, x, y, Graphics.TOP | Graphics.LEFT);
			y += lineHeight;
			h -= lineHeight;
			start = next;
		}
		return y;
	}
}
