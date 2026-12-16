/* SPDX-License-Identifier: MIT */
package javax.microedition.media;

import java.io.IOException;
import java.io.InputStream;

import javax.microedition.media.protocol.ContentDescriptor;
import javax.microedition.media.protocol.DataSource;
import javax.microedition.media.protocol.SourceStream;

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

	private static final TimeBase CLOCK = new TimeBase() {
		private long last;

		public synchronized long getTime() {
			long now = System.currentTimeMillis() * 1000;
			if (now > last)
				last = now;
			return last;
		}
	};

	public Manager() {
	}

	public static TimeBase getSystemTimeBase() {
		return CLOCK;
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

	/* The synth takes buffered sequences. Read one track while the source is
	   started, then release it even if opening or reading the track fails. */
	public static Player createPlayer(DataSource source) throws IOException, MediaException {
		if (source == null)
			throw new IllegalArgumentException();
		source.connect();
		try {
			SourceStream[] streams = source.getStreams();
			if (streams == null || streams.length == 0 || streams[0] == null)
				throw new MediaException("no source stream");
			SourceStream stream = streams[0];
			String type = source.getContentType();
			if (type == null || type.length() == 0) {
				ContentDescriptor descriptor = stream.getContentDescriptor();
				if (descriptor != null)
					type = descriptor.getContentType();
			}
			source.start();
			try {
				return createPlayer(new SourceInput(stream), type);
			} finally {
				source.stop();
			}
		} finally {
			source.disconnect();
		}
	}

	private static final class SourceInput extends InputStream {
		private final SourceStream stream;

		SourceInput(SourceStream stream) {
			this.stream = stream;
		}

		public int read(byte[] b, int off, int len) throws IOException {
			if (len == 0)
				return 0;
			int n = stream.read(b, off, len);
			if (n < -1 || n == 0 || n > len)
				throw new IOException("invalid source read");
			return n;
		}

		public int read() throws IOException {
			byte[] b = new byte[1];
			return read(b, 0, 1) < 0 ? -1 : b[0] & 255;
		}
	}

	public static void playTone(int note, int duration, int volume) throws MediaException {
		if (note < 0 || note > 127 || duration < 0)
			throw new IllegalArgumentException();
		Native.playTone(note, duration, volume < 0 ? 0 : volume > 100 ? 100 : volume);
	}
}
