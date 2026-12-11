/* SPDX-License-Identifier: MIT */
package com.nokia.mid.sound;

import javax.microedition.lcdui.Display;

/*
 * Nokia UI API 1.1's sounds (doc/java-vendor-api.md): a tone of a frequency and length, or
 * data (the Smart Messaging tone format, or WAV). FW89 plays a tone once through audiod
 * (Native.playTone) and data silently; a started sound is reported stopped at once (one that
 * loops for ever stays playing until stopped), and its listener hears both on the event
 * loop's thread.
 */
public class Sound {
	public static final int FORMAT_TONE = 1;
	public static final int FORMAT_WAV = 5;
	public static final int SOUND_PLAYING = 0;
	public static final int SOUND_STOPPED = 1;
	public static final int SOUND_UNINITIALIZED = 3;

	private int state = SOUND_UNINITIALIZED;
	private int gain = 100;
	private SoundListener listener;

	public Sound(byte[] data, int type) {
		init(data, type);
	}

	private int toneHz, toneMs; /* a tone's (Sound(int, long)); 0 for data */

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
		toneHz = 0;
		state = SOUND_STOPPED;
	}

	public void init(int freq, long duration) {
		if (freq < 0 || duration <= 0)
			throw new IllegalArgumentException();
		stopNow();
		toneHz = freq;
		toneMs = (int)Math.min(duration, 4095);
		state = SOUND_STOPPED;
	}

	private void stopNow() {
		if (state == SOUND_PLAYING) {
			state = SOUND_STOPPED;
			post(SOUND_STOPPED);
		}
	}

	public void play(int loop) {
		if (loop < 0)
			throw new IllegalArgumentException();
		if (state == SOUND_UNINITIALIZED)
			throw new IllegalStateException();
		stopNow();
		state = SOUND_PLAYING;
		post(SOUND_PLAYING);
		if (toneHz > 0 && gain > 0)
			fw89.midp.Native.playTone(com.siemens.mp.game.Sound.note(toneHz), toneMs,
			        Math.max(1, gain * 100 / 255));
		if (loop != 0) {
			state = SOUND_STOPPED;
			post(SOUND_STOPPED);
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
