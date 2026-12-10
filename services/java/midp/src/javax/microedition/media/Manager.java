/* SPDX-License-Identifier: MIT */
package javax.microedition.media;

import java.io.IOException;
import java.io.InputStream;

import fw89.midp.Native;

/* FW89's MMAPI (doc/java.md): tones only, until there are codecs. */
public final class Manager {
	public static final String TONE_DEVICE_LOCATOR = "Tone";
	public static final String MIDI_DEVICE_LOCATOR = "Midi";
	public static final String AUDIO_CAPTURE_LOCATOR = "capture://audio";
	public static final String VIDEO_CAPTURE_LOCATOR = "capture://video";
	public static final String RADIO_CAPTURE_LOCATOR = "capture://radio";
	public static final String TONES = "audio/x-tone-seq";

	private Manager() {
	}

	public static String[] getSupportedContentTypes(String protocol) {
		return new String[] {TONES};
	}

	public static String[] getSupportedProtocols(String content_type) {
		return new String[0];
	}

	public static Player createPlayer(String locator) throws IOException, MediaException {
		throw new MediaException("no " + locator);
	}

	public static Player createPlayer(InputStream stream, String type) throws IOException,
	        MediaException {
		throw new MediaException("no " + type);
	}

	public static Player createPlayer(InputStream stream, String type, String locator)
	        throws IOException, MediaException {
		return createPlayer(stream, type);
	}

	public static void playTone(int note, int duration, int volume) throws MediaException {
		if (note < 0 || note > 127 || duration < 0 || volume < -1 || volume > 100)
			throw new IllegalArgumentException();
		Native.playTone(note, duration, volume);
	}
}
