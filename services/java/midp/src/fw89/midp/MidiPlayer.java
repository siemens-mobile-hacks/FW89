/* SPDX-License-Identifier: MIT */
package fw89.midp;

import javax.microedition.media.Control;
import javax.microedition.media.MediaException;
import javax.microedition.media.PlayerListener;

/*
 * MMAPI's Player of audio/midi and audio/x-tone-seq (doc/java.md "Sound"): the sound plays
 * through audiod's synth track (MidiSound). Data that doesn't play makes a silent player, as
 * SilentPlayer's.
 */
public class MidiPlayer extends SilentPlayer implements MidiSound.PositionListener {
	private final MidiSound sound;
	private long mediaMs;
	private final byte[] smf;
	private MidiMetadata metadata;

	/* DATA is an SMF, or (TONES) a tone sequence; a tone player's may come later
	   (ToneControl.setSequence). */
	public MidiPlayer(String type, byte[] data, int kind) {
		super(type);
		smf = kind == MidiSound.SMF ? data : null;
		sound = new MidiSound(data, kind, this);
	}

	private MidiMetadata metadata() {
		if (metadata == null)
			metadata = new MidiMetadata(smf);
		return metadata;
	}

	public Control getControl(String name) {
		Control control = super.getControl(name);
		if (smf != null && name.endsWith("MetaDataControl"))
			return metadata();
		return control;
	}

	public Control[] getControls() {
		Control[] controls = super.getControls();
		if (smf == null)
			return controls;
		Control[] result = new Control[controls.length + 1];
		System.arraycopy(controls, 0, result, 0, controls.length);
		result[controls.length] = metadata();
		return result;
	}

	public void setSequence(byte[] sequence) {
		super.setSequence(sequence);
		if (getState() == STARTED || getState() == PREFETCHED)
			throw new IllegalStateException();
		sound.setData(sequence);
		mediaMs = 0;
	}

	protected boolean startSound() throws MediaException {
		int d = sound.duration();
		if (d >= 0 && mediaMs >= d)
			mediaMs = 0;
		return sound.start(loops, effectiveLevel(), mediaMs);
	}

	protected void stopSound() {
		mediaMs = sound.position();
		sound.stop();
	}

	protected void soundLevel(int level) {
		sound.level(level);
	}

	protected long soundTime() {
		return sound.playing() ? sound.position() : mediaMs;
	}

	protected long soundSeek(long ms) {
		int d = sound.duration();
		mediaMs = d >= 0 && ms > d ? d : ms;
		if (sound.playing())
			sound.start(loops, effectiveLevel(), mediaMs);
		return mediaMs;
	}

	protected long soundDuration() {
		int d = sound.duration();
		return d < 0 ? TIME_UNKNOWN : d;
	}

	public void positionChanged(long ms) {
		stopAt(ms);
	}

	public void midiEvent(MidiSound s, int event) {
		int d = sound.duration();
		if (event == MidiSound.TAKEN) {
			mediaMs = sound.position();
			soundEnded(PlayerListener.STOPPED, mediaMs, false);
		} else {
			mediaMs = event == MidiSound.END && d > 0 ? d : mediaMs;
			if (d >= 0 && stopAt(d))
				return;
			soundEnded(PlayerListener.END_OF_MEDIA, d < 0 ? 0 : d, event == MidiSound.LOOP);
		}
	}
}
