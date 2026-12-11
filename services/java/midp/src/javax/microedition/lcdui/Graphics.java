/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

/*
 * FW89's 2D graphics (doc/java.md): 24-bit colour with an alpha byte in an int[], the screen's
 * buffer or an Image's. Everything is drawn in Java; the hot loops write the array directly.
 */
public class Graphics {
	public static final int HCENTER = 1;
	public static final int VCENTER = 2;
	public static final int LEFT = 4;
	public static final int RIGHT = 8;
	public static final int TOP = 16;
	public static final int BOTTOM = 32;
	public static final int BASELINE = 64;
	public static final int SOLID = 0;
	public static final int DOTTED = 1;

	int[] px;
	int scan;    /* pixels per line of px */
	public int bw, bh;  /* the bounds: the image's size, the canvas's for a Canvas (D74) */
	int clipX, clipY, clipW, clipH;
	int transX, transY;
	int argb = 0xff000000;
	boolean gray;
	Image owner; /* the mutable image drawn into, or null for the screen */
	/* The display that learns a game's size from what covers its canvas from (0, 0)
	   (D74, Centre.AUTO), or null. */
	Display tracker;
	Font font = Font.getDefaultFont();
	int stroke = SOLID;

	Graphics(int[] px, int scan, int w, int h) {
		this.px = px;
		this.scan = scan;
		bw = w;
		bh = h;
		clipW = w;
		clipH = h;
	}

	public void translate(int x, int y) {
		transX += x;
		transY += y;
	}

	public int getTranslateX() {
		return transX;
	}

	public int getTranslateY() {
		return transY;
	}

	public void setColor(int RGB) {
		argb = 0xff000000 | (RGB & 0xffffff);
		gray = false;
	}

	public int getColor() {
		return argb & 0xffffff;
	}

	/* For the vendor APIs (com.nokia.mid.ui): the colour with its alpha, the pixels drawn into
	   (0xAARRGGBB) and their pixels per line. */
	public void fw89SetArgb(int color) {
		argb = color;
		gray = false;
	}

	public int fw89Argb() {
		return argb;
	}

	public int[] fw89Pixels() {
		return px;
	}

	public int fw89Scan() {
		return scan;
	}

	public void setGrayScale(int value) {
		if (value < 0)
			value = 0;
		else if (value > 255)
			value = 255;
		argb = 0xff000000 | (value << 16) | (value << 8) | value;
		gray = true;
	}

	/* MIDP 1.0's, which MIDP 2.0 kept as deprecated: older games call it (MinesS55 does). The
	   values are cut to 0..255. */
	public void setColor(int red, int green, int blue) {
		red = cut(red);
		green = cut(green);
		blue = cut(blue);
		argb = 0xff000000 | (red << 16) | (green << 8) | blue;
		gray = red == green && green == blue;
	}

	private static int cut(int value) {
		return value < 0 ? 0 : value > 255 ? 255 : value;
	}

	public int getGrayScale() {
		return ((argb >> 16 & 255) * 76 + (argb >> 8 & 255) * 150 + (argb & 255) * 30) >> 8;
	}

	public int getRedComponent() {
		return argb >> 16 & 255;
	}

	public int getGreenComponent() {
		return argb >> 8 & 255;
	}

	public int getBlueComponent() {
		return argb & 255;
	}

	public int getDisplayColor(int color) {
		return color & 0xffffff;
	}

	public Font getFont() {
		return font;
	}

	public void setFont(Font font) {
		this.font = font == null ? Font.getDefaultFont() : font;
	}

	public int getStrokeStyle() {
		return stroke;
	}

	public void setStrokeStyle(int style) {
		if (style != SOLID && style != DOTTED)
			throw new IllegalArgumentException();
		stroke = style;
	}

	/* The clip is kept in pixels (device coordinates); the getters tell it in the current
	   coordinate system. */
	public int getClipX() {
		return clipX - transX;
	}

	public int getClipY() {
		return clipY - transY;
	}

	public int getClipWidth() {
		return clipW;
	}

	public int getClipHeight() {
		return clipH;
	}

	/* The user's rectangle, moved to pixels and cut to the bounds. */
	public void setClip(int x, int y, int width, int height) {
		int x0 = Math.max(x + transX, 0), y0 = Math.max(y + transY, 0);
		int x1 = Math.min(x + width + transX, bw), y1 = Math.min(y + height + transY, bh);
		clipX = x0;
		clipY = y0;
		clipW = x1 > x0 ? x1 - x0 : 0;
		clipH = y1 > y0 ? y1 - y0 : 0;
	}

	public void clipRect(int x, int y, int width, int height) {
		int x0 = Math.max(clipX, x + transX), y0 = Math.max(clipY, y + transY);
		int x1 = Math.min(clipX + clipW, x + width + transX), y1 = Math.min(clipY + clipH, y + height + transY);
		clipX = x0;
		clipY = y0;
		clipW = x1 > x0 ? x1 - x0 : 0;
		clipH = y1 > y0 ? y1 - y0 : 0;
	}

	/* One pixel of the current color, when within the clip (Font draws through it). */
	void plot(int x, int y) {
		x += transX;
		y += transY;
		if (x < clipX || y < clipY || x >= clipX + clipW || y >= clipY + clipH)
			return;
		px[y * scan + x] = argb;
	}

	/* A translucent source pixel over an opaque destination. */
	private static int blend(int src, int dst) {
		int a = src >>> 24;
		int na = 255 - a;
		int r = ((src >> 16 & 255) * a + (dst >> 16 & 255) * na) / 255;
		int g = ((src >> 8 & 255) * a + (dst >> 8 & 255) * na) / 255;
		int b = ((src & 255) * a + (dst & 255) * na) / 255;
		return 0xff000000 | r << 16 | g << 8 | b;
	}

	public void drawLine(int x0, int y0, int x1, int y1) {
		int dx = Math.abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
		int dy = -Math.abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
		int err = dx + dy;
		int n = 0;
		for (;;) {
			if (stroke == SOLID || (n++ & 1) == 0)
				plot(x0, y0);
			if (x0 == x1 && y0 == y1)
				break;
			int e2 = 2 * err;
			if (e2 >= dy) {
				err += dy;
				x0 += sx;
			}
			if (e2 <= dx) {
				err += dx;
				y0 += sy;
			}
		}
	}

	public void fillRect(int x, int y, int width, int height) {
		int xa = Math.max(x + transX, clipX), ya = Math.max(y + transY, clipY);
		int xb = Math.min(x + width + transX, clipX + clipW);
		int yb = Math.min(y + height + transY, clipY + clipH);
		if (xa >= xb || ya >= yb)
			return;
		if (tracker != null && xa == 0 && ya == 0)
			tracker.covered(xb, yb);
		int a = argb >>> 24;
		if (a == 255) {
			for (int yy = ya; yy < yb; yy++) {
				int base = yy * scan;
				for (int xx = xa; xx < xb; xx++)
					px[base + xx] = argb;
			}
		} else {
			for (int yy = ya; yy < yb; yy++)
				for (int xx = xa; xx < xb; xx++)
					px[yy * scan + xx] = blend(argb, px[yy * scan + xx]);
		}
	}

	public void drawRect(int x, int y, int width, int height) {
		if (width < 0 || height < 0)
			return;
		if (height > 0) {
			drawLine(x, y, x + width - 1, y);
			drawLine(x, y + height - 1, x + width - 1, y + height - 1);
		}
		if (width > 0 && height > 2) {
			drawLine(x, y + 1, x, y + height - 2);
			drawLine(x + width - 1, y + 1, x + width - 1, y + height - 2);
		}
	}

	/* The pixel centre (ex + 0.5, ey + 0.5) of the box (0, 0, 2a, 2b) within the ellipse of
	   the radii ra, rb about the box's centre. */
	private boolean inEllipse(int ex, int ey, double a, double b, double ra, double rb) {
		double dx = (ex + 0.5 - a) / ra, dy = (ey + 0.5 - b) / rb;
		return dx * dx + dy * dy <= 1.0;
	}

	/* Whether the pixel centre (ex, ey) of the box lies in the arc that starts at startAngle
	   degrees (3 o'clock, clockwise like the screen's y) and spans arcAngle degrees. */
	private boolean inArc(int ex, int ey, double a, double b, int startAngle, int arcAngle) {
		if (arcAngle >= 360 || arcAngle <= -360)
			return true;
		/* The sweep is clockwise (CLDC has no atan2): from the start direction to the end
		   direction, the pixel's direction is between them or not. */
		int span = arcAngle < 0 ? -arcAngle : arcAngle;
		int start = arcAngle < 0 ? startAngle + arcAngle : startAngle;
		double s0 = start * Math.PI / 180.0, s1 = (start + span) * Math.PI / 180.0;
		double ax = Math.cos(s0), ay = Math.sin(s0), bx = Math.cos(s1), by = Math.sin(s1);
		double vx = (ex + 0.5 - a) / a, vy = (ey + 0.5 - b) / b;
		double crossAB = ax * vy - ay * vx, crossVB = vx * by - vy * bx, crossBV = bx * vy - by * vx;
		if (span <= 180)
			return crossAB >= 0 && crossVB >= 0;
		return !(crossBV > 0 && -crossAB > 0);
	}

	public void drawArc(int x, int y, int width, int height, int startAngle, int arcAngle) {
		if (width < 0 || height < 0 || arcAngle == 0)
			return;
		double a = width / 2.0, b = height / 2.0;
		for (int yy = 0; yy < height; yy++) {
			for (int xx = 0; xx < width; xx++) {
				if (!inEllipse(xx, yy, a, b, a, b))
					continue;
				if (a > 1 && b > 1 && inEllipse(xx, yy, a, b, a - 1, b - 1))
					continue;
				if (inArc(xx, yy, a, b, startAngle, arcAngle))
					plot(x + xx, y + yy);
			}
		}
	}

	public void fillArc(int x, int y, int width, int height, int startAngle, int arcAngle) {
		if (width < 0 || height < 0 || arcAngle == 0)
			return;
		double a = width / 2.0, b = height / 2.0;
		for (int yy = 0; yy < height; yy++) {
			for (int xx = 0; xx < width; xx++) {
				if (inEllipse(xx, yy, a, b, a, b) && inArc(xx, yy, a, b, startAngle, arcAngle))
					plot(x + xx, y + yy);
			}
		}
	}

	public void drawRoundRect(int x, int y, int width, int height, int arcWidth, int arcHeight) {
		if (width < 0 || height < 0)
			return;
		int aw = Math.min(arcWidth, width), ah = Math.min(arcHeight, height);
		drawLine(x + aw / 2, y, x + width - 1 - aw / 2, y);
		drawLine(x + aw / 2, y + height - 1, x + width - 1 - aw / 2, y + height - 1);
		if (height > 1) {
			drawLine(x, y + ah / 2, x, y + height - 1 - ah / 2);
			drawLine(x + width - 1, y + ah / 2, x + width - 1, y + height - 1 - ah / 2);
		}
		drawArc(x, y, aw, ah, 180, 90);
		drawArc(x + width - aw, y, aw, ah, 270, 90);
		drawArc(x + width - aw, y + height - ah, aw, ah, 0, 90);
		drawArc(x, y + height - ah, aw, ah, 90, 90);
	}

	public void fillRoundRect(int x, int y, int width, int height, int arcWidth, int arcHeight) {
		if (width < 0 || height < 0)
			return;
		int aw = Math.min(arcWidth, width), ah = Math.min(arcHeight, height);
		fillRect(x + aw / 2, y, width - aw, height);
		fillRect(x, y + ah / 2, width, height - ah);
		fillArc(x, y, aw, ah, 180, 90);
		fillArc(x + width - aw, y, aw, ah, 270, 90);
		fillArc(x + width - aw, y + height - ah, aw, ah, 0, 90);
		fillArc(x, y + height - ah, aw, ah, 90, 90);
	}

	public void fillTriangle(int x1, int y1, int x2, int y2, int x3, int y3) {
		/* Scanline fill: for each row, the span between the edges' intersections. */
		int ymin = Math.min(y1, Math.min(y2, y3)), ymax = Math.max(y1, Math.max(y2, y3));
		double[] span = new double[2];
		for (int y = ymin; y <= ymax; y++) {
			double yc = y + 0.5;
			span[0] = Double.MAX_VALUE;
			span[1] = -Double.MAX_VALUE;
			cross(x1, y1, x2, y2, yc, span);
			cross(x2, y2, x3, y3, yc, span);
			cross(x3, y3, x1, y1, yc, span);
			if (span[0] > span[1])
				continue;
			int x0 = (int)Math.ceil(span[0] - 0.5);
			int xe = (int)Math.floor(span[1] - 0.5);
			for (int x = x0; x <= xe; x++)
				plot(x, y);
		}
	}

	/* Widens the span where the row yc crosses the edge (a-b), if it does. */
	private static void cross(int ax, int ay, int bx, int by, double yc, double[] span) {
		double lo = Math.min(ay, by), hi = Math.max(ay, by);
		if (yc < lo || yc >= hi || by == ay)
			return;
		double x = ax + (yc - ay) * (bx - ax) / (by - ay);
		if (x < span[0])
			span[0] = x;
		if (x > span[1])
			span[1] = x;
	}

	/* --- Text ------------------------------------------------------------------------------- */

	private static final int TEXT_V = TOP | BOTTOM | BASELINE, IMAGE_V = TOP | VCENTER | BOTTOM;

	/* 0 is TOP | LEFT; otherwise exactly one horizontal and one vertical bit (MIDP 2.0). */
	private static void checkAnchor(int anchor, int vertical) {
		if (anchor == 0)
			return;
		int h = anchor & (LEFT | HCENTER | RIGHT), v = anchor & vertical;
		if ((anchor & ~(LEFT | HCENTER | RIGHT | vertical)) != 0 || h == 0 || (h & (h - 1)) != 0
		    || v == 0 || (v & (v - 1)) != 0)
			throw new IllegalArgumentException("anchor " + anchor);
	}

	public void drawChar(char character, int x, int y, int anchor) {
		checkAnchor(anchor, TEXT_V);
		int w = font.charWidth(character), h = font.getHeight(), base = font.getBaselinePosition();
		x = anchorX(x, w, anchor);
		if ((anchor & BOTTOM) != 0)
			y += base - h;
		else if ((anchor & VCENTER) != 0)
			y += base - h / 2;
		else if ((anchor & TOP) != 0)
			y += 0;
		font.draw(this, character, x, y);
	}

	public void drawChars(char[] data, int offset, int length, int x, int y, int anchor) {
		drawString(new String(data, offset, length), x, y, anchor);
	}

	public void drawString(String str, int x, int y, int anchor) {
		if (str == null)
			throw new NullPointerException();
		checkAnchor(anchor, TEXT_V);
		font.drawString(this, str, x, y, anchor);
	}

	public void drawSubstring(String str, int offset, int len, int x, int y, int anchor) {
		if (str == null)
			throw new NullPointerException();
		if (offset < 0 || len < 0 || offset + len > str.length())
			throw new StringIndexOutOfBoundsException();
		checkAnchor(anchor, TEXT_V);
		drawString(str.substring(offset, offset + len), x, y, anchor);
	}

	/* --- Images ----------------------------------------------------------------------------- */

	/* Copies width x height pixels of src (ARGB, scanlength per line) to (x, y) of the
	   destination; with alpha, transparent pixels are skipped and translucent ones blended. */
	void blit(int[] src, int soffset, int scanlength, int dx, int dy, int width, int height,
	        boolean alpha) {
		int xa = Math.max(dx + transX, clipX), ya = Math.max(dy + transY, clipY);
		int xb = Math.min(dx + width + transX, clipX + clipW);
		int yb = Math.min(dy + height + transY, clipY + clipH);
		if (xa >= xb || ya >= yb)
			return;
		if (tracker != null && xa == 0 && ya == 0)
			tracker.covered(xb, yb);
		if (alpha && owner != null)
			owner.alpha = true;
		for (int y = ya; y < yb; y++) {
			int sp = soffset + (y - dy - transY) * scanlength + (xa - dx - transX);
			int base = y * scan;
			if (!alpha) {
				for (int x = xa; x < xb; x++, sp++)
					px[base + x] = 0xff000000 | src[sp];
			} else {
				for (int x = xa; x < xb; x++, sp++) {
					int p = src[sp];
					int a = p >>> 24;
					if (a == 255)
						px[base + x] = p;
					else if (a != 0)
						px[base + x] = blend(p, px[base + x]);
				}
			}
		}
	}

	private int anchorX(int x, int w, int anchor) {
		if ((anchor & HCENTER) != 0)
			return x - w / 2;
		if ((anchor & RIGHT) != 0)
			return x - w;
		return x;
	}

	private int anchorY(int y, int h, int anchor) {
		if ((anchor & VCENTER) != 0)
			return y - h / 2;
		if ((anchor & BOTTOM) != 0)
			return y - h;
		if ((anchor & BASELINE) != 0)
			return y - h;
		return y;
	}

	public void drawImage(Image img, int x, int y, int anchor) {
		if (img == null)
			throw new NullPointerException();
		checkAnchor(anchor, IMAGE_V);
		x = anchorX(x, img.getWidth(), anchor);
		y = anchorY(y, img.getHeight(), anchor);
		img.blitTo(this, x, y);
	}

	public void drawRegion(Image src, int x_src, int y_src, int width, int height, int transform,
	        int x_dest, int y_dest, int anchor) {
		if (src == null)
			throw new NullPointerException();
		if (src == owner)
			throw new IllegalArgumentException("same image");
		if (transform < Image.TRANS_NONE || transform > Image.TRANS_MIRROR_ROT90 || width < 0 ||
		        height < 0 || x_src < 0 || y_src < 0 || x_src + width > src.w || y_src + height > src.h)
			throw new IllegalArgumentException();
		checkAnchor(anchor, IMAGE_V);
		boolean swap = (transform & 4) != 0;
		int dw = swap ? height : width, dh = swap ? width : height;
		int x = anchorX(x_dest, dw, anchor), y = anchorY(y_dest, dh, anchor);
		if (transform == Image.TRANS_NONE) {
			blit(src.px, y_src * src.w + x_src, src.w, x, y, width, height, src.alpha);
			return;
		}
		int xa = Math.max(x + transX, clipX), ya = Math.max(y + transY, clipY);
		int xb = Math.min(x + dw + transX, clipX + clipW), yb = Math.min(y + dh + transY, clipY + clipH);
		if (xa >= xb || ya >= yb)
			return;
		if (tracker != null && xa == 0 && ya == 0)
			tracker.covered(xb, yb);
		if (src.alpha && owner != null)
			owner.alpha = true;
		/* The source pixel of destination (u, v) in the region: s = base + u * du + v * dv. */
		int base, du, dv, sw = src.w;
		switch (transform) {
			case Image.TRANS_MIRROR_ROT180:
				base = (height - 1) * sw; du = 1; dv = -sw; break;
			case Image.TRANS_MIRROR:
				base = width - 1; du = -1; dv = sw; break;
			case Image.TRANS_ROT180:
				base = (height - 1) * sw + width - 1; du = -1; dv = -sw; break;
			case Image.TRANS_MIRROR_ROT270:
				base = 0; du = sw; dv = 1; break;
			case Image.TRANS_ROT90:
				base = (height - 1) * sw; du = -sw; dv = 1; break;
			case Image.TRANS_ROT270:
				base = width - 1; du = sw; dv = -1; break;
			default: /* TRANS_MIRROR_ROT90 */
				base = (height - 1) * sw + width - 1; du = -sw; dv = -1; break;
		}
		base += y_src * sw + x_src;
		int[] s = src.px;
		for (int yy = ya; yy < yb; yy++) {
			int v = yy - y - transY;
			int sp = base + (xa - x - transX) * du + v * dv;
			int row = yy * scan;
			for (int xx = xa; xx < xb; xx++, sp += du) {
				int p = s[sp];
				if (!src.alpha) {
					px[row + xx] = 0xff000000 | p;
					continue;
				}
				int a = p >>> 24;
				if (a == 255)
					px[row + xx] = p;
				else if (a != 0)
					px[row + xx] = blend(p, px[row + xx]);
			}
		}
	}

	public void drawRGB(int[] rgbData, int offset, int scanlength, int x, int y, int width,
	        int height, boolean processAlpha) {
		if (rgbData == null)
			throw new NullPointerException();
		if (width < 0 || height < 0 || offset < 0 || offset + width > rgbData.length)
			throw new IllegalArgumentException();
		blit(rgbData, offset, scanlength, x, y, width, height, processAlpha);
	}

	/* Copies a region of this Graphics' own pixels (the screen) within the bounds. */
	void copyArea(int sx, int sy, int w, int h, int ax, int ay, int anchor) {
		int dx = anchorX(ax, w, anchor) + sx, dy = anchorY(ay, h, anchor) + sy;
		int[] tmp = new int[w * h];
		for (int y = 0; y < h; y++) {
			int yy = sy + y + transY;
			if (yy < 0 || yy >= bh)
				continue;
			for (int x = 0; x < w; x++) {
				int xx = sx + x + transX;
				if (xx >= 0 && xx < bw)
					tmp[y * w + x] = px[yy * scan + xx];
			}
		}
		blit(tmp, 0, w, dx, dy, w, h, false);
	}
}
