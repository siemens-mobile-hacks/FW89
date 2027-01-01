/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import fw89.midp.Keys;

/* FW89's text field (doc/java.md): shown by the form, edited in a TextBox of the display's
   when chosen. */
public class TextField extends Item {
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

	String text = "";
	int max, constraints;

	public TextField(String label, String text, int maxSize, int constraints) {
		this.label = label;
		this.max = checkMax(maxSize);
		this.constraints = checkConstraints(constraints);
		if (text != null)
			setString(text);
	}

	private static int checkMax(int maxSize) {
		if (maxSize <= 0)
			throw new IllegalArgumentException();
		return maxSize;
	}

	private static int checkConstraints(int c) {
		int t = c & CONSTRAINT_MASK;
		if (t < ANY || t > DECIMAL)
			throw new IllegalArgumentException();
		return c;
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
		repaint();
	}

	public int size() {
		return text.length();
	}

	public int getMaxSize() {
		return max;
	}

	public int setMaxSize(int maxSize) {
		max = checkMax(maxSize);
		if (text.length() > max)
			text = text.substring(0, max);
		return max;
	}

	public int getCaretPosition() {
		return text.length();
	}

	public void setConstraints(int constraints) {
		this.constraints = checkConstraints(constraints);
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
		int at = place(text, position);
		setString(text.substring(0, at) + src + text.substring(at));
	}

	/* Where insert() puts a string: a position outside the text is its nearer end (MIDP 2.0). */
	static int place(String text, int position) {
		return Math.max(0, Math.min(position, text.length()));
	}

	public void insert(char[] data, int offset, int length, int position) {
		insert(new String(data, offset, length), position);
	}

	public void delete(int offset, int length) {
		setString(text.substring(0, offset) + text.substring(offset + length));
	}

	boolean editable() {
		return (constraints & UNEDITABLE) == 0;
	}

	boolean focusable() {
		return editable() || super.focusable();
	}

	int height(Form form, int w) {
		return labelHeight(form, w) + boxHeight() + 1;
	}

	/* One line of text in its frame: the end of a longer one. */
	private static int boxHeight() {
		return Font.getDefaultFont().getHeight() + 2;
	}

	private String shownText() {
		return (constraints & PASSWORD) == 0 ? text : mask(text, -1);
	}

	/* A password's stars, with the letter at open (-1: none) as it is. */
	static String mask(String text, int open) {
		StringBuffer b = new StringBuffer();
		for (int i = 0; i < text.length(); i++)
			b.append(i == open ? text.charAt(i) : '*');
		return b.toString();
	}

	void paint(Form form, Graphics g, int x, int y, int w, boolean focused) {
		if (label != null)
			y = Screen.drawWrapped(g, label, x, y, w, Integer.MAX_VALUE);
		if (focused) {
			g.setColor(0xd0e0ff);
			g.fillRect(x, y, w, boxHeight());
		}
		g.setColor(0x808080);
		g.drawRect(x, y, w - 1, boxHeight() - 1);
		g.setColor(0);
		g.drawString(clip(shownText(), g.getFont(), w - 8), x + 4, y + 1, Graphics.TOP | Graphics.LEFT);
	}

	private static String clip(String s, Font f, int w) {
		while (s.length() > 0 && f.stringWidth(s) > w)
			s = s.substring(1);
		return s;
	}

	boolean key(Form form, int type, int keyCode, int game) {
		if (!editable())
			return super.key(form, type, keyCode, game);
		if (type == 1 && (game == Canvas.FIRE || keyCode == Keys.softLeft())) {
			Display.instance().editText(this);
			return true;
		}
		return false;
	}
}
