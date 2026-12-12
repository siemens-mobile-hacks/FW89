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
