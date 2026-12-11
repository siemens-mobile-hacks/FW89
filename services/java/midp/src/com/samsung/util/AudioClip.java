/* SPDX-License-Identifier: MIT */
package com.samsung.util;

import java.io.IOException;

/*
 * Samsung's sound clips (doc/java-vendor-api.md): MMF, MP3 or MIDI from a resource or a byte
 * array. FW89 plays them silently; the resource must exist, as on the phones.
 */
public class AudioClip {
	public static final int TYPE_MMF = 1;
	public static final int TYPE_MP3 = 2;
	public static final int TYPE_MIDI = 3;

	public AudioClip(int type, String filename) throws IOException {
		check(type);
		if (filename == null)
			throw new NullPointerException();
		java.io.InputStream in = getClass().getResourceAsStream(filename.startsWith("/") ?
		        filename : "/" + filename);
		if (in == null)
			throw new IOException("no resource " + filename);
		in.close();
	}

	public AudioClip(int type, byte[] audioData, int audioOffset, int audioLength) {
		check(type);
		if (audioData == null)
			throw new NullPointerException();
		if (audioOffset < 0 || audioLength < 0 || audioOffset + audioLength > audioData.length)
			throw new ArrayIndexOutOfBoundsException();
	}

	private static void check(int type) {
		if (type != TYPE_MMF && type != TYPE_MP3 && type != TYPE_MIDI)
			throw new IllegalArgumentException("type " + type);
	}

	public static boolean isSupported() {
		return true;
	}

	public void play(int loop, int volume) {
		if (loop < 0 || loop > 255 || volume < 0 || volume > 5)
			throw new IllegalArgumentException();
	}

	public void pause() {
	}

	public void resume() {
	}

	public void stop() {
	}
}
