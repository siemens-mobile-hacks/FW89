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

	private static boolean woken;

	/* getEvent() returns 0 at once, as on the phone. */
	public static void wake() {
		synchronized (events) {
			woken = true;
			events.notifyAll();
		}
	}

	public static int screenWidth() {
		return SCREEN_W;
	}

	public static int screenHeight() {
		return SCREEN_H;
	}

	public static int[] lastFlush;
	/* The screen as the phone's frame buffer holds it (javad's frame.c): flushes go into the
	   window, which starts as the whole screen; a new window makes the rest black. A window
	   shown larger than its canvas is scaled as frame.c scales it. */
	public static final int[] frame = new int[SCREEN_W * SCREEN_H];
	/* x, y, w, h, dw, dh */
	public static int[] lastWindow = {0, 0, SCREEN_W, SCREEN_H, SCREEN_W, SCREEN_H};

	public static boolean flushGame(int[] src, int[] screen, int stride, int x, int y, int w, int h) {
		if (x < 0 || y < 0 || w <= 0 || h <= 0 || x > lastWindow[2] - w || y > lastWindow[3] - h ||
		        stride < x + w || (long)stride * (y + h) > src.length)
			return false;
		for (int i = y; i < y + h; i++)
			System.arraycopy(src, i * stride + x, screen, i * SCREEN_W + x, w);
		flush(screen, y * SCREEN_W + x, SCREEN_W, x, y, w, h);
		return true;
	}

	public static void flush(int[] rgb, int offset, int scanlength, int x, int y, int w, int h) {
		lastFlush = new int[] {x, y, w, h, offset};
		int[] win = lastWindow;
		if (win[4] != win[2] || win[5] != win[3]) {
			int origin = offset - y * scanlength - x;
			for (int r = 0; r < win[5]; r++)
				for (int c = 0; c < win[4]; c++)
					frame[(r + win[1]) * SCREEN_W + c + win[0]] =
					        scaled(rgb, origin, scanlength, c, r) & 0xffffff;
			return;
		}
		for (int yy = Math.max(y, 0); yy < Math.min(y + h, win[3]); yy++)
			for (int xx = Math.max(x, 0); xx < Math.min(x + w, win[2]); xx++)
				frame[(yy + win[1]) * SCREEN_W + xx + win[0]] =
				        rgb[offset + (yy - y) * scanlength + xx - x] & 0xffffff;
	}

	/* Whether the window blends (frame.c's smooth). */
	public static boolean lastSmooth;

	/* frame.c's scale_axis: {first source pixel, quarters over the next} of destination pixel i;
	   without smooth {the nearest, 0}. */
	static int[] axis(int i, int s, int d) {
		if (!lastSmooth)
			return new int[] {(int)((2L * i + 1) * s / (2L * d)), 0};
		long a = (long)i * s, b = a + s, k = a / d, edge = (k + 1) * d;
		long q = b > edge ? ((b - edge) * 8 + s) / (2 * s) : 0;
		return q == 4 ? new int[] {(int)k + 1, 0} : new int[] {(int)k, (int)q};
	}

	/* frame.c's avg: the mean of every byte, rounded down. */
	static int avg(int a, int b) {
		return (a & b) + (((a ^ b) >>> 1) & 0x7f7f7f7f);
	}

	/* frame.c's blend: a and b weighted (4 - q) : q. */
	static int mix(int a, int b, int q) {
		int m = avg(a, b);
		return q == 2 ? m : q == 1 ? avg(a, m) : avg(m, b);
	}

	static int scaled(int[] rgb, int origin, int stride, int c, int r) {
		int[] win = lastWindow;
		int[] ax = axis(c, win[2], win[4]), ay = axis(r, win[3], win[5]);
		int top = row(rgb, origin + ay[0] * stride, ax);
		return ay[1] == 0 ? top : mix(top, row(rgb, origin + (ay[0] + 1) * stride, ax), ay[1]);
	}

	static int row(int[] rgb, int start, int[] ax) {
		int p = rgb[start + ax[0]];
		return ax[1] == 0 ? p : mix(p, rgb[start + ax[0] + 1], ax[1]);
	}

	public static boolean window(int w, int h, int x, int y, int dw, int dh, boolean smooth) {
		if (x < 0 || y < 0 || w <= 0 || h <= 0 || dw < w || dh < h || x + dw > SCREEN_W ||
		        y + dh > SCREEN_H)
			return false;
		int[] win = {x, y, w, h, dw, dh};
		if (java.util.Arrays.equals(win, lastWindow) && smooth == lastSmooth)
			return true;
		lastWindow = win;
		lastSmooth = smooth;
		for (int yy = 0; yy < SCREEN_H; yy++)
			for (int xx = 0; xx < SCREEN_W; xx++)
				if (xx < x || yy < y || xx >= x + dw || yy >= y + dh)
					frame[yy * SCREEN_W + xx] = 0;
		return true;
	}

	public static final int EV_PRESS = 1, EV_RELEASE = 2, EV_REPEAT = 3, EV_EXIT = 4, EV_FRONT = 5;

	public static void post(int type, int game, int digit, int role) {
		synchronized (events) {
			events.addElement(new int[] {type, game, digit, role});
			events.notifyAll();
		}
	}

	/* Far from System.currentTimeMillis(), as the phone's: a time of the wrong clock shows. */
	public static long monotonicMs() {
		return System.nanoTime() / 1000000;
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
				if (woken) {
					woken = false;
					return 0;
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

	/* Faults for the record stores' tests. Every byte written and every change of a name costs
	   one of budget (-1: no limit). When it is spent, the power goes (powerCut: this call and
	   every later one throws) or the flash is full (a write keeps what fitted and fails). */
	public static int budget = -1;
	public static boolean powerCut, closeFails, renameFails, readFails;

	private static int written = -1; /* the file opened last with WRITE */

	public static final class PowerCut extends Error {
	}

	private static void alive() {
		if (powerCut && budget == 0)
			throw new PowerCut();
	}

	private static void change() {
		alive();
		if (powerCut && budget > 0)
			budget--;
	}

	private static RandomAccessFile file(int fd) throws IOException {
		return (RandomAccessFile)FILES.elementAt(fd);
	}

	public static int open(String path, int mode) {
		if (mode == READ ? !new File(path).exists() : mode == WRITE || !new File(path).exists()) {
			if (mode == READ)
				return -2;
			change();
		}
		alive();
		try {
			RandomAccessFile f = new RandomAccessFile(path, mode == WRITE ? "rw" : "rws");
			if (mode == WRITE)
				f.setLength(0);
			FILES.addElement(f);
			if (mode == WRITE)
				written = FILES.size() - 1;
			return FILES.size() - 1;
		} catch (IOException e) {
			return -2;
		}
	}

	public static int read(int fd, byte[] b, int off, int len) {
		if (b.length == 0)
			return -22;
		if (readFails)
			return -5;
		alive();
		try {
			RandomAccessFile f = file(fd);
			int n = f.read(b, off, len);
			return n < 0 ? 0 : n;
		} catch (IOException e) {
			return -5;
		}
	}

	/* As the phone's: an array without elements is refused. */
	public static int write(int fd, byte[] b, int off, int len) {
		if (b.length == 0)
			return -22;
		alive();
		try {
			int fits = budget < 0 ? len : Math.min(len, budget);
			file(fd).write(b, off, fits);
			if (budget >= 0)
				budget -= fits;
			if (fits < len) {
				alive();
				return -28;
			}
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
		alive();
		try {
			RandomAccessFile f = file(fd);
			/* As sieffs on a full flash: a new file's end never got there. */
			if (closeFails && fd == written)
				f.setLength(f.length() / 2);
			f.close();
			return closeFails ? -28 : 0;
		} catch (IOException e) {
			return -5;
		}
	}

	public static int remove(String path) {
		change();
		return new File(path).delete() ? 0 : -2;
	}

	/* As sieffs: a name that is taken is refused. */
	public static int rename(String from, String to) {
		change();
		if (renameFails || new File(to).exists())
			return -17;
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
		change();
		try {
			file(fd).setLength(length);
			return 0;
		} catch (IOException e) {
			return -5;
		}
	}

	/* What the MIDlet asked of the phone's devices, for the tests. */
	public static int vibrated, vibraStrength, lit, tones;
	public static int[] lastTone;

	public static String rmsDir() {
		return System.getProperty("fw89.rms", "tmp/rms") + "/";
	}

	public static boolean vibrate(int ms, int strength) {
		vibrated = ms;
		vibraStrength = strength;
		return true;
	}

	public static void backlight(int ms) {
		lit++;
	}

	public static void playTone(int note, int ms, int volume) {
		tones++;
		lastTone = new int[] {note, ms, volume};
	}

	/* The host has no synth: MIDI fails as without audiod (-ENOENT). */
	/* The length every sound has (-2: none plays); the track playing has always just ended. */
	public static int midiMs = -2;
	private static int midiTrack;
	/* The state midiStatus() gives (audiod's; 1: playing), and what another thread does right
	   after it was read. */
	public static int midiState;
	public static volatile Runnable afterStatus;

	public static int midiPlay(byte[] data, int off, int len, int kind, int loops, int level,
	        int startMs) {
		return midiMs < 0 ? -2 : ++midiTrack;
	}

	public static int midiStatus(int[] out) {
		out[0] = midiState;
		int track = midiMs < 0 ? -2 : midiTrack;
		Runnable r = afterStatus;
		afterStatus = null;
		if (r != null)
			r.run();
		return track;
	}

	public static int midiStop(int track) {
		return -2;
	}

	public static int midiLevel(int track, int level) {
		return -2;
	}

	public static int midiDuration(byte[] data, int off, int len, int kind) {
		return midiMs;
	}

	/* The host has no jar scan: as the phone's for a jar that names nothing, unless the test
	   sets the bits. */
	public static final int SCAN_SCREEN_SIZE = 0x100;
	public static int scanBits;

	public static int keyScan(String jarPath) {
		return scanBits;
	}

	public static String link;

	/* A phone without a browser. */
	public static int openLink(String url) {
		if (!url.startsWith("tel:"))
			return -22;
		link = url;
		return 0;
	}

	public static boolean siemensPlatform;

	public static void siemensPlatform() {
		siemensPlatform = true;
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

	/* --- Drawing: the phone's services/java/src/gfx.c, as the Java loops it replaced --- */

	private static int blend(int src, int dst) {
		int a = src >>> 24;
		int na = 255 - a;
		int r = ((src >> 16 & 255) * a + (dst >> 16 & 255) * na) / 255;
		int g = ((src >> 8 & 255) * a + (dst >> 8 & 255) * na) / 255;
		int b = ((src & 255) * a + (dst & 255) * na) / 255;
		return 0xff000000 | r << 16 | g << 8 | b;
	}

	public static boolean collide(int[] p, int a, int au, int av, int[] q, int b,
	        int bu, int bv, int w, int h) {
		for (int y = 0; y < h; y++, a += av, b += bv)
			for (int x = 0; x < w; x++)
				if ((p[a + x * au] >>> 24) != 0 && (q[b + x * bu] >>> 24) != 0)
					return true;
		return false;
	}

	public static int imageCopy(int[] dst, int w, int h, int[] src, int sp, int du, int dv) {
		int flags = 0;
		for (int y = 0; y < h; y++, sp += dv)
			for (int x = 0; x < w; x++) {
				int p = src[sp + x * du];
				dst[y * w + x] = p;
				if (p >>> 24 != 255)
					flags |= p >>> 24 == 0 ? 1 : 2;
			}
		return flags;
	}

	public static void fill(int[] px, int scan, int x0, int y0, int x1, int y1, int argb) {
		for (int y = y0; y < y1; y++)
			for (int x = x0; x < x1; x++)
				px[y * scan + x] = argb >>> 24 == 255 ? argb : blend(argb, px[y * scan + x]);
	}

	public static boolean blit(int[] dst, int scan, int x0, int y0, int x1, int y1, int[] src,
	        int sp, int du, int dv, int alpha) {
		for (int y = y0; y < y1; y++) {
			for (int x = x0; x < x1; x++) {
				int p = src[sp + (x - x0) * du + (y - y0) * dv];
				int a = p >>> 24;
				if (alpha == 0)
					dst[y * scan + x] = 0xff000000 | p;
				else if (a == 255)
					dst[y * scan + x] = p;
				else if (alpha != 2 && a != 0)
					dst[y * scan + x] = blend(p, dst[y * scan + x]);
			}
		}
		return true;
	}

	public static int tiles(int[] dst, int scan, int x0, int y0, int x1, int y1,
	        int[] src, int sw, int mode, int tw, int th, int[] cells, int cols, int first,
	        int[] tiles, int ox, int oy) {
		return 0; /* Exercise the per-cell fallback. */
	}

	public static boolean blit16(int[] dst, int scan, int x0, int y0, int x1, int y1,
	        short[] src, int sp, int du, int dv, int format) {
		for (int y = y0; y < y1; y++)
			for (int x = x0; x < x1; x++) {
				int i = sp + (x - x0) * du + (y - y0) * dv;
				int p = NokiaGraphics.toArgb(src[i] & 0xffff, format);
				if (p >>> 24 != 0)
					dst[y * scan + x] = blend(p, dst[y * scan + x]);
			}
		return true;
	}

	private static void plot(int[] px, int scan, int cx0, int cy0, int cx1, int cy1, int x, int y,
	        int argb) {
		if (x >= cx0 && y >= cy0 && x < cx1 && y < cy1)
			px[y * scan + x] = argb;
	}

	private static final int LINE_SANE = 0x4000;

	/* C's lround(): halves away from zero. */
	private static int lround(double v) {
		return (int) (v < 0 ? -Math.floor(-v + 0.5) : Math.floor(v + 0.5));
	}

	public static void line(int[] px, int scan, int cx0, int cy0, int cx1, int cy1, int x0, int y0,
	        int x1, int y1, int argb, boolean dotted) {
		if (x0 < -LINE_SANE || x0 > LINE_SANE || y0 < -LINE_SANE || y0 > LINE_SANE ||
		    x1 < -LINE_SANE || x1 > LINE_SANE || y1 < -LINE_SANE || y1 > LINE_SANE) {
			double ax = x0, ay = y0, ddx = (double) x1 - ax, ddy = (double) y1 - ay;
			double t0 = 0, t1 = 1;
			double[] p = {-ddx, ddx, -ddy, ddy};
			double[] q = {ax - cx0, cx1 - 1 - ax, ay - cy0, cy1 - 1 - ay};
			for (int i = 0; i < 4; i++) {
				if (p[i] == 0) {
					if (q[i] < 0)
						return;
					continue;
				}
				double r = q[i] / p[i];
				if (p[i] < 0) {
					if (r > t1)
						return;
					if (r > t0)
						t0 = r;
				} else {
					if (r < t0)
						return;
					if (r < t1)
						t1 = r;
				}
			}
			x0 = lround(ax + t0 * ddx);
			y0 = lround(ay + t0 * ddy);
			x1 = lround(ax + t1 * ddx);
			y1 = lround(ay + t1 * ddy);
		}
		int dx = Math.abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
		int dy = -Math.abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
		int err = dx + dy;
		int n = 0;
		for (;;) {
			if (!dotted || (n++ & 1) == 0)
				plot(px, scan, cx0, cy0, cx1, cy1, x0, y0, argb);
			if (x0 == x1 && y0 == y1)
				break;
			int e2 = 2 * err;
			if (e2 >= dy) {
				err += dy;
				x0 += sx;
			}
			if (e2 <= dx) {
				err += dx;
				y0 += sy;
			}
		}
	}

	public static int textWidth(byte[] table, int first, int style, String str,
	        char[] data, int offset, int length) {
		return -1;
	}

	public static boolean text(int[] px, int scan, int cx0, int cy0, int cx1, int cy1,
	        byte[] table, byte[] pool, int first, String str, int x, int baseline, int style, int argb,
	        char[] data, int offset, int length) {
		/* Use Font's per-glyph reference renderer. */
		return false;
	}

	public static void glyph(int[] px, int scan, int cx0, int cy0, int cx1, int cy1, byte[] rows,
	        int off, int w, int h, int left, int top, boolean italic, boolean bold, int argb) {
		int rb = (w + 7) >> 3;
		for (int row = 0; row < h; row++) {
			int shear = italic ? (h - 1 - row) * 2 / (h > 1 ? h - 1 : 1) : 0;
			for (int col = 0; col < w; col++) {
				if ((rows[off + row * rb + (col >> 3)] & 0x80 >> (col & 7)) == 0)
					continue;
				plot(px, scan, cx0, cy0, cx1, cy1, left + col + shear, top + row, argb);
				if (bold)
					plot(px, scan, cx0, cy0, cx1, cy1, left + col + shear + 1, top + row, argb);
			}
		}
	}

	public static void triangle(int[] px, int scan, int cx0, int cy0, int cx1, int cy1, int x1,
	        int y1, int x2, int y2, int x3, int y3, int argb) {
		int ymin = Math.min(y1, Math.min(y2, y3)), ymax = Math.max(y1, Math.max(y2, y3));
		double[] span = new double[2];
		for (int y = ymin; y <= ymax; y++) {
			double yc = y + 0.5;
			span[0] = Double.MAX_VALUE;
			span[1] = -Double.MAX_VALUE;
			cross(x1, y1, x2, y2, yc, span);
			cross(x2, y2, x3, y3, yc, span);
			cross(x3, y3, x1, y1, yc, span);
			if (span[0] > span[1])
				continue;
			int x0 = (int)Math.ceil(span[0] - 0.5);
			int xe = (int)Math.floor(span[1] - 0.5);
			for (int x = x0; x <= xe; x++)
				plot(px, scan, cx0, cy0, cx1, cy1, x, y, argb);
		}
	}

	private static void cross(int ax, int ay, int bx, int by, double yc, double[] span) {
		double lo = Math.min(ay, by), hi = Math.max(ay, by);
		if (yc < lo || yc >= hi || by == ay)
			return;
		double x = ax + (yc - ay) * (bx - ax) / (by - ay);
		if (x < span[0])
			span[0] = x;
		if (x > span[1])
			span[1] = x;
	}

	private static boolean inEllipse(int ex, int ey, double a, double b, double ra, double rb) {
		double dx = (ex + 0.5 - a) / ra, dy = (ey + 0.5 - b) / rb;
		return dx * dx + dy * dy <= 1.0;
	}

	/* Whether the pixel centre (ex, ey) of the box lies in the arc that starts at startAngle
	   degrees (3 o'clock, clockwise like the screen's y) and spans arcAngle degrees: from the
	   start direction to the end direction (CLDC has no atan2). */
	private static boolean inArc(int ex, int ey, double a, double b, int startAngle, int arcAngle) {
		if (arcAngle >= 360 || arcAngle <= -360)
			return true;
		int span = arcAngle < 0 ? -arcAngle : arcAngle;
		int start = arcAngle < 0 ? startAngle + arcAngle : startAngle;
		double s0 = start * Math.PI / 180.0, s1 = (start + span) * Math.PI / 180.0;
		double ax = Math.cos(s0), ay = Math.sin(s0), bx = Math.cos(s1), by = Math.sin(s1);
		double vx = (ex + 0.5 - a) / a, vy = (ey + 0.5 - b) / b;
		double crossAB = ax * vy - ay * vx, crossVB = vx * by - vy * bx, crossBV = bx * vy - by * vx;
		if (span <= 180)
			return crossAB >= 0 && crossVB >= 0;
		return !(crossBV > 0 && -crossAB > 0);
	}

	public static void arc(int[] px, int scan, int cx0, int cy0, int cx1, int cy1, int x, int y,
	        int w, int h, int start, int arc, boolean fill, int argb) {
		double a = w / 2.0, b = h / 2.0;
		for (int yy = 0; yy < h; yy++) {
			for (int xx = 0; xx < w; xx++) {
				if (!inEllipse(xx, yy, a, b, a, b))
					continue;
				if (!fill && a > 1 && b > 1 && inEllipse(xx, yy, a, b, a - 1, b - 1))
					continue;
				if (inArc(xx, yy, a, b, start, arc))
					plot(px, scan, cx0, cy0, cx1, cy1, x + xx, y + yy, argb);
			}
		}
	}

	/* The host decodes PNGs with fw89.midp.Png's own Java path. */
	public static int pngDecode(byte[] zdata, int zlen, int w, int h, int depth, int color,
	        int interlace, int[] palette, byte[] trns, boolean hasTrans, int transColor, int[] px,
	        int zoff) {
		return -1;
	}
}
