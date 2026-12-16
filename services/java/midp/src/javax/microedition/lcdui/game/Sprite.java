/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/*
 * FW89's sprite (doc/java.md): frames cut from one image, a frame sequence, a transform that
 * turns the whole sprite about its reference pixel, collisions on the bounding boxes or on
 * the pixels that are not transparent.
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
	Image[] frames;

	public Sprite(Image image) {
		super(image.getWidth(), image.getHeight());
		source = image;
		frameWidth = image.getWidth();
		frameHeight = image.getHeight();
		frames = new Image[] {image};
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
		int rows = image.getHeight() / frameHeight, cols = image.getWidth() / frameWidth;
		frames = new Image[rows * cols];
		for (int r = 0; r < rows; r++) {
			for (int c = 0; c < cols; c++)
				frames[r * cols + c] = Image.createImage(image, c * frameWidth, r * frameHeight,
				        frameWidth, frameHeight, TRANS_NONE);
		}
		frameSequence = new int[frames.length];
		for (int i = 0; i < frameSequence.length; i++)
			frameSequence[i] = i;
	}

	public Sprite(Sprite s) {
		super(s.w, s.h);
		source = s.source;
		frameWidth = s.frameWidth;
		frameHeight = s.frameHeight;
		frames = s.frames;
		frameSequence = s.frameSequence;
		sequenceIndex = s.sequenceIndex;
		transform = s.transform;
		x = s.x;
		y = s.y;
		refX = s.refX;
		refY = s.refY;
	}

	public void defineReferencePixel(int rx, int ry) {
		refX = rx;
		refY = ry;
	}

	public void setRefPixelPosition(int rx, int ry) {
		setPosition(rx - refX, ry - refY);
	}

	public int getRefPixelX() {
		return x + refX;
	}

	public int getRefPixelY() {
		return y + refY;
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
		return frames.length;
	}

	public int getFrameSequenceLength() {
		return frameSequence.length;
	}

	public void setFrameSequence(int[] sequence) {
		if (sequence == null) {
			frameSequence = new int[frames.length];
			for (int i = 0; i < frameSequence.length; i++)
				frameSequence[i] = i;
		} else {
			for (int i = 0; i < sequence.length; i++) {
				if (sequence[i] < 0 || sequence[i] >= frames.length)
					throw new ArrayIndexOutOfBoundsException();
			}
			frameSequence = sequence;
		}
		sequenceIndex = 0;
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
		this.transform = transform;
	}

	public void setImage(Image img, int frameWidth, int frameHeight) {
		Sprite s = new Sprite(img, frameWidth, frameHeight);
		source = img;
		this.frameWidth = frameWidth;
		this.frameHeight = frameHeight;
		frames = s.frames;
		w = frameWidth;
		h = frameHeight;
		frameSequence = s.frameSequence;
		sequenceIndex = 0;
	}

	public Image getImage() {
		return source;
	}

	private Image frame() {
		return frames[frameSequence[sequenceIndex]];
	}

	/* Where the current frame is drawn, given the transform about the reference pixel. */
	private int drawX() {
		int max = Math.max(w, h);
		switch (transform) {
			default:
				return x;
			case TRANS_ROT90:
				return x + refX - (h - 1 - refY) - (max - h) / 2 + (max - w) / 2;
			case TRANS_ROT270:
				return x + refX - refY - (max - h) / 2 + (max - w) / 2;
			case TRANS_MIRROR_ROT270:
				return x + refX - refY - (max - h) / 2 + (max - w) / 2;
			case TRANS_MIRROR_ROT90:
				return x + refX - (h - 1 - refY) - (max - h) / 2 + (max - w) / 2;
		}
	}

	private int drawY() {
		int max = Math.max(w, h);
		switch (transform) {
			default:
				return y;
			case TRANS_ROT90:
				return y + refY - refX - (max - w) / 2 + (max - h) / 2;
			case TRANS_ROT270:
				return y + refY - (w - 1 - refX) - (max - w) / 2 + (max - h) / 2;
			case TRANS_MIRROR_ROT270:
				return y + refY - (w - 1 - refX) - (max - w) / 2 + (max - h) / 2;
			case TRANS_MIRROR_ROT90:
				return y + refY - refX - (max - w) / 2 + (max - h) / 2;
		}
	}

	public void paint(Graphics g) {
		if (!visible)
			return;
		Image f = frame();
		if (transform == TRANS_NONE) {
			f.blitTo(g, x, y);
			return;
		}
		if (f.fw89TargetOf(g))
			Image.createImage(f, 0, 0, f.w, f.h, transform).blitTo(g, drawX(), drawY());
		else
			g.drawRegion(f, 0, 0, f.w, f.h, transform, drawX(), drawY(), Graphics.TOP | Graphics.LEFT);
	}

	public boolean collidesWith(Sprite s, boolean pixelLevel) {
		return collidesWith(s.frame(), s.drawX(), s.drawY(), pixelLevel);
	}

	public boolean collidesWith(Image image, int x, int y, boolean pixelLevel) {
		int ax = drawX(), ay = drawY();
		int aw = transform == TRANS_ROT90 || transform == TRANS_ROT270 ||
		        transform == TRANS_MIRROR_ROT90 || transform == TRANS_MIRROR_ROT270 ? h : w;
		int ah = transform == TRANS_ROT90 || transform == TRANS_ROT270 ||
		        transform == TRANS_MIRROR_ROT90 || transform == TRANS_MIRROR_ROT270 ? w : h;
		int x0 = Math.max(ax, x), y0 = Math.max(ay, y);
		int x1 = Math.min(ax + aw, x + image.getWidth());
		int y1 = Math.min(ay + ah, y + image.getHeight());
		if (x0 >= x1 || y0 >= y1)
			return false;
		if (!pixelLevel)
			return true;
		Image f = transform == TRANS_NONE ? frame() :
		        Image.createImage(frame(), 0, 0, w, h, transform);
		for (int yy = y0; yy < y1; yy++) {
			for (int xx = x0; xx < x1; xx++) {
				int p = f.px[(yy - ay) * f.w + xx - ax];
				int q = image.px[(yy - y) * image.w + xx - x];
				if ((p >>> 24) != 0 && (q >>> 24) != 0)
					return true;
			}
		}
		return false;
	}

	public boolean collidesWith(TiledLayer t, boolean pixelLevel) {
		return collidesWith(frame(), t.getX(), t.getY(), pixelLevel);
	}

	public void defineCollisionRectangle(int x, int y, int width, int height) {
	}
}
