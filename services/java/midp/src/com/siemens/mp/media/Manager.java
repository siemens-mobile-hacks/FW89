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
		if (!locator.equals(TONE_DEVICE_LOCATOR) && !locator.equals(MIDI_DEVICE_LOCATOR))
			throw new MediaException("no " + locator);
		return new Silent(locator.equals(TONE_DEVICE_LOCATOR) ? "audio/x-tone-seq" : "audio/midi");
	}

	public static Player createPlayer(InputStream stream, String type) throws IOException,
	        MediaException {
		if (stream == null)
			throw new IllegalArgumentException();
		return new Silent(type);
	}

	public static void playTone(int note, int duration, int volume) throws MediaException {
		if (note < 0 || note > 127 || duration < 0)
			throw new IllegalArgumentException();
		Native.playTone(note, duration, volume < 0 ? 0 : volume > 100 ? 100 : volume);
	}

	public static TimeBase getSystemTimeBase() {
		return Silent.CLOCK;
	}

	static final class Silent implements Player, VolumeControl, ToneControl, TimeBase {
		static final Silent CLOCK = new Silent(null);
		private final String type;
		private final Vector listeners = new Vector();
		private int state = UNREALIZED, level = 100, loops = 1;
		private boolean muted;

		Silent(String type) {
			this.type = type;
		}

		public long getTime() {
			return System.currentTimeMillis() * 1000;
		}

		private void tell(String event) {
			for (int i = 0; i < listeners.size(); i++)
				((PlayerListener)listeners.elementAt(i)).playerUpdate(this, event, new Long(0));
		}

		public void realize() {
			if (state == CLOSED)
				throw new IllegalStateException();
			if (state < REALIZED)
				state = REALIZED;
		}

		public void prefetch() {
			realize();
			if (state < PREFETCHED)
				state = PREFETCHED;
		}

		public void start() {
			prefetch();
			tell(PlayerListener.STARTED);
			if (loops != -1)
				tell(PlayerListener.END_OF_MEDIA);
			else
				state = STARTED;
		}

		public void stop() {
			if (state == STARTED) {
				state = PREFETCHED;
				tell(PlayerListener.STOPPED);
			}
		}

		public void deallocate() {
			if (state > REALIZED)
				state = REALIZED;
		}

		public void close() {
			if (state != CLOSED)
				tell(PlayerListener.CLOSED);
			state = CLOSED;
		}

		public void setTimeBase(TimeBase master) {
		}

		public TimeBase getTimeBase() {
			return CLOCK;
		}

		public long setMediaTime(long now) {
			return TIME_UNKNOWN;
		}

		public long getMediaTime() {
			return TIME_UNKNOWN;
		}

		public int getState() {
			return state;
		}

		public long getDuration() {
			return TIME_UNKNOWN;
		}

		public String getContentType() {
			return type;
		}

		public void setLoopCount(int count) {
			if (count == 0)
				throw new IllegalArgumentException();
			loops = count;
		}

		public void addPlayerListener(PlayerListener l) {
			if (l != null)
				listeners.addElement(l);
		}

		public void removePlayerListener(PlayerListener l) {
			listeners.removeElement(l);
		}

		public Control[] getControls() {
			return new Control[] {this, this};
		}

		public Control getControl(String controlType) {
			return controlType.endsWith("VolumeControl") || controlType.endsWith("ToneControl") ? this : null;
		}

		public void setMute(boolean mute) {
			muted = mute;
		}

		public boolean isMuted() {
			return muted;
		}

		public int setLevel(int level) {
			this.level = level < 0 ? 0 : level > 100 ? 100 : level;
			return this.level;
		}

		public int getLevel() {
			return level;
		}

		public void setSequence(byte[] sequence) {
		}
	}
}
