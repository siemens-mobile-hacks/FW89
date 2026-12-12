/* SPDX-License-Identifier: MIT */
/*
 * What the phones' preinstalled MIDlets rely on (doc/java.md, "The phones' own MIDlets"):
 *  - a Canvas whose showNotify() starts the thread that makes its back buffer, which paint()
 *    draws without a null check (NY Nights): "StockMIDlet: painted the buffer", never an
 *    exception from paint;
 *  - the IMEI, which stock games parse without a null check (Wappo 2): "StockMIDlet: imei N
 *    digits";
 *  - Siemens' OptionsMenu, an implicit list whose choice comes as SELECT_COMMAND
 *    (Emergency Phone Book, Survival Dictionary): "StockMIDlet: chose N";
 *  - an exit through its own destroyApp() and notifyDestroyed() (Brick Challenge), after which
 *    FW89 calls no destroyApp: "StockMIDlet: destroyApp 1" only;
 *  - the Siemens API with -6 and -7 in its code (Softex Digital's error codes) still gets the
 *    Siemens key set: Midp's "MIDP: keys siemens".
 * Built into test/java/stock.jar.
 */
import com.siemens.mp.lcdui.OptionsMenu;
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Command;
import javax.microedition.lcdui.CommandListener;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.lcdui.List;
import javax.microedition.midlet.MIDlet;

public class StockMIDlet extends MIDlet implements CommandListener {
	static final int ERR_STORE = -6, ERR_FORMAT = -7;

	private Splash splash;
	private OptionsMenu menu;
	private int destroyed;
	private Object state = new Object();

	public void startApp() {
		String imei = System.getProperty("com.siemens.IMEI");
		StringBuffer line = new StringBuffer("StockMIDlet: imei ");
		line.append(imei == null ? -1 : digits(imei)).append(" digits");
		System.out.println(line.toString());
		splash = new Splash();
		Display.getDisplay(this).setCurrent(splash);
	}

	static int digits(String s) {
		if (s.length() == 0)
			return ERR_STORE;
		for (int i = 0; i < s.length(); i++) {
			if (s.charAt(i) < '0' || s.charAt(i) > '9')
				return ERR_FORMAT;
		}
		return s.length();
	}

	void showMenu() {
		menu = new OptionsMenu("Options");
		menu.append("First", null);
		menu.append("Second", null);
		menu.setSelectedIndex(1, true);
		menu.setCommandListener(this);
		Display.getDisplay(this).setCurrent(menu);
		System.out.println("StockMIDlet: menu");
	}

	public void commandAction(Command c, Displayable d) {
		if (c != List.SELECT_COMMAND)
			return;
		StringBuffer line = new StringBuffer("StockMIDlet: chose ");
		line.append(menu.getSelectedIndex());
		System.out.println(line.toString());
		destroyApp(true);
		notifyDestroyed();
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
		destroyed++;
		StringBuffer line = new StringBuffer("StockMIDlet: destroyApp ");
		line.append(destroyed);
		System.out.println(line.toString());
		state.toString();
		state = null;
	}

	final class Splash extends Canvas implements Runnable {
		private Image buffer;

		protected void showNotify() {
			new Thread(this).start();
		}

		public void run() {
			buffer = Image.createImage(240, 320);
			Graphics g = buffer.getGraphics();
			g.setColor(0x204080);
			g.fillRect(0, 0, 240, 320);
			repaint();
		}

		protected void paint(Graphics g) {
			g.drawImage(buffer, 0, 0, Graphics.TOP | Graphics.LEFT);
			System.out.println("StockMIDlet: painted the buffer");
			Display.getDisplay(StockMIDlet.this).callSerially(new Runnable() {
				public void run() {
					if (menu == null)
						showMenu();
				}
			});
		}
	}
}
