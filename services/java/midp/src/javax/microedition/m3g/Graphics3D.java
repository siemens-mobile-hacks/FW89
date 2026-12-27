/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.util.Hashtable;
import java.util.Vector;

import javax.microedition.lcdui.Graphics;

import fw89.m3g.Render;

/*
 * FW89's M3G renderer (doc/java.md "M3G"): the scene walk, the transforms and the render
 * queue are here; the vertices, the triangles and the pixels are natives (fw89.m3g.Render,
 * services/java/src/m3g*.c) that draw straight into the MIDP Graphics' ARGB pixels.
 */
public class Graphics3D {
	public static final int ANTIALIAS = 2;
	public static final int DITHER = 4;
	public static final int TRUE_COLOR = 8;
	public static final int OVERWRITE = 16;

	static final int MAX_TEXTURE = 1024;
	static final int MAX_VIEWPORT = 1024;

	private static Graphics3D instance;

	private Object target;
	private int[] px;
	private int scan, transX, transY;
	private boolean targetAlpha;
	/* The target's clip, in pixels of px. */
	private int clipX0, clipY0, clipX1, clipY1;
	/* The viewport, in the target's coordinates (after the Graphics' translation). */
	private int vpX, vpY, vpW, vpH;
	private float depthNear = 0f, depthFar = 1f;
	private boolean depthEnabled;
	private int hints;
	private static short[] depth;

	private Camera camera;
	private final float[] cameraToWorld = new float[16];
	private final float[] view = new float[16];
	private final Vector lights = new Vector();
	private final Vector lightMats = new Vector();

	private final int[] st = new int[Render.S_SIZE];
	private final float[] fl = new float[Render.L_SIZE];
	private int[] scratch = new int[64 * Render.VERTEX_INTS];

	private Graphics3D() {
	}

	public static Graphics3D getInstance() {
		if (instance == null)
			instance = new Graphics3D();
		return instance;
	}

	public static Hashtable getProperties() {
		Hashtable h = new Hashtable();
		h.put("supportAntialiasing", Boolean.FALSE);
		h.put("supportTrueColor", Boolean.FALSE);
		h.put("supportDithering", Boolean.FALSE);
		h.put("supportMipmapping", Boolean.FALSE);
		h.put("supportPerspectiveCorrection", Boolean.TRUE);
		h.put("supportLocalCameraLighting", Boolean.TRUE);
		h.put("maxLights", new Integer(Render.MAX_LIGHTS));
		h.put("maxViewportWidth", new Integer(MAX_VIEWPORT));
		h.put("maxViewportHeight", new Integer(MAX_VIEWPORT));
		h.put("maxViewportDimension", new Integer(MAX_VIEWPORT));
		h.put("maxTextureDimension", new Integer(MAX_TEXTURE));
		h.put("maxSpriteCropDimension", new Integer(MAX_TEXTURE));
		h.put("maxTransformsPerVertex", new Integer(4));
		h.put("numTextureUnits", new Integer(Appearance.UNITS));
		return h;
	}

	public void bindTarget(Object target) {
		bindTarget(target, true, 0);
	}

	public void bindTarget(Object target, boolean depthBuffer, int hints) {
		if (target == null)
			throw new NullPointerException();
		if (this.target != null)
			throw new IllegalStateException();
		if ((hints & ~(ANTIALIAS | DITHER | TRUE_COLOR | OVERWRITE)) != 0)
			throw new IllegalArgumentException();
		int w, h;
		if (target instanceof Graphics) {
			Graphics g = (Graphics) target;
			px = g.fw89Pixels();
			scan = g.fw89Scan();
			transX = g.getTranslateX();
			transY = g.getTranslateY();
			clipX0 = g.getClipX() + transX;
			clipY0 = g.getClipY() + transY;
			clipX1 = clipX0 + g.getClipWidth();
			clipY1 = clipY0 + g.getClipHeight();
			int rows = px.length / scan;
			if (clipX0 < 0)
				clipX0 = 0;
			if (clipY0 < 0)
				clipY0 = 0;
			if (clipX1 > scan)
				clipX1 = scan;
			if (clipY1 > rows)
				clipY1 = rows;
			targetAlpha = false;
			w = clipX1 - clipX0;
			h = clipY1 - clipY0;
			vpX = clipX0 - transX;
			vpY = clipY0 - transY;
		} else if (target instanceof Image2D) {
			Image2D im = (Image2D) target;
			if (!im.mutable || (im.format != Image2D.RGB && im.format != Image2D.RGBA))
				throw new IllegalArgumentException();
			px = im.px;
			scan = im.width;
			transX = transY = 0;
			clipX0 = clipY0 = 0;
			clipX1 = w = im.width;
			clipY1 = h = im.height;
			targetAlpha = im.format == Image2D.RGBA;
			vpX = vpY = 0;
		} else {
			throw new IllegalArgumentException();
		}
		if (w > MAX_VIEWPORT || h > MAX_VIEWPORT)
			throw new IllegalArgumentException();
		vpW = w > 0 ? w : 1;
		vpH = h > 0 ? h : 1;
		this.target = target;
		this.hints = hints;
		depthEnabled = depthBuffer;
		if (depthBuffer) {
			int need = px.length;
			if (depth == null || depth.length < need) {
				depth = null;
				depth = new short[need];
			}
		}
	}

	public Object getTarget() {
		return target;
	}

	public void releaseTarget() {
		if (target instanceof Image2D) {
			Image2D im = (Image2D) target;
			/* Pixels written without alpha keep the image's format. */
			if (im.format == Image2D.RGB) {
				for (int i = 0; i < im.px.length; i++)
					im.px[i] |= 0xff000000;
			}
		}
		target = null;
		px = null;
	}

	public boolean isDepthBufferEnabled() {
		return depthEnabled;
	}

	public int getHints() {
		return hints;
	}

	public void setViewport(int x, int y, int width, int height) {
		if (width <= 0 || height <= 0 || width > MAX_VIEWPORT || height > MAX_VIEWPORT)
			throw new IllegalArgumentException();
		vpX = x;
		vpY = y;
		vpW = width;
		vpH = height;
	}

	public int getViewportX() {
		return vpX;
	}

	public int getViewportY() {
		return vpY;
	}

	public int getViewportWidth() {
		return vpW;
	}

	public int getViewportHeight() {
		return vpH;
	}

	public void setDepthRange(float near, float far) {
		if (near < 0f || near > 1f || far < 0f || far > 1f)
			throw new IllegalArgumentException();
		depthNear = near;
		depthFar = far;
	}

	public float getDepthRangeNear() {
		return depthNear;
	}

	public float getDepthRangeFar() {
		return depthFar;
	}

	/* The viewport in pixels of px, cut to the clip: {x0, y0, x1, y1}, or null when empty. */
	private int[] area() {
		int x0 = Math.max(vpX + transX, clipX0), y0 = Math.max(vpY + transY, clipY0);
		int x1 = Math.min(vpX + transX + vpW, clipX1), y1 = Math.min(vpY + transY + vpH, clipY1);
		if (x1 <= x0 || y1 <= y0)
			return null;
		return new int[] {x0, y0, x1, y1};
	}

	private void checkTarget() {
		if (target == null)
			throw new IllegalStateException();
	}

	public void clear(Background background) {
		checkTarget();
		int[] a = area();
		if (a == null)
			return;
		if (background == null) {
			Render.clear(px, scan, depthEnabled ? depth : null, a[0], a[1], a[2], a[3], 0, true,
					depthEnabled, targetAlpha);
			return;
		}
		if (background.colorClear) {
			if (background.image == null) {
				Render.clear(px, scan, null, a[0], a[1], a[2], a[3], background.color, true, false,
						targetAlpha);
			} else {
				int[] b = new int[Render.BG_SIZE];
				Image2D im = background.image;
				b[Render.BG_VX] = vpX + transX;
				b[Render.BG_VY] = vpY + transY;
				b[Render.BG_VW] = vpW;
				b[Render.BG_VH] = vpH;
				b[Render.BG_CX0] = a[0];
				b[Render.BG_CY0] = a[1];
				b[Render.BG_CX1] = a[2];
				b[Render.BG_CY1] = a[3];
				b[Render.BG_IW] = im.width;
				b[Render.BG_IH] = im.height;
				b[Render.BG_CROP_X] = background.cropX;
				b[Render.BG_CROP_Y] = background.cropY;
				b[Render.BG_CROP_W] = background.cropW;
				b[Render.BG_CROP_H] = background.cropH;
				b[Render.BG_REPEAT_X] = background.modeX == Background.REPEAT ? 1 : 0;
				b[Render.BG_REPEAT_Y] = background.modeY == Background.REPEAT ? 1 : 0;
				b[Render.BG_COLOR] = background.color;
				b[Render.BG_COLOR_CLEAR] = 1;
				b[Render.BG_TARGET_ALPHA] = targetAlpha ? 1 : 0;
				Render.background(px, scan, b, im.px);
			}
		}
		if (background.depthClear && depthEnabled)
			Render.clear(px, scan, depth, a[0], a[1], a[2], a[3], 0, false, true, targetAlpha);
	}

	public int addLight(Light light, Transform transform) {
		if (light == null)
			throw new NullPointerException();
		lights.addElement(light);
		lightMats.addElement(matrixOf(transform));
		return lights.size() - 1;
	}

	public void setLight(int index, Light light, Transform transform) {
		if (index < 0 || index >= lights.size())
			throw new IndexOutOfBoundsException();
		lights.setElementAt(light, index);
		lightMats.setElementAt(matrixOf(transform), index);
	}

	public void resetLights() {
		lights.removeAllElements();
		lightMats.removeAllElements();
	}

	public int getLightCount() {
		return lights.size();
	}

	public Light getLight(int index, Transform transform) {
		if (index < 0 || index >= lights.size())
			throw new IndexOutOfBoundsException();
		if (transform != null)
			System.arraycopy((float[]) lightMats.elementAt(index), 0, transform.m, 0, 16);
		return (Light) lights.elementAt(index);
	}

	private static float[] matrixOf(Transform t) {
		float[] m = new float[16];
		if (t == null)
			Mat.identity(m);
		else
			System.arraycopy(t.m, 0, m, 0, 16);
		return m;
	}

	public void setCamera(Camera camera, Transform transform) {
		this.camera = camera;
		if (transform == null)
			Mat.identity(cameraToWorld);
		else
			System.arraycopy(transform.m, 0, cameraToWorld, 0, 16);
		if (camera != null && !Mat.invert(view, cameraToWorld))
			throw new ArithmeticException();
	}

	public Camera getCamera(Transform transform) {
		if (transform != null)
			System.arraycopy(cameraToWorld, 0, transform.m, 0, 16);
		return camera;
	}

	/* --- Rendering ------------------------------------------------------------------------ */

	/* One thing to draw: a submesh or a sprite, with its transform to eye space. */
	private static final class Item {
		Geom geom;
		IndexBuffer ib;
		Appearance app;
		Sprite3D sprite;
		float[] mv;
		float alpha;
		int scope;
		int layer;
		boolean blended;

		boolean lit() {
			return geom != null && geom.nrm != null && app.material != null;
		}
	}

	private static final int[] CLEAR_STATE = new int[Render.S_SIZE];

	/* The projection, normal matrix and lights occupy separate regions of
	   fl. Submeshes of one mesh share an immutable modelview. Invalidate
	   all three regions in prepareLights at the start of every render. */
	private float[] normalView;
	private boolean packedProjection;
	private int packedScope, packedLights;

	/* Lights in eye coordinates, for the draws of one frame. */
	private Light[] frameLights;
	private float[][] frameLightEye;

	public void render(VertexBuffer vertices, IndexBuffer triangles, Appearance appearance,
			Transform transform) {
		render(vertices, triangles, appearance, transform, -1);
	}

	public void render(VertexBuffer vertices, IndexBuffer triangles, Appearance appearance,
			Transform transform, int scope) {
		if (vertices == null || triangles == null || appearance == null)
			throw new NullPointerException();
		checkTarget();
		checkCamera();
		if (vertices.positions == null)
			throw new IllegalStateException();
		if (triangles.maxIndex >= vertices.getVertexCount())
			throw new IllegalStateException();
		Item it = new Item();
		it.geom = Geom.of(vertices);
		it.ib = triangles;
		it.app = appearance;
		it.mv = new float[16];
		it.alpha = 1f;
		it.scope = scope;
		Mat.mul(it.mv, view, matrixOf(transform));
		prepareLights(lights, lightMats);
		drawItem(it);
	}

	private void checkCamera() {
		if (camera == null)
			throw new IllegalStateException();
	}

	public void render(Node node, Transform transform) {
		if (node == null)
			throw new NullPointerException();
		if (!(node instanceof Mesh || node instanceof Sprite3D || node instanceof Group))
			throw new IllegalArgumentException();
		checkTarget();
		checkCamera();
		float[] m = new float[16];
		Mat.mul(m, view, matrixOf(transform));
		Vector items = new Vector();
		collect(node, m, 1f, items, camera.scope, true);
		prepareLights(lights, lightMats);
		drawAll(items);
	}

	public void render(World world) {
		if (world == null)
			throw new NullPointerException();
		checkTarget();
		Camera cam = world.camera;
		if (cam == null)
			throw new IllegalStateException();
		Transform t = new Transform();
		if (!cam.getTransformTo(world, t))
			throw new IllegalStateException();
		float[] v = new float[16];
		if (!Mat.invert(v, t.m))
			throw new ArithmeticException();
		clear(world.background);
		Camera saved = camera;
		float[] savedView = new float[16];
		System.arraycopy(view, 0, savedView, 0, 16);
		camera = cam;
		System.arraycopy(v, 0, view, 0, 16);
		try {
			Vector items = new Vector();
			for (int i = 0; i < world.children.size(); i++)
				collect((Node) world.children.elementAt(i), v, 1f, items, cam.scope, false);

			/* Only meshes with both normals and a material consume lights.
			   Avoid a second traversal of an entirely unlit scene. */
			Vector ls = new Vector(), ms = new Vector();
			for (int i = 0; i < items.size(); i++) {
				Item it = (Item) items.elementAt(i);
				if (it.lit()) {
					findLights(world, null, ls, ms);
					break;
				}
			}
			prepareLights(ls, ms);
			drawAll(items);
		} finally {
			camera = saved;
			System.arraycopy(savedView, 0, view, 0, 16);
		}
	}

	private void findLights(Group g, float[] parent, Vector ls, Vector ms) {
		for (int i = 0; i < g.children.size(); i++) {
			Node n = (Node) g.children.elementAt(i);
			if (!n.rendering || !(n instanceof Light || n instanceof Group))
				continue;
			float[] m = new float[16];
			n.composite(m);
			if (parent != null)
				Mat.mul(m, parent, m);
			if (n instanceof Light) {
				ls.addElement(n);
				ms.addElement(m);
			} else if (n instanceof Group) {
				findLights((Group) n, m, ls, ms);
			}
		}
	}

	private void prepareLights(Vector ls, Vector ms) {
		normalView = null;
		packedProjection = false;
		packedLights = -1;
		int n = ls.size();
		frameLights = new Light[n];
		frameLightEye = new float[n][];
		for (int i = 0; i < n; i++) {
			frameLights[i] = (Light) ls.elementAt(i);
			float[] e = new float[16];
			Mat.mul(e, view, (float[]) ms.elementAt(i));
			frameLightEye[i] = e;
		}
	}

	/* The node's draws into items; the node's own transform is left out for the node given to
	   render(Node, Transform) (JSR-184). */
	private void collect(Node n, float[] parent, float alpha, Vector items, int camScope,
			boolean top) {
		if (!n.rendering)
			return;
		if (n instanceof Group) {
			if (((Group) n).children.isEmpty())
				return;
		} else if (!(n instanceof Mesh || n instanceof Sprite3D) || (n.scope & camScope) == 0) {
			return;
		}
		/* The modelview is read-only throughout the subtree. */
		float[] m = parent;
		if (!top) {
			float[] local = new float[16];
			n.composite(local);
			if (!Mat.isIdentity(local)) {
				m = new float[16];
				Mat.mul(m, parent, local);
			}
		}
		alpha *= n.alpha;
		if (n instanceof Group) {
			Group g = (Group) n;
			for (int i = 0; i < g.children.size(); i++)
				collect((Node) g.children.elementAt(i), m, alpha, items, camScope, false);
			return;
		}
		if (n instanceof Mesh) {
			Mesh mesh = (Mesh) n;
			Geom geom = null;
			for (int s = 0; s < mesh.submeshes.length; s++) {
				Appearance a = mesh.appearances[s];
				if (a == null)
					continue;
				if (geom == null) {
					geom = mesh.geometry();
					if (geom.pos == null)
						return;
				}
				Item it = new Item();
				it.geom = geom;
				it.ib = mesh.submeshes[s];
				it.app = a;
				it.mv = m;
				it.alpha = alpha;
				it.scope = n.scope;
				add(items, it);
			}
			if (n instanceof SkinnedMesh)
				collect(((SkinnedMesh) n).skeleton, m, alpha, items, camScope, false);
		} else if (n instanceof Sprite3D) {
			Sprite3D sp = (Sprite3D) n;
			if (sp.appearance == null)
				return;
			Item it = new Item();
			it.sprite = sp;
			it.app = sp.appearance;
			it.mv = m;
			it.alpha = alpha;
			it.scope = n.scope;
			add(items, it);
		}
	}

	/* Sorted by layer; in a layer the blended ones after the others, otherwise in order. */
	private static void add(Vector items, Item it) {
		it.layer = it.app.layer;
		CompositingMode c = it.app.compositing;
		it.blended = c != null && c.blending != CompositingMode.REPLACE;
		int i = items.size();
		while (i > 0) {
			Item p = (Item) items.elementAt(i - 1);
			if (p.layer < it.layer || (p.layer == it.layer && (!p.blended || it.blended)))
				break;
			i--;
		}
		items.insertElementAt(it, i);
	}

	private void drawAll(Vector items) {
		for (int i = 0; i < items.size(); i++)
			drawItem((Item) items.elementAt(i));
	}

	private void drawItem(Item it) {
		if (area() == null)
			return;
		if (it.sprite != null)
			drawSprite(it);
		else
			drawMesh(it);
	}

	private static int blendCode(CompositingMode c) {
		if (c == null)
			return Render.B_REPLACE;
		switch (c.blending) {
		case CompositingMode.ALPHA:
			return Render.B_ALPHA;
		case CompositingMode.ALPHA_ADD:
			return Render.B_ALPHA_ADD;
		case CompositingMode.MODULATE:
			return Render.B_MODULATE;
		case CompositingMode.MODULATE_X2:
			return Render.B_MODULATE_X2;
		}
		return Render.B_REPLACE;
	}

	private int compositingFlags(CompositingMode c) {
		int f = 0;
		if (c == null || c.colorWrite)
			f |= Render.F_COLOR_WRITE;
		if (c == null || c.alphaWrite)
			f |= Render.F_ALPHA_WRITE;
		if (depthEnabled) {
			f |= Render.F_DEPTH_BUFFER;
			if (c == null || c.depthTest)
				f |= Render.F_DEPTH_TEST;
			if (c == null || c.depthWrite)
				f |= Render.F_DEPTH_WRITE;
		}
		if (targetAlpha)
			f |= Render.F_TARGET_ALPHA;
		return f;
	}

	private void drawMesh(Item it) {
		Geom g = it.geom;
		Appearance a = it.app;
		IndexBuffer ib = it.ib;
		if (ib.maxIndex >= g.count)
			return;
		CompositingMode cm = a.compositing;
		PolygonMode pm = a.polygon;
		Material mat = a.material;
		int[] s = st;
		float[] f = fl;
		System.arraycopy(CLEAR_STATE, 0, s, 0, s.length);
		int flags = compositingFlags(cm);
		boolean lit = it.lit();
		if (lit) {
			flags |= Render.F_LIGHTING;
			if (mat.tracking)
				flags |= Render.F_TRACKING;
		}
		int cull = Render.S_CULL;
		s[cull] = 1;
		if (pm != null) {
			s[cull] = pm.culling == PolygonMode.CULL_NONE ? 0 : pm.culling == PolygonMode.CULL_FRONT ? 2 : 1;
			if (pm.winding == PolygonMode.WINDING_CW)
				flags |= Render.F_CW;
			if (pm.shading == PolygonMode.SHADE_FLAT)
				flags |= Render.F_FLAT;
			if (pm.twoSided)
				flags |= Render.F_TWO_SIDED;
			if (pm.localCamera)
				flags |= Render.F_LOCAL_VIEWER;
			if (pm.perspective)
				flags |= Render.F_PERSPECTIVE;
		} else {
			flags |= Render.F_PERSPECTIVE;
		}
		s[Render.S_FLAGS] = flags;
		s[Render.S_VP_X] = vpX + transX;
		s[Render.S_VP_Y] = vpY + transY;
		s[Render.S_VP_W] = vpW;
		s[Render.S_VP_H] = vpH;
		s[Render.S_CLIP_X0] = clipX0;
		s[Render.S_CLIP_Y0] = clipY0;
		s[Render.S_CLIP_X1] = clipX1;
		s[Render.S_CLIP_Y1] = clipY1;
		s[Render.S_COUNT] = g.count;
		s[Render.S_POS_TYPE] = g.posType;
		s[Render.S_NRM_TYPE] = lit ? g.nrmType : 0;
		s[Render.S_COL_TYPE] = g.col != null ? g.colType : 0;
		s[Render.S_COL_COMPS] = g.colComps;
		s[Render.S_DEFAULT_COLOR] = g.defaultColor;
		s[Render.S_BLEND] = blendCode(cm);
		s[Render.S_ALPHA_REF] = cm == null ? 0 : (int) (cm.threshold * 256f + 0.5f);
		s[Render.S_ALPHA_FACTOR] = (int) (it.alpha * 65536f + 0.5f);
		float[] mv = it.mv;
		System.arraycopy(mv, 0, f, Render.L_MV, 12);
		if (!packedProjection) {
			camera.projection(tmp16);
			System.arraycopy(tmp16, 0, f, Render.L_PROJ, 16);
			packedProjection = true;
		}
		f[Render.L_POS_SCALE] = g.posScale;
		f[Render.L_POS_BIAS] = g.posBias[0];
		f[Render.L_POS_BIAS + 1] = g.posBias[1];
		f[Render.L_POS_BIAS + 2] = g.posBias[2];
		f[Render.L_DEPTH_NEAR] = depthNear;
		f[Render.L_DEPTH_FAR] = depthFar;
		if (cm != null) {
			f[Render.L_OFFSET_FACTOR] = cm.offsetFactor;
			f[Render.L_OFFSET_UNITS] = cm.offsetUnits;
		} else {
			f[Render.L_OFFSET_FACTOR] = f[Render.L_OFFSET_UNITS] = 0f;
		}
		if (lit) {
			if (mv != normalView) {
				normalMatrix(mv, f);
				normalView = mv;
			}
			s[Render.S_MAT_AMBIENT] = mat.ambient;
			s[Render.S_MAT_DIFFUSE] = mat.diffuse;
			s[Render.S_MAT_EMISSIVE] = mat.emissive;
			s[Render.S_MAT_SPECULAR] = mat.specular;
			f[Render.L_SHININESS] = mat.shininess;
			if (packedLights < 0 || packedScope != it.scope) {
				packedLights = packLights(it.scope, f);
				packedScope = it.scope;
			}
			s[Render.S_NLIGHTS] = packedLights;
		}
		Fog fog = a.fog;
		if (fog != null) {
			s[Render.S_FOG_MODE] = fog.mode == Fog.LINEAR ? 1 : 2;
			s[Render.S_FOG_COLOR] = fog.color;
			f[Render.L_FOG_NEAR] = fog.near;
			f[Render.L_FOG_FAR] = fog.far;
			f[Render.L_FOG_DENSITY] = fog.density;
		}
		int[] tex0 = null, tex1 = null;
		for (int u = 0; u < Appearance.UNITS; u++) {
			Texture2D t = a.textures[u];
			if (t == null || g.tc[u] == null)
				continue;
			int o = Render.S_TEX + u * Render.S_TEX_SIZE;
			Image2D im = t.image;
			s[o + Render.TX_ON] = 1;
			s[o + Render.TX_W] = im.width;
			s[o + Render.TX_H] = im.height;
			s[o + Render.TX_FMT] = im.format;
			s[o + Render.TX_FUNC] = t.blending;
			s[o + Render.TX_BLEND_COLOR] = t.blendColor;
			s[o + Render.TX_WRAP] = (t.wrapS == Texture2D.WRAP_REPEAT ? 1 : 0)
					| (t.wrapT == Texture2D.WRAP_REPEAT ? 2 : 0);
			s[o + Render.TX_FILTER] = t.imageFilter == Texture2D.FILTER_LINEAR ? 1 : 0;
			s[o + Render.TX_TYPE] = g.tcType[u];
			s[o + Render.TX_COMPS] = g.tcComps[u];
			int lo = Render.L_TEX + u * Render.L_TEX_SIZE;
			f[lo] = g.tcScale[u];
			f[lo + 1] = g.tcBias[u * 3];
			f[lo + 2] = g.tcBias[u * 3 + 1];
			f[lo + 3] = g.tcBias[u * 3 + 2];
			t.composite(tmp16);
			System.arraycopy(tmp16, 0, f, lo + 4, 8);
			System.arraycopy(tmp16, 12, f, lo + 12, 4);
			if (u == 0)
				tex0 = im.px;
			else
				tex1 = im.px;
		}
		int need = g.count * Render.VERTEX_INTS;
		if (scratch.length < need)
			scratch = new int[need];
		Render.draw(px, scan, depthEnabled ? depth : null, s, f, g.pos, lit ? g.nrm : null,
				g.col, tex0 != null ? g.tc[0] : null, tex1 != null ? g.tc[1] : null, tex0, tex1,
				ib.indices, ib.lengths, scratch);
	}

	private final float[] tmp16 = new float[16];

	/* The inverse transpose of the modelview's 3x3, for the normals. */
	private void normalMatrix(float[] mv, float[] f) {
		float[] inv = tmp16;
		boolean ok = Mat.invert(inv, mv);
		for (int r = 0; r < 3; r++) {
			for (int c = 0; c < 3; c++)
				f[Render.L_NM + r * 3 + c] = ok ? inv[c * 4 + r] : mv[r * 4 + c];
		}
	}

	private int packLights(int scope, float[] f) {
		int n = 0;
		for (int i = 0; i < frameLights.length && n < Render.MAX_LIGHTS; i++) {
			Light l = frameLights[i];
			if (l == null || (l.scope & scope) == 0)
				continue;
			float[] e = frameLightEye[i];
			int o = Render.L_LIGHTS + n * Render.L_LIGHT_SIZE;
			float k = l.intensity / 255f;
			f[o] = l.mode;
			f[o + 1] = (l.color >> 16 & 255) * k;
			f[o + 2] = (l.color >> 8 & 255) * k;
			f[o + 3] = (l.color & 255) * k;
			if (l.mode == Light.AMBIENT) {
				n++;
				continue;
			}
			f[o + 4] = e[3];
			f[o + 5] = e[7];
			f[o + 6] = e[11];
			/* The light's -Z axis. */
			float dx = -e[2], dy = -e[6], dz = -e[10];
			float len = (float) Math.sqrt(dx * dx + dy * dy + dz * dz);
			if (len > 0f) {
				dx /= len;
				dy /= len;
				dz /= len;
			}
			if (l.mode == Light.DIRECTIONAL) {
				dx = -dx;
				dy = -dy;
				dz = -dz;
			}
			f[o + 7] = dx;
			f[o + 8] = dy;
			f[o + 9] = dz;
			f[o + 10] = l.mode == Light.SPOT ? Mat.cos((float) Math.toRadians(l.spotAngle)) : 0f;
			f[o + 11] = l.spotExponent;
			f[o + 12] = l.constant;
			f[o + 13] = l.linear;
			f[o + 14] = l.quadratic;
			n++;
		}
		return n;
	}

	/* A sprite: its origin projected; scaled ones are as large as the node's unit square
	   seen from the camera, unscaled ones as large as their crop in pixels. */
	private void drawSprite(Item it) {
		Sprite3D sp = it.sprite;
		float[] mv = it.mv;
		float[] p = tmp16;
		camera.projection(p);
		float ex = mv[3], ey = mv[7], ez = mv[11];
		float[] c = {ex, ey, ez, 1f};
		Mat.transform4(p, c, 0);
		if (c[3] <= 0f || c[2] < -c[3] || c[2] > c[3])
			return;
		float sx = vpW * 0.5f, sy = vpH * 0.5f;
		float cx = vpX + transX + sx * (1f + c[0] / c[3]);
		float cy = vpY + transY + sy * (1f - c[1] / c[3]);
		float hw, hh;
		if (sp.scaled) {
			float lx = (float) Math.sqrt(mv[0] * mv[0] + mv[4] * mv[4] + mv[8] * mv[8]);
			float ly = (float) Math.sqrt(mv[1] * mv[1] + mv[5] * mv[5] + mv[9] * mv[9]);
			float[] a = {ex + lx * 0.5f, ey + ly * 0.5f, ez, 1f};
			Mat.transform4(p, a, 0);
			if (a[3] <= 0f)
				return;
			hw = Math.abs(sx * (1f + a[0] / a[3]) + vpX + transX - cx);
			hh = Math.abs(cy - (vpY + transY + sy * (1f - a[1] / a[3])));
		} else {
			hw = Math.abs(sp.cropW) * 0.5f;
			hh = Math.abs(sp.cropH) * 0.5f;
		}
		int[] a = area();
		CompositingMode cm = it.app.compositing;
		int[] s = new int[Render.SP_SIZE];
		s[Render.SP_X0] = (int) ((cx - hw) * 16f);
		s[Render.SP_Y0] = (int) ((cy - hh) * 16f);
		s[Render.SP_X1] = (int) ((cx + hw) * 16f);
		s[Render.SP_Y1] = (int) ((cy + hh) * 16f);
		s[Render.SP_CX0] = a[0];
		s[Render.SP_CY0] = a[1];
		s[Render.SP_CX1] = a[2];
		s[Render.SP_CY1] = a[3];
		Image2D im = sp.image;
		s[Render.SP_IW] = im.width;
		s[Render.SP_IH] = im.height;
		s[Render.SP_CROP_X] = sp.cropX;
		s[Render.SP_CROP_Y] = sp.cropY;
		s[Render.SP_CROP_W] = sp.cropW;
		s[Render.SP_CROP_H] = sp.cropH;
		float zw = c[2] / c[3];
		float d = depthNear + (depthFar - depthNear) * (zw + 1f) * 0.5f;
		s[Render.SP_DEPTH] = (int) (d * 65535f);
		s[Render.SP_FLAGS] = compositingFlags(cm);
		s[Render.SP_BLEND] = blendCode(cm);
		s[Render.SP_ALPHA_REF] = cm == null ? 0 : (int) (cm.threshold * 256f + 0.5f);
		Fog fog = it.app.fog;
		s[Render.SP_FOG] = 65536;
		if (fog != null) {
			float dist = -ez;
			float ff;
			if (fog.mode == Fog.LINEAR)
				ff = fog.far == fog.near ? 1f : (fog.far - dist) / (fog.far - fog.near);
			else
				ff = (float) Mat.exp(-fog.density * dist);
			s[Render.SP_FOG] = (int) (Mat.clamp01(ff) * 65536f);
			s[Render.SP_FOG_COLOR] = fog.color;
		}
		s[Render.SP_ALPHA] = (int) (it.alpha * 65536f + 0.5f);
		s[Render.SP_FORMAT_ALPHA] = im.format == Image2D.ALPHA ? 1 : 0;
		Render.sprite(px, scan, depthEnabled ? depth : null, im.px, s);
	}
}
