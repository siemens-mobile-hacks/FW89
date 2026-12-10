/* SPDX-License-Identifier: MIT */
/*
 * A Form with items and a TextBox: "Edit" opens the TextBox, "Back" from it shows the text
 * on the Form (doc/java.md). Built into test/java/forms.jar.
 */
import javax.microedition.lcdui.Command;
import javax.microedition.lcdui.CommandListener;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Form;
import javax.microedition.lcdui.Gauge;
import javax.microedition.lcdui.StringItem;
import javax.microedition.lcdui.TextBox;
import javax.microedition.lcdui.TextField;
import javax.microedition.midlet.MIDlet;
import javax.microedition.midlet.MIDletStateChangeException;

public class FormMIDlet extends MIDlet implements CommandListener {
	private final Command edit = new Command("Edit", Command.OK, 1);
	private final Command back = new Command("Back", Command.BACK, 1);
	private final Command exit = new Command("Exit", Command.EXIT, 2);
	private Form form;
	private TextBox box;
	private StringItem echo;
	private Gauge gauge;
	private int edits;

	public void startApp() {
		if (form == null) {
			form = new Form("FW89 forms");
			form.append(new StringItem("Profile", "MIDP 2.0 / CLDC 1.1"));
			echo = new StringItem("Text", "Hello");
			form.append(echo);
			form.append(new TextField("Name", "World", 16, TextField.ANY));
			gauge = new Gauge("Edits", true, 10, 0);
			form.append(gauge);
			form.addCommand(edit);
			form.addCommand(exit);
			form.setCommandListener(this);
			box = new TextBox("Edit the text", "Hello", 64, TextField.ANY);
			box.addCommand(back);
			box.setCommandListener(this);
		}
		Display.getDisplay(this).setCurrent(form);
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) throws MIDletStateChangeException {
	}

	public void commandAction(Command c, Displayable d) {
		if (c == exit) {
			notifyDestroyed();
		} else if (c == edit) {
			Display.getDisplay(this).setCurrent(box);
		} else if (c == back) {
			StringBuffer text = new StringBuffer();
			text.append(box.getString()).append(" (").append(++edits).append(")");
			echo.setText(text.toString());
			gauge.setValue(edits % 10);
			Display.getDisplay(this).setCurrent(form);
		}
	}
}
