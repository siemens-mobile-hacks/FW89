/* SPDX-License-Identifier: MIT */
import javax.microedition.io.Connector;
import javax.microedition.io.HttpConnection;
import javax.microedition.midlet.MIDlet;
import javax.microedition.rms.RecordStore;
import javax.microedition.rms.RecordStoreException;

/*
 * Run by test_nano.c: checks the records of earlier runs and adds one. Its output is read there. With
 * "wait" in the manifest it stays open for the state's tests, with "port" it only asks the web server
 * of test_nano.py.
 */
public class NanoStoreMIDlet extends MIDlet {
	private static final String STORE = "game/save";
	private static final int SIZE = 900;

	private static byte[] record(int n) {
		byte[] b = new byte[SIZE];
		for (int i = 0; i < SIZE; i++)
			b[i] = (byte) (n * 31 + i);
		return b;
	}

	private static boolean whole(RecordStore rs) throws RecordStoreException {
		for (int n = 1; n <= rs.getNumRecords(); n++) {
			byte[] got = rs.getRecord(n), want = record(n);
			if (got == null || got.length != SIZE)
				return false;
			for (int i = 0; i < SIZE; i++)
				if (got[i] != want[i])
					return false;
		}
		return true;
	}

	private static void ask(String port, int length) {
		StringBuffer url = new StringBuffer("http://127.0.0.1:");
		url.append(port).append("/score?");
		for (int i = 0; i < length; i++)
			url.append((char) ('a' + i % 26));
		StringBuffer line = new StringBuffer("Http: ");
		try {
			HttpConnection c = (HttpConnection) Connector.open(url.toString());
			line.append(c.getResponseCode()).append(" query ").append(c.getQuery().length());
			c.close();
		} catch (Exception e) {
			line.append("refused ").append(length);
		}
		System.out.println(line.toString());
	}

	public void startApp() {
		String port = getAppProperty("port");
		if (port != null) {
			ask(port, 20);
			ask(port, 1500);
			ask(port, 3000);
			notifyDestroyed();
			return;
		}
		String[] names = RecordStore.listRecordStores();
		StringBuffer line = new StringBuffer("Store: listed ");
		line.append(names == null ? 0 : names.length);
		System.out.println(line.toString());
		if ("yes".equals(getAppProperty("delete"))) {
			try {
				RecordStore.deleteRecordStore(STORE);
			} catch (RecordStoreException e) {
			}
		}
		try {
			RecordStore rs = RecordStore.openRecordStore(STORE, true);
			line = new StringBuffer("Store: had ");
			line.append(rs.getNumRecords()).append(whole(rs) ? " whole" : " damaged");
			System.out.println(line.toString());
			byte[] b = record(rs.getNumRecords() + 1);
			try {
				rs.addRecord(b, 0, b.length);
				System.out.println("Store: added");
			} catch (RecordStoreException e) {
				System.out.println("Store: refused");
			}
			rs.closeRecordStore();
			System.out.println("Store: closed");
		} catch (RecordStoreException e) {
			System.out.println("Store: not opened");
		}
		if (!"yes".equals(getAppProperty("wait")))
			notifyDestroyed();
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
	}
}
