/* SPDX-License-Identifier: MIT */
package javax.microedition.media;

public final class Manager {
	public static final String TONE_DEVICE_LOCATOR = "device://tone";
	public static Player createPlayer(String locator) throws java.io.IOException, MediaException { return null; }
	public static Player createPlayer(java.io.InputStream stream, String type) throws java.io.IOException, MediaException { return null; }
	public static void playTone(int note, int duration, int volume) throws MediaException {}
}
