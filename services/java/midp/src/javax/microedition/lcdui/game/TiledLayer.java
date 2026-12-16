/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/* FW89's tiled layer (doc/java.md): a grid of cells, each showing a tile of the image. */
public class TiledLayer extends Layer {
	Image image;
	int tileWidth, tileHeight, rows, cols;
	/* Negative cell indices refer to animation slots. Static indices need
	   no table, and slot zero is unused. */
	int[] tiles = new int[1];
	int[] cells;
	int numStatic;

	public TiledLayer(int columns, int rows, Image image, int tileWidth, int tileHeight) {
		super(0, 0);
		if (columns < 1 || rows < 1 || (long)columns * rows > Integer.MAX_VALUE)
			throw new IllegalArgumentException();
		this.rows = rows;
		this.cols = columns;
		setSheet(image, tileWidth, tileHeight);
		cells = new int[columns * rows];
	}

	public int createAnimatedTile(int staticTileIndex) {
		if (staticTileIndex < 0 || staticTileIndex > numStatic)
			throw new IndexOutOfBoundsException();
		int[] n = new int[tiles.length + 1];
		System.arraycopy(tiles, 0, n, 0, tiles.length);
		n[tiles.length] = staticTileIndex;
		tiles = n;
		return -(tiles.length - 1);
	}

	public void setAnimatedTile(int animatedTileIndex, int staticTileIndex) {
		if (animatedTileIndex >= 0 || animatedTileIndex <= -tiles.length ||
		        staticTileIndex < 0 || staticTileIndex > numStatic)
			throw new IndexOutOfBoundsException();
		tiles[-animatedTileIndex] = staticTileIndex;
	}

	public int getAnimatedTile(int animatedTileIndex) {
		if (animatedTileIndex >= 0 || animatedTileIndex <= -tiles.length)
			throw new IndexOutOfBoundsException();
		return tiles[-animatedTileIndex];
	}

	public void setCell(int col, int row, int tileIndex) {
		if (col < 0 || col >= cols || row < 0 || row >= rows || tileIndex > numStatic ||
		        tileIndex <= -tiles.length)
			throw new IndexOutOfBoundsException();
		cells[row * cols + col] = tileIndex;
	}

	public int getCell(int col, int row) {
		if (col < 0 || col >= cols || row < 0 || row >= rows)
			throw new IndexOutOfBoundsException();
		return cells[row * cols + col];
	}

	public void fillCells(int col, int row, int numCols, int numRows, int tileIndex) {
		if (numCols < 0 || numRows < 0)
			throw new IllegalArgumentException();
		if (col < 0 || row < 0 || col >= cols || row >= rows || col > cols - numCols ||
		        row > rows - numRows || tileIndex > numStatic || tileIndex <= -tiles.length)
			throw new IndexOutOfBoundsException();
		int start = row * cols + col;
		for (int r = 0; r < numRows; r++, start += cols)
			for (int i = start; i < start + numCols; i++)
				cells[i] = tileIndex;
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
		setSheet(image, tileWidth, tileHeight);
	}

	private void setSheet(Image image, int tileWidth, int tileHeight) {
		if (image == null || tileWidth < 1 || tileHeight < 1 ||
		        image.getWidth() % tileWidth != 0 || image.getHeight() % tileHeight != 0 ||
		        (long)cols * tileWidth > Integer.MAX_VALUE || (long)rows * tileHeight > Integer.MAX_VALUE)
			throw new IllegalArgumentException();
		int count = (image.getWidth() / tileWidth) * (image.getHeight() / tileHeight);
		/* Fewer tiles invalidate the old map, including its animations. */
		if (count < numStatic) {
			tiles = new int[1];
			for (int i = 0; i < cells.length; i++)
				cells[i] = 0;
		}
		this.image = image;
		this.tileWidth = tileWidth;
		this.tileHeight = tileHeight;
		w = cols * tileWidth;
		h = rows * tileHeight;
		numStatic = count;
	}

	public final void paint(Graphics g) {
		if (!visible || g.getClipWidth() == 0 || g.getClipHeight() == 0)
			return;
		/* Intersect in layer coordinates before dividing, including partial edge tiles. */
		long left = (long)g.getClipX() - x, top = (long)g.getClipY() - y;
		long right = left + g.getClipWidth(), bottom = top + g.getClipHeight();
		if (right <= 0 || bottom <= 0 || left >= w || top >= h)
			return;
		int c0 = left <= 0 ? 0 : (int)left / tileWidth;
		int r0 = top <= 0 ? 0 : (int)top / tileHeight;
		int c1 = right >= w ? cols : ((int)right - 1) / tileWidth + 1;
		int r1 = bottom >= h ? rows : ((int)bottom - 1) / tileHeight + 1;
		boolean self = image.fw89TargetOf(g);
		if (!self && g.fw89Tiles(image, cells, tiles, cols, r0 * cols + c0, c1 - c0, r1 - r0,
		        x + c0 * tileWidth, y + r0 * tileHeight, tileWidth, tileHeight))
			return;
		int stride = image.getWidth() / tileWidth;
		for (int r = r0; r < r1; r++) {
			int dy = y + r * tileHeight;
			for (int c = c0; c < c1; c++) {
				int index = cells[r * cols + c];
				if (index < 0)
					index = tiles[-index];
				if (index == 0)
					continue;
				int sx = (index - 1) % stride * tileWidth;
				int sy = (index - 1) / stride * tileHeight;
				int dx = x + c * tileWidth;
				if (self)
					Image.createImage(image, sx, sy, tileWidth, tileHeight, Image.TRANS_NONE).blitTo(g, dx, dy);
				else
					image.blitRegionTo(g, sx, sy, tileWidth, tileHeight, dx, dy);
			}
		}
	}
}
