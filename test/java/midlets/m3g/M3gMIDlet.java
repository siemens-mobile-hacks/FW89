/* SPDX-License-Identifier: MIT */
/*
 * FW89's M3G test (doc/java.md "M3G"). Prints "M3G: ..." lines and ends itself:
 *   M3G: check NAME ok|FAILED      API results (Loader, find, pick, properties, animation)
 *   M3G: hash NAME XXXXXXXX        a frame drawn into a 128x128 image, the same on every phone
 *   M3G: fps NAME N.N              frames per second on the whole screen, for FPS_MS
 *   M3G: heap NAME N               Java heap in use after a collection, in bytes
 *   M3G: done
 * The scenes: "immediate" (a lit, textured cube and a translucent quad in fog, built in code)
 * and "world" (scene.m3g, from tools/java/m3g_scene.py: animated cube, morphing and skinned
 * meshes, a sprite and a background).
 */
import javax.microedition.lcdui.Canvas;
import javax.microedition.lcdui.Display;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.m3g.Appearance;
import javax.microedition.m3g.Background;
import javax.microedition.m3g.Camera;
import javax.microedition.m3g.CompositingMode;
import javax.microedition.m3g.Fog;
import javax.microedition.m3g.Graphics3D;
import javax.microedition.m3g.Image2D;
import javax.microedition.m3g.Light;
import javax.microedition.m3g.Loader;
import javax.microedition.m3g.Material;
import javax.microedition.m3g.Mesh;
import javax.microedition.m3g.MorphingMesh;
import javax.microedition.m3g.Node;
import javax.microedition.m3g.Object3D;
import javax.microedition.m3g.PolygonMode;
import javax.microedition.m3g.RayIntersection;
import javax.microedition.m3g.SkinnedMesh;
import javax.microedition.m3g.Texture2D;
import javax.microedition.m3g.Transform;
import javax.microedition.m3g.TriangleStripArray;
import javax.microedition.m3g.VertexArray;
import javax.microedition.m3g.VertexBuffer;
import javax.microedition.m3g.World;
import javax.microedition.midlet.MIDlet;

public class M3gMIDlet extends MIDlet implements Runnable {
	static final int FPS_MS = 6000;

	private Screen screen;
	private World world;
	private VertexBuffer cubeVb;
	private TriangleStripArray cubeIb;
	private Appearance cubeAp, quadAp;
	private VertexBuffer quadVb;
	private TriangleStripArray quadIb;
	private Camera camera;
	private Light sun, ambient;
	private Background clear;
	int mode; /* 0: immediate, 1: world */
	int time;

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

	static void say(String a, String b, String c) {
		StringBuffer s = new StringBuffer("M3G: ");
		s.append(a).append(' ').append(b).append(' ').append(c);
		System.out.println(s.toString());
	}

	static void check(String name, boolean ok) {
		say("check", name, ok ? "ok" : "FAILED");
	}

	public void run() {
		try {
			Thread.sleep(300);
			test();
		} catch (Throwable t) {
			System.out.println("M3G: failed");
			System.out.println(t.toString());
			t.printStackTrace();
		}
		System.out.println("M3G: done");
		notifyDestroyed();
	}

	static void heap(String name) {
		Runtime r = Runtime.getRuntime();
		System.gc();
		StringBuffer s = new StringBuffer();
		s.append(r.totalMemory() - r.freeMemory());
		say("heap", name, s.toString());
	}

	private void test() throws Exception {
		heap("start");
		Object v = Graphics3D.getProperties().get("maxLights");
		check("properties", v instanceof Integer && ((Integer) v).intValue() >= 8);
		build();
		Object3D[] roots = Loader.load("/scene.m3g");
		world = null;
		for (int i = 0; i < roots.length; i++) {
			if (roots[i] instanceof World)
				world = (World) roots[i];
		}
		check("load", roots.length == 1 && world != null);
		check("find", world.find(10) instanceof Mesh && world.find(20) instanceof MorphingMesh &&
		              world.find(40) instanceof SkinnedMesh && world.find(32) instanceof Node &&
		              world.getActiveCamera() == world.find(1));
		Object3D copy = world.find(10).duplicate();
		check("duplicate", copy instanceof Mesh && copy != world.find(10) &&
		                   ((Mesh) copy).getVertexBuffer() == ((Mesh) world.find(10)).getVertexBuffer());

		Image img = Image.createImage(128, 128);
		mode = 0;
		time = 0;
		hash("immediate", img);
		mode = 1;
		time = 0;
		hash("world-0", img);
		time = 750;
		hash("world-750", img);
		time = 1600;
		hash("world-1600", img);
		Transform t = new Transform();
		((Node) world.find(10)).getCompositeTransform(t);
		float[] m = new float[16];
		t.get(m);
		check("animate", m[3] < -1.3f && m[3] > -1.5f && (m[0] < 0.9f || m[5] < 0.9f));

		RayIntersection ri = new RayIntersection();
		boolean hit = world.pick(-1, 0.5f, 0.5f, world.getActiveCamera(), ri);
		check("pick", hit && ri.getIntersected() != null && ri.getDistance() > 0);
		boolean miss = world.pick(-1, 0.02f, 0.02f, world.getActiveCamera(), ri);
		check("pick-miss", !miss);

		mode = 0;
		fps("immediate");
		heap("immediate");
		mode = 1;
		fps("world");
		heap("world");
	}

	private void hash(String name, Image img) {
		Graphics g = img.getGraphics();
		draw(g, 128, 128);
		int[] px = new int[128 * 128];
		img.getRGB(px, 0, 128, 0, 0, 128, 128);
		int h = 0x811c9dc5;
		for (int i = 0; i < px.length; i++)
			h = (h ^ (px[i] & 0xffffff)) * 0x01000193;
		say("hash", name, Integer.toHexString(h));
	}

	private void fps(String name) throws Exception {
		long start = System.currentTimeMillis(), now = start;
		int frames = 0;
		while (now - start < FPS_MS) {
			time = (int) (now - start);
			screen.repaint();
			screen.serviceRepaints();
			frames++;
			now = System.currentTimeMillis();
		}
		long tenths = frames * 10000L / (now - start);
		StringBuffer s = new StringBuffer();
		s.append(tenths / 10).append('.').append(tenths % 10);
		say("fps", name, s.toString());
	}

	void draw(Graphics g, int w, int h) {
		Graphics3D g3d = Graphics3D.getInstance();
		g3d.bindTarget(g);
		try {
			if (mode == 0) {
				camera.setPerspective(50, (float) w / h, 1, 30);
				Transform ct = new Transform();
				ct.postTranslate(0, 0, 5);
				g3d.setCamera(camera, ct);
				g3d.resetLights();
				Transform lt = new Transform();
				lt.postRotate(-35, 1, 1, 0);
				g3d.addLight(sun, lt);
				g3d.addLight(ambient, null);
				g3d.clear(clear);
				Transform mt = new Transform();
				mt.postRotate(time * 0.09f, 0.3f, 1, 0.2f);
				mt.postRotate(25, 1, 0, 0);
				g3d.render(cubeVb, cubeIb, cubeAp, mt);
				Transform qt = new Transform();
				qt.postTranslate(0.4f, -0.3f, 1.6f);
				qt.postRotate(time * 0.05f, 0, 0, 1);
				g3d.render(quadVb, quadIb, quadAp, qt);
			} else {
				Camera c = world.getActiveCamera();
				c.setPerspective(50, (float) w / h, 1, 50);
				world.animate(time);
				g3d.render(world);
			}
		} finally {
			g3d.releaseTarget();
		}
	}

	private void build() {
		short[] pos = new short[72];
		byte[] nrm = new byte[72];
		short[] tc = new short[48];
		int[] faces = {
			0, 0, 1, -1, -1, 1, 1, -1, 1, 1, 1, 1, -1, 1, 1,
			0, 0, -1, 1, -1, -1, -1, -1, -1, -1, 1, -1, 1, 1, -1,
			1, 0, 0, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1, 1, 1,
			-1, 0, 0, -1, -1, -1, -1, -1, 1, -1, 1, 1, -1, 1, -1,
			0, 1, 0, -1, 1, 1, 1, 1, 1, 1, 1, -1, -1, 1, -1,
			0, -1, 0, -1, -1, -1, 1, -1, -1, 1, -1, 1, -1, -1, 1,
		};
		int[] uv = {0, 2, 2, 2, 2, 0, 0, 0};
		int[] idx = new int[24];
		int[] lens = new int[6];
		for (int f = 0; f < 6; f++) {
			for (int c = 0; c < 4; c++) {
				int v = f * 4 + c;
				for (int k = 0; k < 3; k++) {
					pos[v * 3 + k] = (short) (faces[f * 15 + 3 + c * 3 + k] * 64);
					nrm[v * 3 + k] = (byte) (faces[f * 15 + k] * 127);
				}
				tc[v * 2] = (short) uv[c * 2];
				tc[v * 2 + 1] = (short) uv[c * 2 + 1];
			}
			idx[f * 4] = f * 4;
			idx[f * 4 + 1] = f * 4 + 1;
			idx[f * 4 + 2] = f * 4 + 3;
			idx[f * 4 + 3] = f * 4 + 2;
			lens[f] = 4;
		}
		VertexArray pa = new VertexArray(24, 3, 2);
		pa.set(0, 24, pos);
		VertexArray na = new VertexArray(24, 3, 1);
		na.set(0, 24, nrm);
		VertexArray ta = new VertexArray(24, 2, 2);
		ta.set(0, 24, tc);
		cubeVb = new VertexBuffer();
		cubeVb.setPositions(pa, 1.0f / 64, null);
		cubeVb.setNormals(na);
		cubeVb.setTexCoords(0, ta, 1, null);
		cubeIb = new TriangleStripArray(idx, lens);

		byte[] tex = new byte[16 * 16 * 3];
		for (int y = 0; y < 16; y++) {
			for (int x = 0; x < 16; x++) {
				int i = (y * 16 + x) * 3;
				boolean on = ((x >> 2) + (y >> 2) & 1) != 0;
				tex[i] = (byte) (on ? 240 : 40);
				tex[i + 1] = (byte) (on ? 200 : 90);
				tex[i + 2] = (byte) (on ? 64 : 200);
			}
		}
		Texture2D t2 = new Texture2D(new Image2D(Image2D.RGB, 16, 16, tex));
		t2.setFiltering(Texture2D.FILTER_BASE_LEVEL, Texture2D.FILTER_LINEAR);
		t2.setBlending(Texture2D.FUNC_MODULATE);
		Material mat = new Material();
		mat.setColor(Material.DIFFUSE, 0xffffffff);
		mat.setColor(Material.AMBIENT, 0xff606060);
		mat.setColor(Material.SPECULAR, 0xffffffff);
		mat.setShininess(30);
		cubeAp = new Appearance();
		cubeAp.setMaterial(mat);
		cubeAp.setTexture(0, t2);
		Fog fog = new Fog();
		fog.setMode(Fog.LINEAR);
		fog.setLinear(3, 9);
		fog.setColor(0x302040);
		cubeAp.setFog(fog);

		short[] qp = {-1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0};
		byte[] qc = {(byte) 255, 0, 0, (byte) 160, 0, (byte) 255, 0, (byte) 160,
		             0, 0, (byte) 255, (byte) 160, (byte) 255, (byte) 255, (byte) 255, 40};
		VertexArray qpa = new VertexArray(4, 3, 2);
		qpa.set(0, 4, qp);
		VertexArray qca = new VertexArray(4, 4, 1);
		qca.set(0, 4, qc);
		quadVb = new VertexBuffer();
		quadVb.setPositions(qpa, 0.6f, null);
		quadVb.setColors(qca);
		quadIb = new TriangleStripArray(0, new int[] {4});
		quadAp = new Appearance();
		CompositingMode cm = new CompositingMode();
		cm.setBlending(CompositingMode.ALPHA);
		cm.setDepthWriteEnable(false);
		quadAp.setCompositingMode(cm);
		PolygonMode pm = new PolygonMode();
		pm.setCulling(PolygonMode.CULL_NONE);
		quadAp.setPolygonMode(pm);

		camera = new Camera();
		sun = new Light();
		sun.setMode(Light.DIRECTIONAL);
		sun.setColor(0xfff0e0);
		ambient = new Light();
		ambient.setMode(Light.AMBIENT);
		ambient.setIntensity(0.5f);
		clear = new Background();
		clear.setColor(0x182838);
	}

	class Screen extends Canvas {
		protected void paint(Graphics g) {
			if (camera != null && world != null)
				draw(g, getWidth(), getHeight());
		}
	}
}
