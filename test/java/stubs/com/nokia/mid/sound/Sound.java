/* SPDX-License-Identifier: MIT */
package com.nokia.mid.sound;

public class Sound {
	public static final int FORMAT_TONE = 1;
	public static final int FORMAT_WAV = 5;
	public static final int SOUND_PLAYING = 0;
	public static final int SOUND_STOPPED = 1;
	public Sound(int freq, long duration) {}
	public Sound(byte[] data, int type) {}
	public void play(int loop) {}
	public void stop() {}
	public int getState() { return 0; }
	public void setSoundListener(SoundListener listener) {}
}
