/* SPDX-License-Identifier: MIT */
package fw89.midp;

import javax.bluetooth.DataElement;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.PrintStream;
import java.util.Arrays;
import java.util.Vector;

import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Command;
import javax.microedition.lcdui.CommandListener;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Displayable;
import javax.microedition.lcdui.Font;
import javax.microedition.lcdui.Form;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.lcdui.ImageItem;
import javax.microedition.lcdui.StringItem;
import javax.microedition.lcdui.TextField;
import javax.microedition.lcdui.game.GameCanvas;
import javax.microedition.lcdui.game.LayerManager;
import javax.microedition.lcdui.game.Sprite;
import javax.microedition.lcdui.game.TiledLayer;
import javax.microedition.media.Control;
import javax.microedition.media.Manager;
import javax.microedition.media.MediaException;
import javax.microedition.media.Player;
import javax.microedition.media.TimeBase;
import javax.microedition.media.protocol.ContentDescriptor;
import javax.microedition.media.protocol.DataSource;
import javax.microedition.media.protocol.SourceStream;
import javax.microedition.rms.InvalidRecordIDException;
import javax.microedition.rms.RecordComparator;
import javax.microedition.rms.RecordEnumeration;
import javax.microedition.rms.RecordFilter;
import javax.microedition.rms.RecordStore;
import javax.microedition.rms.RecordStoreException;
import javax.microedition.rms.RecordStoreNotFoundException;

import com.nokia.mid.ui.DirectGraphics;
import com.nokia.mid.ui.DirectUtils;
import com.nokia.mid.ui.FullCanvas;

/*
 * FW89's MIDP 2.0 classes on the host's JDK (tools/java/build_midp.py --host-classes, run by
 * test/host/java/test_midp.py): the parts that do not need the phone, driven through the host's
 * natives (test/host/java/fw89/midp/Native.java): the fonts, the graphics primitives, the PNG
 * decoder, the record stores, the jar and manifest readers, and a whole MIDlet (test/java/
 * hello.jar) run by the application manager with its events posted by this program, its
 * screen compared with a golden image by the Python test. Prints "ok <name>" per check and
 * exits with 1 at the first failure.
 *
 * Usage: MidpTest <tmp dir> <hello.jar> <a PNG> ; writes <tmp dir>/hello.ppm
 */
public final class MidpTest {
	private static int failures;
	private static String tmp;
	private static final PrintStream out = System.out;

	public static void main(String[] args) throws Exception {
		tmp = args[0];
		System.setProperty("fw89.rms", tmp + "/rms");
		mediaSources();
		fonts();
		graphics();
		png(args[2], args[3]);
		transforms();
		layers();
		recordStores();
		failures += javax.microedition.rms.StoreTest.run(tmp);
		failures += javax.microedition.lcdui.DisplayTest.run();
		failures += javax.microedition.lcdui.FormTest.run();
		failures += MediaTest.run();
		failures += javax.microedition.m3g.SceneTest.run();
		utf8();
		manifest();
		jar(args[1]);
		keys();
		vendors();
		bluetooth();
		midp2();
		failing();
		repeats();
		files();
		requests();
		midlet(args[1]);
		centring();
		scaling();
		siemens();
		if (failures != 0)
			System.exit(1);
		out.println("MidpTest: all passed");
	}

	private static void bluetooth() throws Exception {
		javax.bluetooth.UUID id = new javax.bluetooth.UUID(0x1101);
		javax.bluetooth.UUID full = new javax.bluetooth.UUID("0000110100001000800000805f9b34fb", false);
		check("Bluetooth UUID", id.equals(full) && id.hashCode() == full.hashCode() &&
		        new javax.bluetooth.UUID(id.toString(), false).equals(id));
		javax.bluetooth.DeviceClass d = new javax.bluetooth.DeviceClass(0x20020d);
		check("Bluetooth class", d.getMajorDeviceClass() == 512 && d.getMinorDeviceClass() == 12 &&
		        d.getServiceClasses() == 0x200000);
		DataElement list = new DataElement(DataElement.DATSEQ);
		DataElement n = new DataElement(DataElement.U_INT_4, 0xffffffffL);
		list.addElement(new DataElement(DataElement.UUID, id));
		list.insertElementAt(n, 0);
		check("SDP sequence", list.getSize() == 2 &&
		        ((java.util.Enumeration)list.getValue()).nextElement() == n &&
		        n.getLong() == 0xffffffffL && list.removeElement(n));
		byte[] bytes = new byte[8];
		DataElement wide = new DataElement(DataElement.U_INT_8, bytes);
		bytes[0] = 3;
		((byte[])wide.getValue())[1] = 4;
		byte[] copy = (byte[])wide.getValue();
		check("SDP copies", copy[0] == 0 && copy[1] == 0);
		try {
			new DataElement(DataElement.INT_1, 128);
			check("SDP overflow", false);
		} catch (IllegalArgumentException expected) {
		}
		try {
			javax.bluetooth.LocalDevice.getLocalDevice();
			check("no Java Bluetooth radio", false);
		} catch (javax.bluetooth.BluetoothStateException expected) {
		}
	}

	private static void check(String name, boolean ok) {
		if (ok)
			out.println("ok " + name);
		else {
			failures++;
			out.println("FAIL " + name);
		}
	}

	private static void check(String name, boolean ok, String detail) {
		if (!ok)
			out.println("   " + detail);
		check(name, ok);
	}

	private static int pixel(Image img, int x, int y) {
		int[] rgb = new int[img.getWidth() * img.getHeight()];
		img.getRGB(rgb, 0, img.getWidth(), 0, 0, img.getWidth(), img.getHeight());
		return rgb[y * img.getWidth() + x];
	}

	private static int pixel(int[] rgb, int scan, int x, int y) {
		return rgb[y * scan + x];
	}

	private static void fonts() {
		Font small = Font.getFont(Font.FACE_PROPORTIONAL, Font.STYLE_PLAIN, Font.SIZE_SMALL);
		Font medium = Font.getDefaultFont();
		Font large = Font.getFont(Font.FACE_SYSTEM, Font.STYLE_BOLD, Font.SIZE_LARGE);
		/* The heights are the ink's: the tallest glyph plus the descenders (build_midp.py). */
		check("font sizes", small.getHeight() == 14 && medium.getHeight() == 16 && large.getHeight() == 18,
		        small.getHeight() + " " + medium.getHeight() + " " + large.getHeight());
		int w = medium.stringWidth("Hello");
		check("font width", w > 20 && w < 60, "width " + w);
		int cyr = medium.stringWidth("\u041f\u0440\u0438\u0432\u0435\u0442");
		check("font cyrillic", cyr > 20 && cyr < 70, "width " + cyr);
		check("font advance", medium.charWidth('W') >= medium.charWidth('i') &&
		        medium.charWidth('i') > 0 && medium.charWidth('\u042f') > 0);
		check("font baseline", medium.getBaselinePosition() > medium.getHeight() / 2 &&
		        medium.getBaselinePosition() < medium.getHeight(), "baseline " +
		        medium.getBaselinePosition());
		check("font bold wider", large.charWidth('W') == Font.getFont(Font.FACE_SYSTEM,
		        Font.STYLE_PLAIN, Font.SIZE_LARGE).charWidth('W') + 1);
		check("font substring", medium.substringWidth("Hello", 1, 3) == medium.stringWidth("ell"));
		for (int style = 0; style < 8; style++) {
			Font styled = Font.getFont(Font.FACE_SYSTEM, style, Font.SIZE_MEDIUM);
			String sample = "xxHello\uffffyy";
			char[] chars = sample.toCharArray();
			check("width slice " + style, styled.charsWidth(chars, 2, 6) == styled.stringWidth("Hello?"));
			Image ref = Image.createImage(96, 24), slice = Image.createImage(96, 24);
			Graphics g = ref.getGraphics(), h = slice.getGraphics();
			g.setFont(styled);
			h.setFont(styled);
			int anchor = Graphics.HCENTER | Graphics.TOP;
			g.drawString("Hello?", 48, 1, anchor);
			h.drawChars(chars, 2, 6, 48, 1, anchor);
			check("drawChars slice " + style, java.util.Arrays.equals(ref.px, slice.px));
			java.util.Arrays.fill(slice.px, -1);
			h.drawSubstring(sample, 2, 6, 48, 1, anchor);
			check("drawSubstring slice " + style, java.util.Arrays.equals(ref.px, slice.px));
			check("font style " + style, styled.getStyle() == style &&
			        styled.stringWidth("Hello") == w + 5 * (style & 1));
		}
		check("wrapped lines", javax.microedition.lcdui.WrapTest.check());
		StringItem text = new StringItem("label", "hello", StringItem.BUTTON);
		text.setFont(large);
		check("string appearance", text.getFont() == large && text.getAppearanceMode() == StringItem.BUTTON);
		text.setFont(null);
		check("string font reset", text.getFont() == medium);
		javax.microedition.lcdui.Alert alert = new javax.microedition.lcdui.Alert("title");
		int initial = alert.getTimeout();
		alert.setTimeout(100);
		check("alert default", alert.getDefaultTimeout() == initial && alert.getTimeout() == 100);
		check("interactive gauge", new javax.microedition.lcdui.Gauge("label", true, 10, 1).isInteractive());
		check("font cache", Font.getDefaultFont() == medium && Font.getFont(0, 0, 8) == small);
	}

	private static void screenCopies(Display d) {
		Canvas canvas = new Canvas() {
			public void paint(Graphics g) {
				for (int y = 0; y < 16; y++)
					for (int x = 0; x < 16; x++) {
						g.setColor(0x101010 + y * 256 + x);
						g.fillRect(x, y, 1, 1);
					}
			}
		};
		d.setCurrent(canvas);
		d.runWork();
		int[][] cases = {{0, 0, 2, 1}, {2, 2, -3, -3}, {1, 0, 2, 0},
		                 {-2, -1, 4, 3}, {-12, 0, 14, 1}};
		for (int i = 0; i < cases.length; i++) {
			int[] c = cases[i];
			int[] before = d.screenPixels();
			canvas.copyArea(c[0], c[1], 10, 10, c[2] + 5, c[3] + 5, Graphics.HCENTER | Graphics.VCENTER);
			int[] after = d.screenPixels();
			boolean same = true;
			for (int y = 0; y < 16; y++)
				for (int x = 0; x < 16; x++) {
					int sx = x - c[2], sy = y - c[3];
					int want = before[y * d.sw + x];
					if (sx >= c[0] && sx < c[0] + 10 && sy >= c[1] && sy < c[1] + 10)
						want = sx < 0 || sy < 0 ? 0xff000000 : before[sy * d.sw + sx];
					same &= after[y * d.sw + x] == want;
				}
			check("screen copy " + c[2] + "," + c[3], same);
		}
	}

	private static void areaAndChoices() {
		Image sprite = Image.createRGBImage(new int[] {0, 0x80000000}, 2, 1, true);
		Image target = Image.createImage(2, 1);
		Graphics tg = target.getGraphics();
		tg.drawImage(sprite, 0, 0, 0);
		check("sprite on white stays opaque", !target.alpha && pixel(target, 0, 0) == 0xffffffff &&
		        pixel(target, 1, 0) == 0xff7f7f7f);
		tg.drawRegion(sprite, 0, 0, 2, 1, 2, 0, 0, 0);
		check("mirrored sprite stays opaque", !target.alpha && pixel(target, 0, 0) == 0xff7f7f7f);
		target = Image.fw89Mutable(2, 1, 0);
		target.getGraphics().drawImage(sprite, 0, 0, 0);
		check("transparent backing retained", target.alpha && pixel(target, 0, 0) == 0);

		Image mask = Image.createRGBImage(new int[] {0, -1}, 2, 1, true);
		mask.fw89PngAlpha(1, true);
		com.siemens.mp.lcdui.Image.setPixelColor(mask, 0, 0, 0x80000000);
		Image white = Image.createImage(2, 1);
		white.getGraphics().drawImage(mask, 0, 0, 0);
		check("edited mask blends partial alpha", pixel(white, 0, 0) == 0xff7f7f7f);

		Image area = Image.createImage(4, 4);
		Graphics ag = area.getGraphics();
		int[] a = ag.fw89Pixels();
		for (int i = 0; i < 16; i++)
			a[i] = i;
		ag.translate(1, 1);
		ag.setClip(1, 0, 2, 3);
		ag.copyArea(-1, -1, 3, 3, 3, 3, Graphics.RIGHT | Graphics.BOTTOM);
		check("copyArea clipped overlap", a[5] == 5 && a[6] == 1 && a[10] == 5 && a[15] == 10);
		ag.setClip(-1, -1, 4, 4);
		ag.copyArea(0, 0, 3, 3, -1, -1, 0);
		check("copyArea upwards", a[0] == 5 && a[5] == 5 && a[10] == 10);
		javax.microedition.lcdui.Choice[] widgets = {
		        new javax.microedition.lcdui.List("", 1), new javax.microedition.lcdui.ChoiceGroup("", 1)};
		for (int i = 0; i < widgets.length; i++) {
			javax.microedition.lcdui.Choice c = widgets[i];
			Font chosen = Font.getFont(Font.FACE_SYSTEM, Font.STYLE_BOLD, Font.SIZE_LARGE);
			c.append("a", null);
			c.setFont(0, chosen);
			c.insert(0, "b", null);
			check("choice font insert", c.getFont(1) == chosen && c.getFont(0) == Font.getDefaultFont());
			c.delete(0);
			c.setFont(0, null);
			check("choice font reset", c.getFont(0) == Font.getDefaultFont());
		}
	}

	private static void graphics() {
		areaAndChoices();
		Image img = Image.createImage(32, 24);
		Graphics g = img.getGraphics();
		g.setColor(0x112233);
		g.fillRect(0, 0, 32, 24);
		check("fillRect", pixel(img, 31, 23) == 0xff112233, Integer.toHexString(pixel(img, 31, 23)));
		g.setColor(0xffffff);
		g.drawLine(0, 0, 31, 23);
		check("drawLine", pixel(img, 0, 0) == 0xffffffff && pixel(img, 31, 23) == 0xffffffff &&
		        pixel(img, 16, 12) == 0xffffffff && pixel(img, 16, 11) != 0xffffffff);
		g.setColor(0xff0000);
		g.drawLine(-2000000000, 20, 2000000000, 20);
		check("drawLine far outside", pixel(img, 0, 20) == 0xffff0000 &&
		        pixel(img, 31, 20) == 0xffff0000 && pixel(img, 16, 19) != 0xffff0000);
		g.setColor(0x00ff00);
		g.drawRect(2, 2, 5, 5);
		check("drawRect", pixel(img, 2, 2) == 0xff00ff00 && pixel(img, 7, 7) == 0xff00ff00 &&
		        pixel(img, 3, 3) == 0xff112233 && pixel(img, 6, 6) == 0xff112233 &&
		        pixel(img, 8, 7) == 0xff112233);
		g.fillRect(10, 10, 3, 3);
		check("fillRect 2", pixel(img, 10, 10) == 0xff00ff00 && pixel(img, 12, 12) == 0xff00ff00 &&
		        pixel(img, 13, 12) != 0xff00ff00);
		g.setColor(0xff0000);
		g.fillArc(20, 2, 10, 10, 0, 90);
		/* The arc from 3 o'clock to 12 o'clock (counter-clockwise): the upper right quarter. */
		check("fillArc", pixel(img, 27, 4) == 0xffff0000 && pixel(img, 28, 9) != 0xffff0000 &&
		        pixel(img, 22, 4) != 0xffff0000, Integer.toHexString(pixel(img, 27, 4)) + " " +
		        Integer.toHexString(pixel(img, 28, 9)));
		g.setColor(0x0000ff);
		g.drawArc(20, 2, 10, 10, 180, 90);
		/* The lower left quarter: below the centre line on the left edge. */
		check("drawArc", pixel(img, 20, 8) == 0xff0000ff && pixel(img, 20, 5) != 0xff0000ff);
		g.setColor(0xaaaaaa);
		g.drawRoundRect(1, 14, 8, 8, 3, 3);
		check("drawRoundRect", pixel(img, 2, 14) == 0xffaaaaaa && pixel(img, 1, 15) == 0xffaaaaaa);
		g.setColor(0x123456);
		g.fillTriangle(20, 20, 30, 20, 20, 23);
		check("fillTriangle", pixel(img, 21, 21) == 0xff123456 && pixel(img, 25, 20) == 0xff123456 &&
		        pixel(img, 29, 22) != 0xff123456);
		/* Text: a glyph leaves ink. */
		g.setColor(0x000000);
		int before = 0;
		g.fillRect(0, 0, 8, 10);
		g.setColor(0xffffff);
		g.drawString("A", 0, 0, Graphics.TOP | Graphics.LEFT);
		int ink = 0;
		for (int y = 0; y < 10; y++)
			for (int x = 0; x < 8; x++)
				if (pixel(img, x, y) == 0xffffffff)
					ink++;
		check("drawString ink", ink > 8 && ink < 60, "ink " + ink);
		/* Alpha: a half-transparent red over white gives pink. */
		Image a = Image.createImage(2, 2);
		int[] argb = {0x80ff0000, 0x80ff0000, 0x80ff0000, 0x80ff0000};
		Graphics ga = a.getGraphics();
		ga.setColor(0xffffff);
		ga.fillRect(0, 0, 2, 2);
		ga.drawRGB(argb, 0, 2, 0, 0, 2, 2, true);
		int p = pixel(a, 0, 0);
		int r = p >> 16 & 255, gg = p >> 8 & 255;
		check("drawRGB alpha", r > 240 && gg > 100 && gg < 150, Integer.toHexString(p));
		/* Anchors: HCENTER | BOTTOM puts the string's centre 8 pixels above the bottom. */
		g.setColor(0x010101);
		g.drawString("IIII", 16, 24, Graphics.BOTTOM | Graphics.HCENTER);
		/* The font's box (16 px) ends at row 23: its ink is in the lower part of it, none above. */
		int inkRows = 0;
		for (int y = 8; y < 24; y++)
			for (int x = 10; x < 22; x++)
				if (pixel(img, x, y) == 0xff010101)
					inkRows++;
		boolean clean = true;
		for (int y = 0; y < 8 && clean; y++)
			for (int x = 10; x < 22; x++)
				if (pixel(img, x, y) == 0xff010101)
					clean = false;
		check("anchor", inkRows > 0 && clean, "ink " + inkRows);
		/* Clip and translate. */
		g.setClip(0, 0, 4, 4);
		g.translate(10, 10);
		check("clip", g.getClipX() == -10 && g.getClipWidth() == 4 && g.getTranslateX() == 10);
		g.setColor(0x777777);
		g.fillRect(-10, -10, 20, 20);
		check("clip fill", pixel(img, 0, 0) == 0xff777777 && pixel(img, 4, 0) != 0xff777777);
		/* MIDP 1.0's three values, each cut to 0..255; grey when they are equal. */
		g.setColor(300, 0x11, -5);
		check("setColor of three", g.getColor() == 0xff1100 && g.getRedComponent() == 255 &&
				g.getGreenComponent() == 0x11 && g.getBlueComponent() == 0);
		g.setColor(7, 7, 7);
		check("setColor of three, grey", g.getGrayScale() == 7);
		g.setColor(0x777777);
		g.translate(-10, -10);
		g.setClip(0, 0, 32, 24);
		/* A dashed line leaves gaps, a solid one does not. */
		int solid = 0, dashed = 0;
		g.setColor(0);
		g.setStrokeStyle(Graphics.SOLID);
		g.drawLine(0, 15, 31, 15);
		for (int x = 0; x < 32; x++)
			if (pixel(img, x, 15) == 0xff000000)
				solid++;
		g.setColor(0);
		g.setStrokeStyle(Graphics.DOTTED);
		g.drawLine(0, 16, 31, 16);
		for (int x = 0; x < 32; x++)
			if (pixel(img, x, 16) == 0xff000000)
				dashed++;
		check("stroke style", solid == 32 && dashed > 8 && dashed < 32, solid + " " + dashed);
		/* Gray scale: 128 gives 0x808080. */
		g.setGrayScale(128);
		check("gray", g.getGrayScale() == 128 && g.getRedComponent() == 128 &&
		        g.getGreenComponent() == 128 && g.getBlueComponent() == 128);
		g.setGrayScale(300);
		check("gray clamp", g.getGrayScale() == 255);
		g.setColor(0x123456);
		check("color components", g.getRedComponent() == 0x12 && g.getGreenComponent() == 0x34 &&
		        g.getBlueComponent() == 0x56 && g.getColor() == 0x123456);
		/* Immutable from mutable, and a copy. */
		Image copy = Image.createImage(img);
		check("createImage copy", !copy.isMutable() && copy.getWidth() == 32 && pixel(copy, 1, 1) ==
		        pixel(img, 1, 1));
		int[] rgb = new int[32 * 24];
		copy.getRGB(rgb, 0, 32, 0, 0, 32, 24);
		Image fromArray = Image.createImage(32, 24, rgb, 0, 32);
		check("createImage rgb", !fromArray.isMutable() && pixel(fromArray, 1, 1) == pixel(img, 1, 1));
		/* Errors. */
		boolean threw = false;
		try {
			img.getGraphics().drawString("x", 0, 0, Graphics.LEFT | Graphics.RIGHT | Graphics.TOP);
		} catch (IllegalArgumentException e) {
			threw = true;
		}
		check("bad anchor throws", threw);
		threw = false;
		try {
			img.getGraphics().drawString("x", 0, 0, Graphics.HCENTER | Graphics.VCENTER);
		} catch (IllegalArgumentException e) {
			threw = true;
		}
		check("VCENTER text throws", threw);
		threw = false;
		try {
			Graphics ig = img.getGraphics();
			ig.drawString("x", 0, 0, 0);
			ig.drawImage(copy, 0, 0, 0);
			ig.drawImage(copy, 16, 12, Graphics.HCENTER | Graphics.VCENTER);
		} catch (IllegalArgumentException e) {
			threw = true;
		}
		check("anchor 0 and VCENTER image accepted", !threw);
		threw = false;
		try {
			Image.createImage(-1, 5);
		} catch (IllegalArgumentException e) {
			threw = true;
		}
		check("negative size throws", threw);
		threw = false;
		try {
			copy.getGraphics();
		} catch (IllegalStateException e) {
			threw = true;
		}
		check("immutable graphics throws", threw);
		/* A resource of the class path: the fonts. */
		Image missing = null;
		try {
			missing = Image.createImage("/no/such/image.png");
		} catch (IOException e) {
		}
		check("missing image throws", missing == null);
	}

	/* A PNG of the raw rows given (each with its filter byte), decoded: its pixels, then 1 when
	   the image counts as having transparency. */
	private static int[] pngPixels(int w, int h, int depth, int color, byte[] raw, byte[] trns)
	        throws IOException {
		java.io.ByteArrayOutputStream png = new java.io.ByteArrayOutputStream();
		png.write(new byte[] {(byte)0x89, 'P', 'N', 'G', 13, 10, 26, 10});
		java.io.ByteArrayOutputStream ihdr = new java.io.ByteArrayOutputStream();
		java.io.DataOutputStream d = new java.io.DataOutputStream(ihdr);
		d.writeInt(w);
		d.writeInt(h);
		d.write(new byte[] {(byte)depth, (byte)color, 0, 0, 0});
		chunk(png, "IHDR", ihdr.toByteArray());
		if (trns != null)
			chunk(png, "tRNS", trns);
		java.util.zip.Deflater z = new java.util.zip.Deflater();
		z.setInput(raw);
		z.finish();
		byte[] buf = new byte[1024];
		int n = z.deflate(buf);
		/* Split inside the zlib header and include an empty chunk. */
		chunk(png, "IDAT", java.util.Arrays.copyOf(buf, 1));
		chunk(png, "IDAT", new byte[0]);
		chunk(png, "IDAT", java.util.Arrays.copyOfRange(buf, 1, n));
		chunk(png, "IEND", new byte[0]);
		byte[] data = png.toByteArray();
		Image img = Image.createImage(data, 0, data.length);
		int[] out = new int[w * h + 1];
		img.getRGB(out, 0, w, 0, 0, w, h);
		out[w * h] = img.alpha ? 1 : 0;
		return out;
	}

	private static void chunk(java.io.ByteArrayOutputStream out, String type, byte[] body)
	        throws IOException {
		java.io.DataOutputStream d = new java.io.DataOutputStream(out);
		java.util.zip.CRC32 crc = new java.util.zip.CRC32();
		crc.update(type.getBytes("ISO-8859-1"));
		crc.update(body);
		d.writeInt(body.length);
		d.write(type.getBytes("ISO-8859-1"));
		d.write(body);
		d.writeInt((int)crc.getValue());
	}

	private static void png(String path, String jpegPath) throws IOException {
		byte[] shortHeader = {(byte)137, 80, 78, 71, 13, 10, 26, 10,
		        0, 0, 0, 0, 73, 72, 68, 82, 0, 0, 0, 0};
		try {
			fw89.midp.Png.decode(shortHeader, 0, shortHeader.length);
			check("short IHDR", false);
		} catch (IOException expected) {
			check("short IHDR", true);
		}
		byte[] data = read(path);
		Image img = Image.createImage(data, 0, data.length);
		int w = img.getWidth(), h = img.getHeight();
		int[] rgb = new int[w * h];
		img.getRGB(rgb, 0, w, 0, 0, w, h);
		/* The test image (test_midp.py): 8x8, the top half red, the bottom blue, a transparent
		   corner pixel, one green pixel at (3, 4). */
		byte[] padded = new byte[data.length + 13];
		System.arraycopy(data, 0, padded, 7, data.length);
		Image offset = Image.createImage(padded, 7, data.length);
		Image partial = Image.createImage(new java.io.ByteArrayInputStream(data) {
			public int available() { return 1; }
			public int read(byte[] b, int off, int len) {
				return super.read(b, off, Math.min(3, len));
			}
		});
		final int[] closed = new int[1];
		Image.createImage(new java.io.ByteArrayInputStream(data) {
			public void close() {
				closed[0]++;
			}
		});
		check("an image's stream stays open", closed[0] == 0);
		Image unknown = Image.createImage(new java.io.ByteArrayInputStream(data) {
			public int available() { return 0; }
		});
		Image[] variants = {offset, partial, unknown};
		for (int i = 0; i < variants.length; i++) {
			int[] pixels = new int[w * h];
			variants[i].getRGB(pixels, 0, w, 0, 0, w, h);
			check("png slice or short stream", java.util.Arrays.equals(pixels, rgb));
		}
		check("png size", w == 8 && h == 8, w + "x" + h);
		check("png red", pixel(rgb, w, 0, 0) == 0xffff0000 && pixel(rgb, w, 7, 3) == 0xffff0000,
		        Integer.toHexString(pixel(rgb, w, 0, 0)));
		check("png blue", pixel(rgb, w, 0, 7) == 0xff0000ff && pixel(rgb, w, 7, 4) == 0xff0000ff);
		check("png green", pixel(rgb, w, 3, 4) == 0xff00ff00, Integer.toHexString(pixel(rgb, w, 3, 4)));
		check("png alpha", pixel(rgb, w, 7, 0) >>> 24 == 0 && img.alpha,
		        Integer.toHexString(pixel(rgb, w, 7, 0)));
		boolean threw = false;
		try {
			Image.createImage(new byte[] {1, 2, 3}, 0, 3);
		} catch (IOException e) {
			threw = true;
		}
		check("bad png throws", threw);

		/* Opaque white in an RGB or grey PNG without tRNS stays opaque (it once matched the
		   "no transparent colour" value); tRNS makes its colour transparent; 16-bit samples
		   give their high byte. */
		int[] p = pngPixels(2, 1, 8, 2, new byte[] {0, -1, -1, -1, 0, 0, 0}, null);
		check("png rgb white opaque", p[0] == 0xffffffff && p[1] == 0xff000000 && p[2] == 0,
		        Integer.toHexString(p[0]));
		p = pngPixels(2, 1, 8, 2, new byte[] {0, -1, -1, -1, 0, 0, 0}, new byte[] {0, 0, 0, 0, 0, 0});
		check("png rgb trns", p[0] == 0xffffffff && p[1] == 0 && p[2] == 1, Integer.toHexString(p[1]));
		p = pngPixels(1, 1, 8, 0, new byte[] {0, -1}, null);
		check("png grey white opaque", p[0] == 0xffffffff && p[1] == 0, Integer.toHexString(p[0]));
		p = pngPixels(1, 1, 16, 2, new byte[] {0, 0x12, 0x34, (byte)0xab, (byte)0xcd, -1, 0}, null);
		check("png rgb 16-bit", p[0] == 0xff12abff, Integer.toHexString(p[0]));
		p = pngPixels(1, 1, 16, 0, new byte[] {0, (byte)0x80, 0}, null);
		check("png grey 16-bit", p[0] == 0xff808080, Integer.toHexString(p[0]));

		/* A JPEG goes to javad's decoder (the JDK's here): data/halves.jpg is red, then blue. */
		byte[] jpg = read(jpegPath);
		Image j = Image.createImage(jpg, 0, jpg.length);
		int[] jrgb = new int[16 * 8];
		j.getRGB(jrgb, 0, 16, 0, 0, 16, 8);
		check("jpeg size", j.getWidth() == 16 && j.getHeight() == 8);
		check("jpeg colours", (pixel(jrgb, 16, 2, 4) & 0xffc0c0c0) == 0xffc00000
		        && (pixel(jrgb, 16, 13, 4) & 0xffc0c0c0) == 0xff0000c0,
		        Integer.toHexString(pixel(jrgb, 16, 2, 4)) + " " + Integer.toHexString(pixel(jrgb, 16, 13, 4)));
	}

	private static byte[] read(String path) throws IOException {
		InputStream in = new File(path).toURI().toURL().openStream();
		ByteArrayOutputStream out = new ByteArrayOutputStream();
		byte[] buf = new byte[4096];
		int n;
		while ((n = in.read(buf)) > 0)
			out.write(buf, 0, n);
		in.close();
		return out.toByteArray();
	}

	private static Image square(int c) {
		Image img = Image.createImage(4, 4);
		Graphics g = img.getGraphics();
		g.setColor(c);
		g.fillRect(0, 0, 4, 4);
		g.setColor(0xffffff);
		g.fillRect(0, 0, 1, 1);
		return img;
	}

	private static void siemensMap() {
		byte[] bits = {1, 2, 4, 8, 16, 32, 64, -128};
		byte[] mask = {-1, 63, -1, -4, 0, -1, 127, -1};
		byte[] map = {0, 1, 2, 3, 0, 2};
		com.siemens.mp.game.TiledBackground bg =
		        new com.siemens.mp.game.TiledBackground(bits, mask, map, 3, 2);
		com.siemens.mp.game.GraphicObjectManager gm = new com.siemens.mp.game.GraphicObjectManager();
		gm.addObject(bg);
		for (int k = -8; k <= 8; k++) {
			Image target = Image.createImage(37, 21);
			java.util.Arrays.fill(target.px, 0xff123456);
			bg.setPositionInMap(k * 7, -k * 5);
			gm.paint(target, k, -k);
			boolean matches = true;
			for (int y = 0; y < 21; y++) {
				for (int x = 0; x < 37; x++) {
					int mx = (x + 6 * k + 72) % 24, my = (y - 4 * k + 48) % 16;
					int tile = x < k || y < -k ? 0 : map[my / 8 * 3 + mx / 8];
					int expected = tile == 1 ? -1 : tile == 2 ? 0xff000000 : 0xff123456;
					int bit = 128 >> (mx & 7);
					if (tile == 3 && (mask[my & 7] & bit) != 0)
						expected = (bits[my & 7] & bit) != 0 ? 0xff000000 : -1;
					matches &= target.px[y * 37 + x] == expected;
				}
			}
			check("Siemens scrolling map " + k, matches);
		}
		com.siemens.mp.game.Sprite sp = new com.siemens.mp.game.Sprite(bits, 0, 8, 8, mask, 0, 1);
		bg.setVisible(false);
		gm.addObject(sp);
		Image im = Image.createImage(6, 4);
		java.util.Arrays.fill(im.px, 0xff123456);
		sp.setPosition(-2, -3);
		gm.paint(im, 0, 0);
		check("Siemens clipped sprite", im.px[2] == 0xff000000 && im.px[1] == -1 &&
		        im.px[5] == 0xff123456 && im.px[8] == 0xff123456);

		/* Two sprites of 8 x 1 in one array, their masks in another. */
		byte[] both = {0x55, 0, (byte)0xf0}, masks = {0, (byte)0x3c, 0x3c};
		sp = new com.siemens.mp.game.Sprite(both, 2, 8, 1, masks, 1, 1);
		gm = new com.siemens.mp.game.GraphicObjectManager();
		gm.addObject(sp);
		im = Image.createImage(8, 1);
		java.util.Arrays.fill(im.px, 0xff123456);
		gm.paint(im, 0, 0);
		int[] want = {0xff123456, 0xff123456, 0xff000000, 0xff000000, -1, -1, 0xff123456, 0xff123456};
		check("Siemens sprite from an offset", java.util.Arrays.equals(im.px, want));
		int[][] offsets = {{3, 0}, {-1, 0}, {0, 3}, {0, -1}, {Integer.MAX_VALUE, 0}};
		int refused = 0;
		for (int i = 0; i < offsets.length; i++) {
			try {
				new com.siemens.mp.game.Sprite(both, offsets[i][0], 8, 1, masks, offsets[i][1], 1);
			} catch (IllegalArgumentException e) {
				refused++;
			}
		}
		check("Siemens sprite outside its arrays", refused == offsets.length);
	}

	private static void transforms() {
		int[] argb = {0x00123456, -1, 0x7f345678, -2, -3, -4};
		Image mixed = Image.createRGBImage(argb, 3, 2, true);
		String[] order = {"012345", "345012", "210543", "543210", "031425", "304152", "251403", "524130"};
		int[] out = new int[7];
		for (int i = 0; i < order.length; i++) {
			Image r = Image.createImage(mixed, 0, 0, 3, 2, i);
			int stride = i < 4 ? 3 : 2;
			r.getRGB(out, 1, stride, 0, 0, stride, 6 / stride);
			for (int j = 0; j < 6; j++)
				check("ARGB transform " + i + " pixel " + j, out[1 + j] == argb[order[i].charAt(j) - '0']);
		}
		Image.createRGBImage(argb, 3, 2, false).getRGB(out, 0, 3, 0, 0, 3, 2);
		check("force opaque", out[0] == 0xff123456 && out[2] == 0xff345678);
		Image src = square(0xff0000);
		int[] rgb = new int[16];
		Image t = Image.createImage(src, 0, 0, 4, 4, Sprite.TRANS_ROT90);
		int w = t.getWidth();
		t.getRGB(rgb, 0, w, 0, 0, w, t.getHeight());
		/* Rotating 90 degrees clockwise (the screen's y is down) moves the top-left to the top-right. */
		check("rot90", pixel(rgb, w, 3, 0) == 0xffffffff, Integer.toHexString(pixel(rgb, w, 3, 0)));
		t = Image.createImage(src, 0, 0, 4, 4, Sprite.TRANS_MIRROR);
		t.getRGB(rgb, 0, w, 0, 0, w, t.getHeight());
		check("mirror", pixel(rgb, w, 3, 0) == 0xffffffff && pixel(rgb, w, 0, 0) == 0xffff0000);
		t = Image.createImage(src, 0, 0, 4, 4, Sprite.TRANS_ROT180);
		t.getRGB(rgb, 0, w, 0, 0, w, t.getHeight());
		check("rot180", pixel(rgb, w, 3, 3) == 0xffffffff, Integer.toHexString(pixel(rgb, w, 3, 3)));
		t = Image.createImage(src, 0, 0, 4, 4, Sprite.TRANS_MIRROR_ROT270);
		t.getRGB(rgb, 0, w, 0, 0, w, t.getHeight());
		/* mirror then rotate 270 (counterclockwise): the transpose. */
		check("mirror_rot270", pixel(rgb, w, 0, 0) == 0xffffffff && pixel(rgb, w, 3, 0) == 0xffff0000,
		        Integer.toHexString(pixel(rgb, w, 0, 0)));
		t = Image.createImage(src, 0, 0, 4, 4, Sprite.TRANS_MIRROR_ROT90);
		t.getRGB(rgb, 0, w, 0, 0, w, t.getHeight());
		check("mirror_rot90", pixel(rgb, w, 3, 3) == 0xffffffff && pixel(rgb, w, 0, 0) == 0xffff0000,
		        Integer.toHexString(pixel(rgb, w, 3, 3)));
		t = Image.createImage(src, 0, 0, 4, 4, Sprite.TRANS_MIRROR_ROT180);
		t.getRGB(rgb, 0, w, 0, 0, w, t.getHeight());
		check("mirror_rot180", pixel(rgb, w, 0, 3) == 0xffffffff, Integer.toHexString(pixel(rgb, w, 0, 3)));
		t = Image.createImage(src, 1, 1, 2, 2, Sprite.TRANS_NONE);
		check("sub image", t.getWidth() == 2 && t.getHeight() == 2 && !t.isMutable());
	}

	private static void tileChanges() {
		Image sheet = Image.createImage(4, 1);
		Graphics g = sheet.getGraphics();
		g.setColor(0x2468ac);
		g.fillRect(2, 0, 2, 1);
		TiledLayer map = new TiledLayer(2, 1, sheet, 2, 1);
		int id = map.createAnimatedTile(2);
		map.setCell(0, 0, id);
		map.setCell(1, 0, 1);
		map.paint(g);
		check("self draw snapshots each tile in order", sheet.px[0] == 0xff2468ac &&
		        sheet.px[3] == 0xff2468ac);
		map.setStaticTileSet(sheet, 1, 1);
		check("larger tile sheet retains animations", map.getAnimatedTile(id) == 2 &&
		        map.getCell(0, 0) == id && map.getWidth() == 2);
		g.setColor(0x124578);
		g.fillRect(1, 0, 1, 1);
		Image dst = Image.createImage(2, 1);
		map.paint(dst.getGraphics());
		check("tiles read the current sheet", dst.px[0] == 0xff124578 && dst.px[1] == 0xff2468ac);
		map.setStaticTileSet(sheet, 4, 1);
		check("fewer static tiles clear every cell", map.getCell(0, 0) == 0 && map.getCell(1, 0) == 0);
		boolean missing = false, invalid = false, outside = false;
		try {
			map.getAnimatedTile(id);
		} catch (IndexOutOfBoundsException expected) {
			missing = true;
		}
		try {
			map.setCell(0, 0, Integer.MIN_VALUE);
		} catch (IndexOutOfBoundsException expected) {
			invalid = true;
		}
		try {
			map.fillCells(0, 0, 3, 1, 1);
		} catch (IndexOutOfBoundsException expected) {
			outside = true;
		}
		check("invalid tile references and ranges", missing && invalid && outside &&
		        map.getCell(0, 0) == 0 && map.getCell(1, 0) == 0);
	}

	private static void layers() {
		tileChanges();
		Image tiles = Image.createImage(8, 4);
		Graphics g = tiles.getGraphics();
		g.setColor(0xff0000);
		g.fillRect(0, 0, 4, 4);
		g.setColor(0x00ff00);
		g.fillRect(4, 0, 4, 4);
		TiledLayer tl = new TiledLayer(3, 2, tiles, 4, 4);
		tl.setCell(0, 0, 1);
		tl.setCell(2, 1, 2);
		tl.fillCells(1, 0, 1, 2, 1);
		int animated = tl.createAnimatedTile(2);
		tl.setCell(0, 1, animated);
		check("tiled layer size", tl.getWidth() == 12 && tl.getHeight() == 8 && tl.getCell(0, 1) ==
		        animated && tl.getAnimatedTile(animated) == 2);
		Image view = Image.createImage(10, 8);
		Graphics clipped = view.getGraphics();
		clipped.translate(2, 1);
		clipped.setClip(0, 2, 5, 3);
		tl.setPosition(-2, -1);
		tl.paint(clipped);
		check("partial animated tile", view.px[42] == 0xff00ff00 && view.px[43] == 0xff00ff00 &&
		        view.px[44] == 0xffff0000 && view.px[36] == 0xffff0000);
		check("tile clip edges", view.px[41] == -1 && view.px[47] == -1 && view.px[62] == -1);
		tl.setPosition(0, 0);
		Sprite sprite = new Sprite(tiles, 4, 4);
		check("sprite frames", sprite.getRawFrameCount() == 2 && sprite.getWidth() == 4 &&
		        sprite.getFrameSequenceLength() == 2);
		sprite.setFrame(1);
		sprite.setPosition(4, 4);
		Sprite sprite2 = new Sprite(sprite);
		sprite2.setPosition(0, 0);
		check("sprite copy", sprite2.getFrame() == 1 && sprite2.getX() == 0);
		LayerManager lm = new LayerManager();
		lm.append(sprite);
		lm.append(tl);
		lm.append(sprite2);
		check("layer manager", lm.getSize() == 3 && lm.getLayerAt(0) == sprite &&
		        lm.getLayerAt(2) == sprite2);
		Image screen = Image.createImage(16, 16);
		Graphics sg = screen.getGraphics();
		sg.setColor(0);
		sg.fillRect(0, 0, 16, 16);
		lm.paint(sg);
		int[] rgb = new int[256];
		screen.getRGB(rgb, 0, 16, 0, 0, 16, 16);
		/* Painted from the highest index down: sprite2 (green, at 0, 0), the tiles over it (cell
		   (0, 0) is red), then the sprite (green, at 4, 4) over the red cell (1, 1). (0, 4) is the animated tile (green), (8, 4) the tile of cell (2, 1);
		   (12, 0) and (15, 15) are the background. */
		check("layer manager paint", pixel(rgb, 16, 1, 1) == 0xffff0000 && pixel(rgb, 16, 5, 1) ==
		        0xffff0000 && pixel(rgb, 16, 5, 5) == 0xff00ff00 && pixel(rgb, 16, 0, 4) == 0xff00ff00 &&
		        pixel(rgb, 16, 8, 4) == 0xff00ff00 && pixel(rgb, 16, 15, 15) == 0xff000000 &&
		        pixel(rgb, 16, 12, 0) == 0xff000000,
		        Integer.toHexString(pixel(rgb, 16, 1, 1)) + " " + Integer.toHexString(pixel(rgb, 16, 5, 1)));
		/* Collisions of opaque frames: their boxes, touching at an edge or a corner included. */
		check("sprite collision", !sprite.collidesWith(sprite2, false));
		sprite.setPosition(2, 2);
		check("sprite collision 2", sprite.collidesWith(sprite2, false) && sprite.collidesWith(sprite2, true));
		/* Frames whose top row alone is opaque: a pixel collision needs opaque pixels of both
		   in the overlap. */
		int[] dotRgb = new int[16];
		for (int i = 0; i < 4; i++)
			dotRgb[i] = 0xffffffff;
		Image dot = Image.createRGBImage(dotRgb, 4, 4, true);
		Sprite probe = new Sprite(dot);
		TiledLayer grid = new TiledLayer(2, 2, dot, 4, 4);
		check("empty tile collision", !probe.collidesWith(grid, false));
		int anim = grid.createAnimatedTile(1);
		grid.setCell(1, 1, anim);
		probe.setPosition(4, 5);
		check("clear tile collision", probe.collidesWith(grid, false) && !probe.collidesWith(grid, true));
		probe.setPosition(4, 4);
		check("animated tile hit", probe.collidesWith(grid, true));
		grid.setAnimatedTile(anim, 0);
		check("hidden animated tile", !probe.collidesWith(grid, false));
		probe.defineCollisionRectangle(0, 1, 4, 3);
		check("exclude top row", !probe.collidesWith(dot, 4, 4, true));
		probe.defineCollisionRectangle(0, -4, 4, 4);
		check("outside frame", probe.collidesWith(dot, 4, 0, false) && !probe.collidesWith(dot, 4, 0, true));
		probe.defineCollisionRectangle(0, 0, 4, 1);
		probe.setTransform(Sprite.TRANS_MIRROR_ROT180);
		Sprite bottom = new Sprite(dot);
		/* The mirrored frame stands on its reference pixel, (0, 0), now its lower left one. */
		bottom.setPosition(4, 4);
		check("mirrored hit", probe.collidesWith(bottom, true) && bottom.collidesWith(probe, true));
		int[] atlas = new int[12];
		atlas[9] = -1;
		Sprite cell = new Sprite(Image.createRGBImage(atlas, 6, 2, true), 3, 2);
		cell.setFrame(1);
		cell.setPosition(5, 5);
		Sprite point = new Sprite(Image.createImage(1, 1));
		for (int turn = 0; turn < 8; turn++) {
			Image seen = Image.createImage(12, 12);
			Graphics canvas = seen.getGraphics();
			canvas.setColor(0);
			canvas.fillRect(0, 0, 12, 12);
			cell.setTransform(turn);
			cell.paint(canvas);
			boolean matches = true;
			int count = 0;
			for (int i = 0; i < 144; i++) {
				point.setPosition(i % 12, i / 12);
				boolean hit = seen.px[i] == -1;
				if (hit)
					count++;
				matches &= cell.collidesWith(point, true) == hit && point.collidesWith(cell, true) == hit;
			}
			check("sheet collision " + turn, matches && count == 1);
		}
		Sprite a = new Sprite(dot), b = new Sprite(dot);
		a.setPosition(2, 2);
		b.setPosition(6, 5);
		check("sprites apart", !a.collidesWith(b, false) && !a.collidesWith(b, true));
		b.setPosition(5, 5);
		check("sprite box collision", a.collidesWith(b, false) && !a.collidesWith(b, true));
		b.setPosition(4, 2);
		check("sprite pixel collision", a.collidesWith(b, true));
		b.setPosition(3, 3);
		check("sprite pixel collision 2", !a.collidesWith(b, true) && a.collidesWith(b, false));
		b.setPosition(2, -2);
		check("sprite collision above", !a.collidesWith(b, false) && !a.collidesWith(b, true));
		sprite.setVisible(false);
		check("invisible sprite", !sprite.isVisible() && !sprite.collidesWith(sprite2, false) &&
		        !sprite2.collidesWith(sprite, true) && !sprite.collidesWith(tl, false));
		sprite.setVisible(true);
		sprite.setTransform(Sprite.TRANS_ROT90);
		check("sprite transform", sprite.getTransform() == Sprite.TRANS_ROT90);
		sprite.nextFrame();
		sprite.prevFrame();
		sprite.defineReferencePixel(1, 1);
		sprite.setRefPixelPosition(10, 10);
		/* (1, 1) of a 4 x 4 frame turned by 90 degrees is at (2, 1). */
		check("sprite reference", sprite.getX() == 8 && sprite.getY() == 9);
		failures += javax.microedition.lcdui.game.GameTest.run();
	}

	private static byte[] record(int n) throws IOException {
		ByteArrayOutputStream b = new ByteArrayOutputStream();
		DataOutputStream out = new DataOutputStream(b);
		out.writeInt(n);
		out.writeUTF("record " + n);
		return b.toByteArray();
	}

	private static int REC1;

	private static void recordStores() throws Exception {
		REC1 = record(1).length;
		String[] names = RecordStore.listRecordStores();
		for (int i = 0; names != null && i < names.length; i++)
			RecordStore.deleteRecordStore(names[i]);
		boolean threw = false;
		try {
			RecordStore.openRecordStore("none", false);
		} catch (RecordStoreNotFoundException e) {
			threw = true;
		}
		check("missing store throws", threw);
		RecordStore rs = RecordStore.openRecordStore("test", true);
		rs.setMode(RecordStore.AUTHMODE_PRIVATE, true);
		boolean denied = false;
		try {
			rs.setMode(RecordStore.AUTHMODE_ANY, false);
		} catch (SecurityException e) {
			denied = true;
		}
		check("RMS remains private", denied);
		check("new store", rs.getNumRecords() == 0 && rs.getName().equals("test") &&
		        rs.getVersion() == 1);
		check("same store twice", RecordStore.openRecordStore("test", true) == rs);
		rs.closeRecordStore();
		int id1 = rs.addRecord(record(1), 0, record(1).length);
		byte[] r2 = record(2);
		int id2 = rs.addRecord(r2, 0, r2.length);
		int id3 = rs.addRecord(record(3), 0, record(3).length);
		check("add records", id1 == 1 && id2 == 2 && id3 == 3 && rs.getNumRecords() == 3);
		byte[] got = rs.getRecord(2);
		byte[] expect = record(2);
		boolean same = got.length == expect.length;
		for (int i = 0; same && i < got.length; i++)
			same = got[i] == expect[i];
		check("get record", same && rs.getRecordSize(2) == expect.length);
		byte[] buf = new byte[100];
		int n = rs.getRecord(1, buf, 10);
		buf = new byte[100];
		n = rs.getRecord(1, buf, 10);
		same = n == record(1).length;
		for (int i = 0; same && i < n; i++)
			same = buf[10 + i] == record(1)[i];
		check("get record into buffer", same);
		rs.setRecord(2, record(22), 0, record(22).length);
		check("set record", rs.getRecord(2).length == record(22).length && rs.getNumRecords() == 3);
		rs.deleteRecord(3);
		check("delete record", rs.getNumRecords() == 2 && rs.getRecordIDs().length == 2);
		threw = false;
		try {
			rs.getRecord(3);
		} catch (javax.microedition.rms.InvalidRecordIDException e) {
			threw = true;
		}
		check("deleted record throws", threw);
		rs.closeRecordStore();
		rs = RecordStore.openRecordStore("test", false);
		check("reopen", rs.getNumRecords() == 2 && rs.getRecord(2).length == record(22).length &&
		        rs.getVersion() == 6, "version " + rs.getVersion());
		final RecordStore frs = rs;
		RecordEnumeration e = rs.enumerateRecords(new RecordFilter() {
			public boolean matches(byte[] candidate) {
				return candidate.length == REC1;
			}
		}, null, false);
		int count = 0;
		while (e.hasNextElement()) {
			e.nextRecord();
			count++;
		}
		check("enumeration filter", count == 1 && e.numRecords() == 1);
		e.destroy();
		e = rs.enumerateRecords(null, new RecordComparator() {
			public int compare(byte[] a, byte[] b) {
				return a.length == b.length ? RecordComparator.EQUIVALENT :
				        a.length < b.length ? RecordComparator.PRECEDES : RecordComparator.FOLLOWS;
			}
		}, false);
		int[] order = new int[2];
		for (int i = 0; i < 2; i++)
			order[i] = e.nextRecordId();
		check("enumeration comparator", order[0] == 1 && order[1] == 2, order[0] + " " + order[1]);
		e.reset();
		check("enumeration reset", e.nextRecordId() == 1 && e.hasNextElement() &&
		        !e.hasPreviousElement());
		e.nextRecord();
		check("enumeration previous", e.hasPreviousElement() && e.previousRecordId() == 1 &&
		        !e.hasPreviousElement());
		e.nextRecord();
		check("enumeration previous record", e.previousRecord().length == record(1).length);
		/* Chess Master reads its settings this way: the loop ends once every id came. */
		e.reset();
		count = 0;
		while (e.hasNextElement() && count < 10) {
			e.nextRecordId();
			count++;
		}
		check("enumeration nextRecordId moves on", count == 2, "" + count);
		threw = false;
		try {
			e.nextRecord();
		} catch (InvalidRecordIDException x) {
			threw = true;
		}
		check("enumeration end throws", threw);
		final Vector events = new Vector();
		rs.addRecordListener(new javax.microedition.rms.RecordListener() {
			public void recordAdded(RecordStore s, int id) {
				events.addElement("added " + id);
			}

			public void recordChanged(RecordStore s, int id) {
				events.addElement("changed " + id);
			}

			public void recordDeleted(RecordStore s, int id) {
				events.addElement("deleted " + id);
			}
		});
		rs.addRecord(record(4), 0, record(4).length);
		rs.deleteRecord(2);
		check("record listener", events.size() == 2 && "added 4".equals(events.elementAt(0)) &&
		        "deleted 2".equals(events.elementAt(1)));
		rs.closeRecordStore();
		/* A deleted record's bytes stay in the file while the live records outnumber the dead
		   ones; closing a store with at least as many dead as live records rewrites the file
		   without them. */
		long size = new File(tmp + "/rms/test.db").length();
		rs = RecordStore.openRecordStore("test", false);
		check("deleted record skipped", rs.getNumRecords() == 2 && rs.getRecordIDs()[1] == 4 &&
		        rs.getRecord(4).length == record(4).length &&
		        new File(tmp + "/rms/test.db").length() == size);
		rs.deleteRecord(4);
		rs.closeRecordStore();
		rs = RecordStore.openRecordStore("test", false);
		check("compacted", rs.getNumRecords() == 1 && new File(tmp + "/rms/test.db").length() < size,
		        size + " -> " + new File(tmp + "/rms/test.db").length());
		check("compaction keeps records", rs.getRecord(1).length == record(1).length);
		rs.closeRecordStore();
		names = RecordStore.listRecordStores();
		boolean listed = false;
		for (int i = 0; names != null && i < names.length; i++)
			if (names[i].equals("test"))
				listed = true;
		check("list stores", listed);
		RecordStore.deleteRecordStore("test");
		check("store gone", !new File(tmp + "/rms/test.db").exists());
		threw = false;
		try {
			RecordStore.deleteRecordStore("test");
		} catch (RecordStoreNotFoundException x) {
			threw = true;
		}
		check("delete missing store throws", threw);
		threw = false;
		try {
			new javax.microedition.lcdui.TextField("x", "y", 0, 0);
		} catch (IllegalArgumentException x) {
			threw = true;
		}
		check("text field size throws", threw);
	}

	private static void utf8() throws IOException {
		check("utf8 ascii", "HelloMIDlet $x".equals(Utf8.decode("HelloMIDlet $x".getBytes())));
		String all = "\u041f\u0440\u0438\u0432\u0435\u0442, \u00e4\u00f6\u00fc \u20ac \ud83d\ude00!";
		byte[] bytes = all.getBytes("UTF-8");
		check("utf8 two, three and four bytes", all.equals(Utf8.decode(bytes)), Utf8.decode(bytes));
		check("utf8 part of an array", "bc".equals(Utf8.decode("abcd".getBytes(), 1, 2)));
		check("utf8 cut at the end", "\u00e4\ufffd".equals(Utf8.decode(new byte[] {(byte)0xc3, (byte)0xa4,
		        (byte)0xc3})));
		check("utf8 bad bytes", "a\ufffd\ufffdb".equals(Utf8.decode(new byte[] {'a', (byte)0x80,
		        (byte)0xff, 'b'})));
		check("utf8 nothing", "".equals(Utf8.decode(new byte[0])));
	}

	private static void manifest() throws IOException {
		byte[] text = ("Manifest-Version: 1.0\r\nMIDlet-Name: FW89 Hello\r\nMIDlet-1: FW89 Hello, ,\r\n" +
		        " HelloMIDlet\r\nHello-Text: property from the manifest\r\nMicroEdition-Profile:\r\n" +
		        "  MIDP-2.0\r\nMIDlet-2: a, b, c\r\n\r\nName: x\r\n").getBytes();
		Manifest m = Manifest.parse(text);
		check("manifest", "FW89 Hello".equals(m.get("MIDlet-Name")) &&
		        "FW89 Hello, ,HelloMIDlet".equals(m.get("MIDlet-1")) &&
		        "property from the manifest".equals(m.get("Hello-Text")) &&
		        "MIDP-2.0".equals(m.get("MicroEdition-Profile")) && "a, b, c".equals(m.get("MIDlet-2")) &&
		        m.get("Name") == null && m.get("no such") == null, m.get("MIDlet-1"));
		check("midlet class", "HelloMIDlet".equals(Midp.midletClass(m.get("MIDlet-1"))) &&
		        Midp.midletClass("x") == null && Midp.midletClass("a,b") == null);
		check("midlet class as a path", "pkg.Main".equals(Midp.midletClass("Game, , pkg/Main")));
		/* A MIDP 1.0 suite's attributes in its .jad alone: the manifest's win. */
		File dir = new File(System.getProperty("java.io.tmpdir"), "fw89-jad-" + System.nanoTime());
		dir.mkdirs();
		File jad = new File(dir, "old.jad");
		FileOutputStream out = new FileOutputStream(jad);
		out.write(("MIDlet-Name: from the jad\r\n\r\nMIDlet-1: Old, /i.png, OldMIDlet\r\nLang: pl\r\n")
		        .getBytes());
		out.close();
		Manifest old = Manifest.parse("Manifest-Version: 1.0\r\nMIDlet-Name: Old\r\n".getBytes());
		old.addJad(new File(dir, "old.jar").getPath());
		Manifest none = Manifest.parse("MIDlet-Name: None\r\n".getBytes());
		none.addJad(new File(dir, "none.jar").getPath());
		jad.delete();
		File capitals = new File(dir, "CAPS.JAD");
		out = new FileOutputStream(capitals);
		out.write("MIDlet-1: Caps, , CapsMIDlet\n".getBytes());
		out.close();
		Manifest caps = Manifest.parse("MIDlet-Name: Caps\r\n".getBytes());
		caps.addJad(new File(dir, "CAPS.JAR").getPath());
		capitals.delete();
		check("jad of GAME.JAR", "Caps, , CapsMIDlet".equals(caps.get("MIDlet-1")));
		dir.delete();
		check("jad attributes", "Old".equals(old.get("MIDlet-Name")) && "OldMIDlet".equals(
		        Midp.midletClass(old.get("MIDlet-1"))) && "pl".equals(old.get("Lang")) &&
		        none.get("MIDlet-1") == null, old.get("MIDlet-1"));
		Canvas c = new Canvas() {
			protected void paint(Graphics g) {
			}
		};
		c.addCommand(null);
		c.removeCommand(null);
		check("null commands ignored", true);
	}

	/* A paint that asks for the next one and throws, each time: the keys still come. */
	private static void failing() {
		Display before = Display.instance();
		Display.install(new Display());
		final int[] n = new int[2];
		Display.instance().setCurrent(new Canvas() {
			protected void paint(Graphics g) {
				n[0]++;
				repaint();
				throw new IllegalStateException("on purpose");
			}

			protected void keyPressed(int key) {
				n[1]++;
			}
		});
		Native.post(Native.EV_PRESS, 0, 5, 0);
		Native.post(Native.EV_PRESS, 0, 5, 0);
		for (int i = 0; i < 10; i++) {
			try {
				Midp.step(Display.instance());
			} catch (IllegalStateException e) {
			}
		}
		Display.install(before);
		check("a failing paint lets the keys in", n[1] == 2 && n[0] >= 4, n[0] + " paints, " + n[1] + " keys");
	}

	/* A held key as the phone sends it: a press, and its own repeats every 150 ms after 500 ms. */
	private static void hold(Display d, int key, int ms, int[] n) throws InterruptedException {
		long start = Native.monotonicMs(), next = start + 500, now;
		d.handleEvent(1, key);
		while ((now = Native.monotonicMs()) < start + ms) {
			if (now >= next) {
				d.handleEvent(3, key);
				next += 150;
			}
			if (d.hasWork())
				d.runWork();
			Thread.sleep(5);
		}
		n[0] = (int)(now - start);
	}

	private static void repeats() throws Exception {
		Display before = Display.instance(), d = new Display();
		Display.install(d);
		final Vector at = new Vector();
		d.setCurrent(new Canvas() {
			protected void paint(Graphics g) {
			}

			protected void keyRepeated(int key) {
				at.addElement(new Long(Native.monotonicMs()));
			}
		});
		int[] took = new int[1];
		long start = Native.monotonicMs();
		hold(d, Canvas.KEY_NUM8, 1500, took);
		int n = at.size();
		boolean slow = n > 0 && ((Long)at.elementAt(0)).longValue() - start >= 600;
		check("a key held on a canvas repeats after 600 ms, then every 400 ms",
		        slow && n >= 1 && n <= 1 + (took[0] - 600) / 400, n + " in " + took[0] + " ms");
		d.handleEvent(2, Canvas.KEY_NUM8);
		Thread.sleep(450);
		if (d.hasWork())
			d.runWork();
		check("none after its release", at.size() == n, at.size() + " " + n);

		/* FW89's own screens keep the phone's repeats: a list scrolls with each. */
		javax.microedition.lcdui.List l = new javax.microedition.lcdui.List("l",
		        javax.microedition.lcdui.List.IMPLICIT, new String[] {"a", "b", "c", "d"}, null);
		d.setCurrent(l);
		int down = fw89.midp.Keys.code(-1, 5);
		d.handleEvent(1, down);
		d.handleEvent(3, down);
		check("a list takes each of the phone's repeats", l.getSelectedIndex() == 2,
		        "" + l.getSelectedIndex());
		d.handleEvent(2, down);
		Display.install(before);
	}

	private static void jar(String hello) throws IOException {
		com.siemens.mp.util.zip.ZipFile zip = new com.siemens.mp.util.zip.ZipFile(hello);
		com.siemens.mp.util.zip.ZipEntry entry = zip.getEntry("HelloMIDlet.class");
		java.util.zip.ZipFile reference = new java.util.zip.ZipFile(hello);
		java.util.zip.ZipEntry expected = reference.getEntry(entry.getName());
		check("Siemens ZIP fields", entry.getCrc() == expected.getCrc() &&
		        entry.getSize() == expected.getSize() && entry.getMethod() == expected.getMethod() &&
		        entry.getCompressedSize() == expected.getCompressedSize());
		byte[] raw = com.siemens.mp.ui.Image.GetByteArrayFromStream(zip.getInputStream(entry));
		check("Siemens stream bytes", raw.length == entry.getSize() && raw[0] == (byte)0xca);
		zip.close();
		check("closed ZIP name", hello.equals(zip.getName()));
		reference.close();
		File bad = File.createTempFile("fw89-bad", ".jar");
		try {
			byte[] end = new byte[22];
			end[0] = 80;
			end[1] = 75;
			end[2] = 5;
			end[3] = 6;
			end[10] = 1;
			end[19] = 127;
			FileOutputStream stream = new FileOutputStream(bad);
			stream.write(end);
			stream.close();
			try {
				new Jar(bad.getPath(), "bad");
				check("bad directory offset", false);
			} catch (IOException invalid) {
				check("bad directory offset", true);
			}
		} finally {
			bad.delete();
		}
		Jar jar = new Jar(hello, "hello");
		check("jar entries", jar.has("META-INF/MANIFEST.MF") && jar.has("HelloMIDlet.class") &&
		        jar.has("HelloMIDlet$HelloCanvas.class"));
		final boolean[] closed = new boolean[1];
		Manifest m = Manifest.read(new java.io.ByteArrayInputStream(jar.read("META-INF/MANIFEST.MF")) {
			public void close() {
				closed[0] = true;
			}
		});
		check("manifest stream closed", closed[0]);
		check("manifest optional", Manifest.read(null).get("MIDlet-1") == null);
		check("jar manifest", "HelloMIDlet".equals(Midp.midletClass(m.get("MIDlet-1"))) &&
		        "property from the manifest".equals(m.get("Hello-Text")));
		byte[] cls = jar.read("HelloMIDlet.class");
		check("jar class bytes", cls.length > 100 && cls[0] == (byte)0xca && cls[1] == (byte)0xfe &&
		        cls[2] == (byte)0xba && cls[3] == (byte)0xbe);
		Vector names = jar.list("HelloMIDlet");
		check("jar list", names.size() == 2, names.toString());
		boolean threw = false;
		try {
			jar.read("no such");
		} catch (IOException e) {
			threw = true;
		}
		check("jar missing entry throws", threw);
	}

	/* The vendor APIs (doc/java-vendor-api.md): Nokia's UI and sound, Samsung's, the
	   Siemens extras and the MIDP 2.0 members the corpus names. */
	private static void vendors() throws Exception {
		check("nokia transforms", NokiaGraphics.transform(0) == Image.TRANS_NONE &&
		        NokiaGraphics.transform(DirectGraphics.ROTATE_90) == Image.TRANS_ROT270 &&
		        NokiaGraphics.transform(DirectGraphics.ROTATE_270) == Image.TRANS_ROT90 &&
		        NokiaGraphics.transform(DirectGraphics.FLIP_HORIZONTAL) == Image.TRANS_MIRROR &&
		        NokiaGraphics.transform(DirectGraphics.FLIP_VERTICAL) == Image.TRANS_MIRROR_ROT180 &&
		        NokiaGraphics.transform(DirectGraphics.FLIP_HORIZONTAL | DirectGraphics.ROTATE_90) ==
		        Image.TRANS_MIRROR_ROT90 && NokiaGraphics.transform(DirectGraphics.FLIP_HORIZONTAL |
		        DirectGraphics.FLIP_VERTICAL) == Image.TRANS_ROT180 && NokiaGraphics.transform(45) == -1);
		/* A flip then a rotation by both ways gives the same pixels. */
		Image src = square(0xff0000);
		Image viaNokia = Image.createImage(4, 4), viaMidp = Image.createImage(4, 4);
		DirectUtils.getDirectGraphics(viaNokia.getGraphics()).drawImage(src, 0, 0, 0,
		        DirectGraphics.FLIP_VERTICAL | DirectGraphics.ROTATE_90);
		viaMidp.getGraphics().drawRegion(src, 0, 0, 4, 4, Image.TRANS_MIRROR_ROT270, 0, 0, 0);
		boolean same = true;
		for (int y = 0; y < 4; y++)
			for (int x = 0; x < 4; x++)
				same &= pixel(viaNokia, x, y) == pixel(viaMidp, x, y);
		/* Rotated a quarter left, the white corner (0, 0) goes to (0, 3); flipped, back to (0, 0). */
		check("nokia flip and rotate", same && pixel(viaNokia, 0, 0) == 0xffffffff &&
		        pixel(viaNokia, 0, 3) == 0xffff0000);
		Image rot = Image.createImage(4, 4);
		DirectUtils.getDirectGraphics(rot.getGraphics()).drawImage(src, 0, 0, 0,
		        DirectGraphics.ROTATE_90);
		check("nokia rotate 90 left", pixel(rot, 0, 3) == 0xffffffff && pixel(rot, 0, 0) == 0xffff0000);
		Image img = Image.createImage(4, 4);
		check("mutable image white", pixel(img, 2, 2) == 0xffffffff);
		DirectGraphics dg = DirectUtils.getDirectGraphics(img.getGraphics());
		packedPixels();
		short[] px4444 = {(short)0xf00f, 0x0f0f, (short)0xff00, 0x00f0};
		dg.drawPixels(px4444, true, 0, 2, 1, 1, 2, 2, 0, DirectGraphics.TYPE_USHORT_4444_ARGB);
		check("nokia 4444 pixels", pixel(img, 1, 1) == 0xff0000ff && pixel(img, 2, 1) ==
		        0xffffffff && pixel(img, 1, 2) == 0xffff0000 && pixel(img, 2, 2) == 0xffffffff,
		        Integer.toHexString(pixel(img, 1, 1)) + " " + Integer.toHexString(pixel(img, 1, 2)));
		short[] back = new short[4];
		dg.getPixels(back, 0, 2, 1, 1, 2, 2, DirectGraphics.TYPE_USHORT_565_RGB);
		check("nokia getPixels 565", back[0] == 0x001f && (back[2] & 0xffff) == 0xf800 &&
		        (back[1] & 0xffff) == 0xffff, Integer.toHexString(back[0]));
		Image poly = Image.createImage(8, 8);
		DirectUtils.getDirectGraphics(poly.getGraphics()).fillPolygon(new int[] {1, 6, 6, 1}, 0,
		        new int[] {1, 1, 6, 6}, 0, 4, 0xff00ff00);
		check("nokia fillPolygon", pixel(poly, 1, 1) == 0xff00ff00 && pixel(poly, 5, 5) ==
		        0xff00ff00 && pixel(poly, 6, 3) == 0xffffffff && pixel(poly, 0, 0) == 0xffffffff);
		DirectUtils.getDirectGraphics(poly.getGraphics()).fillTriangle(0, 0, 8, 0, 0, 8, 0x80000000);
		check("nokia translucent triangle", pixel(poly, 0, 0) == 0xff7f7f7f, Integer.toHexString(
		        pixel(poly, 0, 0)));
		Image clear = DirectUtils.createImage(3, 3, 0x00000000);
		check("nokia transparent image", clear.isMutable() && pixel(clear, 1, 1) == 0 &&
		        DirectUtils.getDirectGraphics(clear.getGraphics()).getNativePixelFormat() ==
		        DirectGraphics.TYPE_USHORT_4444_ARGB);
		FullCanvas fc = new FullCanvas() {
			protected void paint(Graphics g) {
			}
		};
		fc.addCommand(new Command("x", Command.OK, 1));
		check("nokia full canvas", FullCanvas.KEY_SOFTKEY1 == -6 && FullCanvas.KEY_UP_ARROW == -1 &&
		        fc.getWidth() == Native.SCREEN_W);
		Display none = Display.instance();
		Display.install(new Display());
		com.nokia.mid.sound.Sound snd = new com.nokia.mid.sound.Sound(440, 100);
		int tonesBefore = Native.tones;
		snd.play(1);
		check("nokia tone played", Native.tones == tonesBefore + 1);
		int during = snd.getState();
		Thread.sleep(110);
		while (Display.instance().hasWork())
			Display.instance().runWork();
		int afterOnce = snd.getState();
		Display.install(none);
		snd.play(0);
		int looping = snd.getState();
		snd.stop();
		check("nokia sound states", during == com.nokia.mid.sound.Sound.SOUND_PLAYING &&
		        afterOnce == com.nokia.mid.sound.Sound.SOUND_STOPPED &&
		        looping == com.nokia.mid.sound.Sound.SOUND_PLAYING && snd.getState() ==
		        com.nokia.mid.sound.Sound.SOUND_STOPPED);
		com.samsung.util.AudioClip clip = new com.samsung.util.AudioClip(
		        com.samsung.util.AudioClip.TYPE_MIDI, new byte[10], 0, 10);
		clip.play(1, 3);
		clip.stop();
		boolean noRes = false;
		try {
			new com.samsung.util.AudioClip(com.samsung.util.AudioClip.TYPE_MP3, "/no-such.mp3");
		} catch (IOException e) {
			noRes = true;
		}
		check("samsung audio clip", noRes && com.samsung.util.AudioClip.isSupported());
		Form f = new Form("items", new javax.microedition.lcdui.Item[] {new StringItem("a", "b"),
		        new javax.microedition.lcdui.DateField("when", javax.microedition.lcdui.DateField.DATE)});
		check("form with items", f.size() == 2 && f.get(1) instanceof javax.microedition.lcdui.DateField);
		byte[] gsm = com.siemens.mp.misc.StringConverter.Unicode2GSM("@a$\u00e0");
		check("gsm alphabet", gsm.length == 4 && gsm[0] == 0 && gsm[1] == 0x61 && gsm[2] == 2 &&
		        gsm[3] == 0x7f && com.siemens.mp.misc.StringConverter.GSM2Unicode(gsm).equals(
		        "@a$\u00e0"));
		Object p = com.siemens.mp.media.Manager.createPlayer("device://tone");
		check("siemens native player", p instanceof com.siemens.mp.media.NativePlayer);
		Object vc = ((com.siemens.mp.media.Player)p).getControl("VolumeControl");
		check("siemens control is MMAPI's too",
		        vc instanceof javax.microedition.media.control.VolumeControl &&
		        vc instanceof com.siemens.mp.media.control.VolumeControl);

		com.siemens.mp.pim.PIM pim = com.siemens.mp.pim.PIM.getInstance();
		check("no PIM serial formats", pim.supportedSerialFormats(1).length == 0);
		boolean unsupported = false;
		try {
			pim.fromSerialFormat(new java.io.ByteArrayInputStream(new byte[0]), "UTF-8");
		} catch (com.siemens.mp.pim.PIMException e) {
			unsupported = e.getReason() == com.siemens.mp.pim.PIMException.FEATURE_NOT_SUPPORTED;
		}
		check("PIM import unavailable", unsupported);
		boolean push = false;
		try {
			javax.microedition.io.PushRegistry.registerConnection("socket://:2345", "Hello", "*");
		} catch (javax.microedition.io.ConnectionNotFoundException unavailable) {
			push = true;
		}
		check("push unavailable", push && javax.microedition.io.PushRegistry.listConnections(false).length == 0 &&
		        !javax.microedition.io.PushRegistry.unregisterConnection("socket://:2345"));
		boolean noList = false;
		try {
			pim.openPIMList(com.siemens.mp.pim.PIM.CONTACT_LIST, com.siemens.mp.pim.PIM.READ_ONLY);
		} catch (com.siemens.mp.pim.PIMException e) {
			noList = true;
		}
		check("siemens pim has no lists", pim != null && noList
		        && pim.listPIMLists(com.siemens.mp.pim.PIM.CONTACT_LIST).length == 0);
		boolean noMedia = false;
		try {
			com.siemens.mp.media.Manager.createPlayer("no-such.mid");
		} catch (com.siemens.mp.media.MediaException e) {
			noMedia = true;
		}
		check("siemens missing resource player", noMedia);
	}

	/* The key codes of each set (fw89.midp.Keys); roles are enum fw89_role's: 1 left soft,
	   2 right soft, 3 centre, 4 up, 5 down, 6 left, 7 right. */
	private static void keys() {
		Canvas c = new Canvas() {
			protected void paint(Graphics g) {
			}
		};
		Keys.use(Keys.SIEMENS);
		check("key digits", Midp.key(0, 5, 0) == Canvas.KEY_NUM5 && Midp.key(0, 100, 0) ==
		        Canvas.KEY_STAR && Midp.key(0, 101, 0) == Canvas.KEY_POUND);
		check("siemens codes", Midp.key(0, -1, 1) == -1 && Midp.key(0, -1, 2) == -4 &&
		        Midp.key(5, -1, 3) == -26 && Midp.key(1, -1, 4) == -59 && Midp.key(2, -1, 5) == -60 &&
		        Midp.key(3, -1, 6) == -61 && Midp.key(4, -1, 7) == -62 && Midp.key(0, -1, 15) == 0);
		check("siemens actions", c.getGameAction(-59) == Canvas.UP && c.getGameAction(-60) ==
		        Canvas.DOWN && c.getGameAction(-61) == Canvas.LEFT && c.getGameAction(-62) ==
		        Canvas.RIGHT && c.getGameAction(-26) == Canvas.FIRE && c.getGameAction(-1) ==
		        Canvas.FIRE && c.getGameAction(-4) == Canvas.FIRE && c.getGameAction(-11) == 0 &&
		        c.getGameAction(Canvas.KEY_NUM2) == Canvas.UP && c.getGameAction(Canvas.KEY_NUM5) ==
		        Canvas.FIRE && c.getGameAction(Canvas.KEY_NUM1) == Canvas.GAME_A &&
		        c.getKeyCode(Canvas.UP) == -59 && c.getKeyCode(Canvas.FIRE) == -26 &&
		        c.getKeyCode(Canvas.GAME_D) == Canvas.KEY_NUM9);
		/* The stock S75's and EL71's (doc/java-siemens-keys.md). */
		check("siemens names and extra keys", "Softkey 1".equals(c.getKeyName(-1)) &&
		        "NAVI-UP".equals(c.getKeyName(-59)) && "NAVI-CENTER".equals(c.getKeyName(-26)) &&
		        "5".equals(c.getKeyName(Canvas.KEY_NUM5)) && "-99".equals(c.getKeyName(-99)) &&
		        Midp.key(0, -1, 14) == -11 && Midp.key(0, -1, 12) == -13 && Midp.key(0, -1, 13) == -14,
		        c.getKeyName(-1));
		Keys.use(Keys.NOKIA);
		check("nokia codes", Midp.key(0, -1, 1) == -6 && Midp.key(0, -1, 2) == -7 &&
		        Midp.key(5, -1, 3) == -5 && Midp.key(1, -1, 4) == -1 && Midp.key(2, -1, 5) == -2 &&
		        Midp.key(3, -1, 6) == -3 && Midp.key(4, -1, 7) == -4 && c.getGameAction(-1) ==
		        Canvas.UP && c.getGameAction(-5) == Canvas.FIRE && c.getGameAction(-6) == 0 &&
		        Midp.key(0, -1, 14) == -10 && Midp.key(0, -1, 12) == 0);
		Keys.use(Keys.MOTOROLA);
		check("motorola codes", Midp.key(0, -1, 1) == -21 && Midp.key(0, -1, 2) == -22 &&
		        Midp.key(5, -1, 3) == -20 && Midp.key(1, -1, 4) == -1 && Midp.key(2, -1, 5) == -6 &&
		        Midp.key(3, -1, 6) == -2 && Midp.key(4, -1, 7) == -5 && c.getGameAction(-6) ==
		        Canvas.DOWN);
		/* keyscan.h's bits: 1 Siemens codes, 2 Nokia's, 4 Motorola's; 0x10 the Siemens API,
		   0x20 Nokia's, 0x40 Motorola's, 0x80 Samsung's. */
		check("key set choice", Keys.choose(0x03, null) == Keys.SIEMENS &&
		        Keys.choose(0x12, null) == Keys.SIEMENS && Keys.choose(0x14, null) == Keys.SIEMENS &&
		        Keys.choose(0x32, null) == Keys.NOKIA && Keys.choose(0x52, null) == Keys.NOKIA &&
		        Keys.choose(0x112, null) == Keys.SIEMENS && Keys.choose(0x20, null) == Keys.NOKIA &&
		        Keys.choose(0x80, null) == Keys.NOKIA && Keys.choose(0x40, null) == Keys.MOTOROLA &&
		        Keys.choose(0x04, null) == Keys.MOTOROLA && Keys.choose(0x06, null) == Keys.NOKIA &&
		        Keys.choose(0x10, null) == Keys.SIEMENS && Keys.choose(0, null) == Keys.SIEMENS &&
		        Keys.choose(-2, null) == Keys.SIEMENS && Keys.choose(0x02, " Siemens") ==
		        Keys.SIEMENS && Keys.choose(0x01, "nokia") == Keys.NOKIA);
		/* D68: Bombus and its mods get the Siemens set; another suite of the class does not. */
		check("Bombus gets the Siemens keys", Keys.knownSiemens("midlet.Bombus", "Evgs") &&
		        Keys.knownSiemens("midlet.BombusMod", "Evgs and ad") &&
		        Keys.knownSiemens("midlet.Bombus", " Evgs, ad") &&
		        !Keys.knownSiemens("midlet.Bombus", "Someone") &&
		        !Keys.knownSiemens("midlet.Other", "Evgs") && !Keys.knownSiemens(null, null));
		Keys.use(Keys.SIEMENS);
	}

	/* A MIDlet of the class path (hello.jar) through the application manager: the events are
	   posted by the main thread; the screen is written as a PPM for the Python test. */
	/* MIDP 2.0 members the stock games use (doc/java-siemens-api.md). */
	private static void midp2() throws Exception {
		Image src = square(0xff0000);
		Image dst = Image.createImage(4, 4);
		Graphics g = dst.getGraphics();
		g.drawRegion(src, 0, 0, 4, 4, Sprite.TRANS_ROT90, 0, 0, Graphics.TOP | Graphics.LEFT);
		Image ref = Image.createImage(src, 0, 0, 4, 4, Sprite.TRANS_ROT90);
		boolean same = true;
		for (int y = 0; y < 4; y++) {
			for (int x = 0; x < 4; x++)
				same &= pixel(dst, x, y) == pixel(ref, x, y);
		}
		check("drawRegion as createImage", same);
		g.drawRegion(src, 1, 1, 2, 2, Sprite.TRANS_NONE, 4, 4, Graphics.BOTTOM | Graphics.RIGHT);
		check("drawRegion anchor", pixel(dst, 2, 2) == 0xffff0000);
		boolean threw = false;
		try {
			g.drawRegion(dst, 0, 0, 1, 1, 0, 0, 0, 0);
		} catch (IllegalArgumentException e) {
			threw = true;
		}
		check("drawRegion onto itself", threw);

		Image rgb = Image.createRGBImage(new int[] {0x80ff0000, 0xff00ff00}, 2, 1, true);
		check("createRGBImage alpha", !rgb.isMutable() && pixel(rgb, 0, 0) == 0x80ff0000);
		rgb = Image.createRGBImage(new int[] {0x80ff0000, 0xff00ff00}, 2, 1, false);
		check("createRGBImage opaque", pixel(rgb, 0, 0) == 0xffff0000);

		Command c = new Command("Go", "Go now", Command.OK, 1);
		check("command long label", c.getLongLabel().equals("Go now") && c.getLabel().equals("Go"));
		check("font getFont", Font.getFont(Font.FONT_STATIC_TEXT) != null);
		/* Compiled into every jar: MIDP's values, or stock jars' fonts throw. */
		check("font size constants", Font.SIZE_SMALL == 8 && Font.SIZE_MEDIUM == 0 && Font.SIZE_LARGE == 16 &&
		        Font.getFont(Font.FACE_PROPORTIONAL, Font.STYLE_BOLD, 0).getHeight() > 0);

		javax.microedition.media.Player p = javax.microedition.media.Manager.createPlayer(
		        new java.io.ByteArrayInputStream(new byte[4]), "audio/midi");
		final Vector events = new Vector();
		p.addPlayerListener(new javax.microedition.media.PlayerListener() {
			public void playerUpdate(javax.microedition.media.Player pl, String ev, Object d) {
				events.addElement(ev);
			}
		});
		p.start();
		sleep(50);
		check("player events", events.contains(javax.microedition.media.PlayerListener.STARTED) &&
		        events.contains(javax.microedition.media.PlayerListener.END_OF_MEDIA), events.toString());
		check("player volume control",
		        p.getControl("VolumeControl") instanceof javax.microedition.media.control.VolumeControl &&
		        p.getControl("VideoControl") == null);
		javax.microedition.media.control.StopTimeControl stop =
		        (javax.microedition.media.control.StopTimeControl)p.getControl("StopTimeControl");
		stop.setStopTime(0);
		p.start();
		sleep(50);
		check("stop time", p.getState() == javax.microedition.media.Player.PREFETCHED &&
		        events.contains(javax.microedition.media.PlayerListener.STOPPED_AT_TIME) &&
		        stop.getStopTime() == Long.MAX_VALUE);
		p.deallocate();
		p.close();
		check("player closed", p.getState() == javax.microedition.media.Player.CLOSED);

		fw89.midp.MidiPlayer midi = new fw89.midp.MidiPlayer("audio/midi", null, fw89.midp.MidiSound.SMF);
		midi.setLoopCount(-1);
		midi.setStopTime(100000);
		midi.start();
		midi.positionChanged(99);
		check("stop pending", midi.getState() == javax.microedition.media.Player.STARTED);
		midi.setMediaTime(110000);
		check("seek past stop", midi.getState() == javax.microedition.media.Player.PREFETCHED &&
		        midi.getStopTime() == Long.MAX_VALUE);
		midi.close();

		byte[] smf = {'M','T','h','d',0,0,0,6,0,0,0,1,0,96,'M','T','r','k',0,0,0,15,
		        0,-1,3,3,'A','B','C',0,-1,2,4,'2','0','2','6'};
		p = javax.microedition.media.Manager.createPlayer(new java.io.ByteArrayInputStream(smf), "audio/midi");
		p.realize();
		javax.microedition.media.control.MetaDataControl meta =
		        (javax.microedition.media.control.MetaDataControl)p.getControl("MetaDataControl");
		check("MIDI metadata", meta.getKeys().length == 2 && "ABC".equals(meta.getKeyValue("title")) &&
		        "2026".equals(meta.getKeyValue("copyright")) && meta.getKeyValue("author") == null);
		p.close();

		final int[] traversed = new int[1];
		javax.microedition.lcdui.CustomItem ci = new javax.microedition.lcdui.CustomItem("ci") {
			protected int getMinContentWidth() { return 10; }
			protected int getMinContentHeight() { return 10; }
			protected int getPrefContentWidth(int h) { return 20; }
			protected int getPrefContentHeight(int w) { return 20; }
			protected void paint(Graphics gr, int w, int h) { gr.fillRect(0, 0, w, h); }
			protected boolean traverse(int dir, int vw, int vh, int[] inout) {
				traversed[0]++;
				return false;
			}
		};
		Form f = new Form("ci");
		f.append(ci);
		check("custom item", ci.getPreferredWidth() >= 20 && f.size() == 1);

		for (int i = 0; i < CLASSES.length; i++) {
			boolean found;
			try {
				Class.forName(CLASSES[i]);
				found = true;
			} catch (ClassNotFoundException e) {
				found = false;
			}
			check("class " + CLASSES[i], found);
		}
		threw = false;
		try {
			javax.microedition.io.Connector.open("sms://+123");
		} catch (javax.microedition.io.ConnectionNotFoundException e) {
			threw = true;
		}
		check("no sms connection", threw);
	}

	/* Classes stock jars name that FW89 must have, even unused (a missing interface fails the
	   MIDlet's own class). */
	private static final String[] CLASSES = {
		"com.siemens.mp.lcdui.XListStateListener", "com.siemens.mp.lcdui.KeyDispatcher",
		"com.siemens.mp.effect.EffectPlayer", "com.siemens.mp.effect.EffectManager",
		"javax.microedition.io.file.FileSystemListener", "javax.microedition.io.file.IllegalModeException",
		"javax.microedition.media.control.VideoControl", "javax.microedition.media.control.RecordControl",
		"javax.microedition.rms.RecordStoreNotOpenException", "javax.wireless.messaging.MessageListener",
		"javax.wireless.messaging.MultipartMessage", "javax.wireless.messaging.MessagePart",
		"com.siemens.mp.io.ConnectionListener", "com.siemens.mp.media.Manager",
		"com.siemens.mp.util.zip.ZipFile", "com.siemens.mp.m55.Ledcontrol",
		"com.siemens.mp.lcdui.OptionsMenu",
	};

	/* JSR-75 on a directory standing for /data ("0:/"); no card. */
	private static void files() throws Exception {
		File data = new File(tmp + "/data");
		data.mkdirs();
		System.setProperty("fw89.root0", data.getPath());
		System.setProperty("fw89.root1", tmp + "/nocard");
		java.util.Enumeration roots = javax.microedition.io.file.FileSystemRegistry.listRoots();
		check("file roots", roots.hasMoreElements() && "0:/".equals(roots.nextElement()) &&
		        !roots.hasMoreElements());

		javax.microedition.io.file.FileConnection dir = (javax.microedition.io.file.FileConnection)
		        javax.microedition.io.Connector.open("file:///0:/Books/");
		check("file is siemens", dir instanceof com.siemens.mp.io.file.FileConnection);
		check("dir absent", !dir.exists());
		dir.mkdir();
		check("dir made", dir.isDirectory() && new File(data, "Books").isDirectory());
		javax.microedition.io.file.FileConnection fc = (javax.microedition.io.file.FileConnection)
		        javax.microedition.io.Connector.open("file:///0:/Books/a.txt");
		fc.create();
		OutputStream os = fc.openOutputStream();
		os.write("hello world".getBytes());
		os.close();
		check("file size", fc.fileSize() == 11 && fc.exists() && !fc.isDirectory());
		check("file names", fc.getName().equals("a.txt") && fc.getPath().equals("/0:/Books/") &&
		        fc.getURL().equals("file:///0:/Books/a.txt"), fc.getPath());
		os = fc.openOutputStream(6);
		os.write("there".getBytes());
		os.close();
		File full = new File(data, "Books/full.txt");
		javax.microedition.io.file.FileConnection cut = (javax.microedition.io.file.FileConnection)
		        javax.microedition.io.Connector.open("file:///0:/Books/full.txt");
		cut.create();
		os = cut.openOutputStream();
		os.write(new byte[100]);
		Native.closeFails = true;
		boolean told = false;
		try {
			os.close();
		} catch (IOException e) {
			told = true;
		}
		boolean bitmap = false;
		try {
			Bitmaps.writeBmp(Image.createImage(4, 4), full.getPath());
		} catch (IOException e) {
			bitmap = true;
		}
		Native.closeFails = false;
		os.close();
		full.delete();
		check("a full flash at the close is an IOException", told && bitmap, told + " " + bitmap);
		InputStream is = fc.openInputStream();
		byte[] b = new byte[32];
		int n = is.read(b);
		is.close();
		check("file read", new String(b, 0, n).equals("hello there"), new String(b, 0, n));
		fc.truncate(5);
		check("file truncate", fc.fileSize() == 5);
		new File(data, "Books/sub").mkdir();
		java.util.Vector names = new java.util.Vector();
		for (java.util.Enumeration e = dir.list(); e.hasMoreElements();)
			names.addElement(e.nextElement());
		check("file list", names.size() == 2 && names.contains("a.txt") && names.contains("sub/"),
		        names.toString());
		check("file filter", !dir.list("*.TXT", false).nextElement().equals("sub/"));
		names.removeAllElements();
		for (java.util.Enumeration e = dir.list("*.*", false); e.hasMoreElements();)
			names.addElement(e.nextElement());
		check("*.* is everything", names.size() == 2 && names.contains("sub/"), names.toString());
		check("dir size", dir.directorySize(false) == 5);
		fc.rename("b.txt");
		javax.microedition.io.file.FileConnection books = (javax.microedition.io.file.FileConnection)
		        javax.microedition.io.Connector.open("file:///0:/Books");
		check("a directory's name ends in a slash", books.getName().equals("Books/") &&
		        dir.getName().equals("Books/"), books.getName() + " " + dir.getName());
		check("file rename", fc.getName().equals("b.txt") && new File(data, "Books/b.txt").exists());
		dir.setFileConnection("sub");
		check("set file connection", dir.getURL().equals("file:///0:/Books/sub/"), dir.getURL());
		dir.setFileConnection("..");
		check("set file connection up", dir.getURL().equals("file:///0:/Books/"), dir.getURL());
		javax.microedition.io.file.FileConnection ro = (javax.microedition.io.file.FileConnection)
		        javax.microedition.io.Connector.open("file:///0:/Books/b.txt", javax.microedition.io.Connector.READ);
		boolean threw = false;
		try {
			ro.delete();
		} catch (javax.microedition.io.file.IllegalModeException e) {
			threw = true;
		}
		check("file read only", threw);
		fc.delete();
		check("file delete", !fc.exists());
		fc.close();
		threw = false;
		try {
			fc.exists();
		} catch (javax.microedition.io.file.ConnectionClosedException e) {
			threw = true;
		}
		check("file closed", threw);
		threw = false;
		try {
			javax.microedition.io.Connector.open("file:///9:/x");
		} catch (javax.microedition.io.ConnectionNotFoundException e) {
			threw = true;
		}
		check("file bad root", threw);

		com.siemens.mp.io.File sf = new com.siemens.mp.io.File();
		int fd = sf.open("a:/c.bin");
		sf.write(fd, new byte[] {1, 2, 3}, 0, 3);
		check("siemens file", sf.length(fd) == 3 && com.siemens.mp.io.File.exists("0:/c.bin") == 1);
		sf.close(fd);
		int foreign = Native.open(data.getPath() + "/c.bin", Native.READ_WRITE);
		int refused = 0;
		for (int i = 0; i < 7; i++) {
			int which = i == 6 ? fd : foreign;
			try {
				if (i == 0)
					sf.read(which, new byte[1], 0, 1);
				else if (i == 1)
					sf.write(which, new byte[1], 0, 1);
				else if (i == 2)
					sf.seek(which, 0);
				else if (i == 3)
					sf.length(which);
				else if (i == 4)
					com.siemens.mp.io.File.truncate(which, 0);
				else
					sf.close(which);
			} catch (IOException e) {
				refused++;
			}
		}
		check("siemens file takes only its own descriptors", refused == 7 && Native.length(foreign) == 3,
		        "" + refused);
		Native.close(foreign);
		siemensCopies();
		check("siemens file inside", com.siemens.mp.io.File.checkFileName("x.dat") ==
		        com.siemens.mp.io.File.INSIDE_STORAGE_PATH);

		Image img = square(0x00ff00);
		com.siemens.mp.lcdui.Image.writeImageToFile(img, "0:/sq.bmp", com.siemens.mp.lcdui.Image.FILE_BMP);
		byte[] bmp = Bitmaps.readFile(data.getPath() + "/sq.bmp");
		check("bmp written", bmp.length == 54 + 4 * 12 && bmp[0] == 'B' && bmp[54 + 3 * 12 + 1] == (byte)0xff,
		        "" + bmp.length);
		Image scaled = com.siemens.mp.lcdui.Image.clipAndScaleImage(img, 0, 0, 2, 2, 8, 8);
		check("clip and scale", scaled.getWidth() == 8 && pixel(scaled, 1, 1) == 0xffffffff &&
		        pixel(scaled, 7, 7) == 0xff00ff00);
	}

	private static boolean copies(String from, String to) {
		try {
			return com.siemens.mp.io.File.copy(from, to) == 1;
		} catch (IOException e) {
			return false;
		}
	}

	private static void siemensCopies() throws Exception {
		com.siemens.mp.io.File f = new com.siemens.mp.io.File();
		int fd = f.open("0:/from.bin");
		f.write(fd, new byte[3000], 0, 3000);
		f.close(fd);
		boolean onto = copies("0:/from.bin", "0:/FROM.bin".toLowerCase());
		fd = f.open("0:/from.bin");
		check("a copy onto itself keeps the file", onto && f.length(fd) == 3000, "" + f.length(fd));
		f.close(fd);
		check("a copy", copies("0:/from.bin", "0:/to.bin") && com.siemens.mp.io.File.exists("0:/to.bin") == 1);
		com.siemens.mp.io.File.delete("0:/to.bin");
		Native.readFails = true;
		boolean read = copies("0:/from.bin", "0:/to.bin");
		Native.readFails = false;
		boolean left = com.siemens.mp.io.File.exists("0:/to.bin") == 1;
		Native.budget = 1500;
		boolean full = copies("0:/from.bin", "0:/to.bin");
		Native.budget = -1;
		left |= com.siemens.mp.io.File.exists("0:/to.bin") == 1;
		Native.closeFails = true;
		boolean closed = copies("0:/from.bin", "0:/to.bin");
		Native.closeFails = false;
		check("a failed copy says so and leaves nothing", !read && !full && !closed && !left, read + " " +
		        full + " " + closed + " " + left);
	}

	private static void siemens() throws Exception {
		com.siemens.mp.game.Vibrator.startVibrator();
		check("continuous vibration", Native.vibrated == -1 && Native.vibraStrength == 100);
		com.siemens.mp.game.Vibrator.stopVibrator();
		check("cancel vibration", Native.vibrated == 0);
		com.samsung.util.Vibration.start(2, 3);
		check("samsung vibration", Native.vibrated == 2000 && Native.vibraStrength == 60);
		com.nokia.mid.ui.DeviceControl.startVibra(35, 123);
		check("nokia vibration", Native.vibrated == 123 && Native.vibraStrength == 35);
		Native.lit = 0;
		com.siemens.mp.game.Light.setLightOn();
		check("siemens light", Native.lit == 1);
		com.siemens.mp.effect.EffectPlayer ep = com.siemens.mp.effect.EffectManager.createPlayer(1);
		ep.setMaxPlayTime(500);
		ep.start();
		check("siemens effect", Native.lit == 2);

		Image img = Image.createImage(8, 2);
		com.siemens.mp.game.ExtendedImage ei = new com.siemens.mp.game.ExtendedImage(img);
		ei.clear((byte)0);
		ei.setPixel(3, 1, (byte)1);
		check("extended image", ei.getPixel(3, 1) == 1 && ei.getPixel(2, 1) == 0 &&
		        pixel(img, 3, 1) == 0xff000000);

		com.siemens.mp.game.MelodyComposer mc = new com.siemens.mp.game.MelodyComposer();
		mc.appendNote(com.siemens.mp.game.MelodyComposer.TONE_A2, com.siemens.mp.game.MelodyComposer.TONELENGTH_1_4);
		check("melody composer", mc.length() == 1 && mc.getMelody() != null);
		boolean threw = false;
		try {
			mc.appendNote(99, 0);
		} catch (Exception e) {
			threw = true;
		}
		check("melody bad note", threw);

		com.siemens.mp.lcdui.XList xl = new com.siemens.mp.lcdui.XList("x", javax.microedition.lcdui.List.IMPLICIT,
		        new com.siemens.mp.lcdui.XListConfig());
		xl.append("a", null);
		xl.append("b", null);
		final int[] hl = {-1};
		xl.setXListStateListener(new com.siemens.mp.lcdui.XListStateListener() {
			public void highlightStateChanged(com.siemens.mp.lcdui.XList l, int i) {
				hl[0] = i;
			}
		});
		Display.install(new Display());
		Display.instance().setCurrent(xl);
		Display.instance().runWork();
		Display.instance().handleEvent(1, Canvas.KEY_NUM8);
		Display.instance().setCurrent(null);
		check("set current null", Display.instance().getCurrent() == xl);
		check("xlist highlight", hl[0] == 1, "" + hl[0]);

		com.siemens.mp.lcdui.OptionsMenu om = new com.siemens.mp.lcdui.OptionsMenu("Language");
		om.append("English", null);
		om.append("Deutsch", null);
		om.setSelectedIndex(1, true);
		final Command[] got = {null};
		final int[] chosen = {-1};
		om.setCommandListener(new CommandListener() {
			public void commandAction(Command c, Displayable s) {
				got[0] = c;
				chosen[0] = ((javax.microedition.lcdui.List)s).getSelectedIndex();
			}
		});
		Display.instance().setCurrent(om);
		Display.instance().runWork();
		Display.instance().handleEvent(1, Canvas.KEY_NUM5);
		check("options menu", got[0] == javax.microedition.lcdui.List.SELECT_COMMAND && chosen[0] == 1,
		        got[0] + " " + chosen[0]);

		siemensMap();
		com.siemens.mp.game.Sprite sp = new com.siemens.mp.game.Sprite(Image.createImage(8, 16), null, 2);
		sp.setFrame(1);
		sp.setPosition(3, 4);
		check("siemens sprite", sp.getFrame() == 1 && sp.getXPosition() == 3 && sp.isCollidingWithPos(4, 5));

		com.siemens.mp.color_game.Sprite cs = new com.siemens.mp.color_game.Sprite(Image.createImage(4, 4));
		cs.setPosition(2, 3);
		com.siemens.mp.color_game.LayerManager lm = new com.siemens.mp.color_game.LayerManager();
		lm.append(cs);
		check("color_game", lm.getSize() == 1 && cs.getX() == 2 && cs.getY() == 3);

		Image bw = Bitmaps.bw(new byte[] {(byte)0x80, 0}, 8, 2, false);
		check("siemens bitmap", pixel(bw, 0, 0) == 0xff000000 && pixel(bw, 1, 0) == 0xffffffff);
		new com.siemens.mp.ui.Image(new byte[] {(byte)0x80, 0}, 8, 2);
		int[] pixels32 = {0x00223344, 0x80445566, -1, -2, -3, -4};
		com.siemens.mp.ui.Image wrapper = new com.siemens.mp.ui.Image(pixels32, 3, 2, true);
		com.siemens.mp.ui.Image crop = new com.siemens.mp.ui.Image(wrapper, 1, 0, 2, 1, Sprite.TRANS_ROT90);
		check("Siemens crop", crop.getWidth() == 1 && crop.getHeight() == 2);
		int[] target32 = new int[5];
		com.siemens.mp.ui.Image.getRGB32(Image.createRGBImage(pixels32, 3, 2, true), target32,
		        1, 2, 0, 0, 2, 2);
		check("Siemens getRGB32", target32[1] == pixels32[0] && target32[2] == pixels32[1] &&
		        target32[3] == -2 && target32[4] == -3);
		check("Siemens resources", com.siemens.mp.ui.Image.IsJarFileRessource("/fw89/midp/font16.bin") &&
		        !com.siemens.mp.ui.Image.IsJarFileRessource("absent.png") &&
		        com.siemens.mp.ui.Image.createAnimationFromInternalData("absent.png") == null);
		check("resource colour", com.siemens.mp.resource.Resource.getColor(1) == 0);
	}

	private static boolean refused(javax.microedition.midlet.MIDlet m, String url) {
		try {
			m.platformRequest(url);
			return false;
		} catch (javax.microedition.io.ConnectionNotFoundException e) {
			return true;
		}
	}

	private static void requests() throws Exception {
		javax.microedition.midlet.MIDlet m = new javax.microedition.midlet.MIDlet() {
			protected void startApp() {
			}

			protected void pauseApp() {
			}

			protected void destroyApp(boolean unconditional) {
			}
		};
		check("files without a question", m.checkPermission("javax.microedition.io.Connector.file.read") == 1 &&
		        m.checkPermission("javax.microedition.io.Connector.file.write") == 1);
		check("nothing else", m.checkPermission("javax.microedition.io.Connector.http") == 0);
		check("the dialler for a MIDlet", !m.platformRequest("tel:5550100") &&
		        "tel:5550100".equals(Native.link));
		check("what the phone can't open", refused(m, "http://x.y/") && refused(m, "foo"));
		Native.link = null;
		check("Siemens' own", !com.siemens.mp.MIDlet.platformRequest("tel:1") && "tel:1".equals(Native.link));
		check("no address", !m.platformRequest("") && !m.platformRequest(null));
	}

	private static void midlet(final String hello) throws Exception {
		final int[] shown = {0};
		Thread vm = new Thread() {
			public void run() {
				try {
					Midp.main(new String[] {"hello", hello});
				} catch (Throwable t) {
					out.println("FAIL midlet threw " + t);
					failures++;
				}
			}
		};
		vm.start();
		/* The MIDlet starts and paints; then keys (5 changes the colour, 2 is up), then the
		   exit command through the left soft key (one command: the left key runs it). */
		sleep(500);
		Display d = Display.instance();
		Displayable cur = d.getCurrent();
		check("midlet shown", cur instanceof Canvas && cur.isShown(), String.valueOf(cur));
		int[] screen = d.screenPixels();
		int ink = 0;
		for (int i = 0; i < screen.length; i++)
			if (screen[i] != 0xff102030)
				ink++;
		check("midlet painted", Native.SCREEN_W == 240 && Native.SCREEN_H == 320 && ink > 100,
		        "ink " + ink);
		writePpm(tmp + "/hello.ppm", screen, Native.SCREEN_W, Native.SCREEN_H);
		Native.post(1, 5, 5, 4);
		Native.post(2, 5, 5, 4);
		sleep(300);
		check("midlet key", d.screenPixels()[0] == 0xff301020, Integer.toHexString(d.screenPixels()[0]));
		/* The exit command: the left soft key with one command. */
		Native.post(1, 0, -1, 1);
		Native.post(2, 0, -1, 1);
		vm.join(5000);
		check("midlet destroyed", !vm.isAlive(), "still running");
		synchronized (Native.class) {
			check("midlet flush", Native.lastFlush != null && Native.lastFlush[2] == 240);
		}
		/* A second run of the same suite starts again. */
		vm = new Thread() {
			public void run() {
				Midp.main(new String[] {"hello", hello});
			}
		};
		vm.start();
		sleep(300);
		Native.post(4, 0, 0, 0);
		vm.join(5000);
		check("midlet exit request", !vm.isAlive());
		/* Forms and items on the host: a form with items paints and takes a key. */
		Form form = new Form("FW89 Forms");
		form.append(new StringItem("label", "text"));
		form.append(new TextField("name", "abc", 10, TextField.ANY));
		form.append(new javax.microedition.lcdui.Gauge("level", true, 10, 5));
		Image img = Image.createImage(4, 4);
		form.append(new ImageItem("picture", img, ImageItem.LAYOUT_CENTER, "alt"));
		Vector fired = new Vector();
		form.setCommandListener(new CommandListener() {
			public void commandAction(Command c, Displayable dd) {
			}
		});
		Command ok = new Command("OK", Command.OK, 1);
		Command back = new Command("Back", Command.BACK, 2);
		form.addCommand(ok);
		form.addCommand(back);
		check("commands added", form.get(0) != null);
		Display.install(new Display());
		d = Display.instance();
		d.setCurrent(form);
		check("form shown", d.getCurrent() == form && form.size() == 4 && form.get(1) instanceof TextField);
		d.runWork();
		int[] before = d.screenPixels();
		check("form painted", before[0] != 0, Integer.toHexString(before[0]));
		check("form items", form.get(0).getLabel().equals("label") && ((TextField)form.get(1)).getString().equals("abc") &&
		        ((javax.microedition.lcdui.Gauge)form.get(2)).getValue() == 5);
		((TextField)form.get(1)).setString("changed");
		check("text field", ((TextField)form.get(1)).getString().equals("changed") &&
		        ((TextField)form.get(1)).getMaxSize() == 10 && ((TextField)form.get(1)).getConstraints() == TextField.ANY);
		form.delete(2);
		check("form delete", form.size() == 3 && form.get(2) instanceof ImageItem);
		form.deleteAll();
		check("form delete all", form.size() == 0);
		/* GameCanvas key states: the display's. */
		check("key states idle", d.getKeyStates() == 0);
		screenCopies(d);
		/* A game canvas: what the game draws into its buffer reaches the screen by
		   flushGraphics alone. */
		GameCanvas game = new GameCanvas(false) {
			public void paint(Graphics gg) {
			}
		};
		d.setCurrent(game);
		d.runWork();
		Graphics gg = game.getGraphics();
		gg.setColor(0x00ff80);
		gg.fillRect(10, 20, 16, 16);
		check("game canvas before the flush", d.screenPixels()[20 * d.sw + 10] != 0xff00ff80);
		game.flushGraphics(0, 0, 40, 40);
		int[] shot = d.screenPixels();
		check("game canvas flushed", shot[20 * d.sw + 10] == 0xff00ff80 && shot[35 * d.sw + 25] == 0xff00ff80,
		        Integer.toHexString(shot[20 * d.sw + 10]));
		gg.setColor(0xff0000);
		gg.fillRect(0, 0, 8, 8);
		game.flushGraphics(0, 0, 4, 4);
		shot = d.screenPixels();
		check("game canvas partial flush", (shot[d.sw] & 0xffffff) == 0xff0000 &&
		        (shot[7 * d.sw + 7] & 0xffffff) != 0xff0000, Integer.toHexString(shot[d.sw]) + " " +
		        Integer.toHexString(shot[7 * d.sw + 7]));
		game.flushGraphics();
		gg.setColor(0);
		gg.fillRect(0, 0, 8, 8);
		check("game canvas snapshot", d.screenPixels()[7 * d.sw + 7] == 0xffff0000);
		game.flushGraphics(0, 0, 2, 2);
		check("game canvas partial after full", d.screenPixels()[0] == 0xff000000 &&
		        d.screenPixels()[7 * d.sw + 7] == 0xffff0000);
		/* A game canvas that suppresses key events: with the Siemens set it gets every key, as
		   on the stock phones (Chess Master's "Enable Sounds?" and its board); with another
		   set it gets the soft keys and the keys of no game action, as MIDP 2.0 says. The game
		   keys set the states either way. */
		final StringBuffer got = new StringBuffer();
		GameCanvas quiet = new GameCanvas(true) {
			protected void keyPressed(int keyCode) {
				got.append(keyCode).append(' ');
			}
		};
		d.setCurrent(quiet);
		d.runWork();
		for (int set = fw89.midp.Keys.SIEMENS; set <= fw89.midp.Keys.NOKIA; set++) {
			fw89.midp.Keys.use(set);
			got.setLength(0);
			int[] sent = {fw89.midp.Keys.softLeft(), fw89.midp.Keys.softRight(), Canvas.KEY_NUM0,
			        Canvas.KEY_STAR, Canvas.KEY_NUM5, fw89.midp.Keys.code(-1, fw89.midp.Keys.ROLE_UP),
			        fw89.midp.Keys.code(-1, fw89.midp.Keys.ROLE_CENTER)};
			for (int i = 0; i < sent.length; i++) {
				d.handleEvent(1, sent[i]);
				d.handleEvent(2, sent[i]);
				d.runWork();
			}
			check("suppressed game canvas, " + fw89.midp.Keys.setName() + " set: keys",
			        got.toString().equals(set == fw89.midp.Keys.SIEMENS ? "-1 -4 48 42 53 -59 -26 " :
			                "-6 -7 48 42 "), got.toString());
			quiet.getKeyStates();
			d.handleEvent(1, sent[5]);
			check("suppressed game canvas, " + fw89.midp.Keys.setName() + " set: states",
			        (quiet.getKeyStates() & GameCanvas.UP_PRESSED) != 0);
			d.handleEvent(2, sent[5]);
		}
		fw89.midp.Keys.use(fw89.midp.Keys.SIEMENS);
		/* JBenchmark's frame: repaint(), then callSerially of itself. Each pass of the event
		   loop paints once and runs it once; draining the queue ran it for ever unpainted. */
		final Display chainDisplay = d;
		final int[] counts = new int[2];
		final Canvas chain = new Canvas() {
			protected void paint(Graphics cg) {
				counts[0]++;
			}
		};
		Runnable frame = new Runnable() {
			public void run() {
				if (counts[1]++ < 1000) {
					chain.repaint();
					chainDisplay.callSerially(this);
				}
			}
		};
		d.setCurrent(chain);
		d.callSerially(frame);
		for (int i = 0; i < 3; i++)
			d.runWork();
		check("callSerially after the repaint, once a pass", counts[0] == 3 && counts[1] == 3,
		        counts[0] + " paints " + counts[1] + " runs");
		d.setCurrent(form);
		out.println("ok forms (host)");
	}

	/* A canvas that draws fill from (0, 0) (w x h) in its colour and marks (0, 0) red; it
	   never asks for its size. It counts its keys. */
	static final class Painter extends Canvas {
		int w, h, color = 0x2060c0, keys;
		Painter(int w, int h) {
			this.w = w;
			this.h = h;
		}
		protected void paint(Graphics g) {
			g.setColor(color);
			g.fillRect(0, 0, w, h);
			g.setColor(0xff0000);
			g.fillRect(0, 0, 2, 2);
		}
		protected void keyPressed(int keyCode) {
			keys++;
			color = 0x20a040;
			repaint();
		}
	}

	private static int frame(int x, int y) {
		return Native.frame[y * Native.SCREEN_W + x];
	}

	private static String win(Display d) {
		int[] w = d.window();
		return w[0] + "," + w[1] + " " + w[2] + "x" + w[3];
	}

	/* D74: where a canvas goes on the screen (fw89.midp.Centre). */
	private static void centring() {
		int[] o = Centre.parse(null);
		check("centre defaults", o[0] == Centre.AUTO && o[1] == 132 && o[2] == 176);
		o = Centre.parse("centre=on\nsize=176x220\n");
		check("centre options on", o[0] == Centre.ON && o[1] == 176 && o[2] == 220);
		o = Centre.parse("centre=off\nsize=12\n");
		check("centre options off, bad size", o[0] == Centre.OFF && o[1] == 132 && o[2] == 176);
		/* D68: the "Phone name" option, else the suite's FW89-Platform property. */
		check("platform option", Centre.parse(null)[4] == Centre.PLATFORM_AUTO &&
		        Centre.parse("platform=siemens\n")[4] == Centre.PLATFORM_SIEMENS &&
		        Centre.parse("platform=fw89\n")[4] == Centre.PLATFORM_FW89 &&
		        Centre.parse("platform=x\n")[4] == Centre.PLATFORM_AUTO);
		check("platform choice", !Midp.siemensPlatform(Centre.PLATFORM_AUTO, null) &&
		        Midp.siemensPlatform(Centre.PLATFORM_AUTO, " Siemens") &&
		        !Midp.siemensPlatform(Centre.PLATFORM_AUTO, "fw89") &&
		        !Midp.siemensPlatform(Centre.PLATFORM_FW89, "siemens") &&
		        Midp.siemensPlatform(Centre.PLATFORM_SIEMENS, null));
		check("size of a full frame", Arrays.equals(Centre.match(132, 176, 240, 320), new int[] {132, 176}) &&
		        Arrays.equals(Centre.match(129, 173, 240, 320), new int[] {132, 176}) &&
		        Arrays.equals(Centre.match(176, 204, 240, 320), new int[] {176, 208}) &&
		        Arrays.equals(Centre.match(101, 64, 240, 320), new int[] {101, 64}) &&
		        Arrays.equals(Centre.match(240, 320, 240, 320), new int[] {240, 320}));
		check("no size for a part of a frame", Centre.match(133, 176, 240, 320) == null &&
		        Centre.match(60, 60, 240, 320) == null && Centre.match(132, 100, 240, 320) == null);
		/* What is drawn is cut to the canvas first: on the S75 a 176x208 frame covers 132x176. */
		check("the S75's sizes", Arrays.equals(Centre.match(132, 176, 132, 176), new int[] {132, 176}) &&
		        Arrays.equals(Centre.match(101, 80, 132, 176), new int[] {101, 80}) &&
		        Arrays.equals(Centre.match(128, 128, 132, 176), new int[] {128, 128}));

		/* Automatic: drawn from the top left until the first full frame, then centred. */
		Display.install(new Display());
		Display d = Display.instance();
		d.centre(Centre.AUTO, 132, 176);
		Painter p = new Painter(60, 40);
		d.setCurrent(p);
		d.runWork();
		check("auto: no full frame yet", win(d).equals("0,0 240x320") && frame(0, 0) == 0xff0000,
		        win(d));
		check("auto: the canvas keeps the screen's size", p.getWidth() == 240 && p.getHeight() == 320);
		p.w = 132;
		p.h = 176;
		p.repaint();
		d.runWork();
		check("auto: centred at the first full frame", win(d).equals("54,72 132x176"), win(d));
		check("auto: the game's top left", frame(54, 72) == 0xff0000 && frame(56, 74) == 0x2060c0,
		        Integer.toHexString(frame(54, 72)));
		check("auto: its bottom right", frame(185, 247) == 0x2060c0);
		check("auto: black around it", frame(53, 72) == 0 && frame(54, 71) == 0 && frame(186, 247) == 0 &&
		        frame(185, 248) == 0 && frame(0, 0) == 0 && frame(239, 319) == 0);
		/* Keys carry no position: they reach the centred canvas, whose next frame is centred. */
		d.handleEvent(1, Canvas.KEY_NUM5);
		d.runWork();
		check("auto: a key reaches the centred canvas", p.keys == 1 && frame(100, 100) == 0x20a040 &&
		        frame(53, 100) == 0, Integer.toHexString(frame(100, 100)));
		/* Something beyond the game's size that is no full frame does not move it. */
		p.w = 150;
		p.repaint();
		d.runWork();
		check("auto: overflow does not move it", win(d).equals("54,72 132x176"), win(d));
		/* A larger full frame does, once; a smaller one never. */
		p.w = 176;
		p.h = 208;
		p.repaint();
		d.runWork();
		check("auto: a larger full frame", win(d).equals("32,56 176x208") && frame(32, 56) == 0xff0000,
		        win(d));
		p.w = 128;
		p.h = 128;
		p.repaint();
		d.runWork();
		check("auto: never smaller", win(d).equals("32,56 176x208"), win(d));
		/* The other screens have the whole screen, and the canvas its window again. */
		Form f = new Form("form");
		d.setCurrent(f);
		d.runWork();
		check("auto: a form has the whole screen", win(d).equals("0,0 240x320"), win(d));
		d.setCurrent(p);
		d.runWork();
		check("auto: back to the canvas", win(d).equals("32,56 176x208"), win(d));
		/* The commands' menu opens inside the game. */
		p.addCommand(new Command("One", Command.SCREEN, 1));
		p.addCommand(new Command("Two", Command.SCREEN, 2));
		d.runWork();
		d.handleEvent(1, fw89.midp.Keys.softLeft());
		d.runWork();
		check("auto: the menu inside the game", frame(31, 160) == 0 && frame(208, 160) == 0 &&
		        frame(120, 188) != 0x2060c0, Integer.toHexString(frame(120, 188)));
		d.handleEvent(1, fw89.midp.Keys.softRight());
		d.runWork();

		/* A GameCanvas: its buffer's full frame counts. */
		Display.install(new Display());
		d = Display.instance();
		d.centre(Centre.AUTO, 132, 176);
		GameCanvas game = new GameCanvas(false) {
		};
		d.setCurrent(game);
		d.runWork();
		Graphics gg = game.getGraphics();
		gg.setColor(0x804020);
		gg.fillRect(0, 0, 128, 128);
		game.flushGraphics();
		check("auto: a game canvas centred", win(d).equals("56,96 128x128") && frame(56, 96) == 0x804020 &&
		        frame(55, 96) == 0 && frame(184, 96) == 0, win(d));
		game.repaint();
		d.runWork();
		check("auto: a game canvas's own paint keeps the size", win(d).equals("56,96 128x128"), win(d));
		d.handleEvent(1, Canvas.KEY_NUM2);
		check("auto: key states on a centred game canvas",
		        (game.getKeyStates() & GameCanvas.UP_PRESSED) != 0);

		/* On: the canvas is the chosen size, which it is told. */
		Display.install(new Display());
		d = Display.instance();
		d.centre(Centre.ON, 128, 160);
		p = new Painter(500, 500);
		check("on: the size told", p.getWidth() == 128 && p.getHeight() == 160);
		d.setCurrent(p);
		d.runWork();
		check("on: centred from the first frame", win(d).equals("56,80 128x160") &&
		        frame(56, 80) == 0xff0000 && frame(183, 239) == 0x2060c0 && frame(184, 239) == 0 &&
		        frame(183, 240) == 0, win(d));
		GameCanvas sized = new GameCanvas(true) {
		};
		check("on: a game canvas's buffer", sized.getWidth() == 128 && sized.getHeight() == 160);
		Display.install(new Display());
		d = Display.instance();
		d.centre(Centre.ON, 176, 220);
		check("on: a size the screen holds", d.cw == 176 && d.ch == 220);
		d.centre(Centre.ON, 300, 220);
		check("on: a size larger than the screen is the screen", d.cw == 240 && d.ch == 320);

		/* Off: the whole screen, as before; a partial repaint puts its own pixels. */
		Display.install(new Display());
		d = Display.instance();
		d.centre(Centre.OFF, 132, 176);
		p = new Painter(132, 176);
		d.setCurrent(p);
		d.runWork();
		check("off: the whole screen", win(d).equals("0,0 240x320") && frame(0, 0) == 0xff0000 &&
		        frame(140, 0) != 0x2060c0, win(d));
		p.color = 0x123456;
		p.repaint(10, 20, 5, 5);
		d.runWork();
		check("a partial repaint flushes its own pixels", Native.lastFlush[4] == 20 * 240 + 10 &&
		        frame(10, 20) == 0x123456 && frame(30, 30) == 0x2060c0,
		        Native.lastFlush[4] + " " + Integer.toHexString(frame(10, 20)));

		/* A game requests the whole canvas each time but only uses a corner. */
		final int[][] raw = new int[1][];
		Canvas corner = new Canvas() {
			int step;
			protected void paint(Graphics g) {
				if (step++ < 2) {
					g.translate(2, 3);
					g.setClip(1, 1, 7, 8);
					g.setColor(0x998877);
					g.fillRect(0, 0, 20, 20);
					g.drawRGB(new int[] {0xff224466}, 0, 1, 2, 2, 1, 1, true);
				} else if (step == 3) {
					g.translate(10, 8);
					g.setClip(3, 5, 80, 120);
					g.drawString("Test", 5, 60, Graphics.TOP | Graphics.LEFT);
				} else if (step == 4) {
					raw[0] = g.fw89Pixels();
				}
			}
		};
		d.setCurrent(corner);
		d.runWork();
		check("canvas keeps earlier partial writes and clips new draws", frame(4, 5) == 0x224466 &&
		        frame(9, 11) == 0x998877 && frame(10, 20) == 0x123456 &&
		        Native.lastFlush[0] == 3 && Native.lastFlush[1] == 4 &&
		        Native.lastFlush[2] == 12 && Native.lastFlush[3] == 21);
		corner.repaint();
		d.runWork();
		check("full canvas repaint clips to translated writes", Native.lastFlush[0] == 3 &&
		        Native.lastFlush[1] == 4 && Native.lastFlush[2] == 7 &&
		        Native.lastFlush[3] == 8 && frame(9, 11) == 0x998877);
		corner.repaint();
		d.runWork();
		check("translated text only flushes the clipped font rows",
		        Native.lastFlush[0] == 13 && Native.lastFlush[1] == 68 &&
		        Native.lastFlush[2] == 80 && Native.lastFlush[3] == Font.getDefaultFont().getHeight() &&
		        Native.lastFlush[4] == 68 * d.sw + 13);
		corner.repaint();
		d.runWork();
		raw[0][300 * d.sw + 210] = 0xff654321;
		corner.repaint();
		d.runWork();
		check("raw canvas pixels remain live after the paint", frame(210, 300) == 0x654321);
	}

	private static boolean placed(int mode, int w, int h, int sw, int sh, int x, int y, int dw, int dh) {
		return Arrays.equals(Centre.place(mode, w, h, sw, sh), new int[] {x, y, dw, dh});
	}

	/* A canvas smaller than the screen shown larger (Centre.place, javad's area filter). */
	private static void scaling() {
		check("scale defaults to fit", Centre.parse(null)[3] == Centre.FIT &&
		        Centre.parse("centre=on\nsize=1x1\n")[3] == Centre.FIT);
		check("scale options", Centre.parse("scale=integer\n")[3] == Centre.INTEGER &&
		        Centre.parse("scale=smooth\n")[3] == Centre.SMOOTH &&
		        Centre.parse("scale=fill\n")[3] == Centre.FILL && Centre.parse("scale=off\n")[3] == Centre.NONE);
		check("fit: 132x176 fills 240x320", placed(Centre.FIT, 132, 176, 240, 320, 0, 0, 240, 320));
		check("fit: 176x208 to the screen's width", placed(Centre.FIT, 176, 208, 240, 320, 0, 18, 240, 284));
		check("fit: 128x128 and 128x160", placed(Centre.FIT, 128, 128, 240, 320, 0, 40, 240, 240) &&
		        placed(Centre.FIT, 128, 160, 240, 320, 0, 10, 240, 300));
		check("fit: whole factors when they fill", placed(Centre.FIT, 120, 160, 240, 320, 0, 0, 240, 320) &&
		        placed(Centre.FIT, 96, 65, 240, 320, 0, 78, 240, 163));
		check("fit: not for a quarter or less", placed(Centre.FIT, 128, 128, 132, 176, 2, 24, 128, 128) &&
		        placed(Centre.FIT, 101, 80, 132, 176, 0, 35, 132, 105));
		check("integer", placed(Centre.INTEGER, 101, 80, 240, 320, 19, 80, 202, 160) &&
		        placed(Centre.INTEGER, 176, 208, 240, 320, 32, 56, 176, 208));
		check("fill and off", placed(Centre.FILL, 176, 208, 240, 320, 0, 0, 240, 320) &&
		        placed(Centre.NONE, 132, 176, 240, 320, 54, 72, 132, 176));
		check("smooth: fit's size", placed(Centre.SMOOTH, 176, 208, 240, 320, 0, 18, 240, 284) &&
		        placed(Centre.SMOOTH, 128, 128, 132, 176, 2, 24, 128, 128));
		check("the screen's size is never scaled", placed(Centre.FILL, 240, 320, 240, 320, 0, 0, 240, 320));

		/* On at 120x160, fit: every canvas pixel becomes 2x2, the size told stays 120x160. */
		Display.install(new Display());
		Display d = Display.instance();
		d.centre(Centre.ON, 120, 160);
		d.scale(Centre.FIT);
		Painter p = new Painter(120, 160);
		d.setCurrent(p);
		d.runWork();
		check("fit: the canvas keeps its size", p.getWidth() == 120 && p.getHeight() == 160);
		check("fit: shown at 2x", win(d).equals("0,0 120x160") && d.view()[0] == 240 &&
		        d.view()[1] == 320, win(d) + " " + d.view()[0] + "x" + d.view()[1]);
		check("fit: a pixel is 2x2", frame(0, 0) == 0xff0000 && frame(3, 3) == 0xff0000 &&
		        frame(4, 4) == 0x2060c0 && frame(239, 319) == 0x2060c0, Integer.toHexString(frame(4, 4)));

		/* Automatic, fit: centred and scaled once its full frame shows its size. */
		Display.install(new Display());
		d = Display.instance();
		d.centre(Centre.AUTO, 132, 176);
		d.scale(Centre.FIT);
		p = new Painter(176, 208);
		d.setCurrent(p);
		d.runWork();
		check("auto fit: centred and scaled", win(d).equals("0,18 176x208") && d.view()[0] == 240 &&
		        d.view()[1] == 284, win(d));
		check("auto fit: black above and below", frame(120, 17) == 0 && frame(120, 302) == 0 &&
		        frame(120, 18) == 0x2060c0 && frame(120, 301) == 0x2060c0);
		/* Pixel (1, 1) of the game is red, (2, 2) blue: screen pixel (2, 20) straddles both, it
		   covers 176/240 of a game pixel from 2 * 176/240 = 1.47 on, and its centre, 1.83, is in
		   the red one. Fit takes the nearest pixel; smooth blends. */
		check("auto fit: the nearest pixel", frame(2, 20) == 0xff0000, Integer.toHexString(frame(2, 20)));
		d.scale(Centre.SMOOTH);
		p.repaint();
		d.runWork();
		int mixed = frame(2, 20);
		check("auto smooth: a straddling pixel is blended", win(d).equals("0,18 176x208") &&
		        mixed != 0xff0000 && mixed != 0x2060c0 && ((mixed >> 16) & 0xff) > 0x20 &&
		        ((mixed >> 16) & 0xff) < 0xff, Integer.toHexString(mixed));
		d.scale(Centre.FIT);
		p.repaint();
		d.runWork();
		d.handleEvent(1, Canvas.KEY_NUM5);
		d.runWork();
		check("auto fit: a key reaches the scaled game", p.keys == 1 && frame(120, 150) == 0x20a040);
		Form f = new Form("form");
		d.setCurrent(f);
		d.runWork();
		check("auto fit: a form is not scaled", win(d).equals("0,0 240x320") && d.view()[0] == 240);
		d.setCurrent(p);
		d.runWork();
		check("auto fit: back to the scaled canvas", win(d).equals("0,18 176x208") && d.view()[1] == 284);

		/* A GameCanvas with integer scaling: its buffer goes through the fast flush. */
		Display.install(new Display());
		d = Display.instance();
		d.centre(Centre.ON, 101, 80);
		d.scale(Centre.INTEGER);
		GameCanvas game = new GameCanvas(false) {
		};
		d.setCurrent(game);
		d.runWork();
		Graphics gg = game.getGraphics();
		gg.setColor(0x804020);
		gg.fillRect(0, 0, 101, 80);
		gg.setColor(0x00ff00);
		gg.fillRect(100, 79, 1, 1);
		game.flushGraphics();
		check("integer: a game canvas at 2x", win(d).equals("19,80 101x80") && frame(19, 80) == 0x804020 &&
		        frame(18, 80) == 0 && frame(219, 238) == 0x00ff00 && frame(220, 239) == 0x00ff00 &&
		        frame(218, 239) == 0x804020 && frame(221, 239) == 0, win(d));
	}

	private static void sleep(long ms) {
		try {
			Thread.sleep(ms);
		} catch (InterruptedException e) {
		}
	}

	private static void writePpm(String path, int[] rgb, int w, int h) throws IOException {
		OutputStream out = new BufferedOutputStream(new FileOutputStream(path));
		StringBuffer head = new StringBuffer("P6\n").append(w).append(' ').append(h).append("\n255\n");
		out.write(head.toString().getBytes("ISO-8859-1"));
		for (int i = 0; i < w * h; i++) {
			out.write(rgb[i] >> 16 & 255);
			out.write(rgb[i] >> 8 & 255);
			out.write(rgb[i] & 255);
		}
		out.close();
	}

	private static final class AudioSource extends DataSource implements SourceStream {
		byte[] data = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96};
		String type = "audio/midi";
		private int pos;
		String events = "";
		boolean empty;
		boolean fail;

		AudioSource() { super("test:sequence"); }
		public String getContentType() { return null; }
		public void connect() { events += "C"; }
		public void start() { events += "S"; }
		public void stop() { events += "T"; }
		public void disconnect() { events += "D"; }
		public SourceStream[] getStreams() {
			return empty ? new SourceStream[0] : new SourceStream[] {this};
		}
		public Control[] getControls() { return new Control[0]; }
		public Control getControl(String name) { return null; }
		public ContentDescriptor getContentDescriptor() { return new ContentDescriptor(type); }
		public long getContentLength() { return -1; }
		public int getTransferSize() { return 1; }
		public long seek(long where) throws IOException { throw new IOException(); }
		public int getSeekType() { return NOT_SEEKABLE; }
		public long tell() { return pos; }

		public int read(byte[] b, int off, int len) throws IOException {
			if (!"CS".equals(events) || fail)
				throw new IOException();
			if (pos == data.length)
				return -1;
			b[off] = data[pos++];
			return 1;
		}
	}

	private static void mediaSources() throws Exception {
		AudioSource src = new AudioSource();
		Player p = Manager.createPlayer(src);
		check("MMAPI source stream", "test:sequence".equals(src.getLocator()) &&
		        "CSTD".equals(src.events) && src.tell() == 14 && p instanceof MidiPlayer &&
		        "audio/midi".equals(p.getContentType()));
		p.close();
		src = new AudioSource();
		src.type = "audio/x-tone-seq";
		src.data = new byte[] {-2, 1, 60, 1};
		p = Manager.createPlayer(src);
		check("MMAPI stream descriptor", p instanceof MidiPlayer && src.type.equals(p.getContentType()));
		p.close();
		src = new AudioSource();
		src.empty = true;
		try {
			Manager.createPlayer(src);
			check("MMAPI missing stream rejected", false);
		} catch (MediaException expected) {
			check("MMAPI missing stream disconnected", "CD".equals(src.events));
		}
		src = new AudioSource();
		src.fail = true;
		try {
			Manager.createPlayer(src);
			check("MMAPI read error propagated", false);
		} catch (IOException expected) {
			check("MMAPI failed read cleaned up", "CSTD".equals(src.events));
		}

		TimeBase base = Manager.getSystemTimeBase();
		long before = base.getTime();
		sleep(20);
		check("MMAPI system clock microseconds", base.getTime() - before >= 1000);
		p = Manager.createPlayer(Manager.MIDI_DEVICE_LOCATOR);
		try {
			p.getTimeBase();
			check("MMAPI unrealized time base", false);
		} catch (IllegalStateException expected) {
		}
		p.realize();
		p.setTimeBase(base);
		p.setTimeBase(null);
		check("MMAPI shared time base", base == p.getTimeBase());
		try {
			p.setTimeBase(new TimeBase() { public long getTime() { return 0; } });
			check("MMAPI unsupported clock", false);
		} catch (MediaException expected) {
		}
		p.setLoopCount(-1);
		p.start();
		try {
			p.setTimeBase(null);
			check("MMAPI running player clock", false);
		} catch (IllegalStateException expected) {
		}
		p.close();
		try {
			p.getTimeBase();
			check("MMAPI closed player clock", false);
		} catch (IllegalStateException expected) {
		}
	}

	private static void packedPixels() {
		int[] formats = {4444, 444, 555, 1555, 565, DirectGraphics.TYPE_INT_888_RGB,
		        DirectGraphics.TYPE_INT_8888_ARGB};
		short[] packed = {0x1345, 0x7fff, (short)0xc123, 0, (short)0xffff, 0x0001, (short)0x89ab};
		int[] rgb = new int[7], linear = new int[6];
		for (int i = 0; i < rgb.length; i++)
			rgb[i] = packed[i] * 38531;
		for (int f = 0; f < formats.length; f++) {
			int fmt = formats[f];
			boolean ok = true;
			for (int k = 0; k < 16; k++) {
				int manipulation = (k % 4) * 90 | ((k & 4) == 0 ? 0 : DirectGraphics.FLIP_HORIZONTAL);
				boolean alpha = k >= 8;
				Image got = Image.createImage(6, 6), expected = Image.createImage(6, 6);
				Graphics a = got.getGraphics(), b = expected.getGraphics();
				a.translate(1, 1);
				b.translate(1, 1);
				a.setClip(1, 0, 2, 3);
				b.setClip(1, 0, 2, 3);
				DirectGraphics dg = DirectUtils.getDirectGraphics(a);
				if (f < 5)
					dg.drawPixels(packed, alpha, 4, -4, 0, 0, 3, 2, manipulation, fmt);
				else
					dg.drawPixels(rgb, alpha, 4, -4, 0, 0, 3, 2, manipulation, fmt);
				for (int i = 0; i < 6; i++) {
					int j = i < 3 ? i + 4 : i - 3;
					linear[i] = NokiaGraphics.toArgb(f < 5 ? packed[j] & 65535 : rgb[j], fmt);
				}
				b.drawRegion(Image.createRGBImage(linear, 3, 2, alpha), 0, 0, 3, 2,
				        NokiaGraphics.transform(manipulation), 0, 0, Graphics.TOP | Graphics.LEFT);
				ok &= java.util.Arrays.equals(got.px, expected.px);
			}
			check("Nokia clipped negative-stride draws " + fmt, ok);
		}
	}

}
