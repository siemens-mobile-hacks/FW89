/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

import fw89.midp.Native;

/* The Siemens API's tone (Hz, ms), as the nearest MIDI note of Native.playTone. */
public class Sound {
	public static void playTone(int tone_freq, int tone_time) {
		if (tone_freq <= 0 || tone_time <= 0)
			return;
		Native.playTone(note(tone_freq), tone_time, 100);
	}

	/* The MIDI note nearest to freq Hz (A4 = 69 = 440 Hz); Nokia's Sound uses it too. */
	public static int note(int freq) {
		double f = 440.0;
		int n = 69;
		double step = 1.0594630943592953; /* 2^(1/12) */
		while (n < 127 && freq > f * 1.0293022366434921) { /* half a semitone above */
			f *= step;
			n++;
		}
		while (n > 0 && freq < f / 1.0293022366434921) {
			f /= step;
			n--;
		}
		return n;
	}
}
