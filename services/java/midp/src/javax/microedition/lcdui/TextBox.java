/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import fw89.midp.Midp;

/*
 * FW89's text box (doc/java.md): a screen with the text and a caret, edited with the phone's
 * keys as a multi-tap editor: the digit keys give their letters (pressing again changes the
   letter), 0 a space, * the next case, # deletes; the soft keys are the screen's commands,
 * or OK and Clear when it has none. Numeric constraints take the digits as they are.
 */
public class TextBox extends Screen {
	public static final int ANY = 0;
	public static final int EMAILADDR = 1;
	public static final int NUMERIC = 2;
	public static final int PHONENUMBER = 3;
	public static final int URL = 4;
	public static final int DECIMAL = 5;
	public static final int PASSWORD = 0x10000;
	public static final int UNEDITABLE = 0x20000;
	public static final int SENSITIVE = 0x40000;
	public static final int NON_PREDICTIVE = 0x80000;
	public static final int INITIAL_CAPS_WORD = 0x100000;
	public static final int INITIAL_CAPS_SENTENCE = 0x200000;
	public static final int CONSTRAINT_MASK = 0xffff;

	static final String[] LETTERS = {" 0", ".,?!'1-()/:;\"", "abc2", "def3", "ghi4", "jkl5",
	        "mno6", "pqrs7", "tuv8", "wxyz9"};
	static final long TAP_MS = 1000;

	String text;
	int max, constraints;
	int caret;
	int pendingDigit = -1, pendingIndex;
	int upper; /* 0: lower, 1: upper, 2: digits */
	long pendingSince;
	TextField field; /* the form's field being edited, or null */
	Command okCommand = new Command("OK", Command.OK, 0);
	Command clearCommand = new Command("Clear", Command.CANCEL, 1);

	public TextBox(String title, String text, int maxSize, int constraints) {
		setTitle(title);
		if (maxSize <= 0)
			throw new IllegalArgumentException();
		max = maxSize;
		this.constraints = constraints;
		this.text = text == null ? "" : text;
		if (this.text.length() > max)
			throw new IllegalArgumentException();
		caret = this.text.length();
	}

	TextBox(TextField f) {
		this(f.label == null ? "" : f.label, f.text, f.max, f.constraints);
		field = f;
	}

	public String getString() {
		return text;
	}

	public void setString(String text) {
		if (text == null)
			text = "";
		if (text.length() > max)
			throw new IllegalArgumentException();
		this.text = text;
		caret = text.length();
		repaintChrome();
	}

	public int size() {
		return text.length();
	}

	public int getMaxSize() {
		return max;
	}

	public int setMaxSize(int maxSize) {
		if (maxSize <= 0)
			throw new IllegalArgumentException();
		max = maxSize;
		if (text.length() > max)
			text = text.substring(0, max);
		return max;
	}

	public int getCaretPosition() {
		return caret;
	}

	public void setConstraints(int constraints) {
		this.constraints = constraints;
	}

	public int getConstraints() {
		return constraints;
	}

	public void setChars(char[] data, int offset, int length) {
		setString(new String(data, offset, length));
	}

	public void setInitialInputMode(String characterSubset) {
	}

	public int getChars(char[] data) {
		if (data.length < text.length())
			throw new ArrayIndexOutOfBoundsException();
		text.getChars(0, text.length(), data, 0);
		return text.length();
	}

	public void insert(String src, int position) {
		setString(text.substring(0, position) + src + text.substring(position));
		caret = position + src.length();
	}

	public void insert(char[] data, int offset, int length, int position) {
		insert(new String(data, offset, length), position);
	}

	public void delete(int offset, int length) {
		setString(text.substring(0, offset) + text.substring(offset + length));
		caret = offset;
	}

	private boolean numeric() {
		int t = constraints & CONSTRAINT_MASK;
		return t == NUMERIC || t == PHONENUMBER || t == DECIMAL;
	}

	/* Ends the pending multi-tap letter. */
	void commitPending() {
		pendingDigit = -1;
	}

	private void scheduleCommit() {
		final TextBox box = this;
		Display.schedule(new Runnable() {
			public void run() {
				box.commitPending();
				box.repaintChrome();
			}
		}, System.currentTimeMillis() + TAP_MS);
	}

	void keyEvent(int type, int keyCode) {
		if (type != 1 && type != 3)
			return;
		if ((constraints & UNEDITABLE) != 0)
			return;
		int game = 0;
		if (keyCode >= Canvas.KEY_NUM0 && keyCode <= Canvas.KEY_NUM9)
			game = Canvas.KEY_GAMES[keyCode - 48];
		if (keyCode == Display.KEY_SOFT_LEFT || keyCode == Display.KEY_SOFT_RIGHT) {
			/* The display's chrome takes these when the screen has commands. */
			if (commands.size() > 0)
				return;
			if (keyCode == Display.KEY_SOFT_LEFT)
				done();
			else
				delete();
			repaintChrome();
			return;
		}
		if (keyCode == Canvas.KEY_POUND) {
			delete();
		} else if (keyCode == Canvas.KEY_STAR) {
			upper = (upper + 1) % 3;
		} else if (keyCode >= Canvas.KEY_NUM0 && keyCode <= Canvas.KEY_NUM9) {
			int digit = keyCode - 48;
			if (numeric()) {
				typeDigit(digit, (char)('0' + digit));
			} else if (upper == 2) {
				typeDigit(digit, (char)('0' + digit));
				upper = 0;
			} else if (digit == 0) {
				typeDigit(0, ' ');
			} else {
				if (digit == pendingDigit && System.currentTimeMillis() - pendingSince < TAP_MS) {
					pendingIndex = (pendingIndex + 1) % LETTERS[digit].length();
					replacePending(LETTERS[digit].charAt(pendingIndex));
				} else {
					pendingIndex = 0;
					typeDigit(digit, LETTERS[digit].charAt(0));
					pendingDigit = digit;
				}
				pendingSince = System.currentTimeMillis();
				scheduleCommit();
			}
		} else if (game == Canvas.LEFT) {
			commitPending();
			if (caret > 0)
				caret--;
		} else if (game == Canvas.RIGHT) {
			commitPending();
			if (caret < text.length())
				caret++;
		} else if (game == Canvas.UP || game == Canvas.DOWN) {
			commitPending();
		} else if (keyCode == Canvas.KEY_POUND) {
			delete();
		}
		repaintChrome();
	}

	private void typeDigit(int digit, char c) {
		if (pendingDigit >= 0 && pendingDigit != digit)
			commitPending();
		if (text.length() >= max || caret >= max)
			return;
		char ch = c;
		if (upper == 1 && ch >= 'a' && ch <= 'z')
			ch = (char)(ch - 'a' + 'A');
		if (numeric()) {
			int t = constraints & CONSTRAINT_MASK;
			if (c == '.' && t != DECIMAL)
				return;
			if (t == NUMERIC && c == '.')
				return;
		}
		text = text.substring(0, caret) + ch + text.substring(caret);
		caret++;
	}

	private void replacePending(char c) {
		if (caret == 0)
			return;
		char ch = c;
		if (upper == 1 && ch >= 'a' && ch <= 'z')
			ch = (char)(ch - 'a' + 'A');
		text = text.substring(0, caret - 1) + ch + text.substring(caret);
	}

	private void delete() {
		commitPending();
		if (caret > 0) {
			text = text.substring(0, caret - 1) + text.substring(caret);
			caret--;
		}
	}

	void done() {
		commitPending();
		Display d = display;
		if (d == null)
			return;
		if (field != null) {
			field.setString(text);
			Displayable back = field.form;
			d.setCurrent(back);
			field.notifyChanged();
		}
	}

	int paintContent(Graphics g, int y, int h) {
		Font f = g.getFont();
		int lines = Math.max(1, h / f.getHeight());
		int w = getWidth();
		int[] ends = new int[lines + 1];
		/* The lines of the text as wrapped: the caret's line is the last shown when needed. */
		int start = 0, n = text.length(), line = 0;
		int[] starts = new int[n + 1];
		while (start < n && line < lines) {
			int end = start;
			while (end < n && f.substringWidth(text, start, end + 1 - start) <= w - 4)
				end++;
			if (end == start)
				end++;
			starts[line] = start;
			ends[line] = end;
			line++;
			start = end;
		}
		int last = line;
		/* If the caret is past the shown lines, shift the window. */
		while (last > 0 && caret > ends[last - 1] && ends[last - 1] < n) {
			for (int i = 1; i < last; i++) {
				starts[i - 1] = starts[i];
				ends[i - 1] = ends[i];
			}
			int s = ends[last - 2];
			int e = s;
			while (e < n && f.substringWidth(text, s, e + 1 - s) <= w - 4)
				e++;
			if (e == s)
				e++;
			starts[last - 1] = s;
			ends[last - 1] = e;
			if (e >= caret)
				break;
		}
		int yy = y;
		for (int i = 0; i < last; i++) {
			int s = starts[i], e = Math.min(ends[i], n);
			boolean caretHere = caret >= s && caret <= e;
			String lineText = text.substring(s, e);
			g.setColor(0);
			g.drawString(lineText, 2, yy, Graphics.TOP | Graphics.LEFT);
			if (caretHere) {
				int cx = 2 + f.substringWidth(text, s, caret - s);
				int next = caret < n ? caret + 1 : caret;
				int cw = caret < n ? f.substringWidth(text, caret, next - caret) : f.charWidth(' ');
				if (pendingDigit >= 0 && caret > s) {
					cx = 2 + f.substringWidth(text, s, caret - 1 - s);
					cw = f.substringWidth(text, caret - 1, caret - 1 - s + 1);
				}
				g.setColor(0x3050c0);
				g.fillRect(cx, yy, cw, f.getHeight());
				g.setColor(0xffffff);
				int cs = pendingDigit >= 0 && caret > s ? caret - 1 : caret;
				if (cs < n)
					g.drawString(text.substring(cs, cs + 1), cx, yy, Graphics.TOP | Graphics.LEFT);
			}
			yy += f.getHeight();
		}
		if (upper == 1)
			g.drawString("Abc", w - 2, y + last * f.getHeight(), Graphics.TOP | Graphics.RIGHT);
		else if (upper == 2)
			g.drawString("123", w - 2, y + last * f.getHeight(), Graphics.TOP | Graphics.RIGHT);
		return yy;
	}
}
