/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

/*
 * FW89's 2D graphics (doc/java.md): 24-bit colour with an alpha byte in an int[], the screen's
 * buffer or an Image's. The clip and the anchors are worked out here; the pixel loops are
 * natives (fw89.midp.Native, services/java/src/gfx.c).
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
	/* Only Display.paint draws into the shared screen this way. Image and
	   GameCanvas buffers have explicit flush rectangles instead. */
	Display surface;

	void touched(int left, int top, int right, int bottom) {
		if (surface != null) {
			if (left < surface.dirtyLeft)
				surface.dirtyLeft = left;
			if (top < surface.dirtyTop)
				surface.dirtyTop = top;
			if (right > surface.dirtyRight)
				surface.dirtyRight = right;
			if (bottom > surface.dirtyBottom)
				surface.dirtyBottom = bottom;
		}
	}

	void touchedClip() {
		touched(clipX, clipY, clipX + clipW, clipY + clipH);
	}

	/* The generated font's ascent and descent bound every glyph.
	   Text can touch the full clip width due to bearings and style. */
	void touchedText(int y, int height) {
		if (surface == null)
			return;
		int top = Math.max(clipY, y + transY);
		int bottom = Math.min(clipY + clipH, y + transY + height);
		if (top < bottom)
			touched(clipX, top, clipX + clipW, bottom);
	}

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
		if (surface != null)
			surface.exposed = true;
		return px;
	}

	/* The same to look at only: it keeps the display's partial flush. */
	public int[] fw89ReadPixels() {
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

	/* Where size from start on ends, at limit at most: a MIDlet's size may be MAX_VALUE. */
	static int end(int start, int size, int limit) {
		return (int)Math.min((long)start + size, limit);
	}

	/* The user's rectangle, moved to pixels and cut to the bounds. */
	public void setClip(int x, int y, int width, int height) {
		int x0 = Math.max(x + transX, 0), y0 = Math.max(y + transY, 0);
		int x1 = end(x + transX, width, bw), y1 = end(y + transY, height, bh);
		clipX = x0;
		clipY = y0;
		clipW = x1 > x0 ? x1 - x0 : 0;
		clipH = y1 > y0 ? y1 - y0 : 0;
	}

	public void clipRect(int x, int y, int width, int height) {
		int x0 = Math.max(clipX, x + transX), y0 = Math.max(clipY, y + transY);
		int x1 = end(x + transX, width, clipX + clipW), y1 = end(y + transY, height, clipY + clipH);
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
		touched(x, y, x + 1, y + 1);
		px[y * scan + x] = argb;
	}

	public void drawLine(int x0, int y0, int x1, int y1) {
		if (clipW <= 0 || clipH <= 0)
			return;
		touchedClip();
		fw89.midp.Native.line(px, scan, clipX, clipY, clipX + clipW, clipY + clipH, x0 + transX,
		        y0 + transY, x1 + transX, y1 + transY, argb, stroke != SOLID);
	}

	public void fillRect(int x, int y, int width, int height) {
		int xa = Math.max(x + transX, clipX), ya = Math.max(y + transY, clipY);
		int xb = end(x + transX, width, clipX + clipW);
		int yb = end(y + transY, height, clipY + clipH);
		if (xa >= xb || ya >= yb)
			return;
		touched(xa, ya, xb, yb);
		if (tracker != null && xa == 0 && ya == 0)
			tracker.covered(xb, yb);
		fw89.midp.Native.fill(px, scan, xa, ya, xb, yb, argb);
	}

	/* The outline covers (width + 1) x (height + 1) pixels (MIDP 2.0). */
	public void drawRect(int x, int y, int width, int height) {
		if (width < 0 || height < 0)
			return;
		drawLine(x, y, x + width, y);
		if (height > 0)
			drawLine(x, y + height, x + width, y + height);
		if (height > 1) {
			drawLine(x, y + 1, x, y + height - 1);
			if (width > 0)
				drawLine(x + width, y + 1, x + width, y + height - 1);
		}
	}

	/* The pixels of the box whose centres lie in the ellipse and in the arc from startAngle
	   degrees (3 o'clock, counter-clockwise) over arcAngle degrees. The natives count clockwise,
	   like the screen's y (the host's Native has the test in Java). drawArc keeps a one-pixel
	   ring of the ellipse. */
	public void drawArc(int x, int y, int width, int height, int startAngle, int arcAngle) {
		if (width < 0 || height < 0 || arcAngle == 0 || clipW <= 0 || clipH <= 0)
			return;
		touchedClip();
		fw89.midp.Native.arc(px, scan, clipX, clipY, clipX + clipW, clipY + clipH, x + transX,
		        y + transY, width, height, -startAngle, -arcAngle, false, argb);
	}

	public void fillArc(int x, int y, int width, int height, int startAngle, int arcAngle) {
		if (width < 0 || height < 0 || arcAngle == 0 || clipW <= 0 || clipH <= 0)
			return;
		touchedClip();
		fw89.midp.Native.arc(px, scan, clipX, clipY, clipX + clipW, clipY + clipH, x + transX,
		        y + transY, width, height, -startAngle, -arcAngle, true, argb);
	}

	public void drawRoundRect(int x, int y, int width, int height, int arcWidth, int arcHeight) {
		if (width < 0 || height < 0)
			return;
		if (arcWidth <= 0 || arcHeight <= 0) {
			drawRect(x, y, width, height);
			return;
		}
		int right = x + width, bottom = y + height;
		int aw = Math.min(arcWidth, width) + 1, ah = Math.min(arcHeight, height) + 1;
		if (width + 1 > aw / 2 * 2) {
			drawLine(x + aw / 2, y, right - aw / 2, y);
			drawLine(x + aw / 2, bottom, right - aw / 2, bottom);
		}
		if (height + 1 > ah / 2 * 2) {
			drawLine(x, y + ah / 2, x, bottom - ah / 2);
			drawLine(right, y + ah / 2, right, bottom - ah / 2);
		}
		drawArc(x, y, aw, ah, 90, 90);
		drawArc(right + 1 - aw, y, aw, ah, 0, 90);
		drawArc(right + 1 - aw, bottom + 1 - ah, aw, ah, 270, 90);
		drawArc(x, bottom + 1 - ah, aw, ah, 180, 90);
	}

	public void fillRoundRect(int x, int y, int width, int height, int arcWidth, int arcHeight) {
		if (width < 0 || height < 0)
			return;
		int aw = Math.min(arcWidth, width), ah = Math.min(arcHeight, height);
		fillRect(x + aw / 2, y, width - aw, height);
		fillRect(x, y + ah / 2, width, height - ah);
		fillArc(x, y, aw, ah, 90, 90);
		fillArc(x + width - aw, y, aw, ah, 0, 90);
		fillArc(x + width - aw, y + height - ah, aw, ah, 270, 90);
		fillArc(x, y + height - ah, aw, ah, 180, 90);
	}

	/* Scanline fill: for each row, the pixels whose centres lie between the edges. */
	public void fillTriangle(int x1, int y1, int x2, int y2, int x3, int y3) {
		if (clipW <= 0 || clipH <= 0)
			return;
		touchedClip();
		fw89.midp.Native.triangle(px, scan, clipX, clipY, clipX + clipW, clipY + clipH,
		        x1 + transX, y1 + transY, x2 + transX, y2 + transY, x3 + transX, y3 + transY, argb);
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
		else if ((anchor & BASELINE) == 0)
			y += base;
		font.draw(this, character, x, y);
	}

	public void drawChars(char[] data, int offset, int length, int x, int y, int anchor) {
		if (offset < 0 || length < 0 || offset > data.length - length)
			throw new StringIndexOutOfBoundsException();
		checkAnchor(anchor, TEXT_V);
		font.drawString(this, null, data, offset, length, x, y, anchor);
	}

	public void drawString(String str, int x, int y, int anchor) {
		if (str == null)
			throw new NullPointerException();
		checkAnchor(anchor, TEXT_V);
		font.drawString(this, str, null, 0, str.length(), x, y, anchor);
	}

	public void drawSubstring(String str, int offset, int len, int x, int y, int anchor) {
		if (str == null)
			throw new NullPointerException();
		if (offset < 0 || len < 0 || offset > str.length() - len)
			throw new StringIndexOutOfBoundsException();
		checkAnchor(anchor, TEXT_V);
		font.drawString(this, str, null, offset, len, x, y, anchor);
	}

	/* --- Images ----------------------------------------------------------------------------- */

	/* Copies width x height pixels of src (ARGB, scanlength per line) to (x, y) of the
	   destination; with alpha, transparent pixels are skipped and translucent ones blended. */
	void blit(int[] src, int soffset, int scanlength, int dx, int dy, int width, int height,
	        int alpha) {
		int xa = Math.max(dx + transX, clipX), ya = Math.max(dy + transY, clipY);
		int xb = Math.min(dx + width + transX, clipX + clipW);
		int yb = Math.min(dy + height + transY, clipY + clipH);
		if (xa >= xb || ya >= yb)
			return;
		touched(xa, ya, xb, yb);
		if (tracker != null && xa == 0 && ya == 0)
			tracker.covered(xb, yb);
		/* Blending preserves opacity. A zero-alpha source leaves the destination
		   alone, and every written pixel has alpha 255, including drawRegion. */
		int sp = soffset + (ya - dy - transY) * scanlength + (xa - dx - transX);
		if (!fw89.midp.Native.blit(px, scan, xa, ya, xb, yb, src, sp, 1, scanlength, alpha))
			throw new ArrayIndexOutOfBoundsException();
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

	/* TiledLayer has already selected the cells intersecting the clip. Draw
	   the visible rectangle together, including both partial edge cells. */
	public boolean fw89Tiles(Image image, int[] cells, int[] tiles, int cols, int first,
	        int nx, int ny, int x, int y, int tw, int th) {
		x += transX;
		y += transY;
		int x0 = Math.max(x, clipX), y0 = Math.max(y, clipY);
		int x1 = Math.min(x + nx * tw, clipX + clipW);
		int y1 = Math.min(y + ny * th, clipY + clipH);
		if (x0 >= x1 || y0 >= y1 || x0 - x < 0 || y0 - y < 0 || x0 - x >= tw || y0 - y >= th)
			return false;
		touched(x0, y0, x1, y1);
		if (tracker != null && x0 == 0 && y0 == 0) {
			int index = cells[first];
			if ((index < 0 ? tiles[-index] : index) != 0)
				tracker.covered(Math.min(x + tw, x1), Math.min(y + th, y1));
		}
		int result = fw89.midp.Native.tiles(px, scan, x0, y0, x1, y1, image.px, image.w,
		        image.blitMode(), tw, th, cells, cols, first, tiles, x0 - x, y0 - y);
		if (result < 0)
			throw new ArrayIndexOutOfBoundsException();
		return result > 0;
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
			blit(src.px, y_src * src.w + x_src, src.w, x, y, width, height, src.blitMode());
			return;
		}
		fw89DrawPixels(src.px, null, y_src * src.w + x_src, src.w, width, height, transform,
		        x, y, src.blitMode());
	}

	/* Source is either ARGB (mode is a blit mode) or Nokia shorts (mode is
	   the packed format). Clip before converting, including rotated draws. */
	public void fw89DrawPixels(int[] src, short[] packed, int offset, int sw, int width,
	        int height, int transform, int x, int y, int mode) {
		boolean swap = (transform & 4) != 0;
		int dw = swap ? height : width, dh = swap ? width : height;
		int xa = Math.max(x + transX, clipX), ya = Math.max(y + transY, clipY);
		int xb = Math.min(x + dw + transX, clipX + clipW), yb = Math.min(y + dh + transY, clipY + clipH);
		if (xa >= xb || ya >= yb)
			return;
		touched(xa, ya, xb, yb);
		if (tracker != null && xa == 0 && ya == 0)
			tracker.covered(xb, yb);
		/* The source pixel of destination (u, v) in the region: s = base + u * du + v * dv. */
		int base, du, dv;
		switch (transform) {
			case Image.TRANS_NONE:
				base = 0; du = 1; dv = sw; break;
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
		base += offset;
		int sp = base + (xa - x - transX) * du + (ya - y - transY) * dv;
		boolean ok = packed == null ?
		        fw89.midp.Native.blit(px, scan, xa, ya, xb, yb, src, sp, du, dv, mode) :
		        fw89.midp.Native.blit16(px, scan, xa, ya, xb, yb, packed, sp, du, dv, mode);
		if (!ok)
			throw new ArrayIndexOutOfBoundsException();
	}

	public void drawRGB(int[] rgbData, int offset, int scanlength, int x, int y, int width,
	        int height, boolean processAlpha) {
		if (rgbData == null)
			throw new NullPointerException();
		if (width < 0 || height < 0 || offset < 0 || offset + width > rgbData.length)
			throw new IllegalArgumentException();
		blit(rgbData, offset, scanlength, x, y, width, height, processAlpha ? 1 : 0);
	}

	/* Only the destination is clipped. Copy bottom-up when a lower destination
	   overlaps the source. arraycopy handles overlap within each scanline. */
	public void copyArea(int sx, int sy, int w, int h, int x, int y, int anchor) {
		if (owner == null)
			throw new IllegalStateException();
		checkAnchor(anchor, IMAGE_V);
		sx += transX;
		sy += transY;
		if (w < 0 || h < 0 || sx < 0 || sy < 0 || sx > bw - w || sy > bh - h)
			throw new IllegalArgumentException();
		int dx = anchorX(x, w, anchor) + transX;
		int dy = anchorY(y, h, anchor) + transY;
		int left = Math.max(dx, clipX), top = Math.max(dy, clipY);
		int right = Math.min(dx + w, clipX + clipW), bottom = Math.min(dy + h, clipY + clipH);
		if (left >= right || top >= bottom)
			return;
		touched(left, top, right, bottom);
		/* Keep unread rows intact. The row buffer also handles horizontal overlap
		   and leaves zero padding for the opaque blit. */
		int step = dy > sy ? -1 : 1;
		int row = step < 0 ? bottom - 1 : top;
		for (int n = bottom - top; n > 0; n--, row += step)
			System.arraycopy(px, (sy + row - dy) * scan + sx + left - dx,
			        px, row * scan + left, right - left);
	}

	/* Copies a region of this Graphics' own pixels (the screen) within the bounds. */
	void copyScreenArea(int sx, int sy, int w, int h, int ax, int ay, int anchor) {
		int dx = anchorX(ax, w, anchor) + sx, dy = anchorY(ay, h, anchor) + sy;
		if (w <= 0 || h <= 0)
			return;
		sx += transX;
		sy += transY;
		dx += transX;
		dy += transY;
		int left = Math.max(dx, clipX), top = Math.max(dy, clipY);
		int right = Math.min(dx + w, clipX + clipW), bottom = Math.min(dy + h, clipY + clipH);
		if (left >= right || top >= bottom)
			return;
		/* Keep unread rows intact. The row buffer also handles horizontal overlap
		   and leaves zero padding for the opaque blit. */
		int step = dy > sy ? -1 : 1;
		int row = step < 0 ? bottom - 1 : top;
		int[] tmp = new int[right - left];
		int from = sx + left - dx;
		int pad = from < 0 && from > -tmp.length ? -from : 0;
		int count = from >= bw || from <= -tmp.length ? 0 : Math.min(tmp.length - pad, bw - from - pad);
		for (int n = bottom - top; n > 0; n--, row += step) {
			int yy = sy + row - dy;
			if (yy < 0 || yy >= bh || count == 0) {
				fw89.midp.Native.fill(px, scan, left, row, right, row + 1, 0xff000000);
				continue;
			}
			System.arraycopy(px, yy * scan + from + pad, tmp, pad, count);
			fw89.midp.Native.blit(px, scan, left, row, right, row + 1, tmp, 0, 1, tmp.length, 0);
		}
	}
}
