/* SPDX-License-Identifier: MIT */
package com.samsung.util;

import java.io.IOException;
import java.io.InputStream;

import fw89.midp.MidiSound;

/*
 * Samsung's sound clips (doc/java-vendor-api.md): MMF, MP3 or MIDI from a resource or a byte
 * array. MIDI plays through the DSP's synth (doc/java.md "Sound"), whatever type it is given as;
 * MMF and MP3 are silent. The resource must exist, as on the phones.
 */
public class AudioClip {
	public static final int TYPE_MMF = 1;
	public static final int TYPE_MP3 = 2;
	public static final int TYPE_MIDI = 3;

	private MidiSound sound;
	private int loops = 1, level = 100;
	private long pausedMs = -1;

	public AudioClip(int type, String filename) throws IOException {
		check(type);
		if (filename == null)
			throw new NullPointerException();
		InputStream in = getClass().getResourceAsStream(filename.startsWith("/") ?
		        filename : "/" + filename);
		if (in == null)
			throw new IOException("no resource " + filename);
		try {
			take(MidiSound.readAll(in));
		} finally {
			in.close();
		}
	}

	public AudioClip(int type, byte[] audioData, int audioOffset, int audioLength) {
		check(type);
		if (audioData == null)
			throw new NullPointerException();
		if (audioOffset < 0 || audioLength < 0 || audioOffset + audioLength > audioData.length)
			throw new ArrayIndexOutOfBoundsException();
		byte[] d = new byte[audioLength];
		System.arraycopy(audioData, audioOffset, d, 0, audioLength);
		take(d);
	}

	private void take(byte[] data) {
		if (MidiSound.isSmf(data))
			sound = new MidiSound(data, MidiSound.SMF, null);
	}

	private static void check(int type) {
		if (type != TYPE_MMF && type != TYPE_MP3 && type != TYPE_MIDI)
			throw new IllegalArgumentException("type " + type);
	}

	public static boolean isSupported() {
		return true;
	}

	/* LOOP plays (0 as 1); VOLUME 0-5. */
	public void play(int loop, int volume) {
		if (loop < 0 || loop > 255 || volume < 0 || volume > 5)
			throw new IllegalArgumentException();
		loops = loop == 0 ? 1 : loop;
		level = volume * 20;
		pausedMs = -1;
		if (sound != null)
			sound.start(loops, level, 0);
	}

	public void pause() {
		if (sound != null && sound.playing()) {
			pausedMs = sound.position();
			sound.stop();
		}
	}

	public void resume() {
		if (sound != null && pausedMs >= 0)
			sound.start(loops, level, pausedMs);
		pausedMs = -1;
	}

	public void stop() {
		pausedMs = -1;
		if (sound != null)
			sound.stop();
	}
}
