/* SPDX-License-Identifier: MIT */
package com.siemens.mp.color_game;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/* The Siemens API's tiled layer: MIDP 2.0's (javax.microedition.lcdui.game.TiledLayer) does the
   work. */
public class TiledLayer extends Layer {
	private final javax.microedition.lcdui.game.TiledLayer t;

	public TiledLayer(int columns, int rows, Image image, int tileWidth, int tileHeight) {
		super(columns * tileWidth, rows * tileHeight);
		setLayerImage(image);
		t = new javax.microedition.lcdui.game.TiledLayer(columns, rows, image, tileWidth, tileHeight);
	}

	public int createAnimatedTile(int staticTileIndex) {
		return t.createAnimatedTile(staticTileIndex);
	}

	public void fillCells(int col, int row, int width, int height, int tileIndex) {
		t.fillCells(col, row, width, height, tileIndex);
	}

	public int getAnimatedTile(int animatedTileIndex) {
		return t.getAnimatedTile(animatedTileIndex);
	}

	public int getCell(int col, int row) {
		return t.getCell(col, row);
	}

	public final int getCellHeight() {
		return t.getCellHeight();
	}

	public final int getCellWidth() {
		return t.getCellWidth();
	}

	public final int getColumns() {
		return t.getColumns();
	}

	public final int getRows() {
		return t.getRows();
	}

	public final void paint(Graphics g) {
		if (!visible)
			return;
		t.setPosition(x, y);
		t.paint(g);
	}

	public void setAnimatedTile(int animatedTileIndex, int staticTileIndex) {
		t.setAnimatedTile(animatedTileIndex, staticTileIndex);
	}

	public void setCell(int col, int row, int tileIndex) {
		t.setCell(col, row, tileIndex);
	}

	public void setStaticTileSet(Image image, int tileWidth, int tileHeight) {
		t.setStaticTileSet(image, tileWidth, tileHeight);
		setLayerImage(image);
		w = t.getColumns() * tileWidth;
		h = t.getRows() * tileHeight;
	}
}
