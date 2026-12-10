/* SPDX-License-Identifier: MIT */
/*
 * Calls a method that is in no class of the jar (Api.gone()): the VM ends the MIDlet with
 * a NoSuchMethodError (doc/java.md). Built into test/java/missing.jar.
 */
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Form;
import javax.microedition.midlet.MIDlet;
import javax.microedition.midlet.MIDletStateChangeException;

public class MissingMIDlet extends MIDlet {
	private Form form;

	public void startApp() {
		if (form == null) {
			StringBuffer there = new StringBuffer();
			form = new Form("Missing");
			there.append("there ").append(Api.there());
			form.append(there.toString());
			Display.getDisplay(this).setCurrent(form);
		}
		StringBuffer gone = new StringBuffer();
		gone.append("gone ").append(Api.gone());
		form.append(gone.toString());
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) throws MIDletStateChangeException {
	}
}
