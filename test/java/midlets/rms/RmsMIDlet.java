/* SPDX-License-Identifier: MIT */
/*
 * Record storage that survives a restart: every start adds a record "started <n> at <ms>" to
 * the store "runs" and the screen shows how many there are (doc/java.md). "Clear" deletes
 * the store. Built into test/java/rms.jar.
 */
import javax.microedition.lcdui.Command;
import javax.microedition.lcdui.CommandListener;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Form;
import javax.microedition.lcdui.StringItem;
import javax.microedition.midlet.MIDlet;
import javax.microedition.midlet.MIDletStateChangeException;
import javax.microedition.rms.RecordStore;
import javax.microedition.rms.RecordStoreException;

public class RmsMIDlet extends MIDlet implements CommandListener {
	private static final String STORE = "runs";
	private final Command clear = new Command("Clear", Command.ITEM, 1);
	private final Command exit = new Command("Exit", Command.EXIT, 2);
	private Form form;
	private StringItem count;
	private StringItem first;
	private StringItem last;

	private static String record(int n) {
		StringBuffer b = new StringBuffer();
		b.append("started ").append(n).append(" at ").append(System.currentTimeMillis());
		return b.toString();
	}

	private static String text(byte[] data) {
		char[] chars = new char[data.length];
		for (int i = 0; i < data.length; i++) {
			chars[i] = (char) (data[i] & 0xff);
		}
		return new String(chars);
	}

	private void refresh() {
		try {
			RecordStore rs = RecordStore.openRecordStore(STORE, true);
			int n = rs.getNumRecords();
			StringBuffer line = new StringBuffer();
			line.append(n).append(n == 1 ? " start" : " starts");
			count.setText(line.toString());
			if (n > 0) {
				first.setText(text(rs.getRecord(1)));
				last.setText(text(rs.getRecord(n)));
			} else {
				first.setText("-");
				last.setText("-");
			}
			rs.closeRecordStore();
		} catch (RecordStoreException e) {
			StringBuffer text = new StringBuffer("record store error: ");
			count.setText(text.append(e.getMessage()).toString());
		}
	}

	public void startApp() {
		try {
			RecordStore rs = RecordStore.openRecordStore(STORE, true);
			byte[] data = record(rs.getNumRecords() + 1).getBytes();
			rs.addRecord(data, 0, data.length);
			rs.closeRecordStore();
		} catch (RecordStoreException e) {
		}
		if (form == null) {
			form = new Form("FW89 RMS");
			count = new StringItem("Store \"" + STORE + "\"", "");
			first = new StringItem("First", "");
			last = new StringItem("Last", "");
			form.append(count);
			form.append(first);
			form.append(last);
			form.addCommand(clear);
			form.addCommand(exit);
			form.setCommandListener(this);
		}
		refresh();
		Display.getDisplay(this).setCurrent(form);
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) throws MIDletStateChangeException {
	}

	public void commandAction(Command c, Displayable d) {
		if (c == exit) {
			notifyDestroyed();
		} else if (c == clear) {
			try {
				RecordStore.deleteRecordStore(STORE);
			} catch (RecordStoreException e) {
			}
			refresh();
		}
	}
}
