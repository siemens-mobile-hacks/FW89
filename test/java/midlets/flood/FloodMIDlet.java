/* SPDX-License-Identifier: MIT */
/*
 * What a game may ask for without end (doc/java.md, "Frames"): it catches an OutOfMemoryError on
 * its only thread, prints a word in Russian, then draws, lights the screen and prints as fast as it can. The phone's keys
 * must go on working. Built into test/java/flood.jar.
 */
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.game.GameCanvas;
import javax.microedition.midlet.MIDlet;

public class FloodMIDlet extends MIDlet implements Runnable {
	private volatile boolean running = true;

	public void startApp() {
		try {
			int[] big = new int[16 * 1024 * 1024];
			System.out.println("FloodMIDlet: got ".concat(String.valueOf(big.length)));
		} catch (OutOfMemoryError e) {
			System.out.println("FloodMIDlet: caught OutOfMemoryError");
		}
		System.out.println("FloodMIDlet: \u043f\u043e-\u0440\u0443\u0441\u0441\u043a\u0438");
		new Thread(this).start();
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
		running = false;
	}

	public void run() {
		Flood screen = new Flood();
		screen.setFullScreenMode(true);
		Display display = Display.getDisplay(this);
		display.setCurrent(screen);
		Graphics g = screen.graphics();
		for (int frame = 0; running; frame++) {
			g.setColor(frame * 0x010305);
			g.fillRect(frame % 100, 0, 8, 8);
			screen.flushGraphics(0, 0, 108, 8);
			display.flashBacklight(1);
			if (frame % 1000 == 0) {
				System.out.println("FloodMIDlet: frame ".concat(String.valueOf(frame)));
			}
		}
	}

	static final class Flood extends GameCanvas {
		Flood() {
			super(false);
		}

		Graphics graphics() {
			return getGraphics();
		}

		protected void paint(Graphics g) {
		}
	}
}
