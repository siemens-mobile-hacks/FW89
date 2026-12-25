/* SPDX-License-Identifier: MIT */
/*
 * A game adapted to another phone (doc/java-vendor-api.md): it brings a FullCanvas of its own on a
 * class of its own (fit.Fit), whose method it calls, and a copy of Nokia's Sound that does
 * nothing. FW89 must take the first from the jar and the second not. Built into
 * test/java/vendor.jar.
 */
import com.nokia.mid.sound.Sound;
import com.nokia.mid.ui.FullCanvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

public class VendorMIDlet extends MIDlet {
	public void startApp() {
		Screen screen = new Screen();
		System.out.println("VendorMIDlet: canvas ".concat(screen.fitted()));
		Sound sound = new Sound(440, 100L);
		System.out.println("VendorMIDlet: sound ".concat(
		        sound.getState() == Sound.SOUND_UNINITIALIZED ? "the jar's" : "FW89's"));
		Display.getDisplay(this).setCurrent(screen);
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
	}

	final class Screen extends FullCanvas {
		protected void paint(Graphics g) {
			g.setColor(0x00c000);
			g.fillRect(0, 0, getWidth(), getHeight());
			System.out.println("VendorMIDlet: painted");
			notifyDestroyed();
		}
	}
}
