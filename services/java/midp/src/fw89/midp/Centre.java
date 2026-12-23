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
 * A window smaller than the screen is shown larger (place(), doc/java.md "Scaling"):
 *
 *  - FIT, the default: as large as the screen holds with the game's aspect, by whole factors
 *    when that is the largest size, else by any factor, each screen pixel the game's nearest
 *    (javad repeats pixels, as cheap as unscaled); not when it would grow by less than a
 *    quarter (MIN_GROWTH), where the uneven repeats would show for little room.
 *  - SMOOTH: FIT's size, javad's area filter blending the screen pixels that straddle two of
 *    the game's (smoother, dearer: doc/java.md "Scaling").
 *  - INTEGER: by the largest whole factor that fits (none: unscaled).
 *  - FILL: the whole screen, the aspect not kept, nearest pixels.
 *  - NONE: unscaled, centred.
 *
 * The options come from the suite's file in /data/fw89var/java/options (the SDK's
 * fw89_java_options_set, the Java app's options): "centre=auto|on|off", "scale=fit|smooth|
 * integer|fill|off", "size=WxH" and "platform=auto|fw89|siemens" lines.
 */
public final class Centre {
	private Centre() {}

	public static final int AUTO = 0, ON = 1, OFF = 2;
	public static final int FIT = 0, INTEGER = 1, FILL = 2, NONE = 3, SMOOTH = 4;
	/* The "Phone name" option (D68): the suite's FW89-Platform property, FW89's string, or the
	   phone's "SIE-<model>/<version>". */
	public static final int PLATFORM_AUTO = 0, PLATFORM_FW89 = 1, PLATFORM_SIEMENS = 2;
	/* FIT scales only to at least 5/4 of the game's size. */
	static final int MIN_GROWTH_NUM = 5, MIN_GROWTH_DEN = 4;
	/* The size ON takes when the file names none. */
	public static final int DEFAULT_W = 132, DEFAULT_H = 176;
	/* java/java.h's JAVA_OPTIONS_DIR (platform/paths.h, D113); lint checks they agree. */
	public static final String OPTIONS_DIR = "/data/fw89var/java/options/";
	/* The screens of the phones the games were written for, as width, height pairs. */
	static final int[] SIZES = {96, 65, 101, 64, 101, 80, 128, 128, 128, 160, 132, 176, 176, 208,
	        176, 220};
	/* A full frame may stop this many pixels short of its size (a border left undrawn). */
	public static final int SLACK = 4;

	/* {mode, width, height, scale, platform} of an options file's text; null or a bad value
	   gives AUTO, DEFAULT_W x DEFAULT_H, FIT and PLATFORM_AUTO. */
	public static int[] parse(String text) {
		int[] o = {AUTO, DEFAULT_W, DEFAULT_H, FIT, PLATFORM_AUTO};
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
			} else if (key.equals("scale")) {
				o[3] = value.equals("integer") ? INTEGER : value.equals("fill") ? FILL :
				        value.equals("off") ? NONE : value.equals("smooth") ? SMOOTH : FIT;
			} else if (key.equals("platform")) {
				o[4] = value.equals("siemens") ? PLATFORM_SIEMENS : value.equals("fw89") ?
				        PLATFORM_FW89 : PLATFORM_AUTO;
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

	/* Where a w x h window goes on an sw x sh screen with the scaling mode: {x, y, width,
	   height}, centred, never smaller than w x h. */
	public static int[] place(int mode, int w, int h, int sw, int sh) {
		int dw = w, dh = h;
		if (mode == SMOOTH)
			mode = FIT;
		if (w > 0 && h > 0 && w <= sw && h <= sh && (w < sw || h < sh)) {
			int k = Math.min(sw / w, sh / h);
			if (mode == FILL) {
				dw = sw;
				dh = sh;
			} else if (mode == INTEGER || mode == FIT) {
				dw = w * k;
				dh = h * k;
			}
			if (mode == FIT && dw < sw && dh < sh) {
				/* The side that reaches the screen first sets the factor. */
				if ((long)sw * h <= (long)sh * w) {
					dw = sw;
					dh = (int)(((long)h * sw + w / 2) / w);
				} else {
					dh = sh;
					dw = (int)(((long)w * sh + h / 2) / h);
				}
				dw = Math.min(dw, sw);
				dh = Math.min(dh, sh);
				if (dw * MIN_GROWTH_DEN < w * MIN_GROWTH_NUM && dh * MIN_GROWTH_DEN < h * MIN_GROWTH_NUM) {
					dw = w * k;
					dh = h * k;
				}
			}
		}
		return new int[] {(sw - dw) / 2, (sh - dh) / 2, dw, dh};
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
