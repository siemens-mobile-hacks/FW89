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
