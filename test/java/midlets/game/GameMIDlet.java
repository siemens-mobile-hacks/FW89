/* SPDX-License-Identifier: MIT */
/*
 * A GameCanvas: the game actions (joystick or 2, 4, 6, 8; Fire or 5) move a square; the game
 * loop reads getKeyStates() (doc/java.md). Built into test/java/game.jar.
 */
import javax.microedition.lcdui.Command;
import javax.microedition.lcdui.CommandListener;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.game.GameCanvas;
import javax.microedition.midlet.MIDlet;
import javax.microedition.midlet.MIDletStateChangeException;

public class GameMIDlet extends MIDlet implements CommandListener, Runnable {
	private final Command exit = new Command("Exit", Command.EXIT, 1);
	private GameScreen screen;
	private Thread thread;
	private volatile boolean running;

	public void startApp() {
		if (screen == null) {
			screen = new GameScreen();
			screen.addCommand(exit);
			screen.setCommandListener(this);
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

	public void destroyApp(boolean unconditional) throws MIDletStateChangeException {
		pauseApp();
	}

	public void commandAction(Command c, Displayable d) {
		if (c == exit) {
			running = false;
			notifyDestroyed();
		}
	}

	public void run() {
		Graphics g = screen.graphics();
		int x = 20;
		int y = 20;
		int step = 3;
		int moves = 0;
		while (running) {
			int keys = screen.getKeyStates();
			if ((keys & GameCanvas.LEFT_PRESSED) != 0) {
				x -= step;
			}
			if ((keys & GameCanvas.RIGHT_PRESSED) != 0) {
				x += step;
			}
			if ((keys & GameCanvas.UP_PRESSED) != 0) {
				y -= step;
			}
			if ((keys & GameCanvas.DOWN_PRESSED) != 0) {
				y += step;
			}
			if ((keys & GameCanvas.FIRE_PRESSED) != 0) {
				step = step == 3 ? 8 : 3;
			}
			if (keys != 0) {
				moves++;
			}
			int w = screen.getWidth();
			int h = screen.getHeight();
			if (x < 0) {
				x = 0;
			}
			if (y < 0) {
				y = 0;
			}
			if (x > w - 16) {
				x = w - 16;
			}
			if (y > h - 16) {
				y = h - 16;
			}
			g.setColor(0x000000);
			g.fillRect(0, 0, w, h);
			g.setColor(0x00ff80);
			g.fillRect(x, y, 16, 16);
			StringBuffer line = new StringBuffer();
			line.append("moves ").append(moves).append(" keys ").append(keys);
			g.setColor(0xffffff);
			g.drawString(line.toString(), 2, 2, Graphics.TOP | Graphics.LEFT);
			screen.flushGraphics();
			try {
				Thread.sleep(50);
			} catch (InterruptedException e) {
			}
		}
	}

	final class GameScreen extends GameCanvas {
		private Graphics graphics;

		GameScreen() {
			super(false);
		}

		Graphics graphics() {
			if (graphics == null) {
				graphics = getGraphics();
			}
			return graphics;
		}

		protected void paint(Graphics g) {
		}
	}
}
