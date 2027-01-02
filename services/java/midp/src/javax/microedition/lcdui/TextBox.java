/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Vector;

import fw89.midp.Keys;
import fw89.midp.Native;

/*
 * FW89's text box (doc/java.md): a screen with the text and a caret, edited with the phone's
 * keys like its own editor (doc/ui/README.md, "Multi-tap editor"): the digit keys give their letters
 * (pressing again changes the letter, holding gives the digit), 1 a space, # goes on from small letters
 * to one capital and digits, which the line under the text shows, * gives signs. The soft keys are the
 * screen's commands, or OK when a form's field is edited, and Clear on the right while there is text
 * before the caret. Numeric constraints take the digits as they are, and * gives the signs they allow.
 * Up and down go a line up or down; text that can't be edited has no caret and starts at its first
 * line.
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

	/* The phone's own (ui/textinput/multitap.c). */
	private static final String[] LATIN = {".,?!'\"0+-()@/:_", " \n1", "abc2äàæåç", "def3éè", "ghi4ì",
	        "jkl5", "mno6öøòñ", "pqrs7ß", "tuv8üù", "wxyz9"};
	private static final String[] RUSSIAN = {LATIN[0], LATIN[1], "абвг2abc", "деёжзє3def", "ийкл4ghiї",
	        "мно5jkl", "прс6mno", "туфх7pqrs", "цчшщъ8tuv", "ыьэюя9wxyz"};
	/* What key 0 doesn't have and the font does. */
	private static final String SIGNS = "*#&%=;<>[]{}\\~^|£$¥¤§«»¿¡";
	static final long TAP_MS = 1000;

	String text;
	int max, constraints;
	int caret;
	private int top; /* the first line shown */
	/* Where the lines of wrapped start: after a '\n', or where the screen's width ends. */
	private int[] starts;
	private int lines;
	private String wrapped;
	int pendingDigit = -1, pendingIndex;
	private static final int SMALL = 0, ONE_CAPITAL = 1, CAPITALS = 2, DIGITS = 3;
	private int mode = SMALL;
	long pendingSince;
	TextField field; /* the form's field being edited, or null */
	private Displayable back; /* the screen the editing returns to */
	Command okCommand = new Command(word("OK", "ОК"), Command.OK, 0);
	Command clearCommand = new Command(word("Clear", "Стереть"), Command.CANCEL, 1);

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

	TextBox(TextField f, Displayable from) {
		this(f.label == null ? "" : f.label, f.text, f.max, f.constraints);
		field = f;
		back = from;
	}

	Vector softCommands() {
		if (field == null)
			return commands;
		Vector v = new Vector();
		v.addElement(okCommand);
		v.addElement(clearCommand);
		return v;
	}

	/* Whether the right soft key deletes in a MIDlet's own box: no other key does. The command that it
	   has without text is in the menu meanwhile. */
	private boolean clears() {
		return field == null && editable() && caret > 0;
	}

	/* The editor's keys do what their labels say, without a menu: keyEvent() takes them. */
	boolean softKey(int key, int type) {
		return field == null && !(key == Keys.softRight() && clears()) && super.softKey(key, type);
	}

	String leftLabel() {
		return field == null ? super.leftLabel() : okCommand.label;
	}

	String rightLabel() {
		return clears() ? clearCommand.label : super.rightLabel();
	}

	public String getString() {
		return text;
	}

	public void setString(String text) {
		if (text == null)
			text = "";
		if (text.length() > max)
			throw new IllegalArgumentException();
		commitPending();
		this.text = text;
		caret = text.length();
		top = 0;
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
		commitPending();
		if (text.length() > max)
			text = text.substring(0, max);
		caret = Math.min(caret, text.length());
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
		int at = TextField.place(text, position);
		setString(text.substring(0, at) + src + text.substring(at));
		caret = at + src.length();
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

	/* The phone's input language; an address and a password are Latin. */
	private boolean russian() {
		int t = constraints & CONSTRAINT_MASK;
		return t != EMAILADDR && t != URL && (constraints & PASSWORD) == 0 &&
		        "ru".equals(System.getProperty("fw89.input"));
	}

	/* What a digit key gives: a new line only where the text has lines. */
	private String letters(int digit) {
		if (digit == 1 && (field != null || (constraints & (CONSTRAINT_MASK | PASSWORD)) != ANY))
			return " 1";
		return (russian() ? RUSSIAN : LATIN)[digit];
	}

	/* As the phone's editor (mt_upper, mt_is_upper). */
	private static char upper(char c) {
		if (c >= 'a' && c <= 'z' || c >= 0xe0 && c <= 0xfe && c != 0xf7 || c >= 0x430 && c <= 0x44f)
			return (char)(c - 32);
		return c >= 0x450 && c <= 0x45f ? (char)(c - 80) : c;
	}

	private boolean afterCapital() {
		char c = caret > 0 ? text.charAt(caret - 1) : ' ';
		return c >= 'A' && c <= 'Z' || c >= 0xc0 && c <= 0xde && c != 0xd7 || c >= 0x400 && c <= 0x42f;
	}

	/* Ends the pending multi-tap letter. */
	void commitPending() {
		if (pendingDigit >= 0 && mode == ONE_CAPITAL && afterCapital())
			mode = SMALL;
		pendingDigit = -1;
	}

	private void nextMode() {
		commitPending();
		if (mode == SMALL)
			mode = afterCapital() ? CAPITALS : ONE_CAPITAL;
		else
			mode = mode == ONE_CAPITAL ? DIGITS : SMALL;
	}

	private final Runnable commit = new Runnable() {
		public void run() {
			commitPending();
			repaintChrome();
		}
	};

	private void scheduleCommit() {
		if (Display.instance() != null)
			Display.instance().schedule(commit, Native.monotonicMs() + TAP_MS);
	}

	void keyEvent(int type, int keyCode) {
		if (type != 1 && type != 3)
			return;
		int game = Keys.gameAction(keyCode);
		if (!editable()) {
			if (game == Canvas.UP || game == Canvas.DOWN) {
				wrap();
				top = Math.max(0, Math.min(top + (game == Canvas.UP ? -1 : 1), lines - rows(contentHeight())));
				repaintChrome();
			}
			return;
		}
		if (keyCode == Keys.softLeft() || keyCode == Keys.softRight()) {
			if (keyCode == Keys.softLeft())
				done();
			else
				delete();
			repaintChrome();
			return;
		}
		if (keyCode == Canvas.KEY_POUND) {
			if (type == 1 && !numeric())
				nextMode();
		} else if (keyCode == Canvas.KEY_STAR) {
			if (type == 1)
				typeSign();
		} else if (keyCode >= Canvas.KEY_NUM0 && keyCode <= Canvas.KEY_NUM9) {
			if (type == 1)
				typeKey(keyCode - Canvas.KEY_NUM0);
			else
				holdKey(keyCode - Canvas.KEY_NUM0);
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
			moveLine(game == Canvas.UP ? -1 : 1);
		}
		repaintChrome();
	}

	private static final int SIGN = 10; /* pendingDigit of a sign */

	/* The next sign the constraint allows at the caret; pressing again changes it. */
	private void typeSign() {
		if (pendingDigit != SIGN)
			commitPending();
		boolean again = again(SIGN);
		int t = constraints & CONSTRAINT_MASK, at = again ? caret - 1 : caret;
		String rest = again ? text.substring(0, at) + text.substring(caret) : text, signs = SIGNS;
		if (numeric())
			signs = t == PHONENUMBER ? "*+#" : at == 0 && !rest.startsWith("-") ? "-" : "";
		if (t == DECIMAL && rest.indexOf('.') < 0)
			signs = "." + signs;
		if (signs.length() == 0 || rest.length() >= max)
			return;
		choose(SIGN, signs, again);
	}

	/* Whether the key was pressed again in time to change its character. */
	private boolean again(int key) {
		return pendingDigit == key && Native.monotonicMs() - pendingSince < TAP_MS && caret > 0;
	}

	/* The first of a key's characters, or the next one in place of the pending one. */
	private void choose(int key, String from, boolean again) {
		pendingIndex = again ? (pendingIndex + 1) % from.length() : 0;
		if (again) {
			caret--;
			text = text.substring(0, caret) + text.substring(caret + 1);
		}
		char c = from.charAt(pendingIndex);
		insert(mode == ONE_CAPITAL || mode == CAPITALS ? upper(c) : c);
		pendingDigit = key;
		pendingSince = Native.monotonicMs();
		scheduleCommit();
	}

	private void insert(char c) {
		text = text.substring(0, caret) + c + text.substring(caret);
		caret++;
	}

	private void typeKey(int digit) {
		boolean again = again(digit);
		if (!again) {
			commitPending();
			if (text.length() >= max)
				return;
		}
		if (numeric() || mode == DIGITS)
			insert((char)('0' + digit));
		else
			choose(digit, letters(digit), again);
	}

	/* A held key: the digit itself, or the + that starts a number. */
	private void holdKey(int digit) {
		boolean plus = (constraints & CONSTRAINT_MASK) == PHONENUMBER && digit == 0 && caret == 1 &&
		        text.charAt(0) == '0';
		if (!plus && pendingDigit != digit)
			return;
		caret--;
		text = text.substring(0, caret) + text.substring(caret + 1);
		insert(plus ? '+' : (char)('0' + digit));
		commitPending();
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
			/* The MIDlet may have changed the field or its form meanwhile. */
			d.setCurrent(back);
			field.setString(text.substring(0, Math.min(text.length(), field.max)));
			if (field.form == back)
				field.notifyChanged();
		}
	}

	private boolean editable() {
		return (constraints & UNEDITABLE) == 0;
	}

	/* The text as it is painted: a password's letters are hidden but the one being chosen. */
	private String shownText() {
		return (constraints & PASSWORD) == 0 ? text :
		        TextField.mask(text, pendingDigit >= 0 ? caret - 1 : -1);
	}

	private void wrap() {
		String text = shownText();
		if (wrapped == text)
			return;
		Font f = Font.getDefaultFont();
		int n = text.length(), most = getWidth() - 4, width = 0;
		int[] at = new int[16];
		int count = 1;
		for (int i = 0; i < n; i++) {
			char c = text.charAt(i);
			int cw = c == '\n' ? 0 : f.charWidth(c), start = -1;
			if (c == '\n')
				start = i + 1;
			else if (width > 0 && width + cw > most)
				start = i;
			width = start < 0 ? width + cw : cw;
			if (start < 0)
				continue;
			if (count == at.length) {
				int[] more = new int[count * 2];
				System.arraycopy(at, 0, more, 0, count);
				at = more;
			}
			at[count++] = start;
		}
		starts = at;
		lines = count;
		wrapped = text;
	}

	private static int rows(int h) {
		return Math.max(1, h / Font.getDefaultFont().getHeight());
	}

	/* The end of a line's text, before its '\n'. */
	private int lineEnd(int line) {
		if (line == lines - 1)
			return text.length();
		int end = starts[line + 1];
		return wrapped.charAt(end - 1) == '\n' ? end - 1 : end;
	}

	private int lineOf(int pos) {
		int line = lines - 1;
		while (line > 0 && starts[line] > pos)
			line--;
		return line;
	}

	private void moveLine(int by) {
		wrap();
		int from = lineOf(caret), to = from + by;
		if (to < 0 || to >= lines)
			return;
		int end = lineEnd(to);
		/* The place after a line that goes on belongs to the next line. */
		if (to < lines - 1 && end == starts[to + 1])
			end--;
		caret = Math.min(starts[to] + caret - starts[from], end);
	}

	int paintContent(Graphics g, int y, int h) {
		wrap();
		String text = wrapped;
		Font f = g.getFont();
		int w = getWidth(), n = text.length();
		if (pendingDigit == SIGN && !numeric()) {
			h -= f.getHeight();
			g.drawString(SIGNS.substring(pendingIndex), 2, y + h, Graphics.TOP | Graphics.LEFT);
		} else if (mode != SMALL && !numeric()) {
			h -= f.getHeight();
			g.drawString(mode == DIGITS ? "123" : mode == CAPITALS ? russian() ? "АБВ" : "ABC" :
			        russian() ? "Абв" : "Abc", w - 2, y + h, Graphics.TOP | Graphics.RIGHT);
		}
		int rows = rows(h);
		/* The letter being chosen, or the one at the caret. */
		int cell = pendingDigit >= 0 && caret > 0 ? caret - 1 : caret, cellLine = lineOf(cell);
		if (editable())
			top = Math.max(cellLine - rows + 1, Math.min(top, cellLine));
		top = Math.max(0, Math.min(top, lines - rows));
		int yy = y;
		for (int i = top; i < lines && i < top + rows; i++, yy += f.getHeight()) {
			int s = starts[i];
			g.setColor(0);
			g.drawSubstring(text, s, lineEnd(i) - s, 2, yy, Graphics.TOP | Graphics.LEFT);
			if (!editable() || i != cellLine)
				continue;
			boolean letter = cell < n && text.charAt(cell) != '\n';
			int cx = 2 + f.substringWidth(text, s, cell - s);
			g.setColor(0x3050c0);
			g.fillRect(cx, yy, f.charWidth(letter ? text.charAt(cell) : ' '), f.getHeight());
			g.setColor(0xffffff);
			if (letter)
				g.drawSubstring(text, cell, 1, cx, yy, Graphics.TOP | Graphics.LEFT);
		}
		if (!editable() && lines > rows) {
			int bar = Math.max(8, h * rows / lines);
			g.setColor(0x808080);
			g.fillRect(w - 2, y + (h - bar) * top / (lines - rows), 2, bar);
		}
		return yy;
	}
}
