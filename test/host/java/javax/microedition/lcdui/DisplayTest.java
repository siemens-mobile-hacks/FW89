/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Vector;

import javax.microedition.lcdui.game.GameCanvas;

import fw89.midp.Keys;
import fw89.midp.Native;

/*
 * The display's event loop against other threads, the screens' notifications, alerts, the menu
 * and the timers. Prints "ok" and "FAIL" lines as MidpTest does.
 */
public final class DisplayTest {
	private static int failures;
	private static Vector log = new Vector();
	private static Display d;

	private static void check(String name, boolean ok, String detail) {
		System.out.println((ok ? "ok " : "FAIL ") + name + (ok ? "" : ": " + detail));
		if (!ok)
			failures++;
	}

	private static class Screened extends Canvas {
		final String name;
		volatile int paints;

		Screened(String name) {
			this.name = name;
		}

		protected void paint(Graphics g) {
			paints++;
			log.addElement("paint " + name + " " + g.getClipWidth() + "x" + g.getClipHeight());
		}

		protected void showNotify() {
			log.addElement("show " + name);
		}

		protected void hideNotify() {
			log.addElement("hide " + name);
		}

		protected void sizeChanged(int w, int h) {
			log.addElement("size " + name);
		}
	}

	private static void fresh() {
		Display.install(new Display());
		d = Display.instance();
		log.removeAllElements();
	}

	private static String full() {
		return d.cw + "x" + d.ch;
	}

	private static boolean join(Thread t, long ms) throws InterruptedException {
		t.join(ms);
		return !t.isAlive();
	}

	private static Thread start(Runnable r) {
		Thread t = new Thread(r);
		t.setDaemon(true);
		t.start();
		return t;
	}

	/* A game thread holds its monitor and calls the display while the event loop's paint() waits
	   for that monitor. */
	private static void locks() throws Exception {
		for (int i = 0; i < 6; i++) {
			fresh();
			final int call = i;
			final Object monitor = new Object();
			final boolean[] in = new boolean[1];
			final GameCanvas next = new GameCanvas(false) {
			};
			final Screened c = new Screened("c") {
				protected void paint(Graphics g) {
					synchronized (in) {
						in[0] = true;
						in.notifyAll();
					}
					synchronized (monitor) {
						super.paint(g);
					}
				}
			};
			d.setCurrent(c);
			final Display on = d;
			Thread game, loop;
			synchronized (monitor) {
				loop = start(new Runnable() {
					public void run() {
						on.runWork();
					}
				});
				synchronized (in) {
					while (!in[0])
						in.wait(1000);
				}
				/* Another thread makes the call, so that a hang fails the test only. */
				game = start(new Runnable() {
					public void run() {
						if (call == 0)
							c.repaint();
						else if (call == 1)
							on.callSerially(this);
						else if (call == 2)
							on.getCurrent();
						else if (call == 3)
							on.getKeyStates();
						else if (call == 4)
							on.setCurrent(next);
						else
							c.serviceRepaints();
					}
				});
				check("a display call during a waiting paint, " + call, join(game, 3000), "it hangs");
			}
			check("the paint goes on after it, " + call, join(loop, 3000) && c.paints > 0, "");
		}
	}

	private static void services() throws Exception {
		fresh();
		final Screened c = new Screened("c") {
			protected void paint(Graphics g) {
				super.paint(g);
				serviceRepaints();
				repaint();
				if (paints < 3)
					serviceRepaints();
			}
		};
		d.setCurrent(c);
		c.serviceRepaints();
		d.runWork();
		c.paints = 0;
		c.repaint();
		c.serviceRepaints();
		check("serviceRepaints paints at once, never inside a paint", c.paints == 1, "" + c.paints);
		c.serviceRepaints();
		check("a repaint asked for in a paint comes next", c.paints == 2, "" + c.paints);

		fresh();
		Screened a = new Screened("a"), b = new Screened("b");
		d.setCurrent(b);
		a.serviceRepaints();
		check("serviceRepaints of another canvas paints nothing", b.paints == 0, "" + b.paints);
	}

	private static void notifications() throws Exception {
		fresh();
		Screened a = new Screened("a"), b = new Screened("b"), c = new Screened("c") {
			protected void showNotify() {
				super.showNotify();
				repaint(0, 0, 1, 1);
			}
		};
		d.setCurrent(a);
		d.runWork();
		log.removeAllElements();
		d.setCurrent(b);
		d.setCurrent(c);
		d.runWork();
		check("two changes hide the shown screen", log.toString().equals("[hide a, show c, paint c " +
		        full() + "]"), log.toString());
		check("only the shown screen is shown", !a.isShown() && !b.isShown() && c.isShown(), "");
		log.removeAllElements();
		d.setCurrent(a);
		d.setCurrent(c);
		d.runWork();
		check("there and back tells nobody", log.toString().equals("[paint c " + full() + "]"),
		        log.toString());

		fresh();
		a = new Screened("a") {
			protected void hideNotify() {
				log.addElement("shown " + isShown());
				throw new IllegalStateException();
			}
		};
		d.setCurrent(a);
		d.runWork();
		log.removeAllElements();
		d.setCurrent(b);
		try {
			d.runWork();
		} catch (IllegalStateException e) {
		}
		d.runWork();
		check("a throwing hideNotify keeps nothing back", log.toString().equals("[shown false, show b, " +
		        "paint b " + full() + "]"), log.toString());

		fresh();
		a = new Screened("a");
		a.setFullScreenMode(true);
		boolean later = log.isEmpty();
		d.setCurrent(a);
		d.runWork();
		check("sizeChanged comes from the event loop, before the paint", later && log.toString().equals(
		        "[show a, size a, paint a " + full() + "]"), log.toString());
		log.removeAllElements();
		a.setFullScreenMode(true);
		check("the same mode changes nothing", log.isEmpty() && !d.hasWork(), log.toString());
		a.setFullScreenMode(false);
		boolean work = d.hasWork();
		d.runWork();
		check("the other mode does", work && log.toString().equals("[size a]"), log.toString());
	}

	private static void alerts() throws Exception {
		fresh();
		Screened a = new Screened("a");
		Alert first = new Alert("first"), second = new Alert("second");
		first.setTimeout(1);
		d.setCurrent(first);
		d.runWork();
		Thread.sleep(5);
		check("an alert with nothing behind it stays", !d.hasWork() && d.waitTime() == -1 &&
		        d.getCurrent() == first, "wait " + d.waitTime());
		d.setCurrent(a);
		d.runWork();
		d.setCurrent(first);
		Thread.sleep(5);
		boolean work = d.hasWork();
		d.runWork();
		check("setCurrent(alert) goes back to the screen before", work && d.getCurrent() == a && a.isShown(),
		        "");
		second.setTimeout(Alert.FOREVER);
		d.setCurrent(second);
		d.runWork();
		first.setTimeout(1);
		d.setCurrent(first);
		Thread.sleep(5);
		d.runWork();
		check("an alert over an alert too", d.getCurrent() == a, "" + d.getCurrent());

		Command ok = new Command("OK", Command.OK, 1);
		second.addCommand(ok);
		d.setCurrent(second, a);
		d.runWork();
		d.handleEvent(1, Keys.softLeft());
		check("an alert's command dismisses it without a listener", d.getCurrent() == a, "");

		Alert text = new Alert("", "one two three four five six seven eight nine ten eleven twelve " +
		        "thirteen fourteen", null, null);
		Image im = Image.createImage(text.getWidth(), 200);
		int end = text.paintContent(im.getGraphics(), 0, 200);
		check("an alert wraps its text", end >= Font.getDefaultFont().getHeight() * 2, "" + end);
	}

	/* The pixels of the menu's chosen row. */
	private static int marked() {
		int n = 0;
		for (int i = 0; i < d.screen.length; i++)
			if ((d.screen[i] & 0xffffff) == 0x3050c0)
				n++;
		return n;
	}

	private static void menus() throws Exception {
		fresh();
		class Game extends GameCanvas {
			Game() {
				super(false);
			}
		}
		Game game = new Game();
		for (int i = 0; i < 40; i++)
			game.addCommand(new Command("command " + i, Command.SCREEN, i));
		d.setCurrent(game);
		d.runWork();
		Graphics g = game.getGraphics();
		g.setColor(0x123456);
		g.fillRect(0, 0, d.cw, d.ch);
		game.flushGraphics();
		d.handleEvent(1, Keys.softLeft());
		d.runWork();
		int[] top = (int[])d.screen.clone();
		boolean open = marked() > 5;
		game.flushGraphics();
		check("a game's flush leaves the menu", open && java.util.Arrays.equals(top, d.screen), "");
		for (int i = 0; i < 39; i++)
			d.handleEvent(1, Canvas.KEY_NUM8);
		d.runWork();
		check("a long menu scrolls to the chosen command", marked() > 5, "marked " + marked());

		Graphics one = game.getGraphics();
		one.translate(5, 5);
		one.setClip(0, 0, 3, 3);
		one = game.getGraphics();
		check("a game canvas gives a new Graphics each time", one.getTranslateX() == 0 &&
		        one.getClipWidth() == d.cw, "");
	}

	private static void pixels() {
		fresh();
		d.setCurrent(new Canvas() {
			protected void paint(Graphics g) {
				com.nokia.mid.ui.DirectUtils.getDirectGraphics(g).drawPixels(new int[] {-1}, false, 0, 1, 0, 0,
				        1, 1, 0, com.nokia.mid.ui.DirectGraphics.TYPE_INT_8888_ARGB);
			}
		});
		d.runWork();
		check("Nokia's drawPixels keeps the partial flush", !d.exposed, "");
	}

	private static void timers() throws Exception {
		fresh();
		TextBox box = new TextBox("", "", 20, TextField.ANY);
		d.setCurrent(box);
		d.runWork();
		String thrown = null;
		try {
			for (int i = 0; i < 3; i++) {
				d.handleEvent(1, Canvas.KEY_NUM2 + i);
				d.runWork();
			}
		} catch (RuntimeException e) {
			thrown = e.toString();
		}
		check("a text box paints the letter being chosen", thrown == null, thrown);
		fresh();
		final StringBuffer ran = new StringBuffer();
		Runnable a = new Runnable() {
			public void run() {
				ran.append('a');
			}
		}, b = new Runnable() {
			public void run() {
				ran.append('b');
			}
		};
		long now = System.currentTimeMillis();
		d.schedule(a, now + 5);
		d.schedule(b, now + 2);
		d.schedule(a, now + 3);
		Thread.sleep(10);
		while (d.hasWork())
			d.runWork();
		check("timers do not drop each other", ran.toString().equals("ba") && d.waitTime() == -1,
		        ran.toString());
	}

	public static int run() throws Exception {
		Display before = Display.instance();
		for (int i = 0; i < 7; i++) {
			try {
				if (i == 0)
					locks();
				else if (i == 1)
					services();
				else if (i == 2)
					notifications();
				else if (i == 3)
					alerts();
				else if (i == 4)
					menus();
				else if (i == 5)
					timers();
				else
					pixels();
			} catch (Exception e) {
				e.printStackTrace();
				check("section " + i, false, e.toString());
			}
		}
		Display.install(before);
		return failures;
	}

	public static void main(String[] args) throws Exception {
		run();
		System.exit(failures);
	}
}
