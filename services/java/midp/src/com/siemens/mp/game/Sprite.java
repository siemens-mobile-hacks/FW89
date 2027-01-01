/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

import javax.microedition.lcdui.Image;

/*
 * The Siemens API's sprite: frames one below the other, each width x height, with a mask
 * (1: drawn, 0: transparent). Bitmaps: 1 bit per pixel (1 black), from the byte at the array's
 * offset (an assumption, doc/java-siemens-api.md); an Image's own colours are
 * kept, a mask Image's dark pixels are drawn.
 */
public class Sprite extends GraphicObject {
	private final int w, h, frames;
	private final int[] argb; /* all frames, 0: transparent */
	private int x, y, frame;
	private int cx, cy, cw, ch;

	public Sprite(byte[] pixels, int pixel_offset, int width, int height, byte[] mask,
	        int mask_offset, int numFrames) {
		check(width, height * numFrames, numFrames);
		int n = width * height * numFrames;
		if (outside(pixels, pixel_offset, n / 8) || mask != null && outside(mask, mask_offset, n / 8))
			throw new IllegalArgumentException("size");
		w = width;
		h = height;
		frames = numFrames;
		argb = new int[n];
		for (int i = 0; i < n; i++) {
			boolean on = mask == null || (mask[mask_offset + (i >> 3)] >> (7 - (i & 7)) & 1) != 0;
			if (on)
				argb[i] = (pixels[pixel_offset + (i >> 3)] >> (7 - (i & 7)) & 1) != 0 ?
				        ExtendedImage.BLACK : ExtendedImage.WHITE;
		}
		cw = w;
		ch = h;
	}

	private static boolean outside(byte[] bits, int offset, int bytes) {
		return offset < 0 || offset > bits.length - bytes;
	}

	public Sprite(Image pixels, Image mask, int numFrames) {
		check(pixels.getWidth(), pixels.getHeight(), numFrames);
		if (mask != null && (mask.getWidth() != pixels.getWidth() || mask.getHeight() != pixels.getHeight()))
			throw new IllegalArgumentException("mask");
		w = pixels.getWidth();
		h = pixels.getHeight() / numFrames;
		frames = numFrames;
		argb = new int[w * h * frames];
		for (int i = 0; i < argb.length; i++) {
			int p = pixels.px[i];
			if ((p >>> 24) >= 128 && (mask == null || ExtendedImage.dark(mask.px[i])))
				argb[i] = p | 0xff000000;
		}
		cw = w;
		ch = h;
	}

	public Sprite(ExtendedImage pixels, ExtendedImage mask, int numFrames) {
		this(pixels.getImage(), mask == null ? null : mask.getImage(), numFrames);
	}

	private static void check(int width, int height, int numFrames) {
		if (width <= 0 || width % 8 != 0 || numFrames < 1 || height % numFrames != 0)
			throw new IllegalArgumentException();
	}

	public void setPosition(int x, int y) {
		this.x = x;
		this.y = y;
	}

	public int getXPosition() {
		return x;
	}

	public int getYPosition() {
		return y;
	}

	public void setCollisionRectangle(int x, int y, int width, int height) {
		cx = x;
		cy = y;
		cw = width;
		ch = height;
	}

	public boolean isCollidingWith(Sprite other) {
		return x + cx < other.x + other.cx + other.cw && other.x + other.cx < x + cx + cw &&
		        y + cy < other.y + other.cy + other.ch && other.y + other.cy < y + cy + ch;
	}

	public boolean isCollidingWithPos(int xpos, int ypos) {
		return xpos >= x + cx && xpos < x + cx + cw && ypos >= y + cy && ypos < y + cy + ch;
	}

	public void setFrame(int framenumber) {
		if (framenumber < 0 || framenumber >= frames)
			throw new IllegalArgumentException();
		frame = framenumber;
	}

	public int getFrame() {
		return frame;
	}

	void draw(int[] px, int scan, int x0, int y0, int x1, int y1, int ox, int oy) {
		int sx = ox + x, sy = oy + y;
		int xa = Math.max(sx, x0), ya = Math.max(sy, y0);
		int xb = Math.min(sx + w, x1), yb = Math.min(sy + h, y1);
		if (xa >= xb || ya >= yb)
			return;
		int base = (frame * h + ya - sy) * w + xa - sx;
		fw89.midp.Native.blit(px, scan, xa, ya, xb, yb, argb, base, 1, w, 2);
	}
}
