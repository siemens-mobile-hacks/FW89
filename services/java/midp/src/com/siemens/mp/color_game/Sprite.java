/* SPDX-License-Identifier: MIT */
package com.siemens.mp.color_game;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/* The Siemens API's sprite: MIDP 2.0's (javax.microedition.lcdui.game.Sprite) does the work. */
public class Sprite extends Layer {
	final javax.microedition.lcdui.game.Sprite s;

	public Sprite(Image image) {
		this(image, image.getWidth(), image.getHeight());
	}

	public Sprite(Image image, int frameWidth, int frameHeight) {
		super(frameWidth, frameHeight);
		setLayerImage(image);
		s = new javax.microedition.lcdui.game.Sprite(image, frameWidth, frameHeight);
	}

	public Sprite(Sprite other) {
		super(other.w, other.h);
		other.copyAllLayerVariables(this);
		s = new javax.microedition.lcdui.game.Sprite(other.sync());
	}

	javax.microedition.lcdui.game.Sprite sync() {
		s.setPosition(x, y);
		s.setVisible(visible);
		return s;
	}

	public boolean collidesWith(Sprite other, boolean pixelLevel) {
		return visible && other.visible && sync().collidesWith(other.sync(), pixelLevel);
	}

	public boolean collidesWith(Image image, int x, int y, boolean pixelLevel) {
		return visible && sync().collidesWith(image, x, y, pixelLevel);
	}

	public final int getFrame() {
		return s.getFrame();
	}

	public int getFrameSequenceLength() {
		return s.getFrameSequenceLength();
	}

	public int getRawFrameCount() {
		return s.getRawFrameCount();
	}

	public void nextFrame() {
		s.nextFrame();
	}

	public void prevFrame() {
		s.prevFrame();
	}

	public final void paint(Graphics g) {
		if (visible)
			sync().paint(g);
	}

	public void setCollisionRectangle(int x, int y, int width, int height) {
		s.defineCollisionRectangle(x, y, width, height);
	}

	public void setFrame(int sequenceIndex) {
		s.setFrame(sequenceIndex);
	}

	public void setFrameSequence(int[] sequence) {
		s.setFrameSequence(sequence);
	}

	public void setImage(Image image, int frameWidth, int frameHeight) {
		s.setImage(image, frameWidth, frameHeight);
		setLayerImage(image);
		w = frameWidth;
		h = frameHeight;
	}
}
