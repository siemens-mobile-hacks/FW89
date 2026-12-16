/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public final class WrapTest {
	public static boolean check() {
		Image actual = Image.createImage(90, 80), expected = Image.createImage(90, 80);
		Graphics g = actual.getGraphics(), ref = expected.getGraphics();
		Font f = g.getFont();
		int h = f.getHeight(), w = f.stringWidth("aa a");
		int end = Screen.drawWrapped(g, "aa aaa\naa", 3, 5, w, Integer.MAX_VALUE);
		ref.drawString("aa", 3, 5, Graphics.LEFT | Graphics.TOP);
		ref.drawString("aaa", 3, 5 + h, Graphics.LEFT | Graphics.TOP);
		ref.drawString("aa", 3, 5 + h * 2, Graphics.LEFT | Graphics.TOP);
		return end == 5 + h * 3 && java.util.Arrays.equals(actual.px, expected.px) &&
		        Screen.drawWrapped(g, "abc", 3, 5, 0, h) == 5 + h &&
		        Screen.clip("aa aaa", f, w).equals("aa a");
	}
}
