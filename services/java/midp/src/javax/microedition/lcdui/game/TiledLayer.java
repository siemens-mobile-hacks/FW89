/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/* FW89's tiled layer (doc/java.md): a grid of cells, each showing a tile of the image. */
public class TiledLayer extends Layer {
	Image image;
	int tileWidth, tileHeight, rows, cols;
	int[] tiles;
	int[] cells;
	int numStatic;

	public TiledLayer(int columns, int rows, Image image, int tileWidth, int tileHeight) {
		super(columns * tileWidth, rows * tileHeight);
		if (image == null || columns < 1 || rows < 1 || tileWidth < 1 || tileHeight < 1 ||
		        image.getWidth() % tileWidth != 0 || image.getHeight() % tileHeight != 0)
			throw new IllegalArgumentException();
		this.image = image;
		this.tileWidth = tileWidth;
		this.tileHeight = tileHeight;
		this.rows = rows;
		this.cols = columns;
		numStatic = (image.getWidth() / tileWidth) * (image.getHeight() / tileHeight);
		tiles = new int[numStatic + 1];
		for (int i = 0; i <= numStatic; i++)
			tiles[i] = i;
		cells = new int[columns * rows];
	}

	public int createAnimatedTile(int staticTileIndex) {
		if (staticTileIndex < 0 || staticTileIndex > numStatic)
			throw new IndexOutOfBoundsException();
		int[] n = new int[tiles.length + 1];
		System.arraycopy(tiles, 0, n, 0, tiles.length);
		n[tiles.length] = -tiles.length;
		tiles = n;
		setAnimatedTile(-(tiles.length - 1), staticTileIndex);
		return -(tiles.length - 1);
	}

	public void setAnimatedTile(int animatedTileIndex, int staticTileIndex) {
		if (animatedTileIndex >= 0 || -animatedTileIndex >= tiles.length ||
		        staticTileIndex < 0 || staticTileIndex > numStatic)
			throw new IndexOutOfBoundsException();
		tiles[-animatedTileIndex] = staticTileIndex;
	}

	public int getAnimatedTile(int animatedTileIndex) {
		if (animatedTileIndex >= 0 || -animatedTileIndex >= tiles.length)
			throw new IndexOutOfBoundsException();
		return tiles[-animatedTileIndex];
	}

	public void setCell(int col, int row, int tileIndex) {
		if (col < 0 || col >= cols || row < 0 || row >= rows || tileIndex > numStatic ||
		        -tileIndex >= tiles.length)
			throw new IndexOutOfBoundsException();
		cells[row * cols + col] = tileIndex;
	}

	public int getCell(int col, int row) {
		return cells[row * cols + col];
	}

	public void fillCells(int col, int row, int numCols, int numRows, int tileIndex) {
		for (int r = row; r < row + numRows; r++) {
			for (int c = col; c < col + numCols; c++)
				setCell(c, r, tileIndex);
		}
	}

	public int getCellWidth() {
		return tileWidth;
	}

	public int getCellHeight() {
		return tileHeight;
	}

	public int getColumns() {
		return cols;
	}

	public int getRows() {
		return rows;
	}

	public void setStaticTileSet(Image image, int tileWidth, int tileHeight) {
		TiledLayer t = new TiledLayer(cols, rows, image, tileWidth, tileHeight);
		this.image = image;
		this.tileWidth = tileWidth;
		this.tileHeight = tileHeight;
		w = cols * tileWidth;
		h = rows * tileHeight;
		numStatic = t.numStatic;
		tiles = t.tiles;
	}

	private Image tile(int index) {
		int colsPerRow = image.getWidth() / tileWidth;
		return Image.createImage(image, (index - 1) % colsPerRow * tileWidth,
		        (index - 1) / colsPerRow * tileHeight, tileWidth, tileHeight, Image.TRANS_NONE);
	}

	public final void paint(Graphics g) {
		if (!visible)
			return;
		for (int r = 0; r < rows; r++) {
			for (int c = 0; c < cols; c++) {
				int index = cells[r * cols + c];
				if (index == 0)
					continue;
				if (index < 0)
					index = tiles[-index];
				if (index == 0)
					continue;
				Image t = tile(index);
				t.blitTo(g, x + c * tileWidth, y + r * tileHeight);
			}
		}
	}
}
