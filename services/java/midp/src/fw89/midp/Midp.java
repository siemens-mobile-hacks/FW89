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
	private static final int EV_EXIT = 4;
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
		Jar jar;
		try {
			jarPath = args[1];
			jar = new Jar(args[1], args[0]);
			manifest = Manifest.read(jar);
			Keys.use(Keys.choose(Native.keyScan(args[1]), manifest.get("FW89-Keys")));
			System.out.println("MIDP: keys " + Keys.setName());
			String cls = midletClass(manifest.get("MIDlet-1"));
			if (cls == null)
				throw new IOException("no MIDlet-1");
			Class c = Class.forName(cls);
			midlet = (MIDlet)c.newInstance();
			midlet.fw89Start();
			run();
			midlet.fw89Destroy(true);
		} catch (Throwable t) {
			System.err.println("MIDlet failed: " + t);
			t.printStackTrace();
			/* The run ends with 1, as one of a CLDC program whose main throws. */
			System.exit(1);
		}
	}

	/* "name, icon, class" of a MIDlet-n property: the class. */
	static String midletClass(String property) {
		if (property == null)
			return null;
		int c1 = property.indexOf(',');
		if (c1 < 0)
			return null;
		int c2 = property.indexOf(',', c1 + 1);
		if (c2 < 0)
			return null;
		return property.substring(c2 + 1).trim();
	}

	private static void run() {
		Display d = Display.instance();
		while (!destroyed && !exitRequested) {
			if (d.hasWork()) {
				d.runWork();
				continue;
			}
			int t = d.waitTime();
			int got = Native.getEvent(ev, t);
			if (got == 0)
				continue;
			if (ev[0] == EV_EXIT) {
				exitRequested = true;
				continue;
			}
			int key = key(ev[1], ev[2], ev[3]);
			if (key != 0)
				d.handleEvent(ev[0], key);
		}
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
