/* SPDX-License-Identifier: MIT */
/*
 * A game whose GameCanvas suppresses key events (doc/java.md, "Key codes"), as some stock
 * Siemens games do: it asks "Enable sound?" and takes the answer from keyPressed's soft key
 * codes, which its own game loop picks up. Every keyPressed goes to the console as
 * "SuppressMIDlet: key CODE" and on the screen with the key states; the answer as
 * "SuppressMIDlet: sound yes|no". The next key after the answer ends it. Built into
 * test/java/suppress.jar.
 */
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.game.GameCanvas;
import javax.microedition.midlet.MIDlet;

public class SuppressMIDlet extends MIDlet implements Runnable {
	private Prompt screen;
	private Thread thread;
	private volatile boolean running;

	public void startApp() {
		if (screen == null) {
			screen = new Prompt();
			screen.setFullScreenMode(true);
		}
		Display.getDisplay(this).setCurrent(screen);
		running = true;
		thread = new Thread(this);
		thread.start();
	}

	public void pauseApp() {
		running = false;
		try {
			thread.join();
		} catch (InterruptedException e) {
		}
	}

	public void destroyApp(boolean unconditional) {
		pauseApp();
	}

	public void run() {
		Graphics g = screen.graphics();
		String answer = null;
		System.out.println("SuppressMIDlet: ready");
		while (running) {
			int key = screen.take();
			if (answer != null && key != 0) {
				notifyDestroyed();
				return;
			}
			if (key == -1) {
				answer = "no";
			} else if (key == -4) {
				answer = "yes";
			}
			if (answer != null) {
				System.out.println("SuppressMIDlet: sound ".concat(answer));
			}
			int w = screen.getWidth();
			int h = screen.getHeight();
			g.setColor(0x000000);
			g.fillRect(0, 0, w, h);
			g.setColor(0xffffff);
			StringBuffer line = new StringBuffer("key ");
			line.append(screen.last).append(" states ").append(screen.getKeyStates());
			g.drawString(line.toString(), 2, 2, Graphics.TOP | Graphics.LEFT);
			if (answer == null) {
				g.drawString("Enable sound?", w / 2, h - 20, Graphics.BOTTOM | Graphics.HCENTER);
				g.drawString("NO", 2, h - 2, Graphics.BOTTOM | Graphics.LEFT);
				g.drawString("YES", w - 2, h - 2, Graphics.BOTTOM | Graphics.RIGHT);
			} else {
				g.drawString("sound ".concat(answer), w / 2, h / 2, Graphics.TOP | Graphics.HCENTER);
			}
			screen.flushGraphics();
			try {
				Thread.sleep(50);
			} catch (InterruptedException e) {
			}
		}
	}

	final class Prompt extends GameCanvas {
		volatile int last;
		private int pending;

		Prompt() {
			super(true);
		}

		Graphics graphics() {
			return getGraphics();
		}

		protected void paint(Graphics g) {
		}

		protected void keyPressed(int keyCode) {
			System.out.println("SuppressMIDlet: key ".concat(String.valueOf(keyCode)));
			synchronized (this) {
				last = keyCode;
				pending = keyCode;
			}
		}

		synchronized int take() {
			int key = pending;
			pending = 0;
			return key;
		}
	}
}
