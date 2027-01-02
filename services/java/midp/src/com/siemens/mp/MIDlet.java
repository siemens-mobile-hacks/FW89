/* SPDX-License-Identifier: MIT */
package com.siemens.mp;

import javax.microedition.io.ConnectionNotFoundException;

import fw89.midp.Midp;
import fw89.midp.Native;

/* The Siemens API's static MIDlet services (doc/java-siemens-api.md). */
public class MIDlet {
	public MIDlet() {
	}

	public static void notifyDestroyed() {
		Midp.notifyDestroyed(null);
	}

	public static void notifyPaused() {
	}

	public static String getAppProperty(String key) {
		return Midp.getAppProperty(key);
	}

	public static final boolean platformRequest(String locator) throws ConnectionNotFoundException,
	        NotAllowedException {
		if (Native.openLink(locator) != 0)
			throw new ConnectionNotFoundException(locator);
		return false;
	}

	public static String[] getSupportedProtocols() {
		return new String[0];
	}

	/* The arguments a MIDlet was started with (a file it should open): FW89 passes none. */
	public static String[] getCommandLine() {
		return new String[0];
	}
}
