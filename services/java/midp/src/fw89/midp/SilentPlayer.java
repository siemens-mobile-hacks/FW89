/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.util.Vector;

import javax.microedition.lcdui.Display;
import javax.microedition.media.Control;
import javax.microedition.media.MediaException;
import javax.microedition.media.Player;
import javax.microedition.media.PlayerListener;
import javax.microedition.media.control.ToneControl;
import javax.microedition.media.control.VolumeControl;

/*
 * The Player of every content type until FW89 has codecs for Java (doc/java-siemens-api.md): it
 * goes through the states as MMAPI says and plays nothing; started, it reaches its end at once
 * (unless it loops for ever) and tells its listeners on the event loop's thread.
 */
public class SilentPlayer implements Player, VolumeControl, ToneControl, Runnable {
	private final String type;
	private int state = UNREALIZED;
	private int loops = 1;
	private int level = 100;
	private boolean muted;
	private final Vector listeners = new Vector();
	private final Vector pending = new Vector(); /* event, data, event, data ... */

	public SilentPlayer(String type) {
		this.type = type;
	}

	/* The content type of a locator other than the devices: a resource of the suite ("x.mid",
	   "/x.mid", "resource:/x.mid") must exist; a file (file:) is taken as it is. Null for the
	   rest (http:, rtsp:, capture:). */
	public static String locatorType(String locator) {
		String name = locator;
		if (locator.startsWith("resource:"))
			name = locator.substring(9);
		else if (locator.startsWith("file:"))
			name = null;
		else if (locator.indexOf(':') >= 0)
			return null;
		if (name != null) {
			java.io.InputStream in = Midp.resource(name.startsWith("/") ? name : "/" + name);
			if (in == null)
				return null;
			try {
				in.close();
			} catch (java.io.IOException e) {
			}
		}
		String l = locator.toLowerCase();
		if (l.endsWith(".mid") || l.endsWith(".midi"))
			return "audio/midi";
		if (l.endsWith(".wav"))
			return "audio/x-wav";
		if (l.endsWith(".mp3"))
			return "audio/mpeg";
		if (l.endsWith(".amr"))
			return "audio/amr";
		return "audio/x-unknown";
	}

	private void check() {
		if (state == CLOSED)
			throw new IllegalStateException("closed");
	}

	public void realize() throws MediaException {
		check();
		if (state < REALIZED)
			state = REALIZED;
	}

	public void prefetch() throws MediaException {
		realize();
		if (state < PREFETCHED)
			state = PREFETCHED;
	}

	public void start() throws MediaException {
		prefetch();
		if (state == STARTED)
			return;
		state = STARTED;
		post(PlayerListener.STARTED, new Long(0));
		if (loops != -1) {
			state = PREFETCHED;
			post(PlayerListener.END_OF_MEDIA, new Long(0));
		}
	}

	public void stop() throws MediaException {
		check();
		if (state == STARTED) {
			state = PREFETCHED;
			post(PlayerListener.STOPPED, new Long(0));
		}
	}

	public void deallocate() {
		check();
		if (state > REALIZED)
			state = REALIZED;
	}

	public void close() {
		if (state == CLOSED)
			return;
		state = CLOSED;
		post(PlayerListener.CLOSED, null);
	}

	public void setLoopCount(int count) {
		check();
		if (count == 0 || state == STARTED)
			throw count == 0 ? (RuntimeException)new IllegalArgumentException() : new IllegalStateException();
		loops = count;
	}

	public int getState() {
		return state;
	}

	public long setMediaTime(long now) throws MediaException {
		check();
		if (state == UNREALIZED)
			throw new IllegalStateException();
		return 0;
	}

	public long getMediaTime() {
		check();
		return state == UNREALIZED ? TIME_UNKNOWN : 0;
	}

	public long getDuration() {
		check();
		return TIME_UNKNOWN;
	}

	public String getContentType() {
		check();
		return type;
	}

	public void addPlayerListener(PlayerListener l) {
		check();
		if (l != null && !listeners.contains(l))
			listeners.addElement(l);
	}

	public void removePlayerListener(PlayerListener l) {
		check();
		listeners.removeElement(l);
	}

	public Control[] getControls() {
		check();
		return new Control[] {this, this};
	}

	public Control getControl(String controlType) {
		check();
		if (controlType == null)
			throw new IllegalArgumentException();
		if (controlType.endsWith("VolumeControl") || controlType.endsWith("ToneControl"))
			return this;
		return null;
	}

	public void setMute(boolean mute) {
		muted = mute;
	}

	public boolean isMuted() {
		return muted;
	}

	public int setLevel(int level) {
		this.level = level < 0 ? 0 : level > 100 ? 100 : level;
		return this.level;
	}

	public int getLevel() {
		return level;
	}

	public void setSequence(byte[] sequence) {
		if (sequence == null || sequence.length < 2)
			throw new IllegalArgumentException();
	}

	/* Events go to the listeners on the event loop, never inside the call that caused them. */
	private void post(String event, Object data) {
		if (listeners.isEmpty())
			return;
		synchronized (pending) {
			pending.addElement(event);
			pending.addElement(data);
		}
		Display d = Display.instance();
		if (d != null)
			d.callSerially(this);
		else
			run();
	}

	public void run() {
		for (;;) {
			String event;
			Object data;
			synchronized (pending) {
				if (pending.isEmpty())
					return;
				event = (String)pending.elementAt(0);
				data = pending.elementAt(1);
				pending.removeElementAt(0);
				pending.removeElementAt(0);
			}
			for (int i = 0; i < listeners.size(); i++)
				((PlayerListener)listeners.elementAt(i)).playerUpdate(this, event, data);
		}
	}
}
