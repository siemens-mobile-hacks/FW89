/* SPDX-License-Identifier: MIT */
package javax.microedition.midlet;

import fw89.midp.Midp;

/*
 * FW89's MIDlet (doc/java.md): the application manager is fw89.midp.Midp, which creates the
 * MIDlet of the suite's MIDlet-n property, calls startApp() and runs LCDUI's event loop.
 */
public abstract class MIDlet {
	protected MIDlet() {
	}

	protected abstract void startApp() throws MIDletStateChangeException;

	protected abstract void pauseApp();

	protected abstract void destroyApp(boolean unconditional) throws MIDletStateChangeException;

	public final void notifyDestroyed() {
		Midp.notifyDestroyed(this);
	}

	/* FW89's application manager (fw89.midp.Midp) drives the lifecycle through these. */
	public final void fw89Start() throws MIDletStateChangeException {
		startApp();
	}

	public final void fw89Pause() {
		pauseApp();
	}

	public final void fw89Destroy(boolean unconditional) throws MIDletStateChangeException {
		destroyApp(unconditional);
	}

	public final void notifyPaused() {
	}

	public final void resumeRequest() {
	}

	public String getAppProperty(String key) {
		return Midp.getAppProperty(key);
	}

	public final int checkPermission(String permission) {
		return 0;
	}

	/* FW89 has no browser or dialler for a MIDlet to hand a URL to. */
	public final boolean platformRequest(String URL) throws javax.microedition.io.ConnectionNotFoundException {
		if (URL == null || URL.length() == 0)
			return false;
		throw new javax.microedition.io.ConnectionNotFoundException(URL);
	}
}
