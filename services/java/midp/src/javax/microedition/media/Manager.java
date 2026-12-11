/* SPDX-License-Identifier: MIT */
package javax.microedition.media;

import java.io.IOException;
import java.io.InputStream;

import fw89.midp.Native;
import fw89.midp.SilentPlayer;

/* FW89's MMAPI (doc/java-siemens-api.md): every Player is silent until FW89 has codecs for Java,
   so that games which play sound go on; tones go to the phone (Native.playTone). */
public final class Manager {
	public static final String TONE_DEVICE_LOCATOR = "device://tone";
	public static final String MIDI_DEVICE_LOCATOR = "device://midi";

	private static final String[] TYPES = {"audio/x-tone-seq", "audio/midi", "audio/x-wav",
	        "audio/amr", "audio/mpeg"};

	private Manager() {
	}

	public static String[] getSupportedContentTypes(String protocol) {
		return TYPES;
	}

	public static String[] getSupportedProtocols(String content_type) {
		return new String[] {"device"};
	}

	public static Player createPlayer(String locator) throws IOException, MediaException {
		if (locator == null)
			throw new IllegalArgumentException();
		if (locator.equals(TONE_DEVICE_LOCATOR))
			return new SilentPlayer(TYPES[0]);
		if (locator.equals(MIDI_DEVICE_LOCATOR))
			return new SilentPlayer(TYPES[1]);
		String type = SilentPlayer.locatorType(locator);
		if (type == null)
			throw new MediaException("no " + locator);
		return new SilentPlayer(type);
	}

	public static Player createPlayer(InputStream stream, String type) throws IOException,
	        MediaException {
		if (stream == null)
			throw new IllegalArgumentException();
		return new SilentPlayer(type == null ? "audio/x-wav" : type);
	}

	public static void playTone(int note, int duration, int volume) throws MediaException {
		if (note < 0 || note > 127 || duration < 0)
			throw new IllegalArgumentException();
		Native.playTone(note, duration, volume < 0 ? 0 : volume > 100 ? 100 : volume);
	}
}
