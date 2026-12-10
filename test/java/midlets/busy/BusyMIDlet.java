/* SPDX-License-Identifier: MIT */
/*
 * A MIDlet whose thread never waits: it counts in a loop until the MIDlet is destroyed. The
 * VM runs below every other thread of the phone, so the console, the UI and powerd go on
 * answering while it runs, and a stop ends it (doc/java.md). Built into test/java/busy.jar.
 */
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;
import javax.microedition.midlet.MIDletStateChangeException;

public class BusyMIDlet extends MIDlet {
	private volatile boolean running = true;
	private long rounds;

	public void startApp() {
		if (Display.getDisplay(this).getCurrent() == null)
			Display.getDisplay(this).setCurrent(new BusyCanvas());
		/* Not on the event loop's thread: that one waits for events. */
		new Thread(new Counter()).start();
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) throws MIDletStateChangeException {
		running = false;
	}

	final class Counter implements Runnable {
		public void run() {
			while (running)
				rounds++;
			System.out.println("BusyMIDlet: stopped");
		}
	}

	final class BusyCanvas extends Canvas {
		protected void paint(Graphics g) {
			int w = getWidth();
			int h = getHeight();
			g.setColor(0x000000);
			g.fillRect(0, 0, w, h);
			g.setColor(0xffffff);
			g.drawString("busy", 2, 2, Graphics.TOP | Graphics.LEFT);
		}
	}
}
