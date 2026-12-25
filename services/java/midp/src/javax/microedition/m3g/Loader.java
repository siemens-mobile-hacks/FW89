/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Hashtable;

import javax.microedition.lcdui.Image;

import fw89.m3g.Render;

/*
 * The M3G file format (JSR-184, "File format") and PNG images. Sections may be zlib
 * compressed (inflated natively); every object is read through its class's fields, the
 * superclasses' first. The root objects (those no other object of the file refers to) are
 * returned in file order.
 */
public class Loader {
	private static final byte[] M3G_ID = {(byte) 0xab, 0x4a, 0x53, 0x52, 0x31, 0x38, 0x34,
		(byte) 0xbb, 0x0d, 0x0a, 0x1a, 0x0a};

	/* Object indexes in the file identify references directly. Every record
	   creates a fresh object, including external records (a new Loader). */
	private Object3D[] objects;
	private boolean[] referenced;
	private int objectCount;
	private String base;
	private int depthLimit;

	private byte[] d;
	private int p, end;

	private Loader(String base, int depthLimit) {
		this.base = base;
		this.depthLimit = depthLimit;
	}

	public static Object3D[] load(String name) throws IOException {
		if (name == null)
			throw new NullPointerException();
		return new Loader(name, 0).loadName(name);
	}

	public static Object3D[] load(byte[] data, int offset) throws IOException {
		if (data == null)
			throw new NullPointerException();
		if (offset < 0 || offset >= data.length)
			throw new IndexOutOfBoundsException();
		return new Loader(null, 0).loadBytes(data, offset);
	}

	private Object3D[] loadName(String name) throws IOException {
		return loadBytes(read(name), 0);
	}

	private static byte[] read(String name) throws IOException {
		String path = name;
		if (path.startsWith("file://") || path.startsWith("http://") || path.startsWith("https://"))
			throw new IOException("not a resource: " + name);
		if (!path.startsWith("/"))
			path = "/" + path;
		InputStream in;
		try {
			in = Class.forName("fw89.midp.Midp").getResourceAsStream(path);
		} catch (ClassNotFoundException e) {
			throw new IOException("no class");
		}
		if (in == null)
			throw new IOException("no resource " + name);
		ByteArrayOutputStream out = new ByteArrayOutputStream();
		byte[] buf = new byte[4096];
		int n;
		while ((n = in.read(buf)) > 0)
			out.write(buf, 0, n);
		in.close();
		return out.toByteArray();
	}

	private Object3D[] loadBytes(byte[] data, int offset) throws IOException {
		if (isM3G(data, offset)) {
			try {
				return loadM3G(data, offset + M3G_ID.length);
			} catch (RuntimeException e) {
				throw new IOException("bad M3G data");
			}
		}
		if (data.length - offset >= 8 && (data[offset] & 255) == 0x89 && data[offset + 1] == 'P'
				&& data[offset + 2] == 'N' && data[offset + 3] == 'G') {
			Image img = Image.createImage(data, offset, data.length - offset);
			return new Object3D[] {new Image2D(img.alpha ? Image2D.RGBA : Image2D.RGB, img)};
		}
		throw new IOException("not an M3G or PNG file");
	}

	private static boolean isM3G(byte[] data, int off) {
		if (data.length - off < M3G_ID.length)
			return false;
		for (int i = 0; i < M3G_ID.length; i++) {
			if (data[off + i] != M3G_ID[i])
				return false;
		}
		return true;
	}

	private Object3D[] loadM3G(byte[] data, int pos) throws IOException {
		objects = new Object3D[16];
		referenced = new boolean[objects.length];
		objectCount = 2; /* zero is null and one is the header */
		int fileSize = Integer.MAX_VALUE;
		boolean header = true;
		int start = pos - M3G_ID.length; /* the file may lie inside data */
		while (pos < data.length && pos - start < fileSize) {
			if (data.length - pos < 13)
				throw new IOException("truncated section");
			int scheme = data[pos] & 255;
			int total = le32(data, pos + 1);
			int uncompressed = le32(data, pos + 5);
			if (total < 13 || total > data.length - pos || uncompressed < 0)
				throw new IOException("bad section length");
			int objLen = total - 13;
			int stored = le32(data, pos + total - 4);
			if (adler32(data, pos, total - 4) != stored)
				throw new IOException("bad section checksum");
			byte[] body;
			int bodyOff, bodyLen;
			if (scheme == 0) {
				body = data;
				bodyOff = pos + 9;
				bodyLen = objLen;
			} else if (scheme == 1) {
				/* Deflate packs at most 1032 to 1; a damaged length must not ask for the heap. */
				if (uncompressed / 1032 > objLen)
					throw new IOException("bad section length");
				try {
					body = new byte[uncompressed];
				} catch (OutOfMemoryError e) {
					throw new IOException("section too large");
				}
				int n = uncompressed == 0 ? 0 : Render.inflate(data, pos + 9, objLen, body);
				if (n != uncompressed)
					throw new IOException("bad compressed section");
				bodyOff = 0;
				bodyLen = uncompressed;
			} else {
				throw new IOException("unknown compression " + scheme);
			}
			d = body;
			p = bodyOff;
			end = bodyOff + bodyLen;
			while (p < end) {
				int type = u8();
				int len = u32();
				int objEnd = p + len;
				if (len < 0 || objEnd > end)
					throw new IOException("bad object length");
				int saveEnd = end;
				end = objEnd;
				Object3D o;
				if (type == 0) {
					if (!header)
						throw new IOException("header out of place");
					if (u8() != 1 || u8() != 0)
						throw new IOException("unsupported version");
					bool();
					fileSize = u32();
					u32();
					string();
					header = false;
					p = objEnd;
					end = saveEnd;
					continue;
				}
				if (header)
					throw new IOException("no header");
				o = readObject(type);
				if (p != objEnd)
					throw new IOException("object " + type + " has " + (objEnd - p) + " bytes left");
				end = saveEnd;
				if (objectCount == objects.length) {
					Object3D[] next = new Object3D[objectCount * 2];
					boolean[] used = new boolean[next.length];
					System.arraycopy(objects, 0, next, 0, objectCount);
					System.arraycopy(referenced, 0, used, 0, objectCount);
					objects = next;
					referenced = used;
				}
				objects[objectCount++] = o;
			}
			pos += total;
		}
		/* Compact in file order once every reference has been resolved. */
		int roots = 0;
		for (int i = 2; i < objectCount; i++)
			if (!referenced[i])
				objects[roots++] = objects[i];
		Object3D[] r = new Object3D[roots];
		System.arraycopy(objects, 0, r, 0, roots);
		return r;
	}

	static int le32(byte[] b, int o) {
		return (b[o] & 255) | (b[o + 1] & 255) << 8 | (b[o + 2] & 255) << 16 | (b[o + 3] & 255) << 24;
	}

	static int adler32(byte[] b, int off, int len) {
		int a = 1, s = 0;
		while (len > 0) {
			int n = len < 3800 ? len : 3800;
			len -= n;
			while (n-- > 0) {
				a += b[off++] & 255;
				s += a;
			}
			a %= 65521;
			s %= 65521;
		}
		return s << 16 | a;
	}

	/* --- primitive reads --------------------------------------------------------------- */

	private void need(int n) throws IOException {
		if (p + n > end)
			throw new IOException("object data ends early");
	}

	private int u8() throws IOException {
		need(1);
		return d[p++] & 255;
	}

	private int u16() throws IOException {
		need(2);
		int v = (d[p] & 255) | (d[p + 1] & 255) << 8;
		p += 2;
		return v;
	}

	private int u32() throws IOException {
		need(4);
		int v = le32(d, p);
		p += 4;
		return v;
	}

	private boolean bool() throws IOException {
		int v = u8();
		if (v > 1)
			throw new IOException("bad boolean");
		return v == 1;
	}

	private float f32() throws IOException {
		return Float.intBitsToFloat(u32());
	}

	private String string() throws IOException {
		int s = p;
		while (true) {
			need(1);
			if (d[p++] == 0)
				break;
		}
		return new String(d, s, p - s - 1, "UTF-8");
	}

	private int rgb() throws IOException {
		int r = u8(), g = u8(), b = u8();
		return r << 16 | g << 8 | b;
	}

	private int rgba() throws IOException {
		int r = u8(), g = u8(), b = u8(), a = u8();
		return a << 24 | r << 16 | g << 8 | b;
	}

	private int count() throws IOException {
		int n = u32();
		if (n < 0 || n > end - p + 1 && n > 65536)
			throw new IOException("bad count");
		return n;
	}

	private Object3D ref() throws IOException {
		int i = u32();
		if (i == 0)
			return null;
		if (i < 2 || i >= objectCount)
			throw new IOException("bad reference " + i);
		referenced[i] = true;
		return objects[i];
	}

	/* --- objects ----------------------------------------------------------------------- */

	private Object3D readObject(int type) throws IOException {
		try {
			switch (type) {
			case 1:
				return animationController();
			case 2:
				return animationTrack();
			case 3:
				return appearance();
			case 4:
				return background();
			case 5:
				return camera();
			case 6:
				return compositingMode();
			case 7:
				return fog();
			case 8:
				return polygonMode();
			case 9: {
				Group g = new Group();
				group(g);
				return g;
			}
			case 10:
				return image2D();
			case 11:
				return triangleStripArray();
			case 12:
				return light();
			case 13:
				return material();
			case 14:
				return mesh(14);
			case 15:
				return mesh(15);
			case 16:
				return mesh(16);
			case 17:
				return texture2D();
			case 18:
				return sprite();
			case 19:
				return keyframeSequence();
			case 20:
				return vertexArray();
			case 21:
				return vertexBuffer();
			case 22:
				return world();
			case 255:
				return external();
			}
		} catch (ClassCastException e) {
			throw new IOException("reference of the wrong type");
		} catch (IllegalArgumentException e) {
			throw new IOException("bad value in object " + type);
		} catch (IndexOutOfBoundsException e) {
			throw new IOException("bad index in object " + type);
		}
		throw new IOException("unknown object type " + type);
	}

	/* Object3D's fields, applied to o once it exists. */
	private static final class Base {
		int userID;
		AnimationTrack[] tracks;
		Hashtable params;
	}

	private Base object3D() throws IOException {
		Base b = new Base();
		b.userID = u32();
		int n = count();
		if (n > 0) {
			if (n > (end - p) / 4)
				throw new IOException("truncated animation tracks");
			b.tracks = new AnimationTrack[n];
			for (int i = 0; i < n; i++)
				b.tracks[i] = (AnimationTrack) ref();
		}
		int np = count();
		for (int i = 0; i < np; i++) {
			int id = u32();
			int len = count();
			need(len);
			byte[] v = new byte[len];
			System.arraycopy(d, p, v, 0, len);
			p += len;
			if (b.params == null)
				b.params = new Hashtable();
			Integer key = new Integer(id);
			if (b.params.containsKey(key))
				throw new IOException("duplicate user parameter");
			b.params.put(key, v);
		}
		return b;
	}

	private static void apply(Base b, Object3D o) {
		o.userID = b.userID;
		if (b.params != null)
			o.userObject = b.params;
		if (b.tracks != null) {
			for (int i = 0; i < b.tracks.length; i++)
				o.addAnimationTrack(b.tracks[i]);
		}
	}

	private void transformable(Transformable t) throws IOException {
		if (bool()) {
			t.setTranslation(f32(), f32(), f32());
			t.setScale(f32(), f32(), f32());
			float angle = f32(), ax = f32(), ay = f32(), az = f32();
			if (ax != 0f || ay != 0f || az != 0f)
				t.setOrientation(angle, ax, ay, az);
		}
		if (bool()) {
			float[] m = new float[16];
			for (int i = 0; i < 16; i++)
				m[i] = f32();
			Transform tr = new Transform();
			tr.set(m);
			t.setTransform(tr);
		}
	}

	private void node(Node n) throws IOException {
		Base b = object3D();
		transformable(n);
		n.rendering = bool();
		n.picking = bool();
		n.alpha = u8() / 255f;
		n.scope = u32();
		if (bool()) {
			int zt = u8(), yt = u8();
			Node zr = (Node) ref(), yr = (Node) ref();
			n.setAlignment(zr, zt, yr, yt);
		}
		apply(b, n);
	}

	private void group(Group g) throws IOException {
		node(g);
		int n = count();
		for (int i = 0; i < n; i++) {
			Node c = (Node) ref();
			if (c != null)
				g.addChild(c);
		}
	}

	private Object3D world() throws IOException {
		World w = new World();
		group(w);
		Camera c = (Camera) ref();
		if (c != null)
			w.setActiveCamera(c);
		w.setBackground((Background) ref());
		return w;
	}

	private Object3D camera() throws IOException {
		Camera c = new Camera();
		node(c);
		int type = u8();
		if (type == Camera.GENERIC) {
			float[] m = new float[16];
			for (int i = 0; i < 16; i++)
				m[i] = f32();
			Transform t = new Transform();
			t.set(m);
			c.setGeneric(t);
		} else if (type == Camera.PERSPECTIVE || type == Camera.PARALLEL) {
			c.type = type;
			c.fovy = f32();
			c.aspect = f32();
			c.near = f32();
			c.far = f32();
		} else {
			throw new IOException("bad projection");
		}
		return c;
	}

	private Object3D light() throws IOException {
		Light l = new Light();
		node(l);
		l.constant = f32();
		l.linear = f32();
		l.quadratic = f32();
		l.color = rgb();
		l.setMode(u8());
		l.intensity = f32();
		l.spotAngle = f32();
		l.spotExponent = f32();
		return l;
	}

	private Object3D background() throws IOException {
		Base b = object3D();
		Background bg = new Background();
		bg.color = rgba();
		Image2D im = (Image2D) ref();
		int mx = u8(), my = u8();
		int cx = u32(), cy = u32(), cw = u32(), ch = u32();
		bg.setImage(im);
		bg.setImageMode(mx, my);
		bg.cropX = cx;
		bg.cropY = cy;
		bg.cropW = cw;
		bg.cropH = ch;
		bg.depthClear = bool();
		bg.colorClear = bool();
		apply(b, bg);
		return bg;
	}

	private Object3D appearance() throws IOException {
		Base b = object3D();
		Appearance a = new Appearance();
		a.layer = (byte) u8();
		a.compositing = (CompositingMode) ref();
		a.fog = (Fog) ref();
		a.polygon = (PolygonMode) ref();
		a.material = (Material) ref();
		int n = count();
		for (int i = 0; i < n; i++) {
			Texture2D t = (Texture2D) ref();
			if (i < Appearance.UNITS)
				a.textures[i] = t;
		}
		apply(b, a);
		return a;
	}

	private Object3D compositingMode() throws IOException {
		Base b = object3D();
		CompositingMode c = new CompositingMode();
		c.depthTest = bool();
		c.depthWrite = bool();
		c.colorWrite = bool();
		c.alphaWrite = bool();
		c.setBlending(u8());
		c.threshold = u8() / 255f;
		c.offsetFactor = f32();
		c.offsetUnits = f32();
		apply(b, c);
		return c;
	}

	private Object3D fog() throws IOException {
		Base b = object3D();
		Fog f = new Fog();
		f.color = rgb();
		f.setMode(u8());
		if (f.mode == Fog.EXPONENTIAL) {
			f.density = f32();
		} else {
			f.near = f32();
			f.far = f32();
		}
		apply(b, f);
		return f;
	}

	private Object3D polygonMode() throws IOException {
		Base b = object3D();
		PolygonMode m = new PolygonMode();
		m.setCulling(u8());
		m.setShading(u8());
		m.setWinding(u8());
		m.twoSided = bool();
		m.localCamera = bool();
		m.perspective = bool();
		apply(b, m);
		return m;
	}

	private Object3D material() throws IOException {
		Base b = object3D();
		Material m = new Material();
		m.ambient = rgb();
		m.diffuse = rgba();
		m.emissive = rgb();
		m.specular = rgb();
		m.shininess = f32();
		m.tracking = bool();
		apply(b, m);
		return m;
	}

	private byte[] bytes() throws IOException {
		int n = count();
		need(n);
		byte[] r = new byte[n];
		System.arraycopy(d, p, r, 0, n);
		p += n;
		return r;
	}

	private Object3D image2D() throws IOException {
		Base b = object3D();
		int format = u8();
		boolean mutable = bool();
		int w = u32(), h = u32();
		Image2D im;
		if (mutable) {
			im = new Image2D(format, w, h);
		} else {
			byte[] pal = bytes();
			byte[] pix = bytes();
			if (pal.length > 0)
				im = new Image2D(format, w, h, pix, pal);
			else
				im = new Image2D(format, w, h, pix);
		}
		apply(b, im);
		return im;
	}

	private Object3D texture2D() throws IOException {
		Base b = object3D();
		Texture2D t = new Texture2D(placeholder());
		transformable(t);
		Image2D im = (Image2D) ref();
		if (im == null)
			throw new IOException("texture without image");
		t.setImage(im);
		t.blendColor = rgb();
		t.setBlending(u8());
		t.setWrapping(u8(), u8());
		int level = u8(), image = u8();
		t.setFiltering(level, image);
		apply(b, t);
		return t;
	}

	private static Image2D placeholder;

	private static Image2D placeholder() {
		if (placeholder == null)
			placeholder = new Image2D(Image2D.RGB, 1, 1);
		return placeholder;
	}

	private Object3D triangleStripArray() throws IOException {
		Base b = object3D();
		int enc = u8();
		int[] idx = null;
		int start = 0;
		switch (enc) {
		case 0:
			start = u32();
			break;
		case 1:
			start = u8();
			break;
		case 2:
			start = u16();
			break;
		case 128: {
			int n = count();
			idx = new int[n];
			for (int i = 0; i < n; i++)
				idx[i] = u32();
			break;
		}
		case 129: {
			int n = count();
			idx = new int[n];
			for (int i = 0; i < n; i++)
				idx[i] = u8();
			break;
		}
		case 130: {
			int n = count();
			idx = new int[n];
			for (int i = 0; i < n; i++)
				idx[i] = u16();
			break;
		}
		default:
			throw new IOException("bad index encoding");
		}
		int n = count();
		int[] lens = new int[n];
		for (int i = 0; i < n; i++)
			lens[i] = u32();
		TriangleStripArray t = idx == null ? new TriangleStripArray(start, lens)
				: new TriangleStripArray(idx, lens);
		apply(b, t);
		return t;
	}

	private Object3D vertexArray() throws IOException {
		Base b = object3D();
		int size = u8(), comps = u8(), enc = u8(), n = u16();
		if (enc > 1)
			throw new IOException("bad vertex encoding");
		VertexArray va = new VertexArray(n, comps, size);
		int total = n * comps;
		if (size == 1) {
			need(total);
			byte[] v = va.b;
			System.arraycopy(d, p, v, 0, total);
			p += total;
			if (enc == 1) {
				for (int i = comps; i < total; i++)
					v[i] += v[i - comps];
			}
		} else {
			need(total * 2);
			short[] v = va.s;
			for (int i = 0; i < total; i++)
				v[i] = (short) ((d[p + 2 * i] & 255) | d[p + 2 * i + 1] << 8);
			p += total * 2;
			if (enc == 1) {
				for (int i = comps; i < total; i++)
					v[i] += v[i - comps];
			}
		}
		apply(b, va);
		return va;
	}

	private Object3D vertexBuffer() throws IOException {
		Base b = object3D();
		VertexBuffer vb = new VertexBuffer();
		vb.defaultColor = rgba();
		VertexArray pos = (VertexArray) ref();
		float[] bias = {f32(), f32(), f32()};
		float scale = f32();
		if (pos != null)
			vb.setPositions(pos, scale, bias);
		vb.setNormals((VertexArray) ref());
		vb.setColors((VertexArray) ref());
		int n = count();
		for (int i = 0; i < n; i++) {
			VertexArray tc = (VertexArray) ref();
			float[] tb = {f32(), f32(), f32()};
			float ts = f32();
			if (i < Appearance.UNITS && tc != null)
				vb.setTexCoords(i, tc, ts, tb);
		}
		apply(b, vb);
		return vb;
	}

	private Object3D mesh(int type) throws IOException {
		/* The Node fields come first, the class is known only from the type. */
		Group carrier = new Group();
		Base base = object3D();
		transformable(carrier);
		boolean rendering = bool(), picking = bool();
		float alpha = u8() / 255f;
		int scope = u32();
		boolean align = bool();
		int zt = 0, yt = 0;
		Node zr = null, yr = null;
		if (align) {
			zt = u8();
			yt = u8();
			zr = (Node) ref();
			yr = (Node) ref();
		}
		VertexBuffer vb = (VertexBuffer) ref();
		int n = count();
		IndexBuffer[] ibs = new IndexBuffer[n];
		Appearance[] aps = new Appearance[n];
		for (int i = 0; i < n; i++) {
			ibs[i] = (IndexBuffer) ref();
			aps[i] = (Appearance) ref();
		}
		Mesh m;
		if (type == 14) {
			m = new Mesh(vb, ibs, aps);
		} else if (type == 15) {
			int nt = count();
			VertexBuffer[] targets = new VertexBuffer[nt];
			float[] w = new float[nt];
			for (int i = 0; i < nt; i++) {
				targets[i] = (VertexBuffer) ref();
				w[i] = f32();
			}
			MorphingMesh mm = new MorphingMesh(vb, targets, ibs, aps);
			mm.setWeights(w);
			m = mm;
		} else {
			Group skeleton = (Group) ref();
			SkinnedMesh sm = new SkinnedMesh(vb, ibs, aps, skeleton);
			int nb = count();
			for (int i = 0; i < nb; i++) {
				Node bone = (Node) ref();
				int first = u32(), cnt = u32(), weight = u32();
				sm.addTransform(bone, weight, first, cnt);
			}
			m = sm;
		}
		carrier.copyTransformTo(m);
		m.rendering = rendering;
		m.picking = picking;
		m.alpha = alpha;
		m.scope = scope;
		if (align)
			m.setAlignment(zr, zt, yr, yt);
		apply(base, m);
		return m;
	}

	private Object3D sprite() throws IOException {
		Group carrier = new Group();
		Base base = object3D();
		transformable(carrier);
		boolean rendering = bool(), picking = bool();
		float alpha = u8() / 255f;
		int scope = u32();
		boolean align = bool();
		int zt = 0, yt = 0;
		Node zr = null, yr = null;
		if (align) {
			zt = u8();
			yt = u8();
			zr = (Node) ref();
			yr = (Node) ref();
		}
		Image2D im = (Image2D) ref();
		Appearance ap = (Appearance) ref();
		boolean scaled = bool();
		Sprite3D s = new Sprite3D(scaled, im, ap);
		s.setCrop(u32(), u32(), u32(), u32());
		carrier.copyTransformTo(s);
		s.rendering = rendering;
		s.picking = picking;
		s.alpha = alpha;
		s.scope = scope;
		if (align)
			s.setAlignment(zr, zt, yr, yt);
		apply(base, s);
		return s;
	}

	private Object3D keyframeSequence() throws IOException {
		Base b = object3D();
		int interp = u8(), repeat = u8(), enc = u8();
		int duration = u32(), first = u32(), last = u32(), comps = u32(), n = u32();
		if (comps <= 0 || n <= 0 || comps > 1024 || n > 65536)
			throw new IOException("bad keyframes");
		KeyframeSequence ks = new KeyframeSequence(n, comps, interp);
		float[] v = new float[comps];
		if (enc == 0) {
			for (int k = 0; k < n; k++) {
				int t = u32();
				for (int c = 0; c < comps; c++)
					v[c] = f32();
				ks.setKeyframe(k, t, v);
			}
		} else if (enc == 1 || enc == 2) {
			float[] bias = new float[comps], scale = new float[comps];
			for (int c = 0; c < comps; c++)
				bias[c] = f32();
			for (int c = 0; c < comps; c++)
				scale[c] = f32();
			float div = enc == 1 ? 255f : 65535f;
			for (int k = 0; k < n; k++) {
				int t = u32();
				for (int c = 0; c < comps; c++)
					v[c] = bias[c] + scale[c] * ((enc == 1 ? u8() : u16()) / div);
				ks.setKeyframe(k, t, v);
			}
		} else {
			throw new IOException("bad keyframe encoding");
		}
		if (duration > 0)
			ks.setDuration(duration);
		ks.setRepeatMode(repeat);
		ks.setValidRange(first, last);
		apply(b, ks);
		return ks;
	}

	private Object3D animationController() throws IOException {
		Base b = object3D();
		AnimationController c = new AnimationController();
		c.speed = f32();
		c.setWeight(f32());
		int s = u32(), e = u32();
		c.setActiveInterval(s, e);
		c.refSequence = f32();
		c.refWorld = u32();
		apply(b, c);
		return c;
	}

	private Object3D animationTrack() throws IOException {
		Base b = object3D();
		KeyframeSequence ks = (KeyframeSequence) ref();
		AnimationController c = (AnimationController) ref();
		int prop = u32();
		if (ks == null)
			throw new IOException("track without keyframes");
		AnimationTrack t = new AnimationTrack(ks, prop);
		t.controller = c;
		apply(b, t);
		return t;
	}

	/* An external reference: a resource beside the file that refers to it. */
	private Object3D external() throws IOException {
		String uri = string();
		if (depthLimit > 8)
			throw new IOException("references nest too deep");
		String name = uri;
		if (base != null && !uri.startsWith("/") && uri.indexOf(':') < 0) {
			int slash = base.lastIndexOf('/');
			if (slash >= 0)
				name = base.substring(0, slash + 1) + uri;
		}
		Loader l = new Loader(name, depthLimit + 1);
		Object3D[] r = l.loadName(name);
		if (r.length == 0)
			throw new IOException("empty reference " + uri);
		return r[0];
	}
}
