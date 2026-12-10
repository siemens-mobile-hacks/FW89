/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public final class Font {
	public static final int STYLE_PLAIN = 0;
	public static final int STYLE_BOLD = 1;
	public static final int STYLE_ITALIC = 2;
	public static final int STYLE_UNDERLINED = 4;
	public static final int SIZE_SMALL = 8;
	public static final int SIZE_MEDIUM = 16;
	public static final int SIZE_LARGE = 32;
	public static final int FACE_SYSTEM = 0;
	public static final int FACE_MONOSPACE = 32;
	public static final int FACE_PROPORTIONAL = 64;
	public static Font getFont(int face, int style, int size) { return null; }
	public static Font getDefaultFont() { return null; }
	public int getStyle() { return 0; }
	public int getSize() { return 0; }
	public int getFace() { return 0; }
	public boolean isPlain() { return false; }
	public boolean isBold() { return false; }
	public boolean isItalic() { return false; }
	public boolean isUnderlined() { return false; }
	public int getHeight() { return 0; }
	public int getBaselinePosition() { return 0; }
	public int charWidth(char ch) { return 0; }
	public int charsWidth(char[] ch, int offset, int length) { return 0; }
	public int stringWidth(String str) { return 0; }
	public int substringWidth(String str, int offset, int len) { return 0; }
}
