/* SPDX-License-Identifier: MIT */
package fw89.midp;

/*
 * FW89's natives for MIDP (services/java/src/midp.c). The VM finds them by their JNI names at
 * their first call (doc/java.md): these classes are loaded from a jar, not ROMized.
 *
 * Screen: 24-bit RGB (0xRRGGBB) in an int[] the size of the screen; flush() puts a region on
 * the phone's display. Events: the phone's keys, as the UI reports them, and the host's exit
 * request. Files: the record stores' directory; the natives are the POSIX calls with the
 * errno negated.
 */
public final class Native {
	private Native() {}

	/* Wakes the event loop: a repaint, a runnable or a screen change came from another thread. */
	public static native void wake();

	public static native int screenWidth();
	public static native int screenHeight();
	/* The w x h pixels of rgb (offset: the first one's index, scanlength per line) go to (x, y)
	   of the window, cut to it. */
	public static native void flush(int[] rgb, int offset, int scanlength, int x, int y, int w, int h);
	/* The window of the screen the flushes go to (D74: a game centred at its size): w x h at
	   (x, y), the rest of the screen black. A run starts with the whole screen. */
	public static native void window(int x, int y, int w, int h);

	/* Event types (ev[0]). */
	public static final int EV_PRESS = 1, EV_RELEASE = 2, EV_REPEAT = 3, EV_EXIT = 4;
	/* Waits up to timeout ms (-1: forever) for an event and fills ev[0..3]: the type, the
	   phone's game action (fw89_game), the digit (-1: none), the key's code. Returns 1, or 0
	   when the wait ended without one. The wait is cooperative: other Java threads run. */
	public static native int getEvent(int[] ev, int timeout);

	/* File modes. */
	public static final int READ = 1, WRITE = 2, READ_WRITE = 3;
	/* open() returns a handle, or -errno. The other calls return what the POSIX call would,
	   or -errno. list() returns the names in a directory, null when it cannot be read. */
	public static native int open(String path, int mode);
	public static native int read(int fd, byte[] b, int off, int len);
	public static native int write(int fd, byte[] b, int off, int len);
	public static native int seek(int fd, long pos);
	public static native int length(int fd);
	public static native int close(int fd);
	public static native int remove(String path);
	public static native int rename(String from, String to);
	public static native int exists(String path);
	public static native String[] list(String path);
	public static native int mkdir(String path);

	/* stat(): out[0] the size, out[1] the last change (ms since 1970), out[2] the flags
	   (STAT_DIR, STAT_WRITABLE). space(): the bytes free (free) or in all on path's file
	   system. truncate(): the open file's new length. */
	public static final int STAT_DIR = 1, STAT_WRITABLE = 2;
	public static native int stat(String path, long[] out);
	public static native long space(String path, boolean free);
	public static native int truncate(int fd, long length);

	/* The suite's record stores' directory, with the trailing slash. */
	public static native String rmsDir();

	public static native void vibrate(int ms);
	/* Lights the screen as a key press would (powerd's timeout starts again). */
	public static native void backlight(int ms);
	/* playTone(): a MIDI note 0-127, ms, volume -1..100. */
	public static native void playTone(int note, int ms, int volume);

	/* The phones the jar was written for (services/java/src/keyscan.h's bits, SCAN_SCREEN_SIZE
	   among them), or -errno. */
	public static final int SCAN_SCREEN_SIZE = 0x100;
	public static native int keyScan(String jarPath);

	/* jpegDecode(): with pixels null, size gets the width and height; otherwise pixels gets the
	   size[0] * size[1] opaque pixels. 0, or -1 for data javad cannot decode. */
	public static native int jpegDecode(byte[] data, int off, int len, int[] pixels, int[] size);

	/* --- MIDI (doc/java.md "Sound"; fw89.midp.MidiSound) --- */
	/* midiPlay(): an SMF (kind 0) or an MMAPI tone sequence (kind 1) as audiod's synth track,
	   played loops times (-1 for ever) at level 0-100 from startMs; the track's id, or -errno. */
	public static native int midiPlay(byte[] data, int off, int len, int kind, int loops, int level,
	        int startMs);
	/* midiStatus(): out[0] 1 playing, 2 paused, 0 neither; out[1] the position, out[2] the
	   duration in ms; returns audiod's current track id, or -errno. */
	public static native int midiStatus(int[] out);
	/* midiStop() and midiLevel() act only on the track that is still the current one. */
	public static native int midiStop(int track);
	public static native int midiLevel(int track, int level);
	/* midiDuration(): ms, or -errno for data that doesn't play. */
	public static native int midiDuration(byte[] data, int off, int len, int kind);
}
