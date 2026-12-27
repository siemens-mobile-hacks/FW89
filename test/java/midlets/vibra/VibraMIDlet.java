/* SPDX-License-Identifier: MIT */
/*
 * The vibrator through every call a game may use, the same jar on the stock firmware and on FW89
 * (doc/hw/vibra.md, "The same MIDlet on both"). Built into test/java/vibra.jar.
 *
 *  1-7  one vibration of 10, 20, 50, 100, 200, 500, 1000 ms through the call shown
 *  *    the next call: Display.vibrate, Vibrator.triggerVibrator, startVibrator + stopVibrator,
 *       DeviceControl.startVibra at 100 and at 30
 *  0    the series: per call the seven lengths, 700 ms apart from end to start, then the
 *       overlaps. 3 s without vibration stand between two groups.
 *  8    the series while the screen is redrawn without a pause and a thread computes
 *  9    the lengths of Display.vibrate alone, under the same load
 *  #    the call shown with 10, 20 … 400 ms
 */
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

public class VibraMIDlet extends MIDlet implements Runnable {
	static final int[] LENGTHS = {10, 20, 50, 100, 200, 500, 1000};
	static final String[] CALLS = {"Display.vibrate", "triggerVibrator", "start+stopVibrator",
		"startVibra(100)", "startVibra(30)"};
	static final int DISPLAY = 0, TRIGGER = 1, PAIR = 2, NOKIA = 3, NOKIA_30 = 4;

	private Screen screen;
	private Display display;
	int call;
	String text = "1-7 play, * call, 0 series", result = "";
	volatile boolean load;
	private int job;
	volatile int sum;

	public void startApp() {
		if (screen != null)
			return;
		display = Display.getDisplay(this);
		screen = new Screen(this);
		display.setCurrent(screen);
		new Thread(this).start();
		say("ready");
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
	}

	void say(String s) {
		say(s, "");
	}

	void say(String s, String r) {
		text = s;
		result = r;
		System.out.println("VibraMIDlet: ".concat(s).concat(" ").concat(r));
		screen.repaint();
	}

	synchronized void ask(int what) {
		job = what;
		notify();
	}

	private synchronized int next() throws InterruptedException {
		while (job == 0)
			wait();
		int j = job;
		job = 0;
		return j;
	}

	/* The vendor calls sit in classes of their own: a phone without them throws here only. */
	void vibrate(int how, int ms) throws InterruptedException {
		String r = "";
		try {
			if (how == DISPLAY) {
				r = display.vibrate(ms) ? "true" : "false";
			} else if (how == TRIGGER) {
				Siemens.trigger(ms);
			} else if (how == PAIR) {
				Siemens.start();
				Thread.sleep(ms);
				Siemens.stop();
			} else {
				Nokia.start(how == NOKIA ? 100 : 30, ms);
			}
		} catch (InterruptedException e) {
			throw e;
		} catch (Throwable t) {
			r = t.toString();
		}
		say(new StringBuffer(CALLS[how]).append(' ').append(ms).toString(), r);
	}

	void lengths(int how) throws InterruptedException {
		Thread.sleep(3000);
		for (int i = 0; i < LENGTHS.length; i++) {
			vibrate(how, LENGTHS[i]);
			Thread.sleep((how == PAIR ? 0 : LENGTHS[i]) + 700);
		}
	}

	void overlaps(int how) throws InterruptedException {
		Thread.sleep(3000);
		say("20 of 100 every 50");
		for (int i = 0; i < 20; i++) {
			vibrate(how, 100);
			Thread.sleep(50);
		}
		Thread.sleep(3000);
		say("500, then 100 after 200");
		vibrate(how, 500);
		Thread.sleep(200);
		vibrate(how, 100);
		Thread.sleep(3000);
		say("100, then 500 after 50");
		vibrate(how, 100);
		Thread.sleep(50);
		vibrate(how, 500);
		Thread.sleep(3000);
		say("1000, then 0 after 200");
		vibrate(how, 1000);
		Thread.sleep(200);
		vibrate(how, 0);
	}

	void series() throws InterruptedException {
		for (int how = 0; how < CALLS.length; how++)
			lengths(how);
		overlaps(DISPLAY);
		overlaps(TRIGGER);
		Thread.sleep(3000);
		say("startVibrator, left on for 5 s");
		try {
			Siemens.start();
			Thread.sleep(5000);
			Siemens.stop();
		} catch (InterruptedException e) {
			throw e;
		} catch (Throwable t) {
			say(t.toString());
		}
	}

	void sweep() throws InterruptedException {
		Thread.sleep(3000);
		for (int ms = 10; ms <= 400; ms += 10) {
			vibrate(call, ms);
			Thread.sleep((call == PAIR ? 0 : ms) + 400);
		}
	}

	private void busy(boolean on) {
		load = on;
		if (on) {
			new Thread(new Worker(this)).start();
			screen.repaint();
		}
	}

	public void run() {
		try {
			for (;;) {
				int j = next();
				if (j >= '1' && j <= '7') {
					vibrate(call, LENGTHS[j - '1']);
				} else if (j == '*') {
					call = (call + 1) % CALLS.length;
					say(CALLS[call]);
				} else {
					busy(j == '8' || j == '9');
					if (j == '#')
						sweep();
					else if (j == '9')
						lengths(DISPLAY);
					else
						series();
					busy(false);
					Thread.sleep(1500);
					say("done");
				}
			}
		} catch (InterruptedException e) {
		}
	}
}

class Siemens {
	static void trigger(int ms) {
		com.siemens.mp.game.Vibrator.triggerVibrator(ms);
	}

	static void start() {
		com.siemens.mp.game.Vibrator.startVibrator();
	}

	static void stop() {
		com.siemens.mp.game.Vibrator.stopVibrator();
	}
}

class Nokia {
	static void start(int freq, int ms) {
		com.nokia.mid.ui.DeviceControl.startVibra(freq, ms);
	}
}

class Worker implements Runnable {
	private final VibraMIDlet midlet;

	Worker(VibraMIDlet midlet) {
		this.midlet = midlet;
	}

	public void run() {
		while (midlet.load) {
			for (int i = 0; i < 1000; i++)
				midlet.sum += i * midlet.sum;
			Thread.yield();
		}
	}
}

class Screen extends Canvas {
	private final VibraMIDlet midlet;
	private int frame;

	Screen(VibraMIDlet midlet) {
		this.midlet = midlet;
	}

	protected void paint(Graphics g) {
		int w = getWidth(), h = getHeight();
		g.setColor(0xFFFFFF);
		g.fillRect(0, 0, w, h);
		g.setColor(0);
		g.drawString(VibraMIDlet.CALLS[midlet.call], 2, 2, Graphics.LEFT | Graphics.TOP);
		g.drawString(midlet.text, 2, 22, Graphics.LEFT | Graphics.TOP);
		for (int y = 42, from = 0; from < midlet.result.length(); y += 20, from += 16)
			g.drawString(midlet.result.substring(from, Math.min(from + 16, midlet.result.length())),
			        2, y, Graphics.LEFT | Graphics.TOP);
		if (midlet.load) {
			for (int i = 0; i < 40; i++) {
				g.setColor(i * 0x050301);
				g.fillRect((frame + i * 7) % w, 70 + i, 20, h - 70 - i);
			}
			frame++;
			repaint();
		}
	}

	protected void keyPressed(int key) {
		if (key == '*' || key == '#' || key >= '0' && key <= '9')
			midlet.ask(key);
	}
}
