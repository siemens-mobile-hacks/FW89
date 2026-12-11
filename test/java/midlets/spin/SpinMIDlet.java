/* SPDX-License-Identifier: MIT */
/*
 * A MIDlet that ignores its stop: a thread of its own computes without end and without a call,
 * and destroyApp() does the same. Only the VM's own stop ends it, at its next time slice: the
 * emulator test kills it from the switcher and checks that the next MIDlet gets the screen
 * (doc/java.md). Built into test/java/spin.jar.
 */
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

public class SpinMIDlet extends MIDlet {
	static int sink;

	public void startApp() {
		if (Display.getDisplay(this).getCurrent() == null)
			Display.getDisplay(this).setCurrent(new SpinCanvas());
		new Thread(new Spinner()).start();
		System.out.println("SpinMIDlet: spinning");
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
		System.out.println("SpinMIDlet: destroyApp spins");
		int x = 1;
		for (;;)
			x = x * 31 + 7;
	}

	static final class Spinner implements Runnable {
		public void run() {
			int x = 1;
			for (;;)
				x = x * 31 + 7;
		}
	}

	static final class SpinCanvas extends Canvas {
		protected void paint(Graphics g) {
			g.setColor(0xc00000);
			g.fillRect(0, 0, getWidth(), getHeight());
			g.setColor(0xffffff);
			g.drawString("spin", 2, 2, Graphics.TOP | Graphics.LEFT);
		}
	}
}
