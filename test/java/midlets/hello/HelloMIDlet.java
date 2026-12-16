/* SPDX-License-Identifier: MIT */
/*
 * The first FW89 MIDlet: a Canvas that paints text and reports every key it gets
 * (doc/java.md). Built by tools/java/build_midlets.py into test/java/hello.jar.
 */
import java.lang.ref.WeakReference;
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Command;
import javax.microedition.lcdui.CommandListener;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;
import javax.microedition.midlet.MIDletStateChangeException;

public class HelloMIDlet extends MIDlet implements CommandListener {
	private final Command exit = new Command("Exit", Command.EXIT, 1);
	private static final int[] COLORS = {0x102030, 0x301020, 0x203010, 0x101020};
	private HelloCanvas canvas;
	private boolean started;

	/* Leave no strong local in the frame that requests the second collection. */
	private static WeakReference weakObject() {
		return new WeakReference(new Object());
	}

	public void startApp() {
		if (canvas == null) {
			System.gc();
			WeakReference ref = weakObject();
			System.gc();
			System.out.println(ref.get() == null ? "HelloMIDlet: weak ok" : "HelloMIDlet: weak failed");
			canvas = new HelloCanvas();
			canvas.addCommand(exit);
			canvas.setCommandListener(this);
		}
		Display.getDisplay(this).setCurrent(canvas);
		started = true;
	}

	public void pauseApp() {
		started = false;
	}

	public void destroyApp(boolean unconditional) throws MIDletStateChangeException {
	}

	public void commandAction(Command c, Displayable d) {
		if (c == exit) {
			notifyDestroyed();
		}
	}

	final class HelloCanvas extends Canvas {
		private int presses;
		private int lastKey = -1;
		private int lastGame = 0;
		private int background = 0x102030;
		private boolean reported;

		protected void paint(Graphics g) {
			int w = getWidth();
			int h = getHeight();
			if (!reported) {
				/* To the console, not onto the screen: the number differs from run to run. */
				reported = true;
				StringBuffer line = new StringBuffer();
				line.append("HelloMIDlet: canvas ").append(w).append("x").append(h);
				line.append(" free ").append(Runtime.getRuntime().freeMemory());
				System.out.println(line.toString());
			}
			g.setColor(background);
			g.fillRect(0, 0, w, h);
			g.setColor(0xffffff);
			g.drawString("FW89 J2ME", w / 2, 4, Graphics.TOP | Graphics.HCENTER);
			StringBuffer line = new StringBuffer();
			line.append("started ").append(started).append(" time").append(started ? "" : "s");
			g.drawString(line.toString(), w / 2, 24, Graphics.TOP | Graphics.HCENTER);
			line.setLength(0);
			line.append("canvas ").append(w).append("x").append(h);
			g.drawString(line.toString(), w / 2, 40, Graphics.TOP | Graphics.HCENTER);
			line.setLength(0);
			line.append("presses ").append(presses);
			g.drawString(line.toString(), 2, 60, Graphics.TOP | Graphics.LEFT);
			line.setLength(0);
			line.append("key ").append(lastKey).append(" game ").append(lastGame);
			g.drawString(line.toString(), 2, 76, Graphics.TOP | Graphics.LEFT);
			g.drawString(getAppProperty("Hello-Text"), 2, 96, Graphics.TOP | Graphics.LEFT);
			g.setColor(0xffcc00);
			g.drawRect(2, h - 12, w - 5, 10);
		}

		protected void keyPressed(int keyCode) {
			presses++;
			lastKey = keyCode;
			lastGame = getGameAction(keyCode);
			background = COLORS[presses % COLORS.length];
			repaint();
		}
	}
}
