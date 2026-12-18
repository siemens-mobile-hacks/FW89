/* SPDX-License-Identifier: MIT */
/*
 * FW89's Java speed benchmark (doc/java.md, "Speed"): a fixed amount of work per test, timed
 * by the phone's clock. Prints "Bench: NAME MS ms" for each test, then "Bench: total MS ms" and
 * ends itself. The CPU tests run Java alone; the graphics tests draw into a mutable image of the
 * screen's size; "frames" paints the screen through repaint() and serviceRepaints(). Built into
 * test/java/bench.jar with tile.png (64x64, opaque) and ring.png (16x16, transparent).
 */
import java.io.InputStream;
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Font;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.lcdui.game.Sprite;
import javax.microedition.midlet.MIDlet;

public class BenchMIDlet extends MIDlet implements Runnable {
	private Screen screen;
	private long total;
	static int sink;

	public void startApp() {
		if (screen == null) {
			screen = new Screen();
			Display.getDisplay(this).setCurrent(screen);
			new Thread(this).start();
		}
	}

	public void pauseApp() {
	}

	public void destroyApp(boolean unconditional) {
	}

	private void report(String name, long start) {
		long ms = System.currentTimeMillis() - start;
		total += ms;
		StringBuffer line = new StringBuffer("Bench: ");
		line.append(name).append(' ').append(ms).append(" ms");
		System.out.println(line.toString());
	}

	public void run() {
		try {
			Thread.sleep(500);
			bench();
		} catch (Throwable t) {
			System.out.println("Bench: failed");
			System.out.println(t.toString());
		}
		notifyDestroyed();
	}

	private void bench() throws Exception {
		long t = System.currentTimeMillis();
		sink += sieve(20);
		report("sieve", t);

		t = System.currentTimeMillis();
		sink += calls(60000);
		report("calls", t);

		t = System.currentTimeMillis();
		sink += objects(20000);
		report("objects", t);

		t = System.currentTimeMillis();
		sink += arrays(40);
		report("arrays", t);

		t = System.currentTimeMillis();
		sink += longs(20000);
		report("longs", t);

		t = System.currentTimeMillis();
		sink += floats(5000);
		report("floats", t);

		t = System.currentTimeMillis();
		sink += strings(2000);
		report("strings", t);

		/* new String(byte[]) and getBytes(): the default encoding (microedition.encoding), and
		   both spellings of ISO 8859-1, of which phoneME's fast path takes only ISO8859_1. Not
		   in the total, which stays comparable with earlier runs. */
		byte[] text = new byte[64];
		for (int i = 0; i < text.length; i++)
			text[i] = (byte)(0x41 + i % 26);
		String[] encodings = {null, "ISO8859-1", "ISO8859_1"};
		String[] labels = {"bytes-default", "bytes-iso8859-1", "bytes-iso8859_1"};
		for (int e = 0; e < encodings.length; e++) {
			t = System.currentTimeMillis();
			sink += bytes(2000, text, encodings[e]);
			long ms = System.currentTimeMillis() - t;
			StringBuffer line = new StringBuffer("Bench: ");
			line.append(labels[e]).append(' ').append(ms).append(" ms");
			System.out.println(line.toString());
		}

		int w = screen.getWidth(), h = screen.getHeight();
		Image off = Image.createImage(w, h);
		Graphics g = off.getGraphics();
		Image tile = load("/tile.png");
		Image ring = load("/ring.png");
		int[] rgb = new int[32 * 32];
		for (int i = 0; i < rgb.length; i++)
			rgb[i] = (i & 1) == 0 ? 0x80ff0000 : 0xff00ff00;
		Image rgbImage = Image.createRGBImage(rgb, 32, 32, true);

		t = System.currentTimeMillis();
		for (int i = 0; i < 20; i++) {
			g.setColor(i * 0x010203);
			g.fillRect(0, 0, w, h);
		}
		report("fill-screen", t);

		t = System.currentTimeMillis();
		for (int i = 0; i < 3000; i++) {
			g.setColor(i * 0x050301);
			g.fillRect((i * 7) % w, (i * 13) % h, 10, 10);
		}
		report("fill-small", t);

		t = System.currentTimeMillis();
		for (int i = 0; i < 1000; i++) {
			g.setColor(i * 0x030507);
			g.drawLine((i * 7) % w, (i * 13) % h, (i * 11) % w, (i * 5) % h);
		}
		report("lines", t);

		t = System.currentTimeMillis();
		Font font = Font.getFont(Font.FACE_SYSTEM, Font.STYLE_PLAIN, Font.SIZE_MEDIUM);
		g.setFont(font);
		for (int i = 0; i < 300; i++) {
			g.setColor(i * 0x070301);
			g.drawString("JBench 0123", (i * 7) % w, (i * 13) % h, Graphics.TOP | Graphics.LEFT);
		}
		report("text", t);

		t = System.currentTimeMillis();
		for (int i = 0; i < 300; i++)
			g.drawImage(tile, (i * 7) % w, (i * 13) % h, Graphics.TOP | Graphics.LEFT);
		report("image-opaque", t);

		t = System.currentTimeMillis();
		for (int i = 0; i < 2000; i++)
			g.drawImage(ring, (i * 7) % w, (i * 13) % h, Graphics.TOP | Graphics.LEFT);
		report("image-alpha", t);

		t = System.currentTimeMillis();
		for (int i = 0; i < 300; i++)
			g.drawImage(rgbImage, (i * 7) % w, (i * 13) % h, Graphics.TOP | Graphics.LEFT);
		report("image-blend", t);

		t = System.currentTimeMillis();
		for (int i = 0; i < 300; i++)
			g.drawRegion(tile, 0, 0, 48, 32, Sprite.TRANS_ROT90 + (i & 1), (i * 7) % w,
			        (i * 13) % h, Graphics.TOP | Graphics.LEFT);
		report("region", t);

		t = System.currentTimeMillis();
		for (int i = 0; i < 300; i++)
			g.drawRGB(rgb, 0, 32, (i * 7) % w, (i * 13) % h, 32, 32, false);
		report("rgb", t);

		t = System.currentTimeMillis();
		for (int i = 0; i < 200; i++) {
			g.setColor(i * 0x030507);
			int x = (i * 7) % w, y = (i * 13) % h;
			g.fillTriangle(x, y, x + 40, y + 10, x + 15, y + 35);
		}
		report("triangles", t);

		t = System.currentTimeMillis();
		for (int i = 0; i < 20; i++) {
			g.setColor(i * 0x030507);
			g.fillArc((i * 7) % w, (i * 13) % h, 30, 30, 0, 360);
		}
		report("arcs", t);

		t = System.currentTimeMillis();
		for (int i = 0; i < 5; i++)
			sink += load("/tile.png").getWidth();
		report("png", t);

		System.out.println(scene(tile, ring, rgbImage, rgb));
		System.out.println(pngCheck());

		screen.off = off;
		t = System.currentTimeMillis();
		for (int i = 0; i < 50; i++) {
			screen.frame = i;
			screen.repaint();
			screen.serviceRepaints();
		}
		report("frames", t);

		StringBuffer line = new StringBuffer("Bench: total ");
		line.append(total).append(" ms");
		System.out.println(line.toString());
	}

	/* Every drawing primitive once, with a clip and a translation, into a fixed image: the hash
	   of its pixels must not change when the drawing code does ("Bench: scene HASH", then the
	   hash after each group of primitives, to find the one that changed). */
	static String scene(Image tile, Image ring, Image rgbImage, int[] rgb) {
		Image img = Image.createImage(120, 100);
		Graphics g = img.getGraphics();
		StringBuffer steps = new StringBuffer();
		g.setColor(0x336699);
		g.fillRect(-5, -5, 200, 200);
		g.translate(3, 2);
		g.setClip(2, 1, 110, 92);
		g.drawImage(tile, -20, -10, Graphics.TOP | Graphics.LEFT);
		g.drawImage(tile, 100, 90, Graphics.BOTTOM | Graphics.RIGHT);
		step(img, steps);
		for (int t = 0; t < 8; t++)
			g.drawRegion(tile, 3 + t, 5, 21, 13, t, 10 + t * 12, 60 - t * 3,
			        Graphics.TOP | Graphics.LEFT);
		step(img, steps);
		g.drawImage(ring, 40, 40, Graphics.VCENTER | Graphics.HCENTER);
		g.drawImage(ring, 105, -6, Graphics.TOP | Graphics.LEFT);
		for (int t = 0; t < 8; t++)
			g.drawRegion(ring, 1, 2, 13, 11, t, 4 + t * 13, 80, Graphics.TOP | Graphics.LEFT);
		step(img, steps);
		g.drawImage(rgbImage, 70, 20, Graphics.TOP | Graphics.LEFT);
		g.drawRGB(rgb, 3, 32, 50, 50, 20, 10, true);
		g.drawRGB(rgb, 0, 32, -4, 70, 25, 12, false);
		step(img, steps);
		g.setColor(0xff00ff);
		g.drawLine(0, 0, 119, 99);
		g.drawLine(119, 3, -10, 40);
		g.drawLine(30, 90, 30, -5);
		g.setStrokeStyle(Graphics.DOTTED);
		g.drawLine(5, 70, 115, 72);
		g.drawRect(8, 8, 30, 20);
		g.setStrokeStyle(Graphics.SOLID);
		step(img, steps);
		g.setColor(0x10e020);
		g.fillTriangle(60, 5, 110, 30, 75, 95);
		g.fillTriangle(-10, 50, 20, 20, 0, 99);
		step(img, steps);
		g.setColor(0xe0e020);
		g.fillArc(20, 20, 40, 30, 30, 200);
		g.drawArc(60, 50, 33, 25, -45, 270);
		step(img, steps);
		g.fillRoundRect(70, 70, 40, 20, 10, 8);
		g.drawRoundRect(5, 30, 30, 25, 12, 12);
		step(img, steps);
		g.setGrayScale(200);
		g.drawString("Scene 42", 2, 2, Graphics.TOP | Graphics.LEFT);
		g.setFont(Font.getFont(Font.FACE_SYSTEM, Font.STYLE_BOLD | Font.STYLE_ITALIC, Font.SIZE_LARGE));
		g.setColor(0x802010);
		g.drawString("Bold", 110, 90, Graphics.BOTTOM | Graphics.RIGHT);
		g.setFont(Font.getFont(Font.FACE_SYSTEM, Font.STYLE_UNDERLINED, Font.SIZE_SMALL));
		g.drawString("under", 60, 50, Graphics.BASELINE | Graphics.HCENTER);
		int h = step(img, steps);
		return new StringBuffer("Bench: scene ").append(Integer.toHexString(h)).append(" (")
		        .append(steps.toString()).append(')').toString();
	}

	/* The PNG decoder's cases that once went wrong (test/host/java/MidpTest.java has the same):
	   opaque white without tRNS, a tRNS colour, 16-bit samples. "Bench: png-check ok", or the
	   first case that failed. */
	static String pngCheck() {
		try {
			int[] p = pngPixels(2, 1, 8, 2, new byte[] {0, -1, -1, -1, 0, 0, 0}, null);
			if (p[0] != 0xffffffff || p[1] != 0xff000000 || p[2] != 0)
				return "Bench: png-check FAIL rgb white";
			p = pngPixels(2, 1, 8, 2, new byte[] {0, -1, -1, -1, 0, 0, 0}, new byte[6]);
			if (p[0] != 0xffffffff || p[1] != 0 || p[2] != 1)
				return "Bench: png-check FAIL rgb trns";
			p = pngPixels(1, 1, 8, 0, new byte[] {0, -1}, null);
			if (p[0] != 0xffffffff || p[1] != 0)
				return "Bench: png-check FAIL grey white";
			p = pngPixels(1, 1, 16, 2, new byte[] {0, 0x12, 0x34, (byte)0xab, (byte)0xcd, -1, 0}, null);
			if (p[0] != 0xff12abff)
				return "Bench: png-check FAIL rgb 16-bit";
			p = pngPixels(1, 1, 16, 0, new byte[] {0, (byte)0x80, 0}, null);
			if (p[0] != 0xff808080)
				return "Bench: png-check FAIL grey 16-bit";
		} catch (Exception e) {
			return "Bench: png-check FAIL exception";
		}
		return "Bench: png-check ok";
	}

	/* A PNG of the raw rows (each with its filter byte) in one stored deflate block, decoded:
	   its pixels, then 1 when the image counts as having transparency. */
	private static int[] pngPixels(int w, int h, int depth, int color, byte[] raw, byte[] trns)
	        throws Exception {
		java.io.ByteArrayOutputStream png = new java.io.ByteArrayOutputStream();
		png.write(new byte[] {(byte)0x89, 'P', 'N', 'G', 13, 10, 26, 10});
		chunk(png, 0x49484452, new byte[] {0, 0, 0, (byte)w, 0, 0, 0, (byte)h, (byte)depth,
		        (byte)color, 0, 0, 0});
		if (trns != null)
			chunk(png, 0x74524e53, trns);
		byte[] z = new byte[2 + 5 + raw.length + 4];
		z[0] = 0x78;
		z[1] = 0x01;
		z[2] = 1;
		z[3] = (byte)raw.length;
		z[5] = (byte)~raw.length;
		z[6] = (byte)0xff;
		System.arraycopy(raw, 0, z, 7, raw.length);
		chunk(png, 0x49444154, z);
		chunk(png, 0x49454e44, new byte[0]);
		byte[] data = png.toByteArray();
		Image img = Image.createImage(data, 0, data.length);
		int[] out = new int[w * h + 1];
		img.getRGB(out, 0, w, 0, 0, w, h);
		out[w * h] = isAlpha(img) ? 1 : 0;
		return out;
	}

	/* Whether drawing the image over white lets the white through somewhere. */
	private static boolean isAlpha(Image img) {
		Image over = Image.createImage(img.getWidth(), img.getHeight());
		over.getGraphics().drawImage(img, 0, 0, Graphics.TOP | Graphics.LEFT);
		int n = img.getWidth() * img.getHeight();
		int[] a = new int[n], b = new int[n];
		img.getRGB(a, 0, img.getWidth(), 0, 0, img.getWidth(), img.getHeight());
		over.getRGB(b, 0, img.getWidth(), 0, 0, img.getWidth(), img.getHeight());
		for (int i = 0; i < n; i++)
			if ((a[i] | 0xff000000) != b[i])
				return true;
		return false;
	}

	/* A PNG chunk; its CRC is left 0 (the decoder doesn't check it). */
	private static void chunk(java.io.ByteArrayOutputStream out, int type, byte[] body) {
		int n = body.length;
		out.write(n >>> 24);
		out.write(n >>> 16);
		out.write(n >>> 8);
		out.write(n);
		out.write(type >>> 24);
		out.write(type >>> 16);
		out.write(type >>> 8);
		out.write(type);
		out.write(body, 0, n);
		for (int i = 0; i < 4; i++)
			out.write(0);
	}

	private static int step(Image img, StringBuffer steps) {
		int[] out = new int[120 * 100];
		img.getRGB(out, 0, 120, 0, 0, 120, 100);
		int h = 0x811c9dc5;
		for (int i = 0; i < out.length; i++)
			h = (h ^ out[i]) * 0x01000193;
		if (steps.length() > 0)
			steps.append(' ');
		steps.append(Integer.toHexString(h));
		return h;
	}

	private Image load(String name) throws Exception {
		InputStream in = getClass().getResourceAsStream(name);
		byte[] buf = new byte[16384];
		int n = 0;
		for (int r; (r = in.read(buf, n, buf.length - n)) > 0;)
			n += r;
		in.close();
		return Image.createImage(buf, 0, n);
	}

	private static int sieve(int rounds) {
		boolean[] composite = new boolean[8192];
		int count = 0;
		for (int r = 0; r < rounds; r++) {
			for (int i = 0; i < composite.length; i++)
				composite[i] = false;
			count = 0;
			for (int i = 2; i < composite.length; i++) {
				if (composite[i])
					continue;
				count++;
				for (int j = i + i; j < composite.length; j += i)
					composite[j] = true;
			}
		}
		return count;
	}

	static class Node {
		int value;
		Node next;

		Node(int value, Node next) {
			this.value = value;
			this.next = next;
		}

		int get() {
			return value;
		}
	}

	static class Twice extends Node {
		Twice(int value) {
			super(value, null);
		}

		int get() {
			return value * 2;
		}
	}

	private static int add(int a, int b) {
		return a + b;
	}

	private static int calls(int n) {
		Node a = new Node(1, null), b = new Twice(2);
		int sum = 0;
		for (int i = 0; i < n; i++) {
			sum = add(sum, (i & 1) == 0 ? a.get() : b.get());
		}
		return sum;
	}

	private static int objects(int n) {
		Node list = null;
		int sum = 0;
		for (int i = 0; i < n; i++) {
			list = new Node(i, (i & 63) == 0 ? null : list);
			sum += list.value;
		}
		return sum;
	}

	private static int arrays(int rounds) {
		int[] a = new int[4096], b = new int[4096];
		int sum = 0;
		for (int r = 0; r < rounds; r++) {
			for (int i = 0; i < a.length; i++)
				a[i] = i * r;
			System.arraycopy(a, 0, b, 0, a.length);
			for (int i = 0; i < b.length; i += 7)
				sum += b[i];
		}
		return sum;
	}

	private static int longs(int n) {
		long x = 1;
		for (int i = 1; i < n; i++)
			x = x * 31 + i / 3 + (x >> 7);
		return (int)x;
	}

	private static int floats(int n) {
		float f = 1.5f;
		double d = 0.25;
		for (int i = 1; i < n; i++) {
			f = f * 1.0001f + i / 7.0f;
			d = d * 0.999 + Math.sqrt(i);
		}
		return (int)f + (int)d;
	}

	private static int bytes(int n, byte[] text, String encoding) throws Exception {
		int sum = 0;
		for (int i = 0; i < n; i++) {
			String str = encoding == null ? new String(text) : new String(text, encoding);
			byte[] back = encoding == null ? str.getBytes() : str.getBytes(encoding);
			sum += str.charAt(i & 63) + back[(i + 1) & 63];
		}
		return sum;
	}

	private static int strings(int n) {
		int sum = 0;
		for (int i = 0; i < n; i++) {
			StringBuffer s = new StringBuffer("item ");
			s.append(i).append(':').append(i * 3);
			String str = s.toString();
			for (int j = 0; j < str.length(); j++)
				sum += str.charAt(j);
		}
		return sum;
	}

	static final class Screen extends Canvas {
		Image off;
		int frame;

		protected void paint(Graphics g) {
			if (off == null) {
				g.setColor(0);
				g.fillRect(0, 0, getWidth(), getHeight());
				return;
			}
			g.drawImage(off, 0, 0, Graphics.TOP | Graphics.LEFT);
			g.setColor(0xffffff);
			g.fillRect(frame * 2, 0, 4, 4);
		}
	}
}
