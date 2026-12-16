/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Image;

public class TiledLayer extends Layer {
	public TiledLayer(int columns, int rows, Image image, int tileWidth, int tileHeight) {}
	public void setStaticTileSet(Image image, int tileWidth, int tileHeight) {}
	public void fillCells(int col, int row, int numCols, int numRows, int tileIndex) {}
	public int createAnimatedTile(int staticTileIndex) { return 0; }
	public int getAnimatedTile(int animatedTileIndex) { return 0; }
	public void setAnimatedTile(int animatedTileIndex, int staticTileIndex) {}
	public void setCell(int col, int row, int tileIndex) {}
	public int getCell(int col, int row) { return 0; }
	public int getCellWidth() { return 0; }
	public int getCellHeight() { return 0; }
	public int getColumns() { return 0; }
	public int getRows() { return 0; }
	public void paint(javax.microedition.lcdui.Graphics g) {}
}
