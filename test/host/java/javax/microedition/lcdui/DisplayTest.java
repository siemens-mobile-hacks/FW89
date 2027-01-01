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

	private static void loop(long ms) throws InterruptedException {
		for (long end = System.currentTimeMillis() + ms; System.currentTimeMillis() < end; Thread.sleep(1))
			while (d.hasWork())
				d.runWork();
	}

	/* An alert over a canvas: what the listener hears when KEY comes (0: none) and time passes. */
	private static String heard(int commands, int timeout, int key, String text) throws Exception {
		fresh();
		final StringBuffer got = new StringBuffer();
		Screened a = new Screened("a");
		Alert alert = new Alert("", text, null, null);
		alert.setTimeout(timeout);
		for (int i = 0; i < commands; i++)
			alert.addCommand(new Command("c" + i, Command.SCREEN, i));
		alert.setCommandListener(new CommandListener() {
			public void commandAction(Command c, Displayable s) {
				got.append(c == Alert.DISMISS_COMMAND ? "dismiss " : c.getLabel() + " ");
			}
		});
		d.setCurrent(alert, a);
		loop(5);
		if (key != 0)
			d.handleEvent(1, key);
		loop(30);
		return got.append(d.getCurrent() == alert ? "stays" : "gone").toString();
	}

	private static void alertCommands() throws Exception {
		int fire = Canvas.KEY_NUM5, never = Alert.FOREVER;
		StringBuffer longText = new StringBuffer();
		for (int i = 0; i < 60; i++)
			longText.append("line ").append(i).append('\n');
		String[][] cases = {
			{"a key", heard(0, never, fire, "x"), "dismiss stays"},
			{"a soft key", heard(0, never, Keys.softRight(), "x"), "dismiss stays"},
			{"the timeout", heard(0, 10, 0, "x"), "dismiss stays"},
			{"the timeout, one command", heard(1, 10, 0, "x"), "c0 stays"},
			{"a key, one command", heard(1, never, fire, "x"), "c0 stays"},
			{"the timeout, two commands", heard(2, 10, 0, "x"), "stays"},
			{"a key, two commands", heard(2, never, fire, "x"), "stays"},
			{"the timeout, a text to scroll", heard(0, 10, 0, longText.toString()), "stays"},
			{"the left soft key, one command", heard(1, never, Keys.softLeft(), "x"), "c0 stays"},
		};
		for (int i = 0; i < cases.length; i++)
			check("an alert's listener hears " + cases[i][0], cases[i][1].equals(cases[i][2]), cases[i][1]);

		fresh();
		Alert alert = new Alert("", "x", null, null);
		check("an alert stays for ever by default", alert.getTimeout() == Alert.FOREVER && Alert.FOREVER == -2, "");
		d.setCurrent(alert, new Screened("a"));
		d.runWork();
		int[] bare = (int[])d.screen.clone();
		alert.addCommand(Alert.DISMISS_COMMAND);
		loop(1);
		boolean none = java.util.Arrays.equals(bare, d.screen);
		alert.addCommand(new Command("Yes", Command.OK, 1));
		alert.addCommand(new Command("No", Command.CANCEL, 2));
		loop(1);
		int bar = 0;
		for (int i = d.sw * (d.sh - Font.getDefaultFont().getHeight()); i < d.screen.length; i++)
			if (d.screen[i] != bare[i] && (d.screen[i] & 0xffffff) == 0)
				bar++;
		check("an alert's commands are at the soft keys", none && bar > 10, none + " " + bar);

		Gauge gauge = new Gauge(null, false, 10, 5);
		alert = new Alert("", longText.toString(), null, null);
		int[] bad = {0};
		Gauge[] refused = {new Gauge("label", false, 10, 5), new Gauge(null, true, 10, 5), new Gauge(null, false, 1, 0)};
		new Form("").append(refused[2]);
		for (int i = 0; i < refused.length; i++) {
			try {
				alert.setIndicator(refused[i]);
			} catch (IllegalArgumentException e) {
				bad[0]++;
			}
		}
		alert.setIndicator(gauge);
		try {
			new Alert("").setIndicator(gauge);
		} catch (IllegalArgumentException e) {
			bad[0]++;
		}
		check("an alert refuses a gauge that is no indicator", bad[0] == 4 && alert.getIndicator() == gauge, "" + bad[0]);
		d.setCurrent(alert, new Screened("a"));
		loop(1);
		int[] top = (int[])d.screen.clone();
		boolean below = !has(0x808080);
		for (int i = 0; i < 100; i++)
			d.handleEvent(1, Canvas.KEY_NUM8);
		loop(1);
		boolean end = has(0x808080);
		for (int i = 0; i < 100; i++)
			d.handleEvent(1, Canvas.KEY_NUM2);
		loop(1);
		check("a long alert scrolls to its indicator and back", below && end &&
		        java.util.Arrays.equals(top, d.screen) && d.getCurrent() == alert, below + " " + end);
	}

	private static boolean has(int rgb) {
		for (int i = 0; i < d.screen.length; i++)
			if ((d.screen[i] & 0xffffff) == rgb)
				return true;
		return false;
	}

	/* A callback that shows a canvas and paints it before it returns. */
	private static void early() throws Exception {
		fresh();
		final Screened first = new Screened("first");
		d.setCurrent(first);
		check("startApp can poll its first screen", first.isShown() && log.isEmpty(), log.toString());
		final boolean[] visible = new boolean[1];
		join(start(new Runnable() {
			public void run() {
				visible[0] = first.isShown();
			}
		}), 3000);
		check("another thread waits for showNotify", !visible[0], "");
		d.front(false);
		check("no pending screen when covered", !first.isShown(), "");
		d.front(true);
		d.runWork();
		check("one first notification", log.toString().equals("[show first, paint first " +
		        full() + "]"), log.toString());
		Screened next = new Screened("next");
		d.setCurrent(next);
		check("only one visible screen during a switch", first.isShown() && !next.isShown(), "");

		fresh();
		Screened a = new Screened("a"), b = new Screened("b");
		a.setFullScreenMode(true);
		d.setCurrent(a);
		for (int i = 0; i < 3; i++) {
			a.repaint();
			a.serviceRepaints();
		}
		String paint = ", paint a " + full();
		check("a loading loop paints each time, after showNotify", log.toString().equals("[show a, size a" +
		        paint + paint + paint + "]"), log.toString());
		log.removeAllElements();
		loop(1);
		check("the event loop tells nobody again", log.isEmpty(), log.toString());
		d.setCurrent(b);
		b.repaint();
		b.serviceRepaints();
		check("the screen before is hidden first", log.toString().equals("[hide a, show b, paint b " +
		        full() + "]") && !a.isShown() && b.isShown(), log.toString());

		log.removeAllElements();
		final Screened c = new Screened("c");
		d.setCurrent(c);
		join(start(new Runnable() {
			public void run() {
				c.repaint();
				c.serviceRepaints();
			}
		}), 3000);
		boolean waits = log.isEmpty();
		loop(1);
		check("another thread's paint waits for showNotify", waits && log.toString().startsWith("[hide b, show c, paint c"),
		        waits + " " + log);

		fresh();
		final Screened late = new Screened("late");
		Screened slow = new Screened("slow") {
			protected void hideNotify() {
				super.hideNotify();
				try {
					join(start(new Runnable() {
						public void run() {
							late.repaint();
							late.serviceRepaints();
						}
					}), 3000);
				} catch (InterruptedException e) {
				}
			}
		};
		d.setCurrent(slow);
		loop(1);
		log.removeAllElements();
		d.setCurrent(late);
		loop(1);
		check("nor while the screen before is told", log.toString().startsWith("[hide slow, show late, paint late"),
		        log.toString());

		fresh();
		GameCanvas game = new GameCanvas(false) {
		};
		d.setCurrent(game);
		Graphics g = game.getGraphics();
		g.setColor(0x123456);
		g.fillRect(0, 0, d.cw, d.ch);
		game.flushGraphics();
		check("a game canvas flushes before the callback ends", (d.screen[0] & 0xffffff) == 0x123456, "");
	}

	/* Something of the phone covers the MIDlet, and goes. */
	private static void covered() throws Exception {
		fresh();
		final Screened a = new Screened("a"), b = new Screened("b");
		d.setCurrent(a);
		d.runWork();
		log.removeAllElements();
		d.front(false);
		d.front(false);
		check("a covered canvas hears it once", log.toString().equals("[hide a]") && !a.isShown(), log.toString());
		log.removeAllElements();
		a.repaint();
		a.serviceRepaints();
		check("a covered canvas isn't painted", log.isEmpty() && !d.hasWork(), log.toString());
		final boolean[] ran = new boolean[1];
		d.callSerially(new Runnable() {
			public void run() {
				ran[0] = true;
			}
		});
		check("a runnable is work while covered", d.hasWork(), "");
		d.runWork();
		check("a runnable runs while covered", ran[0] && log.isEmpty() && !d.hasWork(), log.toString());
		d.front(true);
		d.runWork();
		check("back in front it is shown and painted whole", log.toString().equals("[show a, paint a " +
		        full() + "]") && a.isShown(), log.toString());

		log.removeAllElements();
		d.front(false);
		d.setCurrent(b);
		d.runWork();
		check("a screen set while covered waits", log.toString().equals("[hide a]") && !b.isShown() && !d.hasWork(),
		        log.toString());
		d.front(true);
		d.runWork();
		check("it is shown when the MIDlet is back", log.toString().equals("[hide a, show b, paint b " +
		        full() + "]"), log.toString());

		log.removeAllElements();
		d.setCurrent(a);
		d.front(false);
		check("covered before a change was told", log.toString().equals("[hide b]"), log.toString());
		d.front(true);
		d.runWork();
		check("and shown after it", log.toString().equals("[hide b, show a, paint a " + full() + "]"),
		        log.toString());

		d.handleEvent(1, Canvas.KEY_NUM5);
		d.front(false);
		check("a held key is let go when covered", d.held[0].key == 0 && d.getKeyStates() == 0, "");
	}

	private static void softKeys() throws Exception {
		fresh();
		final StringBuffer keys = new StringBuffer();
		class Heard extends GameCanvas {
			Heard() {
				super(false);
			}

			protected void keyPressed(int k) {
				keys.append('p').append(k);
			}

			protected void keyRepeated(int k) {
				keys.append('t').append(k);
			}

			protected void keyReleased(int k) {
				keys.append('r').append(k);
			}
		}
		Heard game = new Heard();
		d.setCurrent(game);
		d.runWork();
		int left = Keys.softLeft();
		d.handleEvent(1, left);
		d.handleEvent(3, left); /* the phone's own: the repeat comes by the timer */
		d.held[0].run();
		d.handleEvent(2, left);
		check("a canvas without commands hears a soft key's release", keys.toString().equals("p" + left + "t" +
		        left + "r" + left), keys.toString());
		keys.setLength(0);
		final StringBuffer ran = new StringBuffer();
		game.addCommand(new Command("one", Command.SCREEN, 1));
		game.addCommand(new Command("two", Command.SCREEN, 2));
		game.setCommandListener(new CommandListener() {
			public void commandAction(Command c, Displayable s) {
				ran.append(c.getLabel());
			}
		});
		game.getKeyStates();
		int[] menu = {left, Keys.softRight(), left, Canvas.KEY_NUM8, Canvas.KEY_NUM5};
		for (int i = 0; i < menu.length; i++) {
			d.handleEvent(1, menu[i]);
			d.handleEvent(2, menu[i]);
			if (i == 1)
				check("the right soft key closes the menu", ran.length() == 0, ran.toString());
		}
		check("the menu's keys aren't the game's", ran.toString().equals("two") && game.getKeyStates() == 0,
		        ran + " " + game.getKeyStates() + " " + keys);
	}

	/* A ticker's new text is painted, one wider than the screen runs. */
	private static void tickers() throws Exception {
		fresh();
		Form f = new Form("f");
		Ticker t = new Ticker("a");
		f.setTicker(t);
		d.setCurrent(f);
		loop(1);
		boolean still = d.waitTime() == -1;
		int[] before = (int[])d.screen.clone();
		StringBuffer b = new StringBuffer();
		for (int i = 0; i < 40; i++)
			b.append("news ").append(i);
		t.setString(b.toString());
		loop(1);
		int[] set = (int[])d.screen.clone();
		loop(300);
		check("a ticker shows its new text and runs", still && !java.util.Arrays.equals(before, set) &&
		        !java.util.Arrays.equals(set, d.screen), "");
		d.setCurrent(new Screened("a"));
		loop(300);
		check("a hidden ticker stands still", d.waitTime() == -1, "" + d.waitTime());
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

		final Object[] ran = new Object[1];
		Canvas c = new Canvas() {
			protected void paint(Graphics g) {
			}
		};
		Command[] all = new Command[3];
		for (int i = 0; i < 3; i++)
			c.addCommand(all[i] = new Command("c" + i, Command.SCREEN, i));
		c.setCommandListener(new CommandListener() {
			public void commandAction(Command k, Displayable s) {
				ran[0] = k;
			}
		});
		fresh();
		d.setCurrent(c);
		d.runWork();
		d.handleEvent(1, Keys.softLeft());
		d.handleEvent(1, Canvas.KEY_NUM8);
		c.removeCommand(all[0]);
		c.removeCommand(all[2]);
		d.runWork();
		d.handleEvent(1, Canvas.KEY_NUM5);
		check("an open menu keeps its commands", ran[0] == all[1], "" + ran[0]);

		fresh();
		c = new Canvas() {
			protected void paint(Graphics g) {
			}

			protected void keyPressed(int key) {
				log.addElement("press " + key);
			}

			protected void keyRepeated(int key) {
				log.addElement("repeat " + key);
			}

			protected void keyReleased(int key) {
				log.addElement("release " + key);
			}
		};
		c.addCommand(all[0]);
		c.addCommand(all[1]);
		d.setCurrent(c);
		d.runWork();
		d.handleEvent(1, Keys.softLeft());
		d.handleEvent(2, Keys.softLeft());
		/* The choice comes before the thumb has left the key that moved there. */
		d.handleEvent(1, Canvas.KEY_NUM8);
		d.handleEvent(1, Canvas.KEY_NUM5);
		d.handleEvent(2, Canvas.KEY_NUM8);
		for (int i = 0; i < 7; i++) {
			loop(100);
			d.handleEvent(3, Canvas.KEY_NUM5);
		}
		d.handleEvent(2, Canvas.KEY_NUM5);
		check("the key of a menu's choice isn't the canvas's until it is pressed again", log.isEmpty(), "" + log);
		d.handleEvent(1, Canvas.KEY_NUM5);
		d.handleEvent(2, Canvas.KEY_NUM5);
		check("then it is", log.toString().equals("[press 53, release 53]"), "" + log);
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
		long now = Native.monotonicMs();
		d.schedule(a, now + 5);
		d.schedule(b, now + 2);
		d.schedule(a, now + 3);
		Thread.sleep(10);
		while (d.hasWork())
			d.runWork();
		check("timers do not drop each other", ran.toString().equals("ba") && d.waitTime() == -1,
		        ran.toString());
		d.schedule(a, Native.monotonicMs() + 5000);
		check("a delay doesn't follow the clock the user sets", !d.hasWork() && d.waitTime() > 1000 &&
		        d.waitTime() <= 5000, "" + d.waitTime());
	}

	public static int run() throws Exception {
		Display before = Display.instance();
		for (int i = 0; i < 12; i++) {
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
				else if (i == 6)
					pixels();
				else if (i == 7)
					alertCommands();
				else if (i == 8)
					early();
				else if (i == 9)
					softKeys();
				else if (i == 10)
					covered();
				else
					tickers();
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
