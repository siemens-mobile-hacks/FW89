/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/*
 * FW89's sprite (doc/java.md): frames on a shared sheet, a frame sequence, a transform that
 * turns the whole sprite about its reference pixel, collisions on the bounding boxes or on
 * the pixels that are not transparent. Position and size (Layer) are the turned frame's; the
 * reference pixel and the collision rectangle are kept as in the frame before the transform.
 */
public class Sprite extends Layer {
	public static final int TRANS_NONE = 0;
	public static final int TRANS_MIRROR_ROT180 = 1;
	public static final int TRANS_MIRROR = 2;
	public static final int TRANS_ROT180 = 3;
	public static final int TRANS_MIRROR_ROT270 = 4;
	public static final int TRANS_ROT90 = 5;
	public static final int TRANS_ROT270 = 6;
	public static final int TRANS_MIRROR_ROT90 = 7;

	Image source;
	int frameWidth, frameHeight;
	int[] frameSequence;
	int sequenceIndex, transform;
	int refX, refY;
	private Image sheet;
	private int columns, frameCount;
	private int boxX, boxY, boxW, boxH;
	private boolean customBox, customSequence;

	public Sprite(Image image) {
		super(image.getWidth(), image.getHeight());
		source = image;
		frameWidth = image.getWidth();
		frameHeight = image.getHeight();
		sheet = image;
		columns = frameCount = 1;
		boxW = w;
		boxH = h;
		frameSequence = new int[] {0};
	}

	public Sprite(Image image, int frameWidth, int frameHeight) {
		super(frameWidth, frameHeight);
		if (frameWidth < 1 || frameHeight < 1 || image.getWidth() % frameWidth != 0 ||
		        image.getHeight() % frameHeight != 0)
			throw new IllegalArgumentException();
		source = image;
		this.frameWidth = frameWidth;
		this.frameHeight = frameHeight;
		/* Preserve the frame snapshot for mutable sources without allocating one image per cell. */
		sheet = image.isMutable() ? Image.createImage(image) : image;
		boxW = w;
		boxH = h;
		columns = image.w / frameWidth;
		frameCount = columns * (image.h / frameHeight);
		allFrames();
	}

	public Sprite(Sprite s) {
		super(s.w, s.h);
		source = s.source;
		frameWidth = s.frameWidth;
		frameHeight = s.frameHeight;
		sheet = s.sheet;
		columns = s.columns;
		frameCount = s.frameCount;
		customBox = s.customBox;
		boxX = s.boxX;
		boxY = s.boxY;
		boxW = s.boxW;
		boxH = s.boxH;
		frameSequence = s.frameSequence;
		customSequence = s.customSequence;
		sequenceIndex = s.sequenceIndex;
		transform = s.transform;
		x = s.x;
		y = s.y;
		visible = s.visible;
		refX = s.refX;
		refY = s.refY;
	}

	public void defineReferencePixel(int rx, int ry) {
		refX = rx;
		refY = ry;
	}

	public void setRefPixelPosition(int rx, int ry) {
		x = rx - turnedRef(true);
		y = ry - turnedRef(false);
	}

	public int getRefPixelX() {
		return x + turnedRef(true);
	}

	public int getRefPixelY() {
		return y + turnedRef(false);
	}

	/* The reference pixel's place in the turned frame. */
	private int turnedRef(boolean horizontal) {
		if (horizontal == ((transform & 4) == 0))
			return (transform & 2) == 0 ? refX : frameWidth - 1 - refX;
		return (transform & 1) == 0 ? refY : frameHeight - 1 - refY;
	}

	public void setFrame(int sequenceIndex) {
		if (sequenceIndex < 0 || sequenceIndex >= frameSequence.length)
			throw new IndexOutOfBoundsException();
		this.sequenceIndex = sequenceIndex;
	}

	public final int getFrame() {
		return sequenceIndex;
	}

	public int getRawFrameCount() {
		return frameCount;
	}

	public int getFrameSequenceLength() {
		return frameSequence.length;
	}

	public void setFrameSequence(int[] sequence) {
		if (sequence == null) {
			allFrames();
		} else {
			if (sequence.length == 0)
				throw new IllegalArgumentException();
			for (int i = 0; i < sequence.length; i++) {
				if (sequence[i] < 0 || sequence[i] >= frameCount)
					throw new ArrayIndexOutOfBoundsException();
			}
			frameSequence = new int[sequence.length];
			System.arraycopy(sequence, 0, frameSequence, 0, sequence.length);
			customSequence = true;
		}
		sequenceIndex = 0;
	}

	private void allFrames() {
		frameSequence = new int[frameCount];
		for (int i = 0; i < frameCount; i++)
			frameSequence[i] = i;
		customSequence = false;
	}

	public void nextFrame() {
		sequenceIndex = (sequenceIndex + 1) % frameSequence.length;
	}

	public void prevFrame() {
		sequenceIndex = (sequenceIndex + frameSequence.length - 1) % frameSequence.length;
	}

	public int getTransform() {
		return transform;
	}

	public void setTransform(int transform) {
		if (transform < TRANS_NONE || transform > TRANS_MIRROR_ROT90)
			throw new IllegalArgumentException();
		turn(transform, getRefPixelX(), getRefPixelY());
	}

	private void turn(int transform, int rx, int ry) {
		boolean swap = (transform & 4) != 0;
		this.transform = transform;
		w = swap ? frameHeight : frameWidth;
		h = swap ? frameWidth : frameHeight;
		setRefPixelPosition(rx, ry);
	}

	/* The animation goes on unless there are fewer frames than before, the reference pixel
	   stays where it is on the screen, and the collision rectangle is kept for frames of the
	   same size (MIDP 2.0). */
	public void setImage(Image img, int frameWidth, int frameHeight) {
		Sprite s = new Sprite(img, frameWidth, frameHeight);
		int rx = getRefPixelX(), ry = getRefPixelY();
		boolean resized = frameWidth != this.frameWidth || frameHeight != this.frameHeight;
		boolean fewer = s.frameCount < frameCount;
		source = img;
		this.frameWidth = frameWidth;
		this.frameHeight = frameHeight;
		sheet = s.sheet;
		columns = s.columns;
		frameCount = s.frameCount;
		if (resized) {
			customBox = s.customBox;
			boxX = s.boxX;
			boxY = s.boxY;
			boxW = s.boxW;
			boxH = s.boxH;
			turn(transform, rx, ry);
		}
		if (fewer)
			sequenceIndex = 0;
		if (fewer || !customSequence)
			allFrames();
	}

	public Image getImage() {
		return source;
	}

	private int offset() {
		int frame = frameSequence[sequenceIndex];
		return frame % columns * frameWidth + frame / columns * frameHeight * sheet.w;
	}

	public void paint(Graphics g) {
		if (!visible)
			return;
		int index = frameSequence[sequenceIndex];
		int sx = index % columns * frameWidth, sy = index / columns * frameHeight;
		if (transform == TRANS_NONE)
			sheet.blitRegionTo(g, sx, sy, w, h, x, y);
		else if (sheet.fw89TargetOf(g))
			Image.createImage(sheet, sx, sy, frameWidth, frameHeight, transform).blitTo(g, x, y);
		else
			g.drawRegion(sheet, sx, sy, frameWidth, frameHeight, transform, x, y,
			        Graphics.TOP | Graphics.LEFT);
	}

	/* Start of an overlap in the original sheet, after reversing the frame transform. */
	private int pixelOffset(int u, int v) {
		int sx = (transform & 4) == 0 ? u : v;
		int sy = (transform & 4) == 0 ? v : u;
		if ((transform & 2) != 0)
			sx = frameWidth - 1 - sx;
		if ((transform & 1) != 0)
			sy = frameHeight - 1 - sy;
		return offset() + sy * sheet.w + sx;
	}

	private int step(boolean horizontal) {
		if (horizontal == ((transform & 4) == 0))
			return (transform & 2) == 0 ? 1 : -1;
		return (transform & 1) == 0 ? sheet.w : -sheet.w;
	}

	private int boxStart(boolean horizontal) {
		if (horizontal == ((transform & 4) == 0))
			return (transform & 2) == 0 ? boxX : frameWidth - boxX - boxW;
		return (transform & 1) == 0 ? boxY : frameHeight - boxY - boxH;
	}

	/* An invisible sprite or tiled layer hits nothing (MIDP 2.0). */
	public boolean collidesWith(Sprite s, boolean pixelLevel) {
		if (!visible || !s.visible)
			return false;
		/* Common case: two untransformed frame rectangles on their respective sheets. */
		if ((transform | s.transform) == 0 && !customBox && !s.customBox) {
			int left = Math.max(x, s.x), top = Math.max(y, s.y);
			int right = Math.min(x + w, s.x + s.w), bottom = Math.min(y + h, s.y + s.h);
			if (right <= left || bottom <= top)
				return false;
			if (!pixelLevel || (!sheet.alpha && !s.sheet.alpha))
				return true;
			int a = offset() + (top - y) * sheet.w + left - x;
			int b = s.offset() + (top - s.y) * s.sheet.w + left - s.x;
			return fw89.midp.Native.collide(sheet.px, a, 1, sheet.w, s.sheet.px, b, 1, s.sheet.w,
			        right - left, bottom - top);
		}
		return overlaps(s, s.sheet, s.x, s.y, 0, s.w, s.h, pixelLevel);
	}

	public boolean collidesWith(Image image, int x, int y, boolean pixelLevel) {
		return visible && overlaps(null, image, x, y, 0, image.w, image.h, pixelLevel);
	}

	private boolean overlaps(Sprite other, Image image, int x, int y, int base,
	        int bw, int bh, boolean pixelLevel) {
		int ax = this.x, ay = this.y;
		boolean swap = (transform & 4) != 0;
		int x0 = ax + boxStart(true), y0 = ay + boxStart(false);
		int x1 = x0 + (swap ? boxH : boxW), y1 = y0 + (swap ? boxW : boxH);
		if (other != null) {
			boolean flip = (other.transform & 4) != 0;
			int bx = x + other.boxStart(true), by = y + other.boxStart(false);
			x0 = Math.max(x0, bx);
			y0 = Math.max(y0, by);
			x1 = Math.min(x1, bx + (flip ? other.boxH : other.boxW));
			y1 = Math.min(y1, by + (flip ? other.boxW : other.boxH));
		}
		/* A collision rectangle may extend outside its frame. Only pixels within
		   both frames can contribute to a pixel-level hit. */
		if (pixelLevel) {
			x0 = Math.max(x0, ax);
			y0 = Math.max(y0, ay);
			x1 = Math.min(x1, ax + w);
			y1 = Math.min(y1, ay + h);
		}
		if (pixelLevel || other == null) {
			x0 = Math.max(x0, x);
			y0 = Math.max(y0, y);
			x1 = Math.min(x1, x + bw);
			y1 = Math.min(y1, y + bh);
		}
		if (x0 >= x1 || y0 >= y1)
			return false;
		if (!pixelLevel || (!sheet.alpha && !image.alpha))
			return true;
		int a = pixelOffset(x0 - ax, y0 - ay);
		int b = other == null ? base + (y0 - y) * image.w + x0 - x : other.pixelOffset(x0 - x, y0 - y);
		int au = step(true), av = step(false);
		int bu = other == null ? 1 : other.step(true);
		int bv = other == null ? image.w : other.step(false);
		return fw89.midp.Native.collide(sheet.px, a, au, av, image.px, b, bu, bv, x1 - x0, y1 - y0);
	}

	public boolean collidesWith(TiledLayer t, boolean pixelLevel) {
		if (!visible || !t.visible)
			return false;
		int left = x + boxStart(true) - t.x, top = y + boxStart(false) - t.y;
		int right = Math.min(t.w, left + ((transform & 4) == 0 ? boxW : boxH));
		int bottom = Math.min(t.h, top + ((transform & 4) == 0 ? boxH : boxW));
		int tw = t.tileWidth, th = t.tileHeight, stride = t.image.w / tw;
		for (int r = Math.max(0, top) / th; r * th < bottom; r++) {
			for (int c = Math.max(0, left) / tw; c * tw < right; c++) {
				int index = t.cells[r * t.cols + c];
				if (index < 0)
					index = t.tiles[-index];
				if (index == 0)
					continue;
				int base = (index - 1) / stride * th * t.image.w + (index - 1) % stride * tw;
				if (overlaps(null, t.image, t.x + c * tw, t.y + r * th, base, tw, th, pixelLevel))
					return true;
			}
		}
		return false;
	}

	public void defineCollisionRectangle(int x, int y, int width, int height) {
		if (width < 0 || height < 0)
			throw new IllegalArgumentException();
		customBox = x != 0 || y != 0 || width != frameWidth || height != frameHeight;
		boxX = x;
		boxY = y;
		boxW = width;
		boxH = height;
	}
}
