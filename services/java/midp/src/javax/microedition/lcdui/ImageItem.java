/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public class ImageItem extends Item {
	Image image;
	String altText;
	int appearance;

	public ImageItem(String label, Image img, int layout, String altText) {
		this(label, img, layout, altText, PLAIN);
	}

	public ImageItem(String label, Image img, int layout, String altText, int appearance) {
		this.label = label;
		image = img;
		this.altText = altText;
		this.layout = layout;
		this.appearance = appearance;
	}

	public Image getImage() {
		return image;
	}

	public void setImage(Image img) {
		image = img;
		repaint();
	}

	public String getAltText() {
		return altText;
	}

	public void setAltText(String text) {
		altText = text;
	}

	public int getAppearanceMode() {
		return appearance;
	}

	public int getAppearance() {
		return appearance;
	}

	int height(Form form, int w) {
		int h = labelHeight(form, w);
		if (image != null)
			h += image.getHeight() + 2;
		else if (altText != null)
			h += Screen.drawWrapped(Item.dummyGraphics(), altText, 0, 0, w, Integer.MAX_VALUE);
		return h;
	}

	void paint(Form form, Graphics g, int x, int y, int w, boolean focused) {
		if (label != null)
			y = Screen.drawWrapped(g, label, x, y, w, Integer.MAX_VALUE);
		if (focused)
			highlight(g, x, y, w, height(form, w) - labelHeight(form, w));
		if (image != null) {
			int ax = Graphics.LEFT;
			int dx = x;
			if ((layout & LAYOUT_CENTER) == LAYOUT_CENTER) {
				ax = Graphics.HCENTER;
				dx = x + w / 2;
			} else if ((layout & LAYOUT_RIGHT) != 0) {
				ax = Graphics.RIGHT;
				dx = x + w;
			}
			g.drawImage(image, dx, y, ax | Graphics.TOP);
		} else if (altText != null) {
			Screen.drawWrapped(g, altText, x, y, w, Integer.MAX_VALUE);
		}
	}
}
