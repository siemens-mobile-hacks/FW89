/* SPDX-License-Identifier: MIT */
package fw89.midp;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.util.Vector;

/*
 * The MIDP natives for the host's JDK (tools/java/build_midp.py --host-classes): the same
 * methods as services/java/midp/src/fw89/midp/Native.java, on a directory of the host. The
 * screen is the size of the EL71's, flushed to nothing; events come from a queue the test
 * fills; the record stores' directory is System property "fw89.rms".
 */
public final class Native {
	private Native() {}

	public static final int SCREEN_W = 240, SCREEN_H = 320;
	private static final Vector events = new Vector();

	public static void wake() {
	}

	public static int screenWidth() {
		return SCREEN_W;
	}

	public static int screenHeight() {
		return SCREEN_H;
	}

	public static int[] lastFlush;
	/* The screen as the phone's frame buffer holds it (javad's frame.c): flushes go into the
	   window, which starts as the whole screen; a new window makes the rest black. */
	public static final int[] frame = new int[SCREEN_W * SCREEN_H];
	public static int[] lastWindow = {0, 0, SCREEN_W, SCREEN_H};

	public static void flush(int[] rgb, int offset, int scanlength, int x, int y, int w, int h) {
		lastFlush = new int[] {x, y, w, h, offset};
		int[] win = lastWindow;
		for (int yy = Math.max(y, 0); yy < Math.min(y + h, win[3]); yy++)
			for (int xx = Math.max(x, 0); xx < Math.min(x + w, win[2]); xx++)
				frame[(yy + win[1]) * SCREEN_W + xx + win[0]] =
				        rgb[offset + (yy - y) * scanlength + xx - x] & 0xffffff;
	}

	public static void window(int x, int y, int w, int h) {
		int[] win = {x, y, w, h};
		if (java.util.Arrays.equals(win, lastWindow))
			return;
		lastWindow = win;
		for (int yy = 0; yy < SCREEN_H; yy++)
			for (int xx = 0; xx < SCREEN_W; xx++)
				if (xx < x || yy < y || xx >= x + w || yy >= y + h)
					frame[yy * SCREEN_W + xx] = 0;
	}

	public static final int EV_PRESS = 1, EV_RELEASE = 2, EV_REPEAT = 3, EV_EXIT = 4;

	public static void post(int type, int game, int digit, int role) {
		synchronized (events) {
			events.addElement(new int[] {type, game, digit, role});
			events.notifyAll();
		}
	}

	public static int getEvent(int[] ev, int timeout) {
		synchronized (events) {
			long until = System.currentTimeMillis() + timeout;
			for (;;) {
				if (events.size() > 0) {
					int[] e = (int[])events.elementAt(0);
					events.removeElementAt(0);
					System.arraycopy(e, 0, ev, 0, 4);
					return 1;
				}
				long left = timeout < 0 ? 100 : until - System.currentTimeMillis();
				if (timeout >= 0 && left <= 0)
					return 0;
				try {
					events.wait(left);
				} catch (InterruptedException x) {
					return 0;
				}
			}
		}
	}

	public static final int READ = 1, WRITE = 2, READ_WRITE = 3;
	private static final Vector FILES = new Vector();

	private static RandomAccessFile file(int fd) throws IOException {
		return (RandomAccessFile)FILES.elementAt(fd);
	}

	public static int open(String path, int mode) {
		try {
			RandomAccessFile f = new RandomAccessFile(path, mode == WRITE ? "rw" : "rws");
			if (mode == WRITE)
				f.setLength(0);
			FILES.addElement(f);
			return FILES.size() - 1;
		} catch (IOException e) {
			return -2;
		}
	}

	public static int read(int fd, byte[] b, int off, int len) {
		try {
			RandomAccessFile f = file(fd);
			int n = f.read(b, off, len);
			return n < 0 ? 0 : n;
		} catch (IOException e) {
			return -5;
		}
	}

	public static int write(int fd, byte[] b, int off, int len) {
		try {
			file(fd).write(b, off, len);
			return len;
		} catch (IOException e) {
			return -5;
		}
	}

	public static int seek(int fd, long pos) {
		try {
			file(fd).seek(pos);
			return 0;
		} catch (IOException e) {
			return -29;
		}
	}

	public static int length(int fd) {
		try {
			return (int)file(fd).length();
		} catch (IOException e) {
			return -5;
		}
	}

	public static int close(int fd) {
		try {
			file(fd).close();
			return 0;
		} catch (IOException e) {
			return -5;
		}
	}

	public static int remove(String path) {
		return new File(path).delete() ? 0 : -2;
	}

	public static int rename(String from, String to) {
		return new File(from).renameTo(new File(to)) ? 0 : -1;
	}

	public static int exists(String path) {
		return new File(path).exists() ? 1 : 0;
	}

	public static String[] list(String path) {
		String[] names = new File(path).list();
		return names == null ? null : names;
	}

	public static int mkdir(String path) {
		return new File(path).mkdirs() ? 0 : -17;
	}

	public static final int STAT_DIR = 1, STAT_WRITABLE = 2;

	public static int stat(String path, long[] out) {
		File f = new File(path);
		if (!f.exists())
			return -2;
		out[0] = f.isDirectory() ? 0 : f.length();
		out[1] = f.lastModified();
		out[2] = (f.isDirectory() ? STAT_DIR : 0) | (f.canWrite() ? STAT_WRITABLE : 0);
		return 0;
	}

	public static long space(String path, boolean free) {
		File f = new File(path);
		return free ? f.getUsableSpace() : f.getTotalSpace();
	}

	public static int truncate(int fd, long length) {
		try {
			file(fd).setLength(length);
			return 0;
		} catch (IOException e) {
			return -5;
		}
	}

	/* What the MIDlet asked of the phone's devices, for the tests. */
	public static int vibrated, lit, tones;

	public static String rmsDir() {
		return System.getProperty("fw89.rms", "tmp/rms") + "/";
	}

	public static void vibrate(int ms) {
		vibrated += ms;
	}

	public static void backlight(int ms) {
		lit++;
	}

	public static void playTone(int note, int ms, int volume) {
		tones++;
	}

	/* The host has no synth: MIDI fails as without audiod (-ENOENT). */
	public static int midiPlay(byte[] data, int off, int len, int kind, int loops, int level,
	        int startMs) {
		return -2;
	}

	public static int midiStatus(int[] out) {
		return -2;
	}

	public static int midiStop(int track) {
		return -2;
	}

	public static int midiLevel(int track, int level) {
		return -2;
	}

	public static int midiDuration(byte[] data, int off, int len, int kind) {
		return -2;
	}

	/* The host has no jar scan: as the phone's for a jar that names nothing, unless the test
	   sets the bits. */
	public static final int SCAN_SCREEN_SIZE = 0x100;
	public static int scanBits;

	public static int keyScan(String jarPath) {
		return scanBits;
	}

	/* The phone's tjpgd here is the JDK's decoder, which also takes progressive JPEGs. */
	public static int jpegDecode(byte[] data, int off, int len, int[] pixels, int[] size) {
		java.awt.image.BufferedImage img;
		try {
			img = javax.imageio.ImageIO.read(new java.io.ByteArrayInputStream(data, off, len));
		} catch (IOException e) {
			return -1;
		}
		if (img == null)
			return -1;
		if (pixels == null) {
			size[0] = img.getWidth();
			size[1] = img.getHeight();
			return 0;
		}
		if (size[0] != img.getWidth() || size[1] != img.getHeight())
			return -1;
		img.getRGB(0, 0, size[0], size[1], pixels, 0, size[0]);
		for (int i = 0; i < size[0] * size[1]; i++)
			pixels[i] |= 0xFF000000;
		return 0;
	}
}
