/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

import fw89.midp.Native;

/*
 * A composed melody, played on a thread of its own through Native.playTone (which does nothing
 * until FW89 has tones for Java; the timing is kept, doc/java-siemens-api.md). TONE_C0 is MIDI
 * note 48: TONE_A2 is the A of 440 Hz.
 */
public class Melody implements Runnable {
	private static final Object LOCK = new Object();
	private static Melody playing;
	private final int[] notes;
	private final int bpm;
	private volatile boolean stopped;

	Melody(int[] notes, int bpm) {
		this.notes = notes;
		this.bpm = bpm;
	}

	public void play() {
		stop();
		synchronized (LOCK) {
			stopped = false;
			playing = this;
		}
		new Thread(this).start();
	}

	public static void stop() {
		synchronized (LOCK) {
			if (playing != null)
				playing.stopped = true;
			playing = null;
		}
	}

	/* The length's ms: a quarter note is one beat. */
	static int ms(int length, int bpm) {
		boolean dotted = length >= MelodyComposer.TONELENGTH_DOTTED_1_1;
		int shift = dotted ? length - MelodyComposer.TONELENGTH_DOTTED_1_1 : length;
		int ms = 4 * 60000 / bpm >> shift;
		return dotted ? ms * 3 / 2 : ms;
	}

	public void run() {
		int mark = 0, left = -1, i = 0;
		boolean sounded = false; /* a jump back over no note would never end */
		while (!stopped && i + 1 < notes.length) {
			int note = notes[i], arg = notes[i + 1];
			i += 2;
			if (note <= MelodyComposer.NO_TONE) {
				int t = ms(arg, bpm);
				sounded = true;
				if (note < MelodyComposer.TONE_PAUSE)
					Native.playTone(48 + note, t, 100);
				try {
					Thread.sleep(t);
				} catch (InterruptedException e) {
					return;
				}
				continue;
			}
			if (note != MelodyComposer.TONE_MARK && note != MelodyComposer.TONE_STOP) {
				if (!sounded)
					return;
				sounded = false;
			}
			switch (note) {
				case MelodyComposer.TONE_STOP:
					return;
				case MelodyComposer.TONE_MARK:
					mark = i;
					break;
				case MelodyComposer.TONE_REPEV:
					i = 0;
					break;
				case MelodyComposer.TONE_REPEV_MARK:
					i = mark;
					break;
				default: {
					/* REPEAT/REPON n times from the start or the mark; REPEAT then ends. */
					boolean fromMark = note >= MelodyComposer.TONE_REPEAT_MARK;
					boolean goOn = note == MelodyComposer.TONE_REPON || note == MelodyComposer.TONE_REPON_MARK;
					if (left < 0)
						left = arg;
					if (left-- > 0) {
						i = fromMark ? mark : 0;
					} else {
						left = -1;
						if (!goOn)
							return;
					}
				}
			}
		}
	}
}
