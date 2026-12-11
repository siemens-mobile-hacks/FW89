/* SPDX-License-Identifier: MIT */
/*
 * Sound through the DSP's synth (doc/java.md "Sound"): MIDI files the MIDlet makes itself, played
 * through MMAPI (a stream, a resource locator, a tone sequence, a loop count, the volume, stop()
 * and a player taken over by another), Siemens' Melody, Samsung's AudioClip and Nokia's Sound.
 * Each step prints "MidiMIDlet: STEP EVENT ..." as it happens, then "MidiMIDlet: done", and the
 * MIDlet ends. Built by tools/java/build_midlets.py into test/java/midi.jar, with tune.mid.
 */
import java.io.ByteArrayInputStream;
import java.util.Vector;

import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.media.Manager;
import javax.microedition.media.Player;
import javax.microedition.media.PlayerListener;
import javax.microedition.media.control.ToneControl;
import javax.microedition.media.control.VolumeControl;
import javax.microedition.midlet.MIDlet;

import com.nokia.mid.sound.Sound;
import com.nokia.mid.sound.SoundListener;
import com.samsung.util.AudioClip;
import com.siemens.mp.game.Melody;
import com.siemens.mp.game.MelodyComposer;

public class MidiMIDlet extends MIDlet implements Runnable {
	private final Vector events = new Vector();
	private boolean begun;

	public void startApp() {
		Display.getDisplay(this).setCurrent(new Canvas() {
			protected void paint(Graphics g) {
				g.setColor(0);
				g.fillRect(0, 0, getWidth(), getHeight());
			}
		});
		if (!begun) {
			begun = true;
			new Thread(this).start();
		}
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
	}

	private static void say(String step, String what) {
		StringBuffer line = new StringBuffer("MidiMIDlet: ");
		line.append(step).append(' ').append(what);
		System.out.println(line.toString());
	}

	private static void say(String step, String what, long n) {
		say(step, new StringBuffer(what).append(' ').append(n).toString());
	}

	/* A format-0 SMF at 120 bpm: KEYS one beat each, on program PROGRAM. */
	static byte[] smf(int program, int[] keys) {
		int n = keys.length;
		int len = 7 + 3 + n * 9 + 4;
		byte[] b = new byte[22 + len];
		int i = 0;
		byte[] head = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, (byte)0xE0, 'M', 'T', 'r', 'k'};
		System.arraycopy(head, 0, b, 0, head.length);
		i = head.length;
		b[i++] = (byte)(len >> 24);
		b[i++] = (byte)(len >> 16);
		b[i++] = (byte)(len >> 8);
		b[i++] = (byte)len;
		byte[] tempo = {0, (byte)0xFF, 0x51, 3, 0x07, (byte)0xA1, 0x20};
		System.arraycopy(tempo, 0, b, i, tempo.length);
		i += tempo.length;
		b[i++] = 0;
		b[i++] = (byte)0xC0;
		b[i++] = (byte)program;
		for (int k = 0; k < n; k++) {
			b[i++] = 0;
			b[i++] = (byte)0x90;
			b[i++] = (byte)keys[k];
			b[i++] = 100;
			b[i++] = (byte)0x83; /* 480 ticks */
			b[i++] = 0x60;
			b[i++] = (byte)0x80;
			b[i++] = (byte)keys[k];
			b[i++] = 0;
		}
		b[i++] = 0;
		b[i++] = (byte)0xFF;
		b[i++] = 0x2F;
		b[i++] = 0;
		return b;
	}

	private final PlayerListener listener = new PlayerListener() {
		public void playerUpdate(Player p, String event, Object data) {
			synchronized (events) {
				events.addElement(event);
				events.notifyAll();
			}
		}
	};

	/* Waits up to MS for EVENT (the events before it are dropped); prints it with STEP. */
	private boolean await(String step, String event, long ms) {
		long end = System.currentTimeMillis() + ms;
		synchronized (events) {
			for (;;) {
				while (!events.isEmpty()) {
					String e = (String)events.elementAt(0);
					events.removeElementAt(0);
					if (e.equals(event)) {
						say(step, event);
						return true;
					}
				}
				long left = end - System.currentTimeMillis();
				if (left <= 0) {
					say(step, new StringBuffer("timeout ").append(event).toString());
					return false;
				}
				try {
					events.wait(left);
				} catch (InterruptedException e) {
					return false;
				}
			}
		}
	}

	private static void sleep(long ms) {
		try {
			Thread.sleep(ms);
		} catch (InterruptedException e) {
		}
	}

	private Player player(byte[] data) throws Exception {
		Player p = Manager.createPlayer(new ByteArrayInputStream(data), "audio/midi");
		p.addPlayerListener(listener);
		p.realize();
		return p;
	}

	public void run() {
		try {
			steps();
		} catch (Throwable t) {
			say("error", t.toString());
		}
		say("done", "");
		notifyDestroyed();
	}

	private void steps() throws Exception {
		byte[] four = smf(0, new int[] {60, 64, 67, 72}); /* 2 s */
		byte[] long16 = smf(0, new int[] {60, 62, 64, 65, 67, 69, 71, 72, 72, 71, 69, 67, 65, 64, 62, 60});

		Player p = player(four);
		say("stream", "duration", p.getDuration() / 1000);
		p.setLoopCount(2);
		VolumeControl vc = (VolumeControl)p.getControl("VolumeControl");
		vc.setLevel(80);
		p.start();
		await("stream", PlayerListener.STARTED, 3000);
		await("stream", PlayerListener.END_OF_MEDIA, 4000);
		await("stream", PlayerListener.END_OF_MEDIA, 4000);
		p.close();

		p = Manager.createPlayer("/tune.mid");
		p.addPlayerListener(listener);
		p.start();
		await("locator", PlayerListener.STARTED, 3000);
		await("locator", PlayerListener.END_OF_MEDIA, 6000);
		p.close();

		p = Manager.createPlayer(Manager.TONE_DEVICE_LOCATOR);
		p.addPlayerListener(listener);
		p.realize();
		ToneControl tc = (ToneControl)p.getControl("ToneControl");
		tc.setSequence(new byte[] {ToneControl.VERSION, 1, ToneControl.TEMPO, 30, 69, 16, 72, 16,
		        ToneControl.SILENCE, 8, 76, 16});
		p.start();
		await("tone", PlayerListener.STARTED, 3000);
		await("tone", PlayerListener.END_OF_MEDIA, 5000);
		p.close();

		p = player(long16);
		p.start();
		await("stop", PlayerListener.STARTED, 3000);
		sleep(1000);
		p.stop();
		await("stop", PlayerListener.STOPPED, 3000);
		long t = p.getMediaTime() / 1000;
		if (t > 500 && t < 3000)
			say("stop", "time ok");
		else
			say("stop", "time", t);
		p.close();

		Player a = player(long16), b = player(four);
		a.start();
		await("taken", PlayerListener.STARTED, 3000);
		sleep(500);
		b.start();
		await("taken", PlayerListener.STOPPED, 3000);
		await("taken", PlayerListener.END_OF_MEDIA, 5000);
		a.close();
		b.close();

		MelodyComposer mc = new MelodyComposer();
		mc.setBPM(120);
		mc.appendNote(MelodyComposer.TONE_C2, MelodyComposer.TONELENGTH_1_4);
		mc.appendNote(MelodyComposer.TONE_E2, MelodyComposer.TONELENGTH_1_4);
		mc.appendNote(MelodyComposer.TONE_G2, MelodyComposer.TONELENGTH_1_8);
		mc.appendNote(MelodyComposer.TONE_PAUSE, MelodyComposer.TONELENGTH_1_8);
		mc.appendNote(MelodyComposer.TONE_A2, MelodyComposer.TONELENGTH_1_4);
		Melody m = mc.getMelody();
		m.play();
		say("melody", "played");
		sleep(1500);
		Melody.stop();

		AudioClip clip = new AudioClip(AudioClip.TYPE_MIDI, four, 0, four.length);
		clip.play(1, 5);
		say("audioclip", "played");
		sleep(1000);
		clip.stop();

		Sound s = new Sound(four, Sound.FORMAT_WAV);
		s.setSoundListener(new SoundListener() {
			public void soundStateChanged(Sound sound, int event) {
				synchronized (events) {
					events.addElement(event == Sound.SOUND_PLAYING ? "playing" : "stopped");
					events.notifyAll();
				}
			}
		});
		s.play(1);
		await("nokia", "playing", 3000);
		await("nokia", "stopped", 5000);
	}
}
