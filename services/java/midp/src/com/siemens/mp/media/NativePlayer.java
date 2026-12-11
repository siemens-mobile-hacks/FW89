/* SPDX-License-Identifier: MIT */
package com.siemens.mp.media;

import java.util.Vector;

import com.siemens.mp.media.control.ToneControl;
import com.siemens.mp.media.control.VolumeControl;

/* The Siemens API's players (Manager.createPlayer): silent (doc/java-siemens-api.md); its
   listeners hear of the start and the end at once. Games cast to this class. */
public class NativePlayer implements Player, VolumeControl, ToneControl, TimeBase {
	static final NativePlayer CLOCK = new NativePlayer(null);
	private final String type;
	private final Vector listeners = new Vector();
	private int state = UNREALIZED, level = 100, loops = 1;
	private boolean muted;

	NativePlayer(String type) {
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
