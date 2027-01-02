/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Vector;

import javax.microedition.lcdui.game.GameCanvas;
import javax.microedition.midlet.MIDlet;

import fw89.midp.Centre;
import fw89.midp.Native;
import fw89.midp.Keys;

/*
 * FW89's display (doc/java.md): one screen buffer in RGB, the size of the phone's screen,
 * which the current Displayable paints into; the event loop (fw89.midp.Midp) flushes what
 * was repainted and hands the keys on. The event loop's calls (install, instance, hasWork,
 * runWork, waitTime, handleEvent) are public for it; a MIDlet has no use for them. Other threads ask for repaints, queue runnables
 * (callSerially) or change the current screen. The lock guards the display's state and is held
 * over a flush, never over the MIDlet's code: a paint() that waits for a monitor whose owner
 * calls the display must not stop it. Paints take turns through painter instead.
 *
 * A canvas is drawn at the top left of the buffer in its own coordinates and shown in a
 * window of the screen (D74, fw89.midp.Centre): its size centred, or the whole screen; a
 * window smaller than the screen is shown scaled up as the suite's scaling says (javad scales
 * every flush; the canvas keeps its size). The other screens (forms, lists, alerts) always
 * have the whole screen, unscaled. Keys carry no position, so they need no offset; FW89's
 * phones have no pointer (Canvas.hasPointerEvents()), so no position is ever mapped back.
 */
public class Display {
	public static final int COLOR_BACKGROUND = 0;
	public static final int COLOR_FOREGROUND = 1;
	public static final int COLOR_HIGHLIGHTED_BACKGROUND = 2;
	public static final int COLOR_HIGHLIGHTED_FOREGROUND = 3;
	public static final int COLOR_BORDER = 4;
	public static final int COLOR_HIGHLIGHTED_BORDER = 5;

	private static final int[] PALETTE = {0xffffff, 0x000000, 0x3050c0, 0xffffff, 0x808080,
	        0x404040};
	private static Display instance;

	int[] screen;
	/* Paint writes since the last full-canvas repaint, with exclusive ends.
	   Keep the bounds across partial or interrupted paints. Raw access can
	   write outside them even after paint returns. */
	int dirtyLeft, dirtyTop, dirtyRight, dirtyBottom;
	boolean exposed;
	public int sw, sh;
	private Displayable current;
	private Displayable toShow, toHide; /* set by setCurrent from any thread */
	private Alert alert;
	private boolean repaintPending;
	private int rx, ry, rw, rh;
	private Displayable repaintTarget;
	private final Vector serial = new Vector();
	private int pressed, latched; /* the key states of GameCanvas */
	private final Vector timers = new Vector(); /* of Timer */
	private Thread painter; /* in a MIDlet's paint() */
	private boolean menuOpen;
	private int menuIndex;
	private Vector menuCommands;
	private final Vector menuKeys = new Vector(); /* pressed in the menu and still down, of Integer */
	public final Object lock = new Object(); /* public for the game package: GameCanvas flushes */
	/* A canvas's size: the screen's, or the size Centre.ON gives (getWidth, getHeight). */
	public int cw, ch;
	private int centring = Centre.OFF;
	/* Centre.AUTO: the game's size its full frames showed, 0 before the first. */
	private int gameW, gameH;
	/* The window given to Native.window: where the buffer's top left goes, the canvas's size
	   and the size it is shown at. */
	private int winX, winY, winW, winH, viewW, viewH;
	/* How a window smaller than the screen is scaled (Centre.FIT ...); NONE until the suite's
	   options say. */
	private int scaling = Centre.NONE;
	/* The scaling the window was placed with (-1: place it again at the next flush). */
	private int placed = Centre.NONE;
	/* The window was refused (no memory for scaling): this canvas size is shown unscaled. */
	private int refusedW, refusedH;

	public Display() {
		sw = Native.screenWidth();
		sh = Native.screenHeight();
		screen = new int[sw * sh];
		dirtyRight = sw;
		dirtyBottom = sh;
		cw = winW = viewW = sw;
		ch = winH = viewH = sh;
		Native.window(sw, sh, 0, 0, sw, sh, false);
	}

	/* How the suite's smaller canvases are scaled (Midp, from its options): Centre.FIT,
	   SMOOTH, INTEGER, FILL or NONE. The next flush places the window again. */
	public void scale(int mode) {
		synchronized (lock) {
			scaling = mode;
			refusedW = refusedH = 0;
			placed = -1;
		}
	}

	/* How the suite's canvases are placed (Midp, before the MIDlet exists): Centre.AUTO for
	   a suite that does not ask for its size, Centre.ON at w x h, or Centre.OFF. A size the
	   screen does not hold is the whole screen. */
	public void centre(int mode, int w, int h) {
		synchronized (lock) {
			centring = mode;
			gameW = gameH = 0;
			cw = sw;
			ch = sh;
			if (mode == Centre.ON && w > 0 && h > 0 && w <= sw && h <= sh) {
				cw = w;
				ch = h;
			} else if (mode == Centre.ON) {
				centring = Centre.OFF;
			}
		}
	}

	/* Centre.AUTO: something drawn on a canvas covers it from (0, 0) to (w, h) (public for
	   the Siemens API's ExtendedImage, which draws on the screen itself). */
	public void covered(int w, int h) {
		if (centring != Centre.AUTO)
			return;
		int[] size = Centre.match(w, h, sw, sh);
		if (size != null && size[0] >= gameW && size[1] >= gameH &&
		        (size[0] != gameW || size[1] != gameH)) {
			gameW = size[0];
			gameH = size[1];
			System.out.println("MIDP: game size " + gameW + "x" + gameH);
		}
	}

	/* A Graphics drawing on the current canvas (the screen's buffer, or a GameCanvas' own):
	   with Centre.AUTO, its full frames tell the game's size. */
	public void track(Graphics g) {
		g.tracker = centring == Centre.AUTO ? this : null;
	}

	/* A GameCanvas' buffer, as large as the canvas whatever the game drew into it: no full frame. */
	public static void drawBuffer(Graphics g, Image buffer) {
		Display tracker = g.tracker;
		g.tracker = null;
		g.drawImage(buffer, 0, 0, Graphics.TOP | Graphics.LEFT);
		g.tracker = tracker;
	}

	/* The size of the window: the canvas's, the game's found so far, or the screen's. */
	private int windowWidth(boolean canvas) {
		return !canvas ? sw : centring == Centre.AUTO && gameW > 0 ? gameW : cw;
	}

	private int windowHeight(boolean canvas) {
		return !canvas ? sh : centring == Centre.AUTO && gameW > 0 ? gameH : ch;
	}

	public static Display getDisplay(MIDlet m) {
		return instance;
	}

	public static Display instance() {
		return instance;
	}

	public static void install(Display d) {
		instance = d;
	}

	public void setCurrent(Displayable nextDisplayable) {
		/* null asks for the background (MIDP 2.0): FW89 keeps the screen as it is. */
		if (nextDisplayable == null)
			return;
		synchronized (lock) {
			if (nextDisplayable instanceof Alert)
				/* The screen before it comes back, not an alert it replaces. */
				showAlert((Alert)nextDisplayable, current instanceof Alert ?
				        ((Alert)current).nextDisplayable : current);
			else
				show(nextDisplayable);
		}
		Native.wake();
	}

	public void setCurrent(Alert a, Displayable nextDisplayable) {
		if (nextDisplayable == null)
			throw new NullPointerException();
		synchronized (lock) {
			if (a != null)
				showAlert(a, nextDisplayable);
			else
				show(nextDisplayable);
		}
		Native.wake();
	}

	private void showAlert(Alert a, Displayable next) {
		show(a);
		a.nextDisplayable = next;
		a.shownAt = Native.monotonicMs();
		alert = a;
	}

	/* The event loop tells the screens later: the one shown until then is the one hidden,
	   however often the current one changes before. */
	private void show(Displayable d) {
		alert = null;
		/* What the callback running now draws on d counts already. */
		d.display = this;
		if (current != d) {
			if (toShow == null)
				toHide = current;
			toShow = d;
			if (toHide == d)
				toHide = toShow = null;
			current = d;
			menuOpen = false;
		}
		rePaintAllLocked(d);
	}

	/* ms until the alert's time is over, or -1 when it stays. */
	private long alertLeft() {
		if (alert == null || !alert.timed() || alert.nextDisplayable == null && alert.listener == null)
			return -1;
		return Math.max(0, alert.timeout - (Native.monotonicMs() - alert.shownAt));
	}

	public void setCurrentItem(Item item) {
		Form f = item.form;
		if (f == null)
			throw new IllegalStateException();
		int i = f.items.indexOf(item);
		if (i >= 0 && item.focusable())
			f.setFocus(i);
		setCurrent(f);
	}

	/* The screen buffer (0xRRGGBB), a copy: FW89's host tests read what a MIDlet painted. */
	public int[] screenPixels() {
		synchronized (lock) {
			int[] copy = new int[screen.length];
			System.arraycopy(screen, 0, copy, 0, screen.length);
			return copy;
		}
	}

	public Displayable getCurrent() {
		synchronized (lock) {
			return current;
		}
	}

	public boolean isColor() {
		return true;
	}

	public int numColors() {
		return 65536;
	}

	public int numAlphaLevels() {
		return 256;
	}

	public int getColor(int colorSpecifier) {
		return PALETTE[colorSpecifier >= 0 && colorSpecifier < PALETTE.length ? colorSpecifier : 0];
	}

	public void setColor(int colorSpecifier, int rgb) {
	}

	public static final int LIST_ELEMENT = 1;
	public static final int CHOICE_GROUP_ELEMENT = 2;
	public static final int ALERT = 3;

	/* The image sizes FW89's screens draw best: a row's icon, an alert's picture. */
	public int getBestImageWidth(int imageType) {
		if (imageType < LIST_ELEMENT || imageType > ALERT)
			throw new IllegalArgumentException();
		return imageType == ALERT ? sw : Font.getDefaultFont().getHeight();
	}

	public int getBestImageHeight(int imageType) {
		if (imageType < LIST_ELEMENT || imageType > ALERT)
			throw new IllegalArgumentException();
		return imageType == ALERT ? sh / 2 : Font.getDefaultFont().getHeight();
	}

	public int getBorderStyle(boolean highlighted) {
		return highlighted ? Graphics.SOLID : Graphics.DOTTED;
	}

	public boolean flashBacklight(int duration) {
		Native.backlight(duration);
		return true;
	}

	public boolean vibrate(int duration) {
		if (duration < 0)
			throw new IllegalArgumentException();
		return Native.vibrate(duration, 100);
	}

	private static final class Timer {
		Runnable r;
		long at;
	}

	/* Runs r on the event loop's thread once Native.monotonicMs() is at; an r already waiting gets the
	   new time. Public for the silent players. */
	public void schedule(Runnable r, long at) {
		synchronized (lock) {
			Timer t = null;
			for (int i = 0; i < timers.size() && t == null; i++) {
				if (((Timer)timers.elementAt(i)).r == r)
					t = (Timer)timers.elementAt(i);
			}
			if (t == null) {
				t = new Timer();
				t.r = r;
				timers.addElement(t);
			}
			t.at = at;
		}
		Native.wake();
	}

	/* The timer that is due first, or null. */
	private Timer nextTimer() {
		Timer first = null;
		for (int i = 0; i < timers.size(); i++) {
			Timer t = (Timer)timers.elementAt(i);
			if (first == null || t.at < first.at)
				first = t;
		}
		return first;
	}

	/* Opens a text box for a form's text field; its OK copies the text back. */
	void editText(TextField field) {
		setCurrent(new TextBox(field, getCurrent()));
	}

	/* Runs r on the event loop's thread after the pending repaints. */
	public void callSerially(Runnable r) {
		synchronized (lock) {
			serial.addElement(r);
		}
		Native.wake();
	}

	private void rePaintAllLocked(Displayable d) {
		repaintTarget = d;
		repaintPending = true;
		rx = ry = 0;
		rw = sw;
		rh = sh;
	}

	void requestRepaint(Displayable d, int x, int y, int w, int h) {
		w = Math.min(w, sw - x);
		h = Math.min(h, sh - y);
		synchronized (lock) {
			if (d != current)
				return;
			if (repaintPending && repaintTarget == d) {
				int x2 = Math.max(rx + rw, x + w), y2 = Math.max(ry + rh, y + h);
				rx = Math.min(rx, x);
				ry = Math.min(ry, y);
				rw = x2 - rx;
				rh = y2 - ry;
			} else {
				rePaintAllLocked(d);
				rx = x;
				ry = y;
				rw = w;
				rh = h;
			}
		}
		Native.wake();
	}

	static final int FIRST_PAINT_WAIT_MS = 500;

	private void awaitRepaint(int ms) {
		for (int waited = 0; waited < ms; waited += 10) {
			synchronized (lock) {
				if (repaintPending)
					return;
			}
			try {
				Thread.sleep(10);
			} catch (InterruptedException e) {
				return;
			}
		}
	}

	/* What the event loop has to do before it may wait: a repaint, a runnable, a screen
	   change, an alert that timed out. */
	public boolean hasWork() {
		synchronized (lock) {
			if (serial.size() > 0 || alertLeft() == 0)
				return true;
			if (front && (repaintPending || toShow != null || toHide != null ||
			        current != null && current.resized))
				return true;
			Timer t = nextTimer();
			return t != null && Native.monotonicMs() >= t.at;
		}
	}

	/* Whether the user sees the MIDlet: not while it is minimized, nor behind a call, the switcher or
	   a dialog of the phone. Until it is seen again nothing is shown, hidden or painted; the
	   runnables, the timers and the alerts' times go on. */
	private boolean front = true;

	/* The event loop: the MIDlet is covered, or seen again (MIDP: a canvas hears of both). */
	public void front(boolean on) {
		Displayable hide = null;
		synchronized (lock) {
			if (front == on)
				return;
			front = on;
			if (on) {
				/* Shown and painted whole by the loop's next pass. */
				if (current != null && !current.shown)
					toShow = current;
				return;
			}
			pressed = latched = 0;
			for (int i = 0; i < held.length; i++)
				held[i].key = 0;
			/* The screen that was told it is shown, also when the next one waits already. */
			hide = toHide != null ? toHide : current;
			toHide = null;
			if (hide != null && !hide.shown)
				hide = null;
		}
		if (hide != null) {
			hide.hidden();
			hide.hideNotify();
		}
	}

	/* How long the event loop may wait, or -1. */
	public int waitTime() {
		synchronized (lock) {
			long t = alertLeft();
			Timer timer = nextTimer();
			if (timer != null) {
				long left = Math.max(0, timer.at - Native.monotonicMs());
				t = t < 0 ? left : Math.min(t, left);
			}
			return (int)Math.min(t, Integer.MAX_VALUE);
		}
	}

	/* The event loop's work: the screen change, the repaint, the runnables, the timers. */
	public void runWork() {
		loop = Thread.currentThread();
		Alert over = null;
		synchronized (lock) {
			if (alertLeft() == 0) {
				over = alert;
				alert = null;
			}
		}
		if (over != null)
			over.dismiss();
		notifyScreens();
		paintPending(null, -1);
		/* Only the runnables queued before this pass, each after the repaints asked before it
		   (MIDP): JBenchmark's frame is repaint() then callSerially(itself), and draining the
		   queue ran that runnable for ever without a paint. */
		int queued;
		synchronized (lock) {
			queued = serial.size();
		}
		for (int i = 0; i < queued; i++) {
			Runnable r;
			synchronized (lock) {
				if (serial.isEmpty())
					break;
				r = (Runnable)serial.firstElement();
				serial.removeElementAt(0);
			}
			paintPending(null, -1);
			r.run();
		}
		Timer due;
		synchronized (lock) {
			due = nextTimer();
			if (due != null && Native.monotonicMs() >= due.at)
				timers.removeElement(due);
			else
				due = null;
		}
		if (due != null)
			due.r.run();
	}

	/* The thread of the event loop, which alone tells the screens of a change. */
	private Thread loop = Thread.currentThread();

	/* A startApp that polls isShown() cannot return to the event loop to
	   deliver showNotify first. Only that thread can see a pending first
	   screen, and only when no previous screen is still shown. */
	boolean firstScreen(Displayable d) {
		synchronized (lock) {
			return front && toShow == d && toHide == null && loop == Thread.currentThread();
		}
	}

	/* Tells the screens of a change: the one hidden, the one shown, a new size. */
	private void notifyScreens() {
		Displayable hide, show;
		synchronized (lock) {
			if (!front)
				return;
			hide = toHide != null && toHide.shown ? toHide : null;
			show = toShow;
			toHide = toShow = null;
			/* The first paint waits for what showNotify() sets up. */
			if (show != null)
				repaintPending = false;
		}
		try {
			if (hide != null) {
				hide.hidden();
				hide.hideNotify();
			}
		} finally {
			if (show != null)
				showNow(show);
		}
		Displayable sized = null;
		synchronized (lock) {
			if (current != null && current.resized) {
				sized = current;
				sized.resized = false;
			}
		}
		if (sized != null)
			sized.sizeChanged(sized.getWidth(), sized.getHeight());
	}

	private void showNow(Displayable d) {
		d.shown(this);
		try {
			int threads = Thread.activeCount();
			d.showNotify();
			/* A thread showNotify started sets up before the first paint, as on the stock
			   phones, whose paint comes later: NY Nights makes its back buffer there (a
			   240x320 image, more than one time slice). It has, once it asks for a repaint. */
			if (Thread.activeCount() > threads)
				awaitRepaint(FIRST_PAINT_WAIT_MS);
			else
				Thread.yield();
		} finally {
			synchronized (lock) {
				if (d == current)
					rePaintAllLocked(d);
			}
		}
	}

	/* The longest serviceRepaints() waits for another thread's paint, ms. That paint may itself
	   wait for a monitor the caller holds; its repaint then stays for the event loop. */
	private static final int SERVICE_WAIT_MS = 500;

	/* Takes the repaint asked for (only's, when given) and paints it on this thread, after the
	   paint another thread is in: waitMs at most, -1 for as long as it takes. */
	private void paintPending(Displayable only, int waitMs) {
		Thread me = Thread.currentThread();
		Displayable target;
		int x, y, w, h;
		boolean canvas;
		Graphics g;
		synchronized (lock) {
			if (painter == me || !front)
				return;
			long end = waitMs < 0 || painter == null ? 0 : Native.monotonicMs() + waitMs;
			while (painter != null) {
				long left = waitMs < 0 ? 0 : end - Native.monotonicMs();
				if (left < 0 || waitMs >= 0 && left == 0)
					return;
				try {
					lock.wait(left);
				} catch (InterruptedException e) {
					if (waitMs >= 0)
						return;
				}
			}
			target = repaintTarget;
			if (!repaintPending || only != null && only != target)
				return;
			repaintPending = false;
			if (target == null || target != current)
				return;
			x = rx;
			y = ry;
			w = rw;
			h = rh;
			canvas = target instanceof Canvas;
			g = canvas ? new Graphics(screen, sw, cw, ch) : new Graphics(screen, sw, sw, sh);
			g.setClip(x, y, w, h);
			g.surface = this;
			if (canvas)
				track(g);
			painter = me;
		}
		boolean painted = false;
		try {
			target.paintInto(g);
			painted = true;
		} finally {
			synchronized (lock) {
				g.tracker = null;
				painter = null;
				lock.notifyAll();
				/* A screen that came meanwhile has asked for its own repaint. */
				if (painted && target == current)
					flushPainted(canvas, x, y, w, h);
			}
		}
	}

	private void flushPainted(boolean canvas, int x, int y, int w, int h) {
		if (menuOpen)
			drawMenu(canvas, this);
		if (!exposed && canvas && x == 0 && y == 0 && w >= cw && h >= ch) {
			flushLocked(dirtyLeft, dirtyTop, dirtyRight - dirtyLeft, dirtyBottom - dirtyTop);
			dirtyLeft = sw;
			dirtyTop = sh;
			dirtyRight = dirtyBottom = 0;
		} else {
			flushLocked(x, y, w, h);
		}
	}

	/* Write an opaque rectangle to both snapshots in one call. A window
	   change still needs flushLocked to repaint the entire new window, and an
	   open menu stays over the game (blitToScreen). */
	public boolean flushGame(Image image, int x, int y, int w, int h) {
		return !menuOpen && !image.alpha && image.w == cw && image.h == ch &&
		        windowWidth(true) == winW && windowHeight(true) == winH && placed >= 0 &&
		        Native.flushGame(image.px, screen, image.w, x, y, w, h);
	}

	/* Part of an image onto the screen's buffer, under the open menu:
	   GameCanvas.flushGraphics follows with flushLocked. */
	public void blitToScreen(Image img, int sx, int sy, int width, int height, int x, int y) {
		Graphics g = new Graphics(screen, sw, cw, ch);
		g.setClip(x, y, width, height);
		img.blitRegionTo(g, sx, sy, width, height, x, y);
		if (menuOpen)
			drawMenu(true, null);
	}

	/* Puts a region of the buffer on the screen, through the window of the current screen;
	   a window that changed (a canvas came, or its game's size was found) is put whole. */
	public void flushLocked(int x, int y, int w, int h) {
		boolean canvas = current instanceof Canvas;
		int ww = windowWidth(canvas), wh = windowHeight(canvas);
		int mode = canvas && (ww != refusedW || wh != refusedH) ? scaling : Centre.NONE;
		if (ww != winW || wh != winH || mode != placed) {
			int[] v = Centre.place(mode, ww, wh, sw, sh);
			if (!Native.window(ww, wh, v[0], v[1], v[2], v[3], mode == Centre.SMOOTH)) {
				refusedW = ww;
				refusedH = wh;
				mode = Centre.NONE;
				v = Centre.place(mode, ww, wh, sw, sh);
				Native.window(ww, wh, v[0], v[1], v[2], v[3], false);
			}
			if ((v[2] != ww || v[3] != wh) && (v[2] != viewW || v[3] != viewH || ww != winW || wh != winH))
				System.out.println("MIDP: scaled " + ww + "x" + wh + " to " + v[2] + "x" + v[3]);
			placed = mode;
			winX = v[0];
			winY = v[1];
			winW = ww;
			winH = wh;
			viewW = v[2];
			viewH = v[3];
			x = y = 0;
			w = ww;
			h = wh;
		}
		int x0 = Math.max(x, 0), y0 = Math.max(y, 0);
		int x1 = Graphics.end(x, w, ww), y1 = Graphics.end(y, h, wh);
		if (x0 < x1 && y0 < y1)
			Native.flush(screen, y0 * sw + x0, sw, x0, y0, x1 - x0, y1 - y0);
	}

	/* Where the buffer's top left is on the screen and the window's size (the host test). */
	public int[] window() {
		synchronized (lock) {
			return new int[] {winX, winY, winW, winH};
		}
	}

	/* The size the window is shown at (the host test). */
	public int[] view() {
		synchronized (lock) {
			return new int[] {viewW, viewH};
		}
	}

	/* Canvas.serviceRepaints(): c's pending repaint, painted on the caller's thread. */
	static void serviceRepaints(Canvas c) {
		if (instance != null && instance.told(c))
			instance.paintPending(c, SERVICE_WAIT_MS);
	}

	/* Whether c may be painted now: showNotify() comes first. A callback that shows c and paints it
	   before it returns (a loading bar in startApp) gets its notifications here; for another
	   thread the event loop is about to do both. */
	private boolean told(Canvas c) {
		Thread me = Thread.currentThread();
		synchronized (lock) {
			if (c.shown)
				return true;
			if (!front || toShow != c || loop != me || painter == me)
				return false;
		}
		notifyScreens();
		return true;
	}

	void copyArea(int sx, int sy, int width, int height, int ax, int ay, int anchor) {
		synchronized (lock) {
			Graphics g = new Graphics(screen, sw, cw, ch);
			g.copyScreenArea(sx, sy, width, height, ax, ay, anchor);
			if (menuOpen)
				drawMenu(true, null);
			flushLocked(0, 0, cw, ch);
		}
	}

	/* The key states of a GameCanvas: a press latches its bit until the next poll. */
	public int getKeyStates() {
		synchronized (lock) {
			int s = pressed | latched;
			latched = 0;
			return s;
		}
	}

	public void clearKeyStates() {
		synchronized (lock) {
			pressed = latched = 0;
		}
	}

	/* A held key on a canvas repeats as on the stock phones (doc/hw/stock-java.md fact 18), for games
	   that move with keyRepeated(). FW89's own screens keep the phone's faster repeats. */
	static final int REPEAT_DELAY_MS = 600, REPEAT_MS = 400;
	/* The phone's own repeats come every 150 ms and say that the key is still down. Without one for so
	   long its release was lost, and the next one starts the key again. */
	private static final int HELD_MS = 1000;

	final class Held implements Runnable {
		int key;
		long due, seen;

		/* The event loop's timer. */
		public void run() {
			long now = Native.monotonicMs();
			if (key == 0)
				return;
			if (now - seen > HELD_MS) {
				key = 0;
				return;
			}
			due = due + REPEAT_MS > now ? due + REPEAT_MS : now + REPEAT_MS;
			schedule(this, due);
			Displayable d = getCurrent();
			if (d instanceof Canvas && !menuOpen)
				deliver(3, key, d);
		}
	}

	/* As many keys as the stock repeats at a time. */
	final Held[] held = {new Held(), new Held()};

	/* Notes a key for its repeats. */
	private void hold(int type, int keyCode) {
		long now = Native.monotonicMs();
		Held h = null;
		for (int i = 0; i < held.length; i++) {
			if (held[i].key == keyCode)
				h = held[i];
		}
		if (type == 2) {
			if (h != null)
				h.key = 0;
			return;
		}
		if (type == 3 && h != null) {
			h.seen = now;
			return;
		}
		for (int i = 0; i < held.length && h == null; i++) {
			if (held[i].key == 0)
				h = held[i];
		}
		if (h == null)
			return;
		h.key = keyCode;
		h.seen = now;
		h.due = now + (type == 1 ? REPEAT_DELAY_MS : 0);
		schedule(h, h.due);
	}

	/* The event loop: a key of the phone (type 1 press, 2 release, 3 repeat). */
	public void handleEvent(int type, int keyCode) {
		Displayable d;
		boolean menus = ofMenu(type, new Integer(keyCode));
		hold(menus ? 2 : type, keyCode);
		synchronized (lock) {
			d = current;
			int bit = GameCanvas.bitFor(keyCode);
			if (bit != 0) {
				if (type == 1) {
					/* The menu's keys, and those that open it, aren't the game's. */
					if (!menuOpen && !(Keys.isSoft(keyCode) && d != null && d.softCommands().size() > 0)) {
						pressed |= bit;
						latched |= bit;
					}
				} else if (type == 2) {
					pressed &= ~bit;
				}
			}
		}
		if (d == null)
			return;
		if (menuOpen) {
			if (type == 1)
				menuKey(keyCode, d);
			requestRepaint(d, 0, 0, sw, sh);
			return;
		}
		if (!menus && (type != 3 || !(d instanceof Canvas)))
			deliver(type, keyCode, d);
	}

	/* Whether the event is of a key pressed in the menu: its repeats and its release aren't the
	   screen's, also when the press closed the menu. */
	private boolean ofMenu(int type, Integer key) {
		synchronized (lock) {
			boolean menus = type == 1 ? menuOpen : menuKeys.contains(key);
			if (type != 3)
				menuKeys.removeElement(key);
			if (type == 1 && menus)
				menuKeys.addElement(key);
			return menus;
		}
	}

	private static void deliver(int type, int keyCode, Displayable d) {
		if (!Keys.isSoft(keyCode) || !d.softKey(keyCode, type))
			d.keyEvent(type, keyCode);
	}

	/* The menu keeps the commands it opened with: the MIDlet may change its own at any time. */
	void openMenu(Displayable d) {
		Vector now = d.softCommands(), kept = new Vector();
		synchronized (now) {
			for (int i = 0; i < now.size(); i++)
				kept.addElement(now.elementAt(i));
		}
		synchronized (lock) {
			menuOpen = true;
			menuIndex = 0;
			menuCommands = kept;
		}
		requestRepaint(d, 0, 0, sw, sh);
	}

	private void menuKey(int keyCode, Displayable d) {
		Vector cmds = menuCommands;
		int n = cmds == null ? 0 : cmds.size();
		if (n == 0) {
			menuOpen = false;
			return;
		}
		int game = Keys.gameAction(keyCode);
		if (game == Canvas.UP)
			menuIndex = (menuIndex + n - 1) % n;
		else if (game == Canvas.DOWN)
			menuIndex = (menuIndex + 1) % n;
		/* Before FIRE: the Siemens soft keys are FIRE too. */
		else if (keyCode == Keys.softRight() || game == Canvas.LEFT)
			menuOpen = false;
		else if (game == Canvas.FIRE || keyCode == Keys.softLeft()) {
			Command c = (Command)cmds.elementAt(menuIndex);
			menuOpen = false;
			d.fireCommand(c);
		}
	}

	/* The menu over the current screen: a box in the middle of its window with the commands'
	   labels, scrolled to the chosen one. A paint's menu counts as painted (surface). */
	private void drawMenu(boolean canvas, Display surface) {
		int mw = windowWidth(canvas), mh = windowHeight(canvas);
		Graphics g = new Graphics(screen, sw, sw, sh);
		g.surface = surface;
		int n = menuCommands == null ? 0 : menuCommands.size();
		Font f = Font.getDefaultFont();
		int w = 0;
		for (int i = 0; i < n; i++)
			w = Math.max(w, f.stringWidth(((Command)menuCommands.elementAt(i)).label));
		w = Math.min(mw - 8, w + 16);
		int h = Math.min(mh - 8, n * f.getHeight() + 8);
		int x0 = (mw - w) / 2, y0 = (mh - h) / 2;
		g.setClip(0, 0, mw, mh);
		g.setColor(0xffffff);
		g.fillRect(x0 + 2, y0 + 2, w, h);
		g.setColor(0x000000);
		g.fillRect(x0, y0, w, h);
		g.setColor(0xffffff);
		g.fillRect(x0 + 1, y0 + 1, w - 2, h - 2);
		g.setColor(0);
		g.setClip(x0 + 3, y0 + 3, w - 6, h - 6);
		int rows = Math.max(1, (h - 8) / f.getHeight()), first = Math.max(0, menuIndex - rows + 1);
		for (int i = first; i < Math.min(n, first + rows); i++) {
			int y = y0 + 4 + (i - first) * f.getHeight();
			if (i == menuIndex) {
				g.setColor(0x3050c0);
				g.fillRect(x0 + 3, y, w - 6, f.getHeight());
				g.setColor(0xffffff);
			} else {
				g.setColor(0);
			}
			g.drawString(((Command)menuCommands.elementAt(i)).label, x0 + 6, y, Graphics.TOP | Graphics.LEFT);
		}
	}

	/* The chrome of a Screen: its soft keys' labels at the bottom of the screen buffer. */
	void drawSoftkeys(Graphics g, Displayable d) {
		String left = d.softCommands().size() > 0 ? d.leftLabel() : null, right = d.rightLabel();
		Font f = Font.getDefaultFont();
		int y = sh - f.getHeight();
		g.setColor(0xe0e0e0);
		g.fillRect(0, y, sw, f.getHeight());
		g.setColor(0);
		if (left != null)
			g.drawString(clip(g, left, sw / 2 - 4), 2, y, Graphics.TOP | Graphics.LEFT);
		if (right != null)
			g.drawString(clip(g, right, sw / 2 - 4), sw - 2, y, Graphics.TOP | Graphics.RIGHT);
	}

	private static String clip(Graphics g, String s, int w) {
		Font f = g.getFont();
		if (f.stringWidth(s) <= w)
			return s;
		while (s.length() > 1 && f.stringWidth(s) > w)
			s = s.substring(0, s.length() - 1);
		return s;
	}
}
