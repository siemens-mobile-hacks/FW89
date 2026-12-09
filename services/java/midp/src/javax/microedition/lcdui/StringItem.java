/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public class StringItem extends Item {
	String text;
	int appearance;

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

	public void setFont(Font font) {
	}

	public Font getFont() {
		return Font.getDefaultFont();
	}

	int height(Form form, int w) {
		Graphics g = Item.dummyGraphics();
		int h = labelHeight(form, w);
		if (text != null)
			h += Screen.drawWrapped(g, text, 0, 0, w - 4, Integer.MAX_VALUE);
		return h + 2;
	}

	void paint(Form form, Graphics g, int x, int y, int w, boolean focused) {
		if (label != null)
			y = Screen.drawWrapped(g, label, x, y, w, Integer.MAX_VALUE);
		if (text != null) {
			g.setColor(appearance == HYPERLINK ? 0x0000ff : 0);
			Screen.drawWrapped(g, text, x + 4, y, w - 4, Integer.MAX_VALUE);
		}
	}
}
