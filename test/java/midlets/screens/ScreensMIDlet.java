/* SPDX-License-Identifier: MIT */
/*
 * What a Form and an IMPLICIT List look like when they open (test/emu/java_test.py): a red picture
 * above more text than the screen holds and a field below it, which has the focus; five seconds
 * later a menu of blank rows. Built into test/java/screens.jar.
 */
import java.util.Timer;
import java.util.TimerTask;

import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Form;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.lcdui.List;
import javax.microedition.lcdui.TextField;
import javax.microedition.midlet.MIDlet;

public class ScreensMIDlet extends MIDlet {
	public void startApp() {
		Image red = Image.createImage(40, 20);
		Graphics g = red.getGraphics();
		g.setColor(0xff0000);
		g.fillRect(0, 0, 40, 20);
		Form form = new Form("Form");
		form.append(red);
		for (int i = 0; i < 30; i++)
			form.append("line of a long text\n");
		form.append(new TextField("Name", "", 16, TextField.ANY));
		Display.getDisplay(this).setCurrent(form);
		System.out.println("ScreensMIDlet: form");
		new Timer().schedule(new TimerTask() {
			public void run() {
				List list = new List("List", List.IMPLICIT);
				for (int i = 0; i < 30; i++)
					list.append(" ", null);
				Display.getDisplay(ScreensMIDlet.this).setCurrent(list);
				System.out.println("ScreensMIDlet: list");
			}
		}, 5000);
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
	}
}
