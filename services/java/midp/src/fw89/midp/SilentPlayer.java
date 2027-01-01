/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.util.Vector;

import javax.microedition.lcdui.Display;
import javax.microedition.media.Control;
import javax.microedition.media.MediaException;
import javax.microedition.media.Player;
import javax.microedition.media.PlayerListener;
import javax.microedition.media.control.StopTimeControl;
import javax.microedition.media.control.ToneControl;
import javax.microedition.media.control.VolumeControl;

/*
 * The Player of the content types FW89 doesn't play for Java (doc/java-siemens-api.md): it goes
 * through the states as MMAPI says and plays nothing; started, it reaches its end after the data's
 * length, or a second when that isn't known (unless it loops for ever), and tells its listeners
 * on the event loop's thread. MidiPlayer plays through the hooks below.
 */
public class SilentPlayer implements Player, VolumeControl, ToneControl, StopTimeControl, Runnable {
	private long stopTime = RESET;
	private final String type;
	private int state = UNREALIZED;
	private Runnable silentEnd; /* waits for the end of a start that plays nothing */
	protected int loops = 1;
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
		if (l.endsWith(".mid") || l.endsWith(".midi") || l.endsWith(".kar"))
			return "audio/midi";
		if (l.endsWith(".jts"))
			return "audio/x-tone-seq";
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

	/* Hooks: startSound() returns whether a sound now plays (soundEnded() comes at its end);
	   soundTime() is the media time in ms, soundDuration() the duration or TIME_UNKNOWN. */
	protected boolean startSound() throws MediaException {
		return false;
	}

	protected void stopSound() {
	}

	protected void soundLevel(int level) {
	}

	protected long soundTime() {
		return 0;
	}

	protected long soundSeek(long ms) {
		return 0;
	}

	protected long soundDuration() {
		return TIME_UNKNOWN;
	}

	/* The sound ended (END_OF_MEDIA) or was stopped by another (STOPPED); LOOP posts an
	   END_OF_MEDIA and goes on. */
	protected void soundEnded(String event, long ms, boolean goesOn) {
		if (state != STARTED)
			return;
		if (!goesOn)
			state = PREFETCHED;
		post(event, new Long(ms * 1000));
	}

	public void start() throws MediaException {
		prefetch();
		if (state == STARTED)
			return;
		state = STARTED;
		post(PlayerListener.STARTED, new Long(soundTime() * 1000));
		if (state != STARTED || stopAt(soundTime()))
			return;
		silentEnd = null;
		if (!startSound() && loops != -1) {
			silentEnd = new Runnable() {
				public void run() {
					if (silentEnd == this)
						soundEnded(PlayerListener.END_OF_MEDIA, soundTime(), false);
				}
			};
			after(silentEnd, soundDuration(), loops);
		}
	}

	private static final int SILENT_MS = 1000;

	/* Runs end on the event loop once a silent sound of ms (negative: unknown) has played loops
	   times. Games that repeat their music from the listener would keep the CPU busy with an
	   end that comes at once. */
	public static void after(Runnable end, long ms, int loops) {
		Display d = Display.instance();
		if (d != null)
			d.schedule(end, Native.monotonicMs() + (ms > 0 ? ms * loops : SILENT_MS));
		else
			end.run();
	}

	public synchronized long getStopTime() {
		return stopTime;
	}

	public synchronized void setStopTime(long us) {
		check();
		if (state == STARTED && stopTime != RESET && us != RESET)
			throw new IllegalStateException();
		stopTime = us;
		if (state == STARTED && us != RESET)
			stopAt(soundTime());
	}

	protected synchronized boolean stopAt(long ms) {
		if (state != STARTED || stopTime == RESET || ms * 1000 < stopTime)
			return false;
		stopTime = RESET;
		state = PREFETCHED;
		stopSound();
		post(PlayerListener.STOPPED_AT_TIME, new Long(ms * 1000));
		return true;
	}

	public void stop() throws MediaException {
		check();
		if (state == STARTED) {
			state = PREFETCHED;
			stopSound();
			post(PlayerListener.STOPPED, new Long(soundTime() * 1000));
		}
	}

	public void deallocate() {
		check();
		if (state == STARTED) {
			stopSound();
			post(PlayerListener.STOPPED, new Long(soundTime() * 1000));
		}
		if (state > REALIZED)
			state = REALIZED;
	}

	public void close() {
		if (state == CLOSED)
			return;
		if (state == STARTED)
			stopSound();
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

	public void setTimeBase(javax.microedition.media.TimeBase master) throws MediaException {
		javax.microedition.media.TimeBase clock = getTimeBase();
		if (state == STARTED)
			throw new IllegalStateException();
		if (master != null && master != clock)
			throw new MediaException("unsupported time base");
	}

	public javax.microedition.media.TimeBase getTimeBase() {
		check();
		if (state == UNREALIZED)
			throw new IllegalStateException();
		return javax.microedition.media.Manager.getSystemTimeBase();
	}

	public long setMediaTime(long now) throws MediaException {
		check();
		if (state == UNREALIZED)
			throw new IllegalStateException();
		long ms = soundSeek(now < 0 ? 0 : now / 1000);
		stopAt(ms);
		return ms * 1000;
	}

	public long getMediaTime() {
		check();
		return state == UNREALIZED ? TIME_UNKNOWN : soundTime() * 1000;
	}

	public long getDuration() {
		check();
		long d = soundDuration();
		return d == TIME_UNKNOWN ? d : d * 1000;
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
		return new Control[] {this, this, this};
	}

	public Control getControl(String controlType) {
		check();
		if (controlType == null)
			throw new IllegalArgumentException();
		if (controlType.endsWith("StopTimeControl") || controlType.endsWith("VolumeControl") || controlType.endsWith("ToneControl"))
			return this;
		return null;
	}

	public void setMute(boolean mute) {
		boolean changed = muted != mute;
		muted = mute;
		volumeSet(changed);
	}

	private void volumeSet(boolean changed) {
		soundLevel(effectiveLevel());
		if (changed)
			post(PlayerListener.VOLUME_CHANGED, this);
	}

	/* The level the sound plays at: 0 when muted. */
	protected int effectiveLevel() {
		return muted ? 0 : level;
	}

	public boolean isMuted() {
		return muted;
	}

	public int setLevel(int level) {
		int before = this.level;
		this.level = level < 0 ? 0 : level > 100 ? 100 : level;
		volumeSet(this.level != before);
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
	protected void post(String event, Object data) {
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
