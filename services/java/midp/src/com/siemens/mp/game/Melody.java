/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

import fw89.midp.MidiSound;

/*
 * A composed melody, played through the DSP's synth as an MMAPI tone sequence (doc/java.md
 * "Sound"). Repeats are unrolled; a melody that repeats for ever from its start loops. TONE_C0 is
 * MIDI note 48: TONE_A2 is the A of 440 Hz.
 */
public class Melody {
	private static final Object LOCK = new Object();
	private static Melody playing;
	/* Unrolled notes past this many end the melody. */
	private static final int MAX_NOTES = 2000;
	/* Tone sequence bytes (MMAPI ToneControl). */
	private static final int VERSION = -2, TEMPO = -3, RESOLUTION = -4, SILENCE = -1;
	private static final int UNITS = 64; /* a whole note */
	private final int[] notes;
	private final int bpm;
	private MidiSound sound;
	private boolean forever;

	Melody(int[] notes, int bpm) {
		this.notes = notes;
		this.bpm = bpm;
	}

	public void play() {
		stop();
		synchronized (LOCK) {
			if (sound == null)
				sound = new MidiSound(sequence(), MidiSound.TONES, null);
			playing = this;
		}
		sound.start(forever ? -1 : 1, 100, 0);
	}

	public static void stop() {
		Melody m;
		synchronized (LOCK) {
			m = playing;
			playing = null;
		}
		if (m != null && m.sound != null)
			m.sound.stop();
	}

	/* A length's units of a whole note (64); dotted lengths are half again. */
	static int units(int length) {
		boolean dotted = length >= MelodyComposer.TONELENGTH_DOTTED_1_1;
		int u = UNITS >> (dotted ? length - MelodyComposer.TONELENGTH_DOTTED_1_1 : length);
		u = dotted ? u * 3 / 2 : u;
		return u < 1 ? 1 : u;
	}

	/* The melody as a tone sequence, its repeats unrolled. */
	byte[] sequence() {
		byte[] out = new byte[6 + 2 * MAX_NOTES];
		int n = 0;
		int tempo = bpm / 4;
		out[n++] = (byte)VERSION;
		out[n++] = 1;
		out[n++] = (byte)TEMPO;
		out[n++] = (byte)(tempo < 5 ? 5 : tempo > 127 ? 127 : tempo);
		out[n++] = (byte)RESOLUTION;
		out[n++] = (byte)UNITS;
		int mark = 0, left = -1, i = 0, count = 0;
		boolean sounded = false; /* a jump back over no note would never end */
		while (i + 1 < notes.length && count < MAX_NOTES) {
			int note = notes[i], arg = notes[i + 1];
			i += 2;
			if (note <= MelodyComposer.NO_TONE) {
				sounded = true;
				out[n++] = (byte)(note < MelodyComposer.TONE_PAUSE ? 48 + note : SILENCE);
				out[n++] = (byte)units(arg);
				count++;
				continue;
			}
			if (note != MelodyComposer.TONE_MARK && note != MelodyComposer.TONE_STOP) {
				if (!sounded)
					break;
				sounded = false;
			}
			if (note == MelodyComposer.TONE_STOP)
				break;
			if (note == MelodyComposer.TONE_MARK) {
				mark = i;
			} else if (note == MelodyComposer.TONE_REPEV && mark == 0) {
				forever = true;
				break;
			} else if (note == MelodyComposer.TONE_REPEV) {
				i = 0;
			} else if (note == MelodyComposer.TONE_REPEV_MARK) {
				i = mark;
			} else {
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
						break;
				}
			}
		}
		byte[] seq = new byte[n];
		System.arraycopy(out, 0, seq, 0, n);
		return seq;
	}
}
