/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Font;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/*
 * MIDP 2.0's rules for sprites, layers and the outlines of Graphics. Prints "ok" and "FAIL"
 * lines as MidpTest does.
 */
public final class GameTest {
	private static int failures;

	private static void check(String name, boolean ok, String detail) {
		System.out.println((ok ? "ok " : "FAIL ") + name + (ok ? "" : ": " + detail));
		if (!ok)
			failures++;
	}

	private static final int SIZE = 40;

	private static Image canvas() {
		Image i = Image.createImage(SIZE, SIZE);
		Graphics g = i.getGraphics();
		g.setColor(0);
		g.fillRect(0, 0, SIZE, SIZE);
		return i;
	}

	private static Graphics white(Image i) {
		Graphics g = i.getGraphics();
		g.setColor(0xffffff);
		return g;
	}

	/* The bounding box of what is not black, "x,y wxh". */
	private static String box(Image i) {
		int[] p = new int[SIZE * SIZE];
		i.getRGB(p, 0, SIZE, 0, 0, SIZE, SIZE);
		int x0 = SIZE, y0 = SIZE, x1 = -1, y1 = -1;
		for (int k = 0; k < p.length; k++) {
			if ((p[k] & 0xffffff) == 0)
				continue;
			x0 = Math.min(x0, k % SIZE);
			x1 = Math.max(x1, k % SIZE);
			y0 = Math.min(y0, k / SIZE);
			y1 = Math.max(y1, k / SIZE);
		}
		return x1 < 0 ? "nothing" : x0 + "," + y0 + " " + (x1 - x0 + 1) + "x" + (y1 - y0 + 1);
	}

	private static int at(Image i, int x, int y) {
		int[] p = new int[1];
		i.getRGB(p, 0, 1, x, y, 1, 1);
		return p[0] & 0xffffff;
	}

	/* Every transform keeps the reference pixel's place: the marked pixel of the frame is it. */
	private static void references() {
		int[][] sizes = {{6, 6, 1, 2}, {8, 4, 0, 0}, {3, 7, 2, 5}, {5, 4, 4, 0}};
		for (int k = 0; k < sizes.length; k++) {
			int w = sizes[k][0], h = sizes[k][1], rx = sizes[k][2], ry = sizes[k][3];
			int[] px = new int[w * h];
			for (int i = 0; i < px.length; i++)
				px[i] = 0xff00ff00;
			px[ry * w + rx] = 0xffff0000;
			Image frame = Image.createRGBImage(px, w, h, true);
			String bad = null;
			for (int t = 0; t < 8; t++) {
				Sprite s = new Sprite(frame);
				s.defineReferencePixel(rx, ry);
				s.setRefPixelPosition(20, 18);
				s.setTransform(t);
				Image seen = canvas();
				s.paint(seen.getGraphics());
				String want = s.getX() + "," + s.getY() + " " + s.getWidth() + "x" + s.getHeight();
				boolean swap = (t & 4) != 0;
				if (at(seen, 20, 18) != 0xff0000 || !box(seen).equals(want) || s.getWidth() != (swap ? h : w) ||
				        s.getRefPixelX() != 20 || s.getRefPixelY() != 18)
					bad = t + " drew " + box(seen) + ", says " + want;
				s.setRefPixelPosition(22, 19);
				seen = canvas();
				s.paint(seen.getGraphics());
				if (at(seen, 22, 19) != 0xff0000)
					bad = t + " moved";
			}
			check("transforms about the reference pixel, " + w + "x" + h, bad == null, bad);
		}
	}

	private static void animations() {
		Sprite s = new Sprite(Image.createImage(12, 4), 4, 4);
		int[] sequence = {2, 0, 1};
		s.setFrameSequence(sequence);
		sequence[0] = 99;
		s.setFrame(1);
		s.defineCollisionRectangle(1, 1, 1, 1);
		s.defineReferencePixel(3, 0);
		s.setTransform(Sprite.TRANS_ROT90);
		s.setRefPixelPosition(9, 9);
		s.setImage(Image.createImage(16, 4), 4, 4);
		Sprite dot = new Sprite(Image.createImage(1, 1));
		dot.setPosition(s.getX(), s.getY());
		check("a new sheet keeps the animation", s.getFrame() == 1 && s.getFrameSequenceLength() == 3 &&
		        s.getRefPixelX() == 9 && !s.collidesWith(dot, false), "frame " + s.getFrame());
		s.setFrame(0);
		boolean threw = false;
		try {
			s.paint(canvas().getGraphics());
			s.setFrameSequence(new int[0]);
		} catch (IllegalArgumentException e) {
			threw = true;
		} catch (RuntimeException e) {
		}
		check("a sequence is copied, an empty one refused", threw, "");
		s.setImage(Image.createImage(12, 8), 6, 8);
		check("a sheet with fewer frames starts over", s.getFrame() == 0 && s.getFrameSequenceLength() == 2 &&
		        s.getWidth() == 8 && s.getHeight() == 6 && s.getRefPixelX() == 9 && s.getRefPixelY() == 9, "");
		s = new Sprite(Image.createImage(8, 4), 4, 4);
		s.setFrame(1);
		s.setImage(Image.createImage(16, 4), 4, 4);
		check("a sheet with more frames plays them all", s.getFrame() == 1 && s.getFrameSequenceLength() == 4,
		        "");
	}

	private static void managers() {
		Image seen = canvas();
		Graphics g = seen.getGraphics();
		Image white = Image.createImage(30, 30);
		LayerManager lm = new LayerManager();
		lm.append(new Sprite(white));
		lm.setViewWindow(0, 0, 20, 20);
		g.setClip(5, 6, 30, 10);
		lm.paint(g, 2, 2);
		check("a layer manager keeps to the clip", box(seen).equals("5,6 17x10"), box(seen));
		check("and gives it back", g.getClipX() == 5 && g.getClipY() == 6 && g.getClipWidth() == 30 &&
		        g.getClipHeight() == 10, g.getClipX() + " " + g.getClipWidth());
		seen = canvas();
		lm = new LayerManager();
		lm.append(new Sprite(white));
		lm.paint(seen.getGraphics(), -5, 3);
		check("a layer manager without a window", box(seen).equals("0,3 25x30"), box(seen));
	}

	private static void outlines() {
		int[] sizes = {0, 1, 2, 5, 9};
		String bad = null;
		for (int i = 0; i < sizes.length; i++) {
			for (int j = 0; j < sizes.length; j++) {
				int w = sizes[i], h = sizes[j];
				String want = "7,8 " + (w + 1) + "x" + (h + 1);
				Image rect = canvas(), round = canvas();
				white(rect).drawRect(7, 8, w, h);
				white(round).drawRoundRect(7, 8, w, h, 4, 4);
				if (!box(rect).equals(want) || !box(round).equals(want))
					bad = want + " drew " + box(rect) + " and " + box(round);
				for (int y = 0; y <= h; y++)
					for (int x = 0; x <= w; x++)
						if ((at(rect, 7 + x, 8 + y) != 0) != (x == 0 || y == 0 || x == w || y == h))
							bad = "the rectangle " + w + "x" + h;
			}
		}
		check("outlines cover one pixel more than their size", bad == null, bad);
		Image round = canvas();
		white(round).drawRoundRect(5, 5, 20, 20, 8, 8);
		boolean even = true;
		for (int y = 0; y <= 20; y++)
			for (int x = 0; x <= 20; x++)
				even &= at(round, 5 + x, 5 + y) == at(round, 25 - x, 5 + y) &&
				        at(round, 5 + x, 5 + y) == at(round, 5 + x, 25 - y);
		check("a round rectangle is even", even && at(round, 5, 5) == 0 && at(round, 5, 15) != 0 &&
		        at(round, 15, 25) != 0, "");
		round = canvas();
		white(round).fillRoundRect(5, 5, 20, 20, 8, 8);
		check("and a filled one", at(round, 5, 5) == 0 && at(round, 24, 24) == 0 && at(round, 5, 24) == 0 &&
		        at(round, 7, 7) != 0 && at(round, 22, 22) != 0 && at(round, 22, 7) != 0, "");
	}

	private static void characters() {
		int[] anchors = {Graphics.TOP | Graphics.LEFT, 0, Graphics.BOTTOM | Graphics.RIGHT,
		        Graphics.BASELINE | Graphics.HCENTER};
		boolean same = true;
		for (int i = 0; i < anchors.length; i++) {
			Image c = canvas(), s = canvas();
			white(c).drawChar('A', 20, 20, anchors[i]);
			white(s).drawString("A", 20, 20, anchors[i]);
			same &= box(c).equals(box(s)) && !box(c).equals("nothing");
		}
		check("drawChar stands where drawString does", same && Font.getDefaultFont().getHeight() > 0, "");
	}

	public static int run() {
		references();
		animations();
		managers();
		outlines();
		characters();
		return failures;
	}

	public static void main(String[] args) {
		System.exit(run());
	}
}
