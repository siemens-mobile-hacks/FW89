/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import fw89.midp.Native;
import java.io.IOException;
import java.io.InputStream;

/*
 * FW89's images (doc/java.md): ARGB pixels in an int[]; a mutable one is drawn into with its
 * Graphics, an immutable one is decoded from PNG or JPEG, or copied.
 */
public class Image {
	public static final int TRANS_NONE = 0;
	public static final int TRANS_MIRROR_ROT180 = 1;
	public static final int TRANS_MIRROR = 2;
	public static final int TRANS_ROT180 = 3;
	public static final int TRANS_MIRROR_ROT270 = 4;
	public static final int TRANS_ROT90 = 5;
	public static final int TRANS_ROT270 = 6;
	public static final int TRANS_MIRROR_ROT90 = 7;

	/* Public for the game package (doc/java.md): the pixels and the size. */
	public int[] px;
	public int w, h;
	boolean mutable;
	public boolean alpha; /* some pixel is not opaque */
	private boolean masked;

	/* On an immutable PNG, remember the native decoder's per-pass alpha flags.
	   Mutable copies keep the general blend path because their pixels can change. */
	public void fw89PngAlpha(int flags, boolean channel) {
		/* ExtendedImage also uses the presence of a channel to select two-bit mode. */
		alpha = flags != 0 || channel;
		masked = alpha && (flags & 2) == 0 && !mutable;
	}

	public void fw89SetPixel(int x, int y, int color) {
		px[y * w + x] = color;
		int a = color >>> 24;
		if (a != 255) {
			alpha = true;
			if (a != 0)
				masked = false;
		}
	}

	int blitMode() {
		return !alpha ? 0 : masked ? 2 : 1;
	}

	private Graphics graphics;
	private String name = "image";

	private Image(int w, int h, int[] px, boolean mutable) {
		this.w = w;
		this.h = h;
		this.px = px;
		this.mutable = mutable;
	}

	public static Image createImage(int width, int height) {
		if (width <= 0 || height <= 0)
			throw new IllegalArgumentException();
		return fw89Mutable(width, height, 0xffffffff);
	}

	/* A mutable image filled with a colour (MIDP's are white; Nokia's DirectUtils takes any,
	   transparent too). */
	public static Image fw89Mutable(int width, int height, int argb) {
		int[] px = new int[width * height];
		if (argb >>> 24 == 255) {
			Native.fill(px, width, 0, 0, width, height, argb);
		} else if (argb != 0) {
			for (int i = 0; i < px.length; i++)
				px[i] = argb;
		}
		Image img = new Image(width, height, px, true);
		img.alpha = argb >>> 24 != 255;
		return img;
	}

	/* A mutable copy of an image (Nokia's DirectUtils.createImage of image data). */
	public static Image fw89MutableCopy(Image src) {
		Image img = new Image(src.w, src.h, new int[src.px.length], true);
		System.arraycopy(src.px, 0, img.px, 0, src.px.length);
		img.alpha = src.alpha;
		return img;
	}

	public static Image createImage(Image source) {
		if (source == null)
			throw new NullPointerException();
		Image img = new Image(source.w, source.h, new int[source.px.length], false);
		System.arraycopy(source.px, 0, img.px, 0, source.px.length);
		img.alpha = source.alpha;
		return img;
	}

	public static Image createImage(byte[] imageData, int imageOffset, int imageLength)
	        throws IOException {
		if (imageData == null)
			throw new NullPointerException();
		if (imageOffset < 0 || imageLength < 0 || imageOffset > imageData.length - imageLength)
			throw new ArrayIndexOutOfBoundsException();
		return fw89.midp.Png.decode(imageData, imageOffset, imageLength);
	}

	public static Image createImage(InputStream stream) throws IOException {
		if (stream == null)
			throw new NullPointerException();
		/* phoneME knows the remaining size of a JAR resource. Other streams can
		   underestimate it, so grow on demand and read through EOF. */
		byte[] data;
		int used = 0, hint = stream.available();
		data = new byte[hint > 0 && hint <= 256 * 1024 ? hint : 2048];
		while (true) {
			if (used == data.length) {
				int next = stream.read();
				if (next == -1)
					break;
				byte[] bigger = new byte[used * 2];
				System.arraycopy(data, 0, bigger, 0, used);
				data = bigger;
				data[used++] = (byte)next;
				continue;
			}
			int n = stream.read(data, used, data.length - used);
			if (n <= 0)
				break;
			used += n;
		}
		return fw89.midp.Png.decode(data, 0, used);
	}

	/* A resource of the MIDlet's suite: a name starting with "/" is absolute, otherwise it is
	   relative to this class's package (MIDP's rule is the package of the MIDlet class). */
	public static Image createImage(String name) throws IOException {
		if (name == null)
			throw new NullPointerException();
		InputStream in = resource(name);
		Image img;
		try {
			img = createImage(in);
		} finally {
			in.close();
		}
		img.name = name;
		return img;
	}

	private static Class resourceClass;

	static InputStream resource(String name) throws IOException {
		String path = name;
		if (!path.startsWith("/"))
			path = "/" + path;
		/* No class literal (javac's class$ needs NoClassDefFoundError.initCause, which CLDC
		   lacks); the path is absolute, so any class of ours finds it. */
		InputStream in;
		try {
			if (resourceClass == null)
				resourceClass = Class.forName("fw89.midp.Midp");
			in = resourceClass.getResourceAsStream(path);
		} catch (ClassNotFoundException e) {
			throw new IOException("no class " + e.getMessage());
		}
		if (in == null)
			throw new IOException("no resource " + name);
		return in;
	}

	public static Image createImage(int width, int height, int[] rgb, int offset, int scanlength) {
		if (rgb == null)
			throw new NullPointerException();
		if (width <= 0 || height <= 0 || offset < 0 || scanlength < width)
			throw new IllegalArgumentException();
		return copy(width, height, rgb, offset, 1, scanlength, false);
	}

	private static Image copy(int w, int h, int[] src, int sp, int du, int dv, boolean channel) {
		Image img = new Image(w, h, new int[w * h], false);
		int flags = Native.imageCopy(img.px, w, h, src, sp, du, dv);
		if (flags < 0)
			throw new ArrayIndexOutOfBoundsException();
		img.fw89PngAlpha(flags, channel);
		return img;
	}

	public static Image createRGBImage(int[] rgb, int width, int height, boolean processAlpha) {
		if (rgb == null)
			throw new NullPointerException();
		if (width <= 0 || height <= 0)
			throw new IllegalArgumentException();
		if (height > rgb.length / width)
			throw new ArrayIndexOutOfBoundsException();
		if (processAlpha)
			return copy(width, height, rgb, 0, 1, width, false);
		Image img = new Image(width, height, new int[width * height], false);
		Native.blit(img.px, width, 0, 0, width, height, rgb, 0, 1, width, 0);
		return img;
	}

	/* For the Siemens API (com.siemens.mp): a blank immutable image, filled by its caller. */
	public static Image fw89Blank(int width, int height) {
		return new Image(width, height, new int[width * height], false);
	}

	public static Image createImage(Image image, int x, int y, int width, int height, int transform) {
		if (image == null)
			throw new NullPointerException();
		if (x < 0 || y < 0 || width <= 0 || height <= 0 || x > image.w - width || y > image.h - height)
			throw new IllegalArgumentException();
		if (transform < TRANS_NONE || transform > TRANS_MIRROR_ROT90)
			throw new IllegalArgumentException();
		boolean inverted = (transform & 4) != 0;
		int dw = inverted ? height : width, dh = inverted ? width : height;
		/* Mirror source axes before transposing. Copy even the RGB of clear pixels. */
		int du = (transform & 2) == 0 ? 1 : -1;
		int dv = (transform & 1) == 0 ? image.w : -image.w;
		int sp = (y + (dv < 0 ? height - 1 : 0)) * image.w + x + (du < 0 ? width - 1 : 0);
		Image img = copy(dw, dh, image.px, sp, inverted ? dv : du, inverted ? du : dv, image.alpha);
		img.name = image.name;
		return img;
	}

	public Graphics getGraphics() {
		if (!mutable)
			throw new IllegalStateException("immutable");
		/* A new one every time: the state of one drawing does not leak into the next. */
		graphics = new Graphics(px, w, w, h);
		graphics.owner = this;
		return graphics;
	}

	public int getWidth() {
		return w;
	}

	public int getHeight() {
		return h;
	}

	public boolean isMutable() {
		return mutable;
	}

	public void getRGB(int[] rgbData, int offset, int scanlength, int x, int y, int width, int height) {
		if (rgbData == null)
			throw new NullPointerException();
		if (width <= 0 || height <= 0 || x < 0 || y < 0 || x > w - width || y > h - height ||
		        offset < 0 || scanlength < width)
			throw new IllegalArgumentException();
		if (width == w && scanlength == w) {
			System.arraycopy(px, y * w, rgbData, offset, w * height);
			return;
		}
		for (int yy = 0; yy < height; yy++)
			System.arraycopy(px, (y + yy) * w + x, rgbData, offset + yy * scanlength, width);
	}

	/* A game layer drawing into its own sheet needs a snapshot. */
	public boolean fw89TargetOf(Graphics g) {
		return g.owner == this;
	}

	/* Copies the whole image to (x, y) of g, as opaque pixels when it has no transparency. */
	public void blitTo(Graphics g, int x, int y) {
		g.blit(px, 0, w, x, y, w, h, blitMode());
	}

	/* Copies a region of this image to (x, y) of g, as opaque pixels when it has no
	   transparency. */
	public void blitRegionTo(Graphics g, int sx, int sy, int width, int height, int x, int y) {
		g.blit(px, sy * w + sx, w, x, y, width, height, blitMode());
	}
}
