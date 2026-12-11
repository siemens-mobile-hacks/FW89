/* SPDX-License-Identifier: MIT */
package com.siemens.mp.media;

import java.io.IOException;
import java.io.InputStream;
import java.util.Vector;

import com.siemens.mp.media.control.ToneControl;
import com.siemens.mp.media.control.VolumeControl;

import fw89.midp.MidiSound;
import fw89.midp.Native;

/* The Siemens API's media manager: as javax.microedition.media.Manager, MIDI and tone sequences
   play (doc/java.md "Sound") and the other types are silent (doc/java-siemens-api.md). */
public final class Manager {
	public static final String TONE_DEVICE_LOCATOR = "device://tone";
	public static final String MIDI_DEVICE_LOCATOR = "device://midi";

	private Manager() {
	}

	public static String[] getSupportedContentTypes(String protocol) {
		return javax.microedition.media.Manager.getSupportedContentTypes(protocol);
	}

	public static String[] getSupportedProtocols(String content_type) {
		return javax.microedition.media.Manager.getSupportedProtocols(content_type);
	}

	public static Player createPlayer(String locator) throws IOException, MediaException {
		if (locator == null)
			throw new MediaException("no locator");
		if (locator.equals(TONE_DEVICE_LOCATOR))
			return new NativePlayer("audio/x-tone-seq", null, MidiSound.TONES);
		if (locator.equals(MIDI_DEVICE_LOCATOR))
			return new NativePlayer("audio/midi", null, MidiSound.SMF);
		/* The stock phones take a resource of the suite by its name too. */
		String type = fw89.midp.SilentPlayer.locatorType(locator);
		if (type == null)
			throw new MediaException("no " + locator);
		return player(type, type.equals("audio/midi") || type.equals("audio/x-tone-seq")
		        ? MidiSound.load(locator) : null);
	}

	private static NativePlayer player(String type, byte[] data) {
		if (MidiSound.isSmf(data))
			return new NativePlayer("audio/midi", data, MidiSound.SMF);
		if (data != null && "audio/x-tone-seq".equals(type))
			return new NativePlayer(type, data, MidiSound.TONES);
		return new NativePlayer(type, null, MidiSound.SMF);
	}

	public static Player createPlayer(InputStream stream, String type) throws IOException,
	        MediaException {
		if (stream == null)
			throw new IllegalArgumentException();
		String t = type == null ? "" : type.toLowerCase();
		boolean maybe = t.length() == 0 || t.indexOf("mid") >= 0 || t.indexOf("tone") >= 0;
		return player(type, maybe ? MidiSound.readAll(stream) : null);
	}

	public static void playTone(int note, int duration, int volume) throws MediaException {
		if (note < 0 || note > 127 || duration < 0)
			throw new IllegalArgumentException();
		Native.playTone(note, duration, volume < 0 ? 0 : volume > 100 ? 100 : volume);
	}

	public static TimeBase getSystemTimeBase() {
		return NativePlayer.CLOCK;
	}
}
