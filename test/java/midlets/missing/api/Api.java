/* SPDX-License-Identifier: MIT */
/*
 * Only to compile MissingMIDlet against (tools/java/build_midlets.py): gone() is in no
 * class of the jar, so the VM cannot find it when the MIDlet calls it.
 */
public class Api {
	public static int there() {
		return 1;
	}

	public static int gone() {
		return 2;
	}
}
