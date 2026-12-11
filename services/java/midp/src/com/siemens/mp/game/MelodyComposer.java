/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

/* The Siemens API's melody: notes and lengths (or a special constant and its count) in pairs. */
public class MelodyComposer {
	public static final int TONE_C0 = 0, TONE_CIS0 = 1, TONE_D0 = 2, TONE_DIS0 = 3, TONE_E0 = 4,
	        TONE_F0 = 5, TONE_FIS0 = 6, TONE_G0 = 7, TONE_GIS0 = 8, TONE_A0 = 9, TONE_AIS0 = 10,
	        TONE_H0 = 11;
	public static final int TONE_C1 = 12, TONE_CIS1 = 13, TONE_D1 = 14, TONE_DIS1 = 15,
	        TONE_E1 = 16, TONE_F1 = 17, TONE_FIS1 = 18, TONE_G1 = 19, TONE_GIS1 = 20, TONE_A1 = 21,
	        TONE_AIS1 = 22, TONE_H1 = 23;
	public static final int TONE_C2 = 24, TONE_CIS2 = 25, TONE_D2 = 26, TONE_DIS2 = 27,
	        TONE_E2 = 28, TONE_F2 = 29, TONE_FIS2 = 30, TONE_G2 = 31, TONE_GIS2 = 32, TONE_A2 = 33,
	        TONE_AIS2 = 34, TONE_H2 = 35;
	public static final int TONE_C3 = 36, TONE_CIS3 = 37, TONE_D3 = 38, TONE_DIS3 = 39,
	        TONE_E3 = 40, TONE_F3 = 41, TONE_FIS3 = 42, TONE_G3 = 43, TONE_GIS3 = 44, TONE_A3 = 45,
	        TONE_AIS3 = 46, TONE_H3 = 47;
	public static final int TONE_C4 = 48, TONE_CIS4 = 49, TONE_D4 = 50, TONE_DIS4 = 51,
	        TONE_E4 = 52, TONE_F4 = 53, TONE_FIS4 = 54, TONE_G4 = 55, TONE_GIS4 = 56, TONE_A4 = 57;
	public static final int TONE_PAUSE = 58, NO_TONE = 59, TONE_STOP = 60, TONE_REPEAT = 61,
	        TONE_REPEV = 62, TONE_REPON = 63, TONE_MARK = 64, TONE_REPEAT_MARK = 65,
	        TONE_REPEV_MARK = 66, TONE_REPON_MARK = 67;
	public static final int TONELENGTH_1_1 = 0, TONELENGTH_1_2 = 1, TONELENGTH_1_4 = 2,
	        TONELENGTH_1_8 = 3, TONELENGTH_1_16 = 4, TONELENGTH_1_32 = 5, TONELENGTH_1_64 = 6,
	        TONELENGTH_DOTTED_1_1 = 7, TONELENGTH_DOTTED_1_2 = 8, TONELENGTH_DOTTED_1_4 = 9,
	        TONELENGTH_DOTTED_1_8 = 10, TONELENGTH_DOTTED_1_16 = 11, TONELENGTH_DOTTED_1_32 = 12,
	        TONELENGTH_DOTTED_1_64 = 13;
	public static final int BPM = 60;

	private static final int MAX = 512;
	private int[] notes = new int[2 * 16];
	private int count; /* pairs */
	private int bpm = BPM;

	public MelodyComposer() {
	}

	public MelodyComposer(int[] notes, int bpm) throws Exception {
		setBPM(bpm);
		for (int i = 0; i + 1 < notes.length; i += 2)
			appendNote(notes[i], notes[i + 1]);
	}

	public void setBPM(int bpm) {
		if (bpm <= 0)
			throw new IllegalArgumentException();
		this.bpm = bpm;
	}

	public void appendNote(int note, int length) throws Exception {
		if (note < TONE_C0 || note > TONE_REPON_MARK)
			throw new IllegalArgumentException("note " + note);
		if (note <= NO_TONE && (length < TONELENGTH_1_1 || length > TONELENGTH_DOTTED_1_64))
			throw new IllegalArgumentException("length " + length);
		if (count >= MAX)
			throw new Exception("melody full");
		if (2 * count + 2 > notes.length) {
			int[] n = new int[notes.length * 2];
			System.arraycopy(notes, 0, n, 0, 2 * count);
			notes = n;
		}
		notes[2 * count] = note;
		notes[2 * count + 1] = length;
		count++;
	}

	public Melody getMelody() {
		int[] copy = new int[2 * count];
		System.arraycopy(notes, 0, copy, 0, copy.length);
		return new Melody(copy, bpm);
	}

	public void resetMelody() {
		count = 0;
	}

	public int length() {
		return count;
	}

	public static int maxLength() {
		return MAX;
	}
}
