/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

import javax.microedition.lcdui.Image;

/*
 * The Siemens API's background of 8 x 8 tiles: a map of tile numbers (0 transparent, 1 white,
 * 2 black, 3 the first of the MIDlet's tiles), repeated over the whole drawing area, the map's
 * point setPositionInMap() at the area's top left.
 */
public class TiledBackground extends GraphicObject {
	private final int[][] tiles; /* 64 ARGB pixels each, 0: transparent */
	private final byte[] map;
	private final int mw, mh;
	private int px, py;

	public TiledBackground(byte[] tilePixels, byte[] tileMask, byte[] map, int widthInTiles,
	        int heightInTiles) {
		this(user(tilePixels, tileMask), map, widthInTiles, heightInTiles);
	}

	public TiledBackground(Image tilePixels, Image tileMask, byte[] map, int widthInTiles,
	        int heightInTiles) {
		this(user(tilePixels, tileMask), map, widthInTiles, heightInTiles);
	}

	public TiledBackground(ExtendedImage tilePixels, ExtendedImage tileMask, byte[] map,
	        int widthInTiles, int heightInTiles) {
		this(tilePixels.getImage(), tileMask == null ? null : tileMask.getImage(), map, widthInTiles,
		        heightInTiles);
	}

	private TiledBackground(int[][] user, byte[] map, int widthInTiles, int heightInTiles) {
		if (widthInTiles <= 0 || heightInTiles <= 0 || map.length < widthInTiles * heightInTiles)
			throw new IllegalArgumentException();
		tiles = new int[3 + user.length][];
		tiles[0] = new int[64];
		tiles[1] = new int[64];
		tiles[2] = new int[64];
		for (int i = 0; i < 64; i++) {
			tiles[1][i] = ExtendedImage.WHITE;
			tiles[2][i] = ExtendedImage.BLACK;
		}
		System.arraycopy(user, 0, tiles, 3, user.length);
		for (int i = 0; i < widthInTiles * heightInTiles; i++) {
			if ((map[i] & 255) >= tiles.length)
				throw new IllegalArgumentException("tile " + (map[i] & 255));
		}
		this.map = map;
		mw = widthInTiles;
		mh = heightInTiles;
	}

	private static int[][] user(byte[] pixels, byte[] mask) {
		int[][] t = new int[pixels.length / 8][];
		for (int n = 0; n < t.length; n++) {
			t[n] = new int[64];
			for (int i = 0; i < 64; i++) {
				int b = n * 8 + (i >> 3), bit = 7 - (i & 7);
				if (mask == null || (mask[b] >> bit & 1) != 0)
					t[n][i] = (pixels[b] >> bit & 1) != 0 ? ExtendedImage.BLACK : ExtendedImage.WHITE;
			}
		}
		return t;
	}

	private static int[][] user(Image pixels, Image mask) {
		if (pixels.getWidth() != 8 || pixels.getHeight() % 8 != 0)
			throw new IllegalArgumentException();
		int[][] t = new int[pixels.getHeight() / 8][];
		for (int n = 0; n < t.length; n++) {
			t[n] = new int[64];
			for (int i = 0; i < 64; i++) {
				int p = pixels.px[n * 64 + i];
				if (mask == null || ExtendedImage.dark(mask.px[n * 64 + i]))
					t[n][i] = p | 0xff000000;
			}
		}
		return t;
	}

	public void setPositionInMap(int x, int y) {
		px = x;
		py = y;
	}

	void draw(int[] dst, int scan, int x0, int y0, int x1, int y1, int ox, int oy) {
		int fw = mw * 8, fh = mh * 8;
		for (int yy = y0; yy < y1; yy++) {
			int my = (py + yy - oy) % fh;
			if (my < 0)
				my += fh;
			int row = (my >> 3) * mw, ty = (my & 7) << 3;
			int mx = (px + x0 - ox) % fw;
			if (mx < 0)
				mx += fw;
			for (int xx = x0; xx < x1; xx++) {
				int p = tiles[map[row + (mx >> 3)] & 255][ty + (mx & 7)];
				if (p != 0)
					dst[yy * scan + xx] = p;
				if (++mx == fw)
					mx = 0;
			}
		}
	}
}
