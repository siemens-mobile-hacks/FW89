/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.zip.Adler32;

/* M3G's parts that need no renderer: a pick through a Group, a damaged file. Prints "ok" and
   "FAIL" lines as MidpTest does. */
public final class SceneTest {
	private static int failures;

	private static void check(String name, boolean ok, String detail) {
		System.out.println((ok ? "ok " : "FAIL ") + name + (ok ? "" : ": " + detail));
		if (!ok)
			failures++;
	}

	private static boolean hit(int groupScope, int meshScope, int scope) {
		VertexArray pos = new VertexArray(3, 3, 1);
		pos.set(0, 3, new byte[] {-10, -10, 0, 10, -10, 0, 0, 10, 0});
		VertexBuffer vb = new VertexBuffer();
		vb.setPositions(pos, 1f, null);
		Appearance a = new Appearance();
		PolygonMode both = new PolygonMode();
		both.setCulling(PolygonMode.CULL_NONE);
		a.setPolygonMode(both);
		Mesh mesh = new Mesh(vb, new TriangleStripArray(0, new int[] {3}), a);
		mesh.setScope(meshScope);
		Group inner = new Group(), root = new Group();
		inner.setScope(groupScope);
		inner.addChild(mesh);
		root.addChild(inner);
		return root.pick(scope, 0f, 0f, 5f, 0f, 0f, -1f, new RayIntersection());
	}

	private static void strips() {
		VertexArray pos = new VertexArray(3, 3, 2);
		short[] xyz = {-1, -1, 0, 1, -1, 0, 0, 1, 0};
		pos.set(0, 3, xyz);
		VertexBuffer vb = new VertexBuffer();
		vb.setPositions(pos, 1, null);
		IndexBuffer ib = new TriangleStripArray(new int[] {0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2},
				new int[] {3, 3, 3, 3});
		Mesh mesh = new Mesh(vb, new IndexBuffer[] {ib, ib}, new Appearance[] {null, new Appearance()});
		mesh.setTranslation(1, 0, 2);
		Group root = new Group(), parent = new Group();
		parent.setScale(2, 1, 3);
		parent.addChild(mesh);
		root.addChild(parent);
		RayIntersection ri = new RayIntersection();
		check("pick a transformed strip boundary", root.pick(-1, 2, 1, 9, 0, 0, -1, ri)
				&& ri.getDistance() == 3 && ri.getSubmeshIndex() == 1 && ri.getNormalZ() == 1, "edge");
		check("parallel miss", !root.pick(-1, 8, 0, 9, 0, 0, -1, ri), "outside");
		check("oblique hit", root.pick(-1, 8, 0, 9, -2, 0, -1, ri), "crossing");
		for (int i = 0; i < xyz.length; i += 3)
			xyz[i] += 3;
		pos.set(0, 3, xyz);
		check("pick updated positions", root.pick(-1, 8, 0, 9, 0, 0, -1, ri), "set");
		vb.setPositions(pos, -1, new float[] {3, 0, 0});
		check("pick updated scale and bias", root.pick(-1, 2, 0, 9, 0, 0, -1, ri), "setPositions");
		parent.translate(10, 0, 0);
		check("pick after parent translation", root.pick(-1, 12, 0, 9, 0, 0, -1, ri)
				&& !root.pick(-1, 2, 0, 9, 0, 0, -1, ri), "parent");
		parent.applyAnimation(AnimationTrack.TRANSLATION, new float[] {0, 0, 0}, 3);
		check("pick after animation", root.pick(-1, 2, 0, 9, 0, 0, -1, ri), "animated parent");
		mesh.setScale(0, 1, 1);
		check("singular transform misses", !root.pick(-1, 2, 0, 9, 0, 0, -1, ri), "singular");
	}

	private static void geometryChanges() {
		VertexBuffer vb = new VertexBuffer();
		VertexArray p = new VertexArray(3, 3, 1);
		vb.setPositions(p, 1, null);
		Mesh mesh = new Mesh(vb, new TriangleStripArray(0, new int[] {3}), new Appearance());
		p.set(0, 1, new byte[] {1, 2, 3});
		check("plain positions", mesh.geometry().x(0) == 1, "first");
		p.set(0, 1, new byte[] {4, 5, 6});
		check("edited positions", mesh.geometry().x(0) == 4, "in place");
		vb.setPositions(new VertexArray(3, 3, 1), 1, null);
		check("rebound positions", mesh.geometry().x(0) == 0, "new array");
		vb.setDefaultColor(0xff12abcd);
		check("updated color", mesh.geometry().defaultColor == 0xff12abcd, "set");
		vb.applyAnimation(AnimationTrack.ALPHA, new float[] {0}, 1);
		check("animated alpha", mesh.geometry().defaultColor == 0x12abcd, "animation");
		Transform t = new Transform();
		t.postTranslate(7, 8, 9);
		mesh.localTransform();
		mesh.setTransform(t);
		check("replaced general transform", mesh.localTransform()[3] == 7, "translation");
		mesh.setTransform(null);
		mesh.postRotate(90, 0, 0, 1);
		check("rotated local transform", Math.abs(mesh.localTransform()[4] - 1) < 0.001f, "rotation");
	}

	private static void le32(ByteArrayOutputStream b, int v) {
		for (int i = 0; i < 4; i++)
			b.write(v >> 8 * i);
	}

	/* A file whose one compressed section says it unpacks to UNCOMPRESSED bytes. */
	private static String load(int uncompressed) {
		ByteArrayOutputStream b = new ByteArrayOutputStream();
		int[] id = {0xab, 'J', 'S', 'R', '1', '8', '4', 0xbb, 13, 10, 0x1a, 10};
		for (int i = 0; i < id.length; i++)
			b.write(id[i]);
		b.write(1);
		le32(b, 13 + 4);
		le32(b, uncompressed);
		le32(b, 0);
		byte[] body = b.toByteArray();
		Adler32 sum = new Adler32();
		sum.update(body, id.length, body.length - id.length);
		le32(b, (int)sum.getValue());
		try {
			Loader.load(b.toByteArray(), 0);
			return "loaded";
		} catch (IOException e) {
			return "IOException";
		} catch (Throwable t) {
			return t.toString();
		}
	}

	public static int run() {
		strips();
		geometryChanges();
		check("a pick ignores a group's scope", hit(2, 1, 1) && hit(1, 1, 1) && !hit(1, 2, 1), hit(2, 1, 1) +
		        " " + hit(1, 1, 1) + " " + !hit(1, 2, 1));
		check("a damaged section length is an IOException", load(Integer.MAX_VALUE).equals("IOException"),
		        load(Integer.MAX_VALUE));
		return failures;
	}

	public static void main(String[] args) {
		System.exit(run());
	}
}
