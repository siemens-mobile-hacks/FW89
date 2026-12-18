/* SPDX-License-Identifier: MIT */
package fw89.midp;

/*
 * Where a suite's canvases go on the screen (D74, doc/java.md "Screen size"). A game written
 * for a smaller phone is centred at its own size, the rest of the screen black:
 *
 *  - AUTO, the default: a suite that never asks a canvas for its size (the jar scan, keyscan.c)
 *    is centred at the size its drawing shows. Its first full frame tells it: a fill or an
 *    image that covers the canvas from (0, 0) to one of SIZES (within SLACK pixels). Until
 *    then it is drawn from the top left as before; a later full frame of a larger size moves
 *    it once more. A suite that asks gets the whole screen.
 *  - ON: the canvas is w x h, which getWidth() and getHeight() report, centred.
 *  - OFF: the whole screen from the top left, whatever the suite does.
 *
 * The options come from the suite's file in /data/fw89var/java/options (the SDK's
 * fw89_java_options_set, the Java app's options): "centre=auto|on|off" and "size=WxH" lines.
 */
public final class Centre {
	private Centre() {}

	public static final int AUTO = 0, ON = 1, OFF = 2;
	/* The size ON takes when the file names none. */
	public static final int DEFAULT_W = 132, DEFAULT_H = 176;
	/* java/java.h's JAVA_OPTIONS_DIR (platform/paths.h, D113); lint checks they agree. */
	public static final String OPTIONS_DIR = "/data/fw89var/java/options/";
	/* The screens of the phones the games were written for, as width, height pairs. */
	static final int[] SIZES = {96, 65, 101, 64, 101, 80, 128, 128, 128, 160, 132, 176, 176, 208,
	        176, 220};
	/* A full frame may stop this many pixels short of its size (a border left undrawn). */
	public static final int SLACK = 4;

	/* {mode, width, height} of an options file's text; null or a bad value gives AUTO and
	   DEFAULT_W x DEFAULT_H. */
	public static int[] parse(String text) {
		int[] o = {AUTO, DEFAULT_W, DEFAULT_H};
		if (text == null)
			return o;
		int start = 0;
		while (start < text.length()) {
			int end = text.indexOf('\n', start);
			if (end < 0)
				end = text.length();
			String line = text.substring(start, end).trim();
			start = end + 1;
			int eq = line.indexOf('=');
			if (eq < 0)
				continue;
			String key = line.substring(0, eq).trim(), value = line.substring(eq + 1).trim();
			if (key.equals("centre")) {
				if (value.equals("on"))
					o[0] = ON;
				else if (value.equals("off"))
					o[0] = OFF;
				else
					o[0] = AUTO;
			} else if (key.equals("size")) {
				int x = value.indexOf('x');
				try {
					int w = Integer.parseInt(value.substring(0, x)), h = Integer.parseInt(value.substring(x + 1));
					if (w > 0 && h > 0) {
						o[1] = w;
						o[2] = h;
					}
				} catch (RuntimeException e) {
					/* the default size stays */
				}
			}
		}
		return o;
	}

	/* The size that an area from (0, 0) to (w, h) fills: one of SIZES that fits the screen,
	   or the screen itself, as {width, height}; null when it fills none. */
	public static int[] match(int w, int h, int sw, int sh) {
		for (int i = 0; i < SIZES.length; i += 2) {
			int cw = SIZES[i], ch = SIZES[i + 1];
			if (cw <= sw && ch <= sh && w <= cw && h <= ch && w >= cw - SLACK && h >= ch - SLACK)
				return new int[] {cw, ch};
		}
		if (w >= sw - SLACK && h >= sh - SLACK)
			return new int[] {sw, sh};
		return null;
	}
}
