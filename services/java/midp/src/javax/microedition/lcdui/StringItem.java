/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public class StringItem extends Item {
	String text;
	int appearance;
	private Font font;

	public StringItem(String label, String text) {
		this(label, text, PLAIN);
	}

	public StringItem(String label, String text, int appearance) {
		this.label = label;
		this.text = text;
		this.appearance = appearance;
	}

	public String getText() {
		return text;
	}

	public void setText(String text) {
		this.text = text;
		repaint();
	}

	public int getAppearance() {
		return appearance;
	}

	public int getAppearanceMode() {
		return appearance;
	}

	public void setFont(Font font) {
		this.font = font;
		repaint();
	}

	public Font getFont() {
		return font == null ? Font.getDefaultFont() : font;
	}

	int height(Form form, int w) {
		Graphics g = Item.dummyGraphics();
		int h = labelHeight(form, w);
		if (text != null) {
			Font old = g.getFont();
			g.setFont(getFont());
			h += Screen.drawWrapped(g, text, 0, 0, w - 4, Integer.MAX_VALUE);
			g.setFont(old);
		}
		return h + 2;
	}

	void paint(Form form, Graphics g, int x, int y, int w, boolean focused) {
		if (label != null)
			y = Screen.drawWrapped(g, label, x, y, w, Integer.MAX_VALUE);
		if (text != null) {
			if (focused)
				highlight(g, x, y, w, height(form, w) - labelHeight(form, w));
			g.setColor(appearance == HYPERLINK ? 0x0000ff : 0);
			Font old = g.getFont();
			g.setFont(getFont());
			Screen.drawWrapped(g, text, x + 4, y, w - 4, Integer.MAX_VALUE);
			g.setFont(old);
		}
	}
}
