/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.ByteArrayInputStream;

import javax.microedition.lcdui.Display;

import com.siemens.mp.media.Manager;
import com.siemens.mp.media.Player;
import com.siemens.mp.media.PlayerListener;

/* The players' events against the event loop. Prints "ok" and "FAIL" lines as MidpTest does. */
public final class MediaTest {
	private static int failures;

	private static void check(String name, boolean ok, String detail) {
		System.out.println((ok ? "ok " : "FAIL ") + name + (ok ? "" : ": " + detail));
		if (!ok)
			failures++;
	}

	/* The event loop for ms, or until n events came; the ms it took. */
	private static long loop(Display d, long ms, int[] events, int n) throws InterruptedException {
		long start = System.currentTimeMillis();
		for (long end = start + ms; System.currentTimeMillis() < end && events[0] < n;) {
			if (d.hasWork())
				d.runWork();
			else
				Thread.sleep(1);
		}
		return System.currentTimeMillis() - start;
	}

	private static Player player(final int[] ends, final Thread[] on, final boolean again) throws Exception {
		Player p = Manager.createPlayer(new ByteArrayInputStream(new byte[4]), "audio/x-wav");
		PlayerListener l = new PlayerListener() {
			public void playerUpdate(Player pl, String event, Object data) {
				on[0] = Thread.currentThread();
				if (!event.equals(END_OF_MEDIA))
					return;
				ends[0]++;
				if (again) {
					try {
						pl.start();
					} catch (Exception e) {
					}
				}
			}
		};
		p.addPlayerListener(l);
		p.addPlayerListener(l);
		return p;
	}

	private static void siemens(Display d) throws Exception {
		int[] ends = new int[1];
		Thread[] on = new Thread[1];
		Player p = player(ends, on, true);
		String thrown = null;
		try {
			p.start();
		} catch (Throwable t) {
			thrown = t.toString();
		}
		check("a Siemens player calls no listener inside start()", thrown == null && on[0] == null &&
		        ends[0] == 0, thrown + " " + ends[0]);
		if (thrown != null)
			return;
		long ms = loop(d, 2500, ends, 2);
		check("one that starts itself again rests between its ends", ends[0] == 2 && ms > 1000,
		        ends[0] + " ends in " + ms);
		boolean refused = false;
		try {
			p.setLoopCount(2);
		} catch (IllegalStateException e) {
			refused = true;
		}
		check("no loop count while it plays", refused, "");
		p.close();
	}

	private static void silent(Display d) throws Exception {
		final int[] ends = new int[1];
		final SilentPlayer p = new SilentPlayer("audio/x-wav");
		p.addPlayerListener(new javax.microedition.media.PlayerListener() {
			public void playerUpdate(javax.microedition.media.Player pl, String event, Object data) {
				if (event.equals(END_OF_MEDIA)) {
					ends[0]++;
					try {
						pl.start();
					} catch (javax.microedition.media.MediaException e) {
					}
				}
			}
		});
		p.start();
		long ms = loop(d, 2500, ends, 2);
		check("a silent player ends after a while", ends[0] == 2 && ms > 1000, ends[0] + " ends in " + ms);
		p.stop();
		loop(d, 1200, ends, 3);
		check("a stopped one does not end", ends[0] == 2, "" + ends[0]);
	}

	/* A listener that throws must not take the ends of the other sounds with it. */
	private static void watcher() throws Exception {
		final int[] ends = new int[1];
		Native.midiMs = 10;
		try {
			new MidiSound(new byte[4], MidiSound.SMF, new MidiSound.Listener() {
				public void midiEvent(MidiSound s, int event) {
					throw new IllegalStateException("on purpose");
				}
			}).start(1, 100, 0);
			Thread.sleep(300);
			new MidiSound(new byte[4], MidiSound.SMF, new MidiSound.Listener() {
				public void midiEvent(MidiSound s, int event) {
					ends[0]++;
				}
			}).start(1, 100, 0);
			for (int i = 0; i < 100 && ends[0] == 0; i++)
				Thread.sleep(10);
		} finally {
			Native.midiMs = -2;
		}
		check("the watcher outlives a throwing listener", ends[0] == 1, "" + ends[0]);
	}

	public static int run() throws Exception {
		Display before = Display.instance();
		Display.install(new Display());
		siemens(Display.instance());
		Display.install(new Display());
		silent(Display.instance());
		watcher();
		Display.install(before);
		return failures;
	}

	public static void main(String[] args) throws Exception {
		System.exit(run());
	}
}
