/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.IOException;
import java.io.InputStream;
import java.util.Vector;

/*
 * One MIDI sound (an SMF or an MMAPI tone sequence) through audiod's synth track (doc/java.md
 * "Sound"). The phone plays one at a time: a start takes the synth from the sound playing, which
 * hears TAKEN. A watcher thread polls audiod while sounds play and tells their listeners of the
 * end, of each loop and of being taken over.
 */
public final class MidiSound {
	public static final int SMF = 0, TONES = 1;
	public static final int END = 0, LOOP = 1, TAKEN = 2;
	private static final int POLL_MS = 100;

	public interface Listener {
		void midiEvent(MidiSound sound, int event);
	}

	interface PositionListener extends Listener {
		void positionChanged(long ms);
	}

	private static final Vector active = new Vector();
	private static Thread watcher;

	private byte[] data;
	private final int kind;
	private final Listener listener;
	private int track, duration = -2;
	private long lastMs;

	public MidiSound(byte[] data, int kind, Listener listener) {
		this.data = data;
		this.kind = kind;
		this.listener = listener;
	}

	/* An SMF's first bytes ("MThd"). */
	public static boolean isSmf(byte[] d) {
		return d != null && d.length >= 14 && d[0] == 'M' && d[1] == 'T' && d[2] == 'h' && d[3] == 'd';
	}

	/* The bytes of a stream to its end. */
	public static byte[] readAll(InputStream in) throws IOException {
		byte[] b = new byte[4096];
		int n = 0;
		for (;;) {
			if (n == b.length) {
				byte[] c = new byte[b.length * 2];
				System.arraycopy(b, 0, c, 0, n);
				b = c;
			}
			int k = in.read(b, n, b.length - n);
			if (k < 0)
				break;
			n += k;
		}
		byte[] out = new byte[n];
		System.arraycopy(b, 0, out, 0, n);
		return out;
	}

	/* A locator's bytes: a resource of the suite ("x.mid", "/x.mid", "resource:/x.mid") or a
	   file (file:///0:/x.mid); null if there is none. */
	public static byte[] load(String locator) {
		InputStream in = null;
		try {
			if (locator.startsWith("file:")) {
				String path = FileConn.hostPath(locator);
				int fd = path == null ? -1 : Native.open(path, Native.READ);
				if (fd < 0)
					return null;
				int len = Native.length(fd);
				byte[] b = new byte[len > 0 ? len : 0];
				int n = len > 0 ? Native.read(fd, b, 0, len) : 0;
				Native.close(fd);
				return n == b.length ? b : null;
			}
			String name = locator.startsWith("resource:") ? locator.substring(9) : locator;
			in = Midp.resource(name.startsWith("/") ? name : "/" + name);
			return in == null ? null : readAll(in);
		} catch (IOException e) {
			return null;
		} finally {
			try {
				if (in != null)
					in.close();
			} catch (IOException e) {
			}
		}
	}

	public void setData(byte[] data) {
		stop();
		this.data = data;
		duration = -2;
	}

	public byte[] data() {
		return data;
	}

	/* The sound's length in ms, -1 if it doesn't play. */
	public int duration() {
		if (duration == -2)
			duration = data == null ? -1 : Native.midiDuration(data, 0, data.length, kind);
		return duration < 0 ? -1 : duration;
	}

	public boolean playable() {
		return duration() >= 0;
	}

	/* Plays LOOPS times (-1 for ever) from FROM_MS at LEVEL 0-100; false if it can't. */
	public boolean start(int loops, int level, long fromMs) {
		if (!playable())
			return false;
		stop();
		int t = Native.midiPlay(data, 0, data.length, kind, loops, level, (int)fromMs);
		if (t < 0)
			return false;
		synchronized (active) {
			track = t;
			lastMs = fromMs;
			active.addElement(this);
			if (watcher == null) {
				watcher = new Thread(new Runnable() {
					public void run() {
						watch();
					}
				});
				watcher.start();
			}
		}
		return true;
	}

	public void stop() {
		int t;
		synchronized (active) {
			t = track;
			track = 0;
			active.removeElement(this);
		}
		if (t > 0)
			Native.midiStop(t);
	}

	public boolean playing() {
		return track > 0;
	}

	/* The position in ms: audiod's while playing, else where it stopped. */
	public long position() {
		int t = track;
		if (t > 0) {
			int[] st = new int[3];
			if (Native.midiStatus(st) == t)
				lastMs = st[1];
		}
		return lastMs;
	}

	public void level(int level) {
		if (track > 0)
			Native.midiLevel(track, level < 0 ? 0 : level > 100 ? 100 : level);
	}

	private static void watch() {
		int[] st = new int[3];
		for (;;) {
			try {
				Thread.sleep(POLL_MS);
			} catch (InterruptedException e) {
			}
			MidiSound[] list;
			int[] tracks;
			synchronized (active) {
				if (active.isEmpty()) {
					watcher = null;
					return;
				}
				list = new MidiSound[active.size()];
				active.copyInto(list);
				tracks = new int[list.length];
				for (int i = 0; i < list.length; i++)
					tracks[i] = list[i].track;
			}
			int cur = Native.midiStatus(st);
			if (cur < 0)
				continue;
			for (int i = 0; i < list.length; i++) {
				MidiSound s = list[i];
				int event = -1;
				synchronized (active) {
					/* Stopped, or started again since: audiod's answer isn't about this track. */
					if (s.track <= 0 || s.track != tracks[i])
						continue;
					/* Paused is an end too: audiod pauses a track whose output failed. */
					if (s.track != cur || st[0] != 1) {
						event = s.track != cur ? TAKEN : END;
						s.lastMs = event == END ? 0 : s.lastMs;
						s.track = 0;
						active.removeElement(s);
					} else {
						if (st[1] + POLL_MS < s.lastMs)
							event = LOOP;
						s.lastMs = st[1];
					}
				}
				/* The one watcher serves every sound: a listener's error is not its end. */
				try {
					if (event >= 0 && s.listener != null)
						s.listener.midiEvent(s, event);
					else if (event < 0 && s.listener instanceof PositionListener)
						((PositionListener)s.listener).positionChanged(st[1]);
				} catch (Throwable t) {
					System.out.println("MIDP: a sound's listener threw " + t);
				}
			}
		}
	}
}
