/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.IOException;

import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.midlet.MIDlet;
import javax.microedition.midlet.MIDletStateChangeException;

/*
 * FW89's application manager (doc/java.md): the VM's main class for a MIDlet suite. It reads
 * the suite's manifest, creates the MIDlet of MIDlet-1, calls startApp() and runs the
 * display's event loop until the MIDlet says it is destroyed or the host asks it to end;
 * then destroyApp(). The phone's keys come as the events of javad.c: a game action, a
 * digit (-1: none, 100 and 101 for * and #) and a role; they become the MIDP key codes the
 * same way whichever phone it is (Canvas).
 */
public final class Midp {
	private static final int EV_EXIT = 4, EV_FRONT = 5;
	private static MIDlet midlet;
	private static Manifest manifest;
	private static boolean destroyed;
	private static boolean exitRequested;
	private static int[] ev = new int[4];
	private static String jarPath;

	public static void main(String[] args) {
		if (args.length < 2)
			return;
		Display.install(new Display());
		try {
			jarPath = args[1];
			manifest = Manifest.suite(args[1], args[0]);
			int scan = Native.keyScan(args[1]);
			String keys = manifest.get("FW89-Keys");
			if (keys == null && Keys.knownSiemens(midletClass(manifest.get("MIDlet-1")),
			        manifest.get("MIDlet-Vendor")))
				keys = Keys.NAME_SIEMENS;
			Keys.use(Keys.choose(scan, keys));
			System.out.println("MIDP: keys " + Keys.setName());
			int[] o = Centre.parse(readText(Centre.OPTIONS_DIR + args[0]));
			if (siemensPlatform(o[4], manifest.get("FW89-Platform")))
				Native.siemensPlatform();
			System.out.println("MIDP: platform " + System.getProperty("microedition.platform"));
			centre(args[0], scan);
			String cls = midletClass(manifest.get("MIDlet-1"));
			if (cls == null)
				throw new IOException("no MIDlet-1");
			Class c = Class.forName(cls);
			midlet = (MIDlet)c.newInstance();
			midlet.fw89Start();
			run();
			/* A MIDlet that called notifyDestroyed() is destroyed: MIDP calls no destroyApp then
			   (Brick Challenge's own destroyApp, run from its menu, would run twice). What
			   destroyApp throws on the way out is the MIDlet's: the run still ended. */
			if (!destroyed) {
				try {
					midlet.fw89Destroy(true);
				} catch (Throwable t) {
					System.out.println("MIDP: destroyApp threw " + t);
				}
			}
		} catch (Throwable t) {
			System.err.println("MIDlet failed: " + t);
			t.printStackTrace();
			/* The run ends with 1, as one of a CLDC program whose main throws. */
			System.exit(1);
		}
	}

	private static final String[] SCALES = {"fit", "integer", "fill", "off", "smooth"};

	/* Where the suite's canvases go (D74, Centre): its "Centre on screen" option; automatic
	   centring only for a suite that never asks for the size (or whose scan failed). */
	static void centre(String suite, int scan) {
		int[] o = Centre.parse(readText(Centre.OPTIONS_DIR + suite));
		int mode = o[0];
		if (mode == Centre.AUTO && (scan < 0 || (scan & Native.SCAN_SCREEN_SIZE) != 0))
			mode = Centre.OFF;
		Display d = Display.instance();
		d.centre(mode, o[1], o[2]);
		d.scale(o[3]);
		System.out.println("MIDP: screen " + (mode == Centre.AUTO ? "auto" :
		        d.cw + "x" + d.ch) + " scale " + SCALES[o[3]]);
	}

	/* A small text file (at most 256 bytes, ISO 8859-1), or null. */
	static String readText(String path) {
		int fd = Native.open(path, Native.READ);
		if (fd < 0)
			return null;
		byte[] b = new byte[256];
		int n = 0, got;
		while (n < b.length && (got = Native.read(fd, b, n, b.length - n)) > 0)
			n += got;
		Native.close(fd);
		return new String(b, 0, n);
	}

	/* The suite's platform string (D68): its "Phone name" option, else its FW89-Platform
	   property ("siemens" or "fw89"), else FW89's own. */
	static boolean siemensPlatform(int option, String property) {
		if (option != Centre.PLATFORM_AUTO)
			return option == Centre.PLATFORM_SIEMENS;
		return property != null && property.trim().equalsIgnoreCase("siemens");
	}

	/* "name, icon, class" of a MIDlet-n property: the class. Some suites name it as a path
	   ("pkg/Main"); that is the class pkg.Main. */
	static String midletClass(String property) {
		if (property == null)
			return null;
		int c1 = property.indexOf(',');
		if (c1 < 0)
			return null;
		int c2 = property.indexOf(',', c1 + 1);
		if (c2 < 0)
			return null;
		return property.substring(c2 + 1).trim().replace('/', '.');
	}

	/* The event loop. What a callback throws (paint, the keys, a command, a serial runnable)
	   is the MIDlet's error, not its end: it is printed and the loop goes on, as the MIDP
	   implementations' event threads do (doc/java.md, "Games": paints before the images are
	   loaded). */
	private static void run() {
		Display d = Display.instance();
		int thrown = 0;
		while (!destroyed && !exitRequested) {
			try {
				step(d);
			} catch (Throwable t) {
				/* The first few in full; a paint that always fails would fill the console. */
				if (thrown++ < 3) {
					System.out.println("MIDP: callback threw " + t);
					t.printStackTrace();
				}
			}
		}
	}

	private static boolean failed; /* the last pass's work threw */

	static void step(Display d) {
		int wait = 0;
		/* Work that queues itself again, or throws each time, keeps the work coming: the keys
		   and an exit must still get in. */
		if (!d.hasWork()) {
			wait = d.waitTime();
		} else if (failed) {
			failed = false;
		} else {
			failed = true;
			d.runWork();
			failed = false;
		}
		if (Native.getEvent(ev, wait) == 0)
			return;
		if (ev[0] == EV_EXIT) {
			exitRequested = true;
			return;
		}
		if (ev[0] == EV_FRONT) {
			d.front(ev[1] != 0);
			return;
		}
		int key = key(ev[1], ev[2], ev[3]);
		if (key != 0)
			d.handleEvent(ev[0], key);
	}

	/* The MIDP key code of an event: the digits, * and #, the soft keys and the joystick in
	   the suite's set (Keys). */
	static int key(int game, int digit, int role) {
		return Keys.code(digit, role);
	}

	/* A resource of the suite by its absolute name, or null. */
	public static java.io.InputStream resource(String name) {
		try {
			return Class.forName("fw89.midp.Midp").getResourceAsStream(name);
		} catch (ClassNotFoundException e) {
			return null;
		}
	}

	public static void notifyDestroyed(MIDlet m) {
		destroyed = true;
		Native.wake();
	}

	public static String getAppProperty(String key) {
		String v = manifest == null ? null : manifest.get(key);
		return v == null && key.equals("Siemens-Storage-Path") ? storagePath() : v;
	}

	/* The stock phones' installer gives a suite its folder ("0:\Java\...\"); FW89's is the
	   jar's own (Download Assistant keeps its files there). */
	private static String storagePath() {
		String p = jarPath;
		int slash = p == null ? -1 : p.lastIndexOf('/');
		String root = p == null ? null : p.startsWith("/data/") ? "0:" : p.startsWith("/card/") ? "4:" : null;
		if (root == null)
			return null;
		return (root + p.substring(5, slash + 1)).replace('/', '\\');
	}
}
