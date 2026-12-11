/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

/*
 * FW89's fonts: FW89's Ark Pixel bitmaps (OFL) in three pixel sizes; the faces are the same
 * font, bold draws every glyph twice, italic shears it, underlined draws a line.
 */
public final class Font {
	public static final int STYLE_PLAIN = 0;
	public static final int STYLE_BOLD = 1;
	public static final int STYLE_ITALIC = 2;
	public static final int STYLE_UNDERLINED = 4;
	public static final int SIZE_SMALL = 8;
	public static final int SIZE_MEDIUM = 0;
	public static final int SIZE_LARGE = 16;
	public static final int FACE_SYSTEM = 0;
	public static final int FACE_MONOSPACE = 32;
	public static final int FACE_PROPORTIONAL = 64;

	private static final Font[] CACHE = new Font[3 * 8];
	private static final Font DEFAULT = getFont(FACE_SYSTEM, STYLE_PLAIN, SIZE_MEDIUM);

	fw89.midp.BitmapFont bf;
	private int face, style, size;

	private Font(int face, int style, int size) {
		this.face = face;
		this.style = style;
		this.size = size;
		int px = size == SIZE_SMALL ? 10 : size == SIZE_MEDIUM ? 12 : 16;
		bf = fw89.midp.BitmapFont.load("/fw89/midp/font" + px + ".bin");
		if (bf == null)
			throw new IllegalStateException("no font " + px);
	}

	public static Font getFont(int face, int style, int size) {
		if ((face & ~(FACE_MONOSPACE | FACE_PROPORTIONAL)) != 0 || (style & ~7) != 0 ||
		        (size != SIZE_SMALL && size != SIZE_MEDIUM && size != SIZE_LARGE))
			throw new IllegalArgumentException();
		int si = size == SIZE_SMALL ? 0 : size == SIZE_MEDIUM ? 1 : 2;
		int i = si * 8 + style;
		synchronized (CACHE) {
			if (CACHE[i] == null)
				CACHE[i] = new Font(face, style, size);
			return CACHE[i];
		}
	}

	public static final int FONT_STATIC_TEXT = 0;
	public static final int FONT_INPUT_TEXT = 1;

	public static Font getFont(int fontSpecifier) {
		if (fontSpecifier != FONT_STATIC_TEXT && fontSpecifier != FONT_INPUT_TEXT)
			throw new IllegalArgumentException();
		return DEFAULT;
	}

	public static Font getDefaultFont() {
		return DEFAULT;
	}

	public int getStyle() {
		return style;
	}

	public int getSize() {
		return size;
	}

	public int getFace() {
		return face;
	}

	public boolean isPlain() {
		return style == 0;
	}

	public boolean isBold() {
		return (style & STYLE_BOLD) != 0;
	}

	public boolean isItalic() {
		return (style & STYLE_ITALIC) != 0;
	}

	public boolean isUnderlined() {
		return (style & STYLE_UNDERLINED) != 0;
	}

	public int getHeight() {
		return bf.size;
	}

	public int getBaselinePosition() {
		return bf.ascent;
	}

	private int glyph(char c) {
		int g = bf.glyph(c);
		return g >= 0 ? g : bf.glyph('?');
	}

	public int charWidth(char ch) {
		int w = bf.advance(glyph(ch));
		return isBold() ? w + 1 : w;
	}

	public int charsWidth(char[] ch, int offset, int length) {
		int w = 0;
		for (int i = 0; i < length; i++)
			w += charWidth(ch[offset + i]);
		return w;
	}

	public int stringWidth(String str) {
		return substringWidth(str, 0, str.length());
	}

	public int substringWidth(String str, int offset, int len) {
		int w = 0;
		for (int i = 0; i < len; i++)
			w += charWidth(str.charAt(offset + i));
		return w;
	}

	/* Draws with the baseline at y and the left edge at x, in user coordinates. */
	void draw(Graphics g, char c, int x, int y) {
		int gi = glyph(c);
		int w = bf.width(gi), h = bf.height(gi);
		int top = y - bf.yoff(gi) - h;
		int left = x + bf.xoff(gi);
		int bold = isBold() ? 1 : 0;
		for (int row = 0; row < h; row++) {
			int shear = isItalic() ? (h - 1 - row) * 2 / (h > 1 ? h - 1 : 1) : 0;
			for (int col = 0; col < w; col++) {
				if (bf.ink(gi, row, col)) {
					g.plot(left + col + shear, top + row);
					if (bold != 0)
						g.plot(left + col + shear + 1, top + row);
				}
			}
		}
		if (isUnderlined())
			g.fillRect(x, y + 1, charWidth(c) - bold, 1);
	}

	/* drawString/drawSubstring of Graphics: the anchor's horizontal and vertical senses. */
	void drawString(Graphics g, String str, int x, int y, int anchor) {
		if ((anchor & Graphics.HCENTER) != 0)
			x -= stringWidth(str) / 2;
		else if ((anchor & Graphics.RIGHT) != 0)
			x -= stringWidth(str);
		int baseline;
		if ((anchor & Graphics.BOTTOM) != 0)
			baseline = y - (getHeight() - getBaselinePosition());
		else if ((anchor & Graphics.BASELINE) != 0)
			baseline = y;
		else
			baseline = y + getBaselinePosition();
		int cx = x;
		for (int i = 0; i < str.length(); i++) {
			char c = str.charAt(i);
			draw(g, c, cx, baseline);
			cx += charWidth(c);
		}
	}
}
