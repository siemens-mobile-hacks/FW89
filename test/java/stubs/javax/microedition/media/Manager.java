/* SPDX-License-Identifier: MIT */
package javax.microedition.media;

public final class Manager {
	public static final String TONE_DEVICE_LOCATOR = "device://tone";
	public static final String MIDI_DEVICE_LOCATOR = "device://midi";
	public static String[] getSupportedContentTypes(String protocol) { return null; }
	public static String[] getSupportedProtocols(String type) { return null; }
	public static Player createPlayer(String locator) throws java.io.IOException, MediaException { return null; }
	public static Player createPlayer(java.io.InputStream stream, String type) throws java.io.IOException, MediaException { return null; }
	public static Player createPlayer(javax.microedition.media.protocol.DataSource source)
	        throws java.io.IOException, MediaException { return null; }
	public static TimeBase getSystemTimeBase() { return null; }
	public static void playTone(int note, int duration, int volume) throws MediaException {}
}
