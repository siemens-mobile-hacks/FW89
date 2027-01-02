/* SPDX-License-Identifier: MIT */
package fw89.midp;

/*
 * FW89's natives for MIDP (services/java/src/midp.c). The VM finds them by their JNI names at
 * their first call (doc/java.md): these classes are loaded from a jar, not ROMized.
 *
 * Screen: ARGB words (0xAARRGGBB) in an int[] the size of the screen; flush() puts a region on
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
	public static native boolean flushGame(int[] src, int[] screen, int stride, int x, int y, int w, int h);
	public static native void flush(int[] rgb, int offset, int scanlength, int x, int y, int w, int h);
	/* The window of the screen the flushes go to (D74: a game centred at its size): the w x h
	   pixels of the canvas shown at (x, y) as dw x dh (larger: scaled up, Centre.place), the
	   rest of the screen black. A run starts with the whole screen. False when it was refused
	   (the window stays as it was). */
	public static native boolean window(int w, int h, int x, int y, int dw, int dh, boolean smooth);

	/* Event types (ev[0]). */
	public static final int EV_PRESS = 1, EV_RELEASE = 2, EV_REPEAT = 3, EV_EXIT = 4, EV_FRONT = 5;
	/* Waits up to timeout ms (-1: forever) for an event and fills ev[0..3]: the type, the
	   phone's game action (fw89_game), the digit (-1: none), the key's role. Returns 1, or 0
	   when the wait ended without one. EV_FRONT has 1 or 0 in the action's place: the user sees the
	   MIDlet, or something covers it. The wait is cooperative: other Java threads run. */
	public static native int getEvent(int[] ev, int timeout);
	/* The time for delays and deadlines: ms that setting the phone's clock doesn't move. */
	public static native long monotonicMs();

	/* File modes. */
	public static final int READ = 1, WRITE = 2, READ_WRITE = 3;
	/* open() returns a handle, or -errno. The other calls return what the POSIX call would,
	   or -errno. list() returns the names in a directory, null when it cannot be read. A path is
	   at most 255 bytes of UTF-8 (midp.c, param_path): a longer one is -ENAMETOOLONG. */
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

	public static native boolean vibrate(int ms, int strength);
	/* Lights the screen as a key press would (powerd's timeout starts again). */
	public static native void backlight(int ms);
	/* playTone(): a MIDI note 0-127, ms, volume -1..100. */
	public static native void playTone(int note, int ms, int volume);

	/* The phones the jar was written for (services/java/src/keyscan.h's bits, SCAN_SCREEN_SIZE
	   among them), or -errno. */
	public static final int SCAN_SCREEN_SIZE = 0x100;
	public static native int keyScan(String jarPath);

	/* microedition.platform is the phone's "SIE-<model>/<version>" for the rest of the run, as
	   on the stock phones (doc/java.md "System properties"). */
	public static native void siemensPlatform();

	/* Has the phone ask the user whether to open a web address, or the dialler with a "tel:" number.
	   0, or -errno for anything else, and for a web address without a browser. */
	public static native int openLink(String url);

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

	/* --- Drawing (services/java/src/gfx.c; doc/java.md "Speed") ---
	   Into px (scan pixels per line), in device coordinates; a clip is [cx0, cx1) x [cy0, cy1)
	   and must lie inside px. Each does what the Java loops of the host's twin do. */
	/* The colour over [x0, x1) x [y0, y1), blended when not opaque. */
	public static native boolean collide(int[] p, int a, int au, int av, int[] q, int b,
	        int bu, int bv, int w, int h);
	public static native int imageCopy(int[] dst, int w, int h, int[] src, int sp, int du, int dv);

	public static native void fill(int[] px, int scan, int x0, int y0, int x1, int y1, int argb);
	/* Destination (x, y) of [x0, x1) x [y0, y1) takes src[sp + (x - x0) * du + (y - y0) * dv],
	   0 opaque, 1 blended, 2 binary mask. False, with nothing drawn, when an index is outside src. */
	public static native boolean blit(int[] dst, int scan, int x0, int y0, int x1, int y1,
	        int[] src, int sp, int du, int dv, int alpha);
	/* One visible rectangle of a tile map. Positive on success, zero to use the
	   Java loop, negative for an invalid map that may already be partly drawn. */
	public static native int tiles(int[] dst, int scan, int x0, int y0, int x1, int y1,
	        int[] src, int sw, int mode, int tw, int th, int[] cells, int cols, int first,
	        int[] tiles, int ox, int oy);
	public static native boolean blit16(int[] dst, int scan, int x0, int y0, int x1, int y1,
	        short[] src, int sp, int du, int dv, int format);
	public static native void line(int[] px, int scan, int cx0, int cy0, int cx1, int cy1, int x0,
	        int y0, int x1, int y1, int argb, boolean dotted);
	public static native int textWidth(byte[] table, int first, int style, String str,
	        char[] data, int offset, int length);
	public static native boolean text(int[] px, int scan, int cx0, int cy0, int cx1, int cy1,
	        byte[] table, byte[] pool, int first, String str, int x, int baseline, int style, int argb,
	        char[] data, int offset, int length);

	/* A glyph of h rows of (w + 7) / 8 bytes from rows[off], its top left at (left, top). */
	public static native void glyph(int[] px, int scan, int cx0, int cy0, int cx1, int cy1,
	        byte[] rows, int off, int w, int h, int left, int top, boolean italic, boolean bold,
	        int argb);
	public static native void triangle(int[] px, int scan, int cx0, int cy0, int cx1, int cy1,
	        int x1, int y1, int x2, int y2, int x3, int y3, int argb);
	public static native void arc(int[] px, int scan, int cx0, int cy0, int cx1, int cy1, int x,
	        int y, int w, int h, int start, int arc, boolean fill, int argb);
	/* The pixels of a PNG (fw89.midp.Png) from its IDAT chunks' zlib stream: bit 0 for alpha 0,
	   bit 1 for partial alpha, negative for Java fallback. */
	public static native int pngDecode(byte[] zdata, int zlen, int w, int h, int depth, int color,
	        int interlace, int[] palette, byte[] trns, boolean hasTrans, int transColor, int[] px,
	        int zoff);
}
