/* SPDX-License-Identifier: MIT */
package com.siemens.mp.media;

import java.io.IOException;
import java.io.InputStream;
import java.util.Vector;

import com.siemens.mp.media.control.ToneControl;
import com.siemens.mp.media.control.VolumeControl;

import fw89.midp.Native;

/* The Siemens API's media manager: as javax.microedition.media.Manager, every Player is silent
   (doc/java-siemens-api.md); its listeners hear of the start and the end at once. */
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
			return new NativePlayer("audio/x-tone-seq");
		if (locator.equals(MIDI_DEVICE_LOCATOR))
			return new NativePlayer("audio/midi");
		/* The stock phones take a resource of the suite by its name too. */
		String type = fw89.midp.SilentPlayer.locatorType(locator);
		if (type == null)
			throw new MediaException("no " + locator);
		return new NativePlayer(type);
	}

	public static Player createPlayer(InputStream stream, String type) throws IOException,
	        MediaException {
		if (stream == null)
			throw new IllegalArgumentException();
		return new NativePlayer(type);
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
