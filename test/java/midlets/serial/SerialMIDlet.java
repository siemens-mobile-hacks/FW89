/* SPDX-License-Identifier: MIT */
/*
 * A benchmark's frame loop (doc/java.md, "Games"), as JBenchmark draws: a Canvas whose
 * runnable calls repaint() and then Display.callSerially() of itself, and whose paint()
 * measures the time. Each phase starts with the screen filled white, then text is drawn on
 * it frame after frame without clearing. After each phase of PHASE_MS it prints
 * "SerialMIDlet: phase N frames F in MS ms" and after the last one ends itself. Built into
 * test/java/serial.jar.
 */
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

public class SerialMIDlet extends MIDlet {
	static final int PHASES = 2;
	static final long PHASE_MS = 1500;
	private Bench bench;

	public void startApp() {
		if (bench == null) {
			bench = new Bench(Display.getDisplay(this));
			Display.getDisplay(this).setCurrent(bench);
			new Thread(bench).start();
		}
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
	}

	final class Bench extends Canvas implements Runnable {
		private final Display display;
		private int phase;
		private int frames;
		private long start = System.currentTimeMillis();
		private long elapsed;
		private boolean fresh = true;

		Bench(Display display) {
			this.display = display;
		}

		public void run() {
			repaint();
			display.callSerially(this);
			if (elapsed > PHASE_MS && phase < PHASES) {
				StringBuffer line = new StringBuffer("SerialMIDlet: phase ");
				line.append(phase).append(" frames ").append(frames).append(" in ").append(elapsed)
				        .append(" ms");
				System.out.println(line.toString());
				phase++;
				frames = 0;
				elapsed = 0;
				start = System.currentTimeMillis();
				fresh = true;
				if (phase == PHASES) {
					notifyDestroyed();
				}
			}
		}

		protected void paint(Graphics g) {
			if (fresh) {
				fresh = false;
				g.setColor(255, 255, 255);
				g.fillRect(0, 0, getWidth(), getHeight());
			}
			frames++;
			elapsed = System.currentTimeMillis() - start;
			g.setColor((frames * 40) & 0xff, 0, 0x80);
			g.drawString("frame", (frames * 7) % getWidth(), (frames * 13) % getHeight(),
			        Graphics.TOP | Graphics.LEFT);
			g.setColor(0x2060c0);
			g.fillRect(0, 0, 50, 14);
			g.setColor(0xffffff);
			g.drawString(String.valueOf(frames), 2, 0, Graphics.TOP | Graphics.LEFT);
		}
	}
}
