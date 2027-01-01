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
		long start = Native.monotonicMs();
		for (long end = start + ms; Native.monotonicMs() < end && events[0] < n;) {
			if (d.hasWork())
				d.runWork();
			else
				Thread.sleep(1);
		}
		return Native.monotonicMs() - start;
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

	/* Nokia's tones and silent data: their end comes when it is due, for the play it belongs to. */
	private static void nokia(Display d) throws Exception {
		final int[] stops = {0};
		final boolean[] again = {true};
		com.nokia.mid.sound.SoundListener l = new com.nokia.mid.sound.SoundListener() {
			public void soundStateChanged(com.nokia.mid.sound.Sound s, int event) {
				if (event != com.nokia.mid.sound.Sound.SOUND_STOPPED)
					return;
				stops[0]++;
				if (again[0])
					s.play(1);
			}
		};
		com.nokia.mid.sound.Sound tone = new com.nokia.mid.sound.Sound(440, 100);
		tone.setSoundListener(l);
		int before = Native.tones;
		long began = Native.monotonicMs();
		tone.play(1);
		loop(d, 2000, stops, 3);
		long took = Native.monotonicMs() - began;
		check("chained tones come one after the other", took >= 300 && Native.tones == before + 4, took + " ms, " +
		        (Native.tones - before) + " tones");
		again[0] = false;
		tone.stop();
		loop(d, 5, new int[1], 1);
		stops[0] = 0;
		tone.play(1);
		loop(d, 50, stops, 1);
		tone.play(1);
		loop(d, 5, new int[1], 1);
		int replayed = stops[0];
		loop(d, 70, new int[1], 1);
		check("the end of a replaced tone is not the new one's", replayed == 1 && stops[0] == 1 && tone.getState() ==
		        com.nokia.mid.sound.Sound.SOUND_PLAYING, replayed + " " + stops[0]);
		tone.stop();
		loop(d, 150, new int[1], 1);
		check("a stopped tone ends once", stops[0] == 2, "" + stops[0]);
		tone.play(1);
		tone.stop();
		boolean silenced = Native.lastTone[1] == 1 && Native.lastTone[2] == 1;
		tone.play(1);
		tone.release();
		silenced &= Native.lastTone[1] == 1 && Native.lastTone[2] == 1;
		tone.init(440, 10);
		before = Native.tones;
		tone.play(1);
		loop(d, 40, new int[1], 1);
		tone.stop();
		check("stop() and release() end the tone itself, but none that is over", silenced &&
		        Native.tones == before + 1, silenced + " " + (Native.tones - before));
		com.nokia.mid.sound.Sound data = new com.nokia.mid.sound.Sound(new byte[4],
		        com.nokia.mid.sound.Sound.FORMAT_WAV);
		data.setSoundListener(l);
		stops[0] = 0;
		data.play(1);
		took = loop(d, 2000, stops, 1);
		check("silent data ends after a second", stops[0] == 1 && took >= 900, took + " ms");
	}

	private static void volume(Display d) throws Exception {
		final StringBuffer heard = new StringBuffer();
		javax.microedition.media.Player p = javax.microedition.media.Manager.createPlayer(new ByteArrayInputStream(new byte[4]),
		        "audio/x-wav");
		p.addPlayerListener(new javax.microedition.media.PlayerListener() {
			public void playerUpdate(javax.microedition.media.Player from, String event, Object data) {
				javax.microedition.media.control.VolumeControl v = (javax.microedition.media.control.VolumeControl)data;
				heard.append(event).append(v.getLevel()).append(v.isMuted() ? "m " : " ");
			}
		});
		p.realize();
		javax.microedition.media.control.VolumeControl v =
		        (javax.microedition.media.control.VolumeControl)p.getControl("VolumeControl");
		int[] levels = {100, 30, 30, 250, 100, -5, 0};
		for (int i = 0; i < levels.length; i++) {
			v.setLevel(levels[i]);
			loop(d, 2, new int[1], 1);
		}
		for (int i = 0; i < 4; i++) {
			v.setMute(i < 2);
			loop(d, 2, new int[1], 1);
		}
		check("a changed volume is told, the same one is not", heard.toString().equals("volumeChanged30 " +
		        "volumeChanged100 volumeChanged0 volumeChanged0m volumeChanged0 "), "" + heard);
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

	/* A sound started again while the watcher asks audiod isn't taken over. */
	private static void restarted() throws Exception {
		final int[] events = new int[1];
		final MidiSound s = new MidiSound(new byte[4], MidiSound.SMF, new MidiSound.Listener() {
			public void midiEvent(MidiSound m, int event) {
				events[0]++;
			}
		});
		Native.midiMs = 100000;
		Native.midiState = 1;
		boolean asked;
		try {
			s.start(-1, 100, 0);
			Native.afterStatus = new Runnable() {
				public void run() {
					s.start(-1, 100, 0);
				}
			};
			for (int i = 0; i < 200 && Native.afterStatus != null; i++)
				Thread.sleep(10);
			asked = Native.afterStatus == null;
			Thread.sleep(250);
		} finally {
			Native.midiMs = -2;
			Native.midiState = 0;
			Native.afterStatus = null;
		}
		check("a sound restarted in between plays on", asked && s.playing() && events[0] == 0, asked + " " +
		        s.playing() + " " + events[0]);
		s.stop();
	}

	public static int run() throws Exception {
		Display before = Display.instance();
		Display.install(new Display());
		siemens(Display.instance());
		Display.install(new Display());
		silent(Display.instance());
		Display.install(new Display());
		nokia(Display.instance());
		volume(Display.instance());
		watcher();
		restarted();
		Display.install(before);
		return failures;
	}

	public static void main(String[] args) throws Exception {
		System.exit(run());
	}
}
