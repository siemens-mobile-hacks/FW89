/* SPDX-License-Identifier: MIT */
package com.siemens.mp.game;

public class MelodyComposer {
	public static final int TONE_C2 = 24, TONE_E2 = 28, TONE_G2 = 31, TONE_A2 = 33, TONE_PAUSE = 58;
	public static final int TONELENGTH_1_4 = 2, TONELENGTH_1_8 = 3;
	public MelodyComposer() {}
	public void setBPM(int bpm) {}
	public void appendNote(int note, int length) throws Exception {}
	public Melody getMelody() { return null; }
}
