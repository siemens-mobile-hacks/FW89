/* SPDX-License-Identifier: MIT */
package com.siemens.mp.media;

import java.util.Vector;

import com.siemens.mp.media.control.ToneControl;
import com.siemens.mp.media.control.VolumeControl;

import javax.microedition.lcdui.Display;

import fw89.midp.MidiSound;
import fw89.midp.Native;
import fw89.midp.SilentPlayer;

/* The Siemens API's players (Manager.createPlayer). MIDI data and tone sequences play through the
   DSP's synth (fw89.midp.MidiSound, doc/java.md "Sound"); other types are silent and end after
   a while (SilentPlayer). Listeners are called on the event loop's thread. Games cast to this class, and its controls
   to MMAPI's too (Wappo 2: javax.microedition.media.control.VolumeControl). */
public class NativePlayer implements Player, VolumeControl, ToneControl, TimeBase, MidiSound.Listener,
        javax.microedition.media.control.VolumeControl, javax.microedition.media.control.ToneControl {
	static final NativePlayer CLOCK = new NativePlayer(null, null, MidiSound.SMF);
	private final String type;
	private final Vector listeners = new Vector();
	private final Vector pending = new Vector(); /* of {event, media time} */
	private final MidiSound sound;
	private Runnable silentEnd; /* waits for the end of a start that plays nothing */
	private int state = UNREALIZED, level = 100, loops = 1;
	private boolean muted;
	private long mediaMs;

	NativePlayer(String type, byte[] data, int kind) {
		this.type = type;
		sound = new MidiSound(data, kind, this);
	}

	public long getTime() {
		return Native.monotonicMs() * 1000;
	}

	/* Never inside the call that caused the event: a listener may start the player again. */
	private void tell(String event, long ms) {
		if (listeners.isEmpty())
			return;
		pending.addElement(new Object[] {event, new Long(ms * 1000)});
		Runnable r = new Runnable() {
			public void run() {
				deliver();
			}
		};
		if (Display.instance() != null)
			Display.instance().callSerially(r);
		else
			r.run();
	}

	private void deliver() {
		Object[] e;
		synchronized (pending) {
			if (pending.isEmpty())
				return;
			e = (Object[])pending.elementAt(0);
			pending.removeElementAt(0);
		}
		for (int i = 0; i < listeners.size(); i++)
			((PlayerListener)listeners.elementAt(i)).playerUpdate(this, (String)e[0], e[1]);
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

	private int effectiveLevel() {
		return muted ? 0 : level;
	}

	public void start() {
		prefetch();
		if (state == STARTED)
			return;
		int d = sound.duration();
		if (d >= 0 && mediaMs >= d)
			mediaMs = 0;
		state = STARTED;
		tell(PlayerListener.STARTED, mediaMs);
		silentEnd = null;
		if (!sound.start(loops, effectiveLevel(), mediaMs) && loops != -1) {
			silentEnd = new Runnable() {
				public void run() {
					if (silentEnd != this || state != STARTED)
						return;
					state = PREFETCHED;
					tell(PlayerListener.END_OF_MEDIA, 0);
				}
			};
			SilentPlayer.after(silentEnd, d, loops);
		}
	}

	public void midiEvent(MidiSound s, int event) {
		if (state != STARTED)
			return;
		int d = sound.duration();
		if (event == MidiSound.TAKEN) {
			mediaMs = sound.position();
			state = PREFETCHED;
			tell(PlayerListener.STOPPED, mediaMs);
			return;
		}
		if (event == MidiSound.END) {
			mediaMs = d > 0 ? d : 0;
			state = PREFETCHED;
		}
		tell(PlayerListener.END_OF_MEDIA, d < 0 ? 0 : d);
	}

	public void stop() {
		if (state == STARTED) {
			mediaMs = sound.position();
			sound.stop();
			state = PREFETCHED;
			tell(PlayerListener.STOPPED, mediaMs);
		}
	}

	public void deallocate() {
		stop();
		if (state > REALIZED)
			state = REALIZED;
	}

	public void close() {
		if (state == STARTED)
			sound.stop();
		if (state != CLOSED)
			tell(PlayerListener.CLOSED, 0);
		state = CLOSED;
	}

	public void setTimeBase(TimeBase master) {
	}

	public TimeBase getTimeBase() {
		return CLOCK;
	}

	public long setMediaTime(long now) {
		int d = sound.duration();
		if (d < 0)
			return TIME_UNKNOWN;
		long ms = now < 0 ? 0 : now / 1000;
		mediaMs = ms > d ? d : ms;
		if (sound.playing())
			sound.start(loops, effectiveLevel(), mediaMs);
		return mediaMs * 1000;
	}

	public long getMediaTime() {
		if (sound.duration() < 0)
			return TIME_UNKNOWN;
		return (sound.playing() ? sound.position() : mediaMs) * 1000;
	}

	public int getState() {
		return state;
	}

	public long getDuration() {
		int d = sound.duration();
		return d < 0 ? TIME_UNKNOWN : d * 1000L;
	}

	public String getContentType() {
		return type;
	}

	public void setLoopCount(int count) {
		if (count == 0)
			throw new IllegalArgumentException();
		if (state == STARTED)
			throw new IllegalStateException();
		loops = count;
	}

	public void addPlayerListener(PlayerListener l) {
		if (l != null && !listeners.contains(l))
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
		sound.level(effectiveLevel());
	}

	public boolean isMuted() {
		return muted;
	}

	public int setLevel(int level) {
		this.level = level < 0 ? 0 : level > 100 ? 100 : level;
		sound.level(effectiveLevel());
		return this.level;
	}

	public int getLevel() {
		return level;
	}

	public void setSequence(byte[] sequence) {
		if (state == STARTED || state == PREFETCHED)
			throw new IllegalStateException();
		sound.setData(sequence);
		mediaMs = 0;
	}
}
