/* SPDX-License-Identifier: MIT */
/*
 * A MIDlet's own timing thread: every 100 ms it counts a tick and repaints, and every 20 ticks
 * it prints how long they took by the phone's clock. A key changes the background and is
 * printed. The emulator test minimizes it (javad's CPU floor drops to 6.5 MHz, D70), checks
 * that it was told, that its ticks keep time meanwhile, and that keys and frames go on once it is back
 * (test/emu/java_hidden_test.py). Built into test/java/tick.jar.
 */
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

public class TickMIDlet extends MIDlet implements Runnable {
	private static final int[] COLORS = {0x203040, 0x402030, 0x304020, 0x202040};
	private TickCanvas canvas;
	private volatile boolean running;
	private volatile int ticks;

	public void startApp() {
		if (canvas == null) {
			canvas = new TickCanvas();
		}
		Display.getDisplay(this).setCurrent(canvas);
		if (!running) {
			running = true;
			new Thread(this).start();
		}
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
		running = false;
	}

	public void run() {
		long start = System.currentTimeMillis();
		System.out.println("TickMIDlet: ticking");
		while (running) {
			try {
				Thread.sleep(100);
			} catch (InterruptedException e) {
			}
			ticks++;
			canvas.repaint();
			if (ticks % 20 == 0) {
				long now = System.currentTimeMillis();
				StringBuffer line = new StringBuffer();
				line.append("TickMIDlet: ticks ").append(ticks).append(" in ").append(now - start)
				        .append(" ms");
				System.out.println(line.toString());
				start = now;
			}
		}
	}

	final class TickCanvas extends Canvas {
		private int keys;

		protected void paint(Graphics g) {
			int w = getWidth();
			int h = getHeight();
			g.setColor(COLORS[keys % COLORS.length]);
			g.fillRect(0, 0, w, h);
			g.setColor(0xffffff);
			StringBuffer line = new StringBuffer();
			line.append("ticks ").append(ticks);
			g.drawString(line.toString(), w / 2, h / 2, Graphics.TOP | Graphics.HCENTER);
			g.fillRect(0, h - 8, (ticks % 20) * w / 20, 8);
		}

		protected void showNotify() {
			System.out.println("TickMIDlet: seen");
		}

		protected void hideNotify() {
			System.out.println("TickMIDlet: covered");
		}

		protected void keyPressed(int keyCode) {
			keys++;
			StringBuffer line = new StringBuffer();
			line.append("TickMIDlet: key ").append(keyCode);
			System.out.println(line.toString());
			repaint();
		}
	}
}
