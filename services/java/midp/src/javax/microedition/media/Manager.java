/* SPDX-License-Identifier: MIT */
package javax.microedition.media;

import java.io.IOException;
import java.io.InputStream;

import fw89.midp.MidiPlayer;
import fw89.midp.MidiSound;
import fw89.midp.Native;
import fw89.midp.SilentPlayer;

/* FW89's MMAPI (doc/java-siemens-api.md, doc/java.md "Sound"): MIDI and tone sequences play
   through the DSP's synth (MidiPlayer); the other types are silent players, so that games which
   play them go on; Manager.playTone goes to the phone's beep (Native.playTone). */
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
			return new MidiPlayer(TYPES[0], null, MidiSound.TONES);
		if (locator.equals(MIDI_DEVICE_LOCATOR))
			return new SilentPlayer(TYPES[1]);
		String type = SilentPlayer.locatorType(locator);
		if (type == null)
			throw new MediaException("no " + locator);
		return player(type, type.equals(TYPES[1]) || type.equals(TYPES[0]) ? MidiSound.load(locator) : null);
	}

	/* A MidiPlayer for MIDI data (whatever type it was given as) and tone sequences. */
	private static Player player(String type, byte[] data) {
		if (MidiSound.isSmf(data))
			return new MidiPlayer(TYPES[1], data, MidiSound.SMF);
		if (data != null && TYPES[0].equals(type))
			return new MidiPlayer(type, data, MidiSound.TONES);
		return new SilentPlayer(type);
	}

	public static Player createPlayer(InputStream stream, String type) throws IOException,
	        MediaException {
		if (stream == null)
			throw new IllegalArgumentException();
		String t = type == null ? "" : type.toLowerCase();
		/* Games give MIDI as audio/x-midi, audio/mid, sp-midi ... or no type at all. */
		boolean maybe = t.length() == 0 || t.indexOf("mid") >= 0 || t.indexOf("tone") >= 0;
		return player(type == null ? "audio/x-wav" : type, maybe ? MidiSound.readAll(stream) : null);
	}

	public static void playTone(int note, int duration, int volume) throws MediaException {
		if (note < 0 || note > 127 || duration < 0)
			throw new IllegalArgumentException();
		Native.playTone(note, duration, volume < 0 ? 0 : volume > 100 ? 100 : volume);
	}
}
