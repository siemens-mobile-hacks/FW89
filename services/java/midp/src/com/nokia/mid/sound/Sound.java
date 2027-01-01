/* SPDX-License-Identifier: MIT */
package com.nokia.mid.sound;

import javax.microedition.lcdui.Display;

import fw89.midp.MidiSound;
import fw89.midp.Native;

/*
 * Nokia UI API 1.1's sounds (doc/java-vendor-api.md): a tone of a frequency and length, or
 * data (the Smart Messaging tone format, or WAV). FW89 plays a tone once through audiod
 * (Native.playTone), MIDI data (an SMF, whatever type it is given as) through the DSP's synth
 * (doc/java.md "Sound") and other data silently. A sound is reported stopped at its end, a
 * silent one after a second (one that loops for ever stays playing until stopped). The listener
 * hears the changes on the event loop's thread.
 */
public class Sound implements MidiSound.Listener {
	public static final int FORMAT_TONE = 1;
	public static final int FORMAT_WAV = 5;
	public static final int SOUND_PLAYING = 0;
	public static final int SOUND_STOPPED = 1;
	public static final int SOUND_UNINITIALIZED = 3;

	private int state = SOUND_UNINITIALIZED;
	private int gain = 100;
	private SoundListener listener;
	private MidiSound midi;

	public Sound(byte[] data, int type) {
		init(data, type);
	}

	private int toneHz, toneMs; /* a tone's (Sound(int, long)); 0 for data */

	private final Object lock = new Object(); /* state and plays */
	private int plays; /* counts plays and stops: the end of an earlier play is none of this one */

	public Sound(int freq, long duration) {
		init(freq, duration);
	}

	public static int getConcurrentSoundCount(int type) {
		return 1;
	}

	public static int[] getSupportedFormats() {
		return new int[] {FORMAT_TONE, FORMAT_WAV};
	}

	public void init(byte[] data, int type) {
		if (data == null)
			throw new NullPointerException();
		if (type != FORMAT_TONE && type != FORMAT_WAV)
			throw new IllegalArgumentException("type " + type);
		stopNow();
		toneHz = toneMs = 0;
		midi = MidiSound.isSmf(data) ? new MidiSound(data, MidiSound.SMF, this) : null;
		state = SOUND_STOPPED;
	}

	public void init(int freq, long duration) {
		if (freq < 0 || duration <= 0)
			throw new IllegalArgumentException();
		stopNow();
		midi = null;
		toneHz = freq;
		toneMs = (int)Math.min(duration, 4095);
		state = SOUND_STOPPED;
	}

	private void stopNow() {
		if (midi != null)
			midi.stop();
		int stop;
		synchronized (lock) {
			/* Only another tone ends one of audiod's: this one can't be heard. */
			if (state == SOUND_PLAYING && toneHz > 0)
				Native.playTone(0, 1, 1);
			stop = ++plays;
		}
		ended(stop);
	}

	private void ended(int play) {
		synchronized (lock) {
			if (play != plays || state != SOUND_PLAYING)
				return;
			state = SOUND_STOPPED;
		}
		post(SOUND_STOPPED);
	}

	public void play(int loop) {
		if (loop < 0)
			throw new IllegalArgumentException();
		if (state == SOUND_UNINITIALIZED)
			throw new IllegalStateException();
		stopNow();
		final int play;
		synchronized (lock) {
			state = SOUND_PLAYING;
			play = plays;
		}
		post(SOUND_PLAYING);
		if (midi != null && midi.start(loop == 0 ? -1 : loop, gain * 100 / 255, 0))
			return;
		if (toneHz > 0 && gain > 0)
			Native.playTone(com.siemens.mp.game.Sound.note(toneHz), toneMs,
			        Math.max(1, gain * 100 / 255));
		if (loop != 0) {
			fw89.midp.SilentPlayer.after(new Runnable() {
				public void run() {
					ended(play);
				}
			}, toneMs, 1);
		}
	}

	public void resume() {
		if (state == SOUND_STOPPED)
			play(1);
	}

	public void stop() {
		stopNow();
	}

	public void release() {
		stopNow();
		state = SOUND_UNINITIALIZED;
	}

	public int getState() {
		return state;
	}

	public int getGain() {
		return gain;
	}

	public void setGain(int gain) {
		this.gain = gain < 0 ? 0 : gain > 255 ? 255 : gain;
		if (midi != null)
			midi.level(this.gain * 100 / 255);
	}

	public void midiEvent(MidiSound s, int event) {
		if (event != MidiSound.LOOP && s == midi && !s.playing())
			ended(plays);
	}

	public void setSoundListener(SoundListener listener) {
		this.listener = listener;
	}

	private void post(final int event) {
		final SoundListener l = listener;
		Display d = Display.instance();
		if (l == null || d == null)
			return;
		d.callSerially(new Runnable() {
			public void run() {
				l.soundStateChanged(Sound.this, event);
			}
		});
	}
}
