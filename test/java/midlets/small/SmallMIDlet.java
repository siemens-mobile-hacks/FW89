/* SPDX-License-Identifier: MIT */
/*
 * A game written for a 132x176 phone that never asks the canvas for its size (D74, doc/java.md
 * "Screen size"): each frame clears 132x176 from (0, 0) and marks its four corners. On the
 * EL71 FW89 centres it, the rest of the screen black; on the S75 and the S68, whose screen is
 * 132x176, it fills the screen. A key changes the background (blue, then green), so a test can
 * see that keys reach the centred canvas. Built by tools/java/build_midlets.py into
 * test/java/small.jar.
 */
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

public class SmallMIDlet extends MIDlet {
	private SmallCanvas canvas;

	public void startApp() {
		if (canvas == null)
			canvas = new SmallCanvas();
		Display.getDisplay(this).setCurrent(canvas);
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
	}

	final class SmallCanvas extends Canvas {
		private int keys;
		private boolean told;

		protected void paint(Graphics g) {
			g.setColor(keys == 0 ? 0x2060c0 : 0x20a040);
			g.fillRect(0, 0, 132, 176);
			g.setColor(0xff0000);
			g.fillRect(0, 0, 4, 4);
			g.fillRect(128, 0, 4, 4);
			g.fillRect(0, 172, 4, 4);
			g.fillRect(128, 172, 4, 4);
			if (!told) {
				told = true;
				System.out.println("SmallMIDlet: painted");
			}
		}

		protected void keyPressed(int keyCode) {
			keys++;
			System.out.println("SmallMIDlet: key");
			repaint();
		}
	}
}
