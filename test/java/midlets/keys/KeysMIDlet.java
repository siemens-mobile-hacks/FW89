/* SPDX-License-Identifier: MIT */
/*
 * A game written for Siemens phones (doc/java.md, "Key codes"): its code compares the key codes
 * with the Siemens arrows, so FW89 gives it the Siemens set. Every key goes to the console as
 * "KeysMIDlet: key CODE game ACTION name NAME"; the canvas has no commands, so the soft keys
 * reach it too. Built by tools/java/build_midlets.py into test/java/keys.jar.
 */
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.midlet.MIDlet;

public class KeysMIDlet extends MIDlet {
	private KeysCanvas canvas;

	public void startApp() {
		if (canvas == null) {
			canvas = new KeysCanvas();
			canvas.setFullScreenMode(true);
			StringBuffer line = new StringBuffer("KeysMIDlet: codes");
			line.append(" up ").append(canvas.getKeyCode(Canvas.UP));
			line.append(" down ").append(canvas.getKeyCode(Canvas.DOWN));
			line.append(" left ").append(canvas.getKeyCode(Canvas.LEFT));
			line.append(" right ").append(canvas.getKeyCode(Canvas.RIGHT));
			line.append(" fire ").append(canvas.getKeyCode(Canvas.FIRE));
			System.out.println(line.toString());
		}
		Display.getDisplay(this).setCurrent(canvas);
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
	}

	final class KeysCanvas extends Canvas {
		private int x = 60, y = 60;
		private String last = "no key yet";

		protected void paint(Graphics g) {
			g.setColor(0x000040);
			g.fillRect(0, 0, getWidth(), getHeight());
			g.setColor(0xffcc00);
			g.fillRect(x, y, 10, 10);
			g.setColor(0xffffff);
			g.drawString(last, 2, 2, Graphics.TOP | Graphics.LEFT);
		}

		protected void keyPressed(int keyCode) {
			/* The Siemens codes, as the games compare them. */
			switch (keyCode) {
			case -59:
				y -= 4;
				break;
			case -60:
				y += 4;
				break;
			case -61:
				x -= 4;
				break;
			case -62:
				x += 4;
				break;
			default:
				break;
			}
			StringBuffer line = new StringBuffer("key ");
			line.append(keyCode).append(" game ").append(getGameAction(keyCode));
			line.append(" name ").append(getKeyName(keyCode));
			last = line.toString();
			line.insert(0, "KeysMIDlet: ");
			System.out.println(line.toString());
			if (keyCode == -4)
				notifyDestroyed();
			repaint();
		}
	}
}
