/* SPDX-License-Identifier: MIT */
/*
 * A game written for Nokia's UI API (doc/java-vendor-api.md): a FullCanvas drawn through
 * DirectGraphics, a Sound, the lights. It checks its drawing by reading the pixels back and
 * reports to the console: "NokiaMIDlet: pixels ok", then "NokiaMIDlet: key CODE game ACTION"
 * for each key; the right soft key (-7) ends it. Built by tools/java/build_midlets.py into
 * test/java/nokia.jar.
 */
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.midlet.MIDlet;

import com.nokia.mid.sound.Sound;
import com.nokia.mid.ui.DeviceControl;
import com.nokia.mid.ui.DirectGraphics;
import com.nokia.mid.ui.DirectUtils;
import com.nokia.mid.ui.FullCanvas;

public class NokiaMIDlet extends MIDlet {
	private NokiaCanvas canvas;

	public void startApp() {
		if (canvas == null) {
			canvas = new NokiaCanvas();
			check();
			DeviceControl.setLights(0, 100);
			Sound s = new Sound(880, 100);
			s.play(1);
		}
		Display.getDisplay(this).setCurrent(canvas);
	}

	/* A translucent triangle on a transparent image, read back as 4444 pixels. */
	private static void check() {
		Image img = DirectUtils.createImage(8, 8, 0x00000000);
		DirectGraphics dg = DirectUtils.getDirectGraphics(img.getGraphics());
		dg.fillTriangle(0, 0, 8, 0, 0, 8, 0xffff0000);
		short[] px = new short[64];
		dg.getPixels(px, 0, 8, 0, 0, 8, 8, DirectGraphics.TYPE_USHORT_4444_ARGB);
		boolean ok = (px[0] & 0xffff) == 0xff00 && px[63] == 0 &&
		        dg.getNativePixelFormat() == DirectGraphics.TYPE_USHORT_4444_ARGB;
		StringBuffer line = new StringBuffer("NokiaMIDlet: pixels ");
		if (ok)
			line.append("ok");
		else
			line.append("bad ").append(Integer.toHexString(px[0] & 0xffff)).append(' ')
			        .append(Integer.toHexString(px[63] & 0xffff));
		System.out.println(line.toString());
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
	}

	final class NokiaCanvas extends FullCanvas {
		private Image arrow;

		protected void paint(Graphics g) {
			int w = getWidth(), h = getHeight();
			g.setColor(0x204020);
			g.fillRect(0, 0, w, h);
			if (arrow == null) {
				arrow = DirectUtils.createImage(16, 16, 0x00000000);
				DirectUtils.getDirectGraphics(arrow.getGraphics()).fillTriangle(0, 0, 15, 8, 0, 15,
				        0xffffcc00);
			}
			DirectGraphics dg = DirectUtils.getDirectGraphics(g);
			dg.drawImage(arrow, w / 2, h / 2, Graphics.HCENTER | Graphics.VCENTER, 0);
			dg.drawImage(arrow, w / 2, h / 2 - 24, Graphics.HCENTER | Graphics.VCENTER,
			        DirectGraphics.ROTATE_90);
			dg.drawImage(arrow, w / 2 - 24, h / 2, Graphics.HCENTER | Graphics.VCENTER,
			        DirectGraphics.FLIP_HORIZONTAL);
			dg.fillTriangle(0, h, w / 4, h - w / 4, w / 2, h, 0x80ffffff);
			g.setColor(0xffffff);
			g.drawString("FW89 Nokia UI", w / 2, 2, Graphics.TOP | Graphics.HCENTER);
		}

		protected void keyPressed(int keyCode) {
			StringBuffer line = new StringBuffer("NokiaMIDlet: key ");
			line.append(keyCode).append(" game ").append(getGameAction(keyCode));
			System.out.println(line.toString());
			switch (keyCode) {
			case FullCanvas.KEY_SOFTKEY2:
				notifyDestroyed();
				break;
			case FullCanvas.KEY_SOFTKEY1:
			default:
				repaint();
				break;
			}
		}
	}
}
