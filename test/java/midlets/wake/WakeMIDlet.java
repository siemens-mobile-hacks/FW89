/* SPDX-License-Identifier: MIT */
/*
 * Wake-ups while the event loop waits: a second thread queues runnables (each is a wake-up
 * of the host) while the MIDlet's own thread waits for its events. The host once unblocked
 * that thread twice for one wake-up and the VM's list of blocked threads was corrupted
 * (doc/java.md). The canvas counts the runnables that ran; after RUNS of them the MIDlet
 * ends by itself. Built into test/java/wake.jar.
 */
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;
import javax.microedition.midlet.MIDletStateChangeException;

public class WakeMIDlet extends MIDlet {
	private static final int RUNS = 40;
	private WakeCanvas canvas;

	public void startApp() {
		if (canvas == null) {
			canvas = new WakeCanvas();
			Display.getDisplay(this).setCurrent(canvas);
			new Thread(new Waker()).start();
		}
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) throws MIDletStateChangeException {
	}

	final class Waker implements Runnable {
		public void run() {
			for (int i = 0; i < RUNS; i++) {
				Display.getDisplay(WakeMIDlet.this).callSerially(canvas);
				try {
					Thread.sleep(25);
				} catch (InterruptedException e) {
				}
			}
		}
	}

	final class WakeCanvas extends Canvas implements Runnable {
		private int runs;
		private boolean said;

		/* On the MIDlet's own thread, between its waits. */
		public void run() {
			runs++;
			if (runs == RUNS) {
				StringBuffer line = new StringBuffer();
				line.append("WakeMIDlet: ").append(runs).append(" runnables");
				System.out.println(line.toString());
				repaint();
			}
		}

		protected void paint(Graphics g) {
			int w = getWidth();
			int h = getHeight();
			g.setColor(0x000000);
			g.fillRect(0, 0, w, h);
			g.setColor(0x00ff80);
			g.drawRect(runs * (w - 2) / RUNS, h / 2 - 8, 1, 16);
			g.setColor(0xffffff);
			StringBuffer line = new StringBuffer();
			line.append("runnables ").append(runs).append(" of ").append(RUNS);
			g.drawString(line.toString(), 2, 2, Graphics.TOP | Graphics.LEFT);
			if (runs == RUNS && !said) {
				said = true;
				notifyDestroyed();
			}
		}
	}
}
