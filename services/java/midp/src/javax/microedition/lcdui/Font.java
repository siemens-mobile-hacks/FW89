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
	/* Styles change how glyphs are drawn, but share one bitmap per size.
	   The constructor is only called while holding CACHE's monitor. */
	private static final fw89.midp.BitmapFont[] BITMAPS = new fw89.midp.BitmapFont[3];
	private static final Font DEFAULT = getFont(FACE_SYSTEM, STYLE_PLAIN, SIZE_MEDIUM);

	fw89.midp.BitmapFont bf;
	private int face, style, size;

	private Font(int face, int style, int size, int si) {
		this.face = face;
		this.style = style;
		this.size = size;
		if (BITMAPS[si] == null) {
			int px = size == SIZE_SMALL ? 10 : size == SIZE_MEDIUM ? 12 : 16;
			BITMAPS[si] = fw89.midp.BitmapFont.load("/fw89/midp/font" + px + ".bin");
			if (BITMAPS[si] == null)
				throw new IllegalStateException("no font " + px);
		}
		bf = BITMAPS[si];
	}

	public static Font getFont(int face, int style, int size) {
		if ((face & ~(FACE_MONOSPACE | FACE_PROPORTIONAL)) != 0 || (style & ~7) != 0 ||
		        (size != SIZE_SMALL && size != SIZE_MEDIUM && size != SIZE_LARGE))
			throw new IllegalArgumentException();
		int si = size == SIZE_SMALL ? 0 : size == SIZE_MEDIUM ? 1 : 2;
		int i = si * 8 + style;
		synchronized (CACHE) {
			if (CACHE[i] == null)
				CACHE[i] = new Font(face, style, size, si);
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
		if (length >= 4) {
			int width = fw89.midp.Native.textWidth(bf.table, bf.first, style, null, ch, offset, length);
			if (width >= 0)
				return width;
		}
		int w = 0;
		for (int i = 0; i < length; i++)
			w += charWidth(ch[offset + i]);
		return w;
	}

	public int stringWidth(String str) {
		return substringWidth(str, 0, str.length());
	}

	public int substringWidth(String str, int offset, int len) {
		if (len >= 4) {
			int width = fw89.midp.Native.textWidth(bf.table, bf.first, style, str, null, offset, len);
			if (width >= 0)
				return width;
		}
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
		g.touchedText(top, h);
		if (g.clipW > 0 && g.clipH > 0)
			fw89.midp.Native.glyph(g.px, g.scan, g.clipX, g.clipY, g.clipX + g.clipW,
			        g.clipY + g.clipH, bf.pool, bf.offset(gi), w, h, left + g.transX, top + g.transY,
			        isItalic(), bold != 0, g.argb);
		if (isUnderlined())
			g.fillRect(x, y + 1, charWidth(c) - bold, 1);
	}

	/* drawString/drawSubstring of Graphics: the anchor's horizontal and vertical senses. */
	void drawString(Graphics g, String str, char[] data, int offset, int length,
	        int x, int y, int anchor) {
		if ((anchor & (Graphics.HCENTER | Graphics.RIGHT)) != 0) {
			int width = str != null ? substringWidth(str, offset, length) : charsWidth(data, offset, length);
			x -= (anchor & Graphics.HCENTER) != 0 ? width / 2 : width;
		}
		int baseline;
		if ((anchor & Graphics.BOTTOM) != 0)
			baseline = y - (getHeight() - getBaselinePosition());
		else if ((anchor & Graphics.BASELINE) != 0)
			baseline = y;
		else
			baseline = y + getBaselinePosition();
		if (g.clipW == 0 || g.clipH == 0)
			return;
		g.touchedText(baseline - bf.ascent, bf.size);
		if (!isUnderlined() && fw89.midp.Native.text(g.px, g.scan, g.clipX, g.clipY,
		        g.clipX + g.clipW, g.clipY + g.clipH, bf.table, bf.pool, bf.first, str,
		        x + g.transX, baseline + g.transY, style, g.argb, data, offset, length))
			return;
		int cx = x;
		for (int i = 0; i < length; i++) {
			char c = str != null ? str.charAt(offset + i) : data[offset + i];
			draw(g, c, cx, baseline);
			cx += charWidth(c);
		}
	}
}
