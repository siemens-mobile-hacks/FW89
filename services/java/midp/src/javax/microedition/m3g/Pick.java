/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

/*
 * Group.pick: the ray against every pickable mesh's triangles, in each mesh's own coordinates
 * (the ray is carried there by the inverse of the mesh's transform to the group), the nearest
 * hit in front of the origin. Back faces are skipped where the appearance culls them.
 * Sprites are not picked.
 */
final class Pick {
	private Pick() {
	}

	private static final class Hit {
		float t = Float.MAX_VALUE;
		Node node;
		int submesh;
		float u, v;
		int i0, i1, i2;
		Geom g;
		float[] inverse;
	}

	static boolean pick(Group root, int scope, float[] org, float[] dir, RayIntersection ri,
			Camera camera) {
		Hit hit = new Hit();
		float[] m = Mat.IDENTITY;
		for (int i = 0; i < root.children.size(); i++)
			visit((Node) root.children.elementAt(i), m, scope, org, dir, hit);
		if (hit.node == null)
			return false;
		if (ri != null) {
			ri.node = hit.node;
			ri.distance = hit.t;
			ri.submesh = hit.submesh;
			for (int i = 0; i < 3; i++) {
				ri.ray[i] = org[i];
				ri.ray[3 + i] = dir[i];
			}
			fill(ri, hit);
		}
		return true;
	}

	private static void visit(Node n, float[] parent, int scope, float[] org, float[] dir, Hit hit) {
		/* A Group's own scope says nothing about its children (as when rendering). */
		if (!n.picking || !(n instanceof Group) && (n.scope & scope) == 0)
			return;
		float[] m = n.composeWith(parent);
		if (n instanceof Group) {
			Group g = (Group) n;
			for (int i = 0; i < g.children.size(); i++)
				visit((Node) g.children.elementAt(i), m, scope, org, dir, hit);
		} else if (n instanceof Mesh) {
			mesh((Mesh) n, m, org, dir, hit);
		}
		if (n instanceof SkinnedMesh)
			visit(((SkinnedMesh) n).skeleton, m, scope, org, dir, hit);
	}

	/* Bounds for repeated axis-parallel queries on static triangle strips.
	   The token changes on any vertex write, without retaining old arrays. */
	static final class Bounds {
		final Object key;
		final float scale;
		final float[] bias, limits;

		Bounds(Mesh mesh, Geom g, int count) {
			VertexArray pos = mesh.vertices.positions;
			if (pos.boundsKey == null)
				pos.boundsKey = new Object();
			key = pos.boundsKey;
			scale = g.posScale;
			bias = g.posBias;
			limits = new float[count * 6];
			int base = 0;
			for (int s = 0; s < mesh.submeshes.length; s++) {
				IndexBuffer ib = mesh.submeshes[s];
				int p = 0;
				for (int k = 0; k < ib.lengths.length; k++, base += 6) {
					for (int j = 0; j < 3; j++) {
						limits[base + j] = Float.MAX_VALUE;
						limits[base + j + 3] = -Float.MAX_VALUE;
					}
					for (int i = 0; i < ib.lengths[k]; i++) {
						int v = ib.indices[p++];
						if (v >= g.count)
							continue;
						for (int j = 0; j < 3; j++) {
							float x = pos.value(v, j) * scale + bias[j];
							if (x < limits[base + j])
								limits[base + j] = x;
							if (x > limits[base + j + 3])
								limits[base + j + 3] = x;
						}
					}
				}
			}
		}

		boolean misses(int base, float[] o, float[] d) {
			for (int j = 0; j < 3; j++) {
				if (d[j] == 0 && (o[j] < limits[base + j] || o[j] > limits[base + j + 3]))
					return true;
			}
			return false;
		}
	}

	private static Bounds bounds(Mesh mesh, Geom g, float[] d) {
		if (g.posType == 4 || (d[0] != 0 && d[1] != 0 && d[2] != 0))
			return null;
		Bounds b = mesh.pickBounds;
		if (b != null && b.key == mesh.vertices.positions.boundsKey && b.scale == g.posScale
				&& b.bias[0] == g.posBias[0] && b.bias[1] == g.posBias[1] && b.bias[2] == g.posBias[2])
			return b;
		int count = 0;
		for (int i = 0; i < mesh.submeshes.length; i++)
			count += mesh.submeshes[i].lengths.length;
		/* Avoid caching tiny meshes and cap storage at 6 KiB per mesh. */
		if (count < 4 || count > 256)
			return null;
		return mesh.pickBounds = new Bounds(mesh, g, count);
	}

	/* A group can be queried with several rays. The composed matrices
	   passed down by visit are immutable, including the ancestor transform. */
	static final class Inverse {
		final float[] forward;
		final float[] inverse = new float[16];

		Inverse(float[] m) {
			forward = m;
		}

		boolean matches(float[] m) {
			if (m != forward) {
				for (int i = 0; i < 16; i++)
					if (m[i] != forward[i])
						return false;
			}
			return true;
		}
	}

	private static void mesh(Mesh mesh, float[] toGroup, float[] org, float[] dir, Hit hit) {
		Inverse cached = mesh.pickInverse;
		if (cached == null || !cached.matches(toGroup)) {
			cached = new Inverse(toGroup);
			if (!Mat.invert(cached.inverse, toGroup))
				return;
			mesh.pickInverse = cached;
		}
		float[] inv = cached.inverse;
		float[] o = {org[0], org[1], org[2], 1f}, d = {dir[0], dir[1], dir[2], 0f};
		Mat.transform4(inv, o, 0);
		Mat.transform4(inv, d, 0);
		Geom g = mesh.geometry();
		if (g.pos == null)
			return;
		Bounds bounds = bounds(mesh, g, d);
		int base = 0;
		for (int s = 0; s < mesh.submeshes.length; s++) {
			Appearance a = mesh.appearances[s];
			if (a == null) {
				base += mesh.submeshes[s].lengths.length * 6;
				continue;
			}
			int cull = a.polygon == null ? PolygonMode.CULL_BACK : a.polygon.culling;
			boolean cw = a.polygon != null && a.polygon.winding == PolygonMode.WINDING_CW;
			IndexBuffer ib = mesh.submeshes[s];
			int p = 0;
			for (int k = 0; k < ib.lengths.length; k++, base += 6) {
				if (bounds != null && bounds.misses(base, o, d)) {
					p += ib.lengths[k];
					continue;
				}
				for (int i = 0; i < ib.lengths[k] - 2; i++) {
					int i0 = ib.indices[p + i], i1 = ib.indices[p + i + 1], i2 = ib.indices[p + i + 2];
					if ((i & 1) != 0) {
						int x = i0;
						i0 = i1;
						i1 = x;
					}
					if (i0 >= g.count || i1 >= g.count || i2 >= g.count)
						continue;
					if (triangle(g, i0, i1, i2, o, d, cull, cw, hit)) {
						hit.node = mesh;
						hit.submesh = s;
						hit.i0 = i0;
						hit.i1 = i1;
						hit.i2 = i2;
						hit.g = g;
						hit.inverse = inv;
					}
				}
				p += ib.lengths[k];
			}
		}
	}

	private static boolean outside(float x, float a, float b, float c) {
		return (x < a && x < b && x < c) || (x > a && x > b && x > c);
	}

	/* Moller-Trumbore. */
	private static boolean triangle(Geom g, int i0, int i1, int i2, float[] o, float[] d, int cull,
			boolean cw, Hit hit) {
		/* A constant ray coordinate must lie in the triangle's extent. */
		float ax = g.x(i0), bx = g.x(i1), cx = g.x(i2);
		if (d[0] == 0 && outside(o[0], ax, bx, cx))
			return false;
		float ay = g.y(i0), by = g.y(i1), cy = g.y(i2);
		if (d[1] == 0 && outside(o[1], ay, by, cy))
			return false;
		float az = g.z(i0);
		float e1x = bx - ax, e1y = by - ay, e1z = g.z(i1) - az;
		float e2x = cx - ax, e2y = cy - ay, e2z = g.z(i2) - az;
		float px = d[1] * e2z - d[2] * e2y, py = d[2] * e2x - d[0] * e2z, pz = d[0] * e2y - d[1] * e2x;
		float det = e1x * px + e1y * py + e1z * pz;
		if (det == 0f)
			return false;
		/* det = -d . (e1 x e2): positive when the ray meets the counter-clockwise side. */
		boolean front = cw ? det < 0f : det > 0f;
		if ((cull == PolygonMode.CULL_BACK && !front) || (cull == PolygonMode.CULL_FRONT && front))
			return false;
		float inv = 1f / det;
		float tx = o[0] - ax, ty = o[1] - ay, tz = o[2] - az;
		float u = (tx * px + ty * py + tz * pz) * inv;
		if (u < 0f || u > 1f)
			return false;
		float qx = ty * e1z - tz * e1y, qy = tz * e1x - tx * e1z, qz = tx * e1y - ty * e1x;
		float v = (d[0] * qx + d[1] * qy + d[2] * qz) * inv;
		if (v < 0f || u + v > 1f)
			return false;
		float t = (e2x * qx + e2y * qy + e2z * qz) * inv;
		if (t < 0f || t >= hit.t)
			return false;
		hit.t = t;
		hit.u = u;
		hit.v = v;
		return true;
	}

	private static void fill(RayIntersection ri, Hit h) {
		Geom g = h.g;
		float w0 = 1f - h.u - h.v;
		float[] n = new float[4];
		if (g.nrm != null) {
			for (int c = 0; c < 3; c++) {
				n[c] = w0 * Geom.read(g.nrm, g.nrmType, 3, h.i0, c)
						+ h.u * Geom.read(g.nrm, g.nrmType, 3, h.i1, c)
						+ h.v * Geom.read(g.nrm, g.nrmType, 3, h.i2, c);
			}
		} else {
			float e1x = g.x(h.i1) - g.x(h.i0), e1y = g.y(h.i1) - g.y(h.i0), e1z = g.z(h.i1) - g.z(h.i0);
			float e2x = g.x(h.i2) - g.x(h.i0), e2y = g.y(h.i2) - g.y(h.i0), e2z = g.z(h.i2) - g.z(h.i0);
			n[0] = e1y * e2z - e1z * e2y;
			n[1] = e1z * e2x - e1x * e2z;
			n[2] = e1x * e2y - e1y * e2x;
		}
		float[] it = new float[16];
		System.arraycopy(h.inverse, 0, it, 0, 16);
		Mat.transpose(it);
		Mat.transform4(it, n, 0);
		float len = (float) Math.sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		if (len > 0f) {
			ri.normal[0] = n[0] / len;
			ri.normal[1] = n[1] / len;
			ri.normal[2] = n[2] / len;
		}
		for (int u = 0; u < Appearance.UNITS; u++) {
			ri.s[u] = ri.t[u] = 0f;
			if (g.tc[u] == null)
				continue;
			int c = g.tcComps[u];
			float sc = g.tcScale[u];
			ri.s[u] = sc * (w0 * Geom.read(g.tc[u], g.tcType[u], c, h.i0, 0)
					+ h.u * Geom.read(g.tc[u], g.tcType[u], c, h.i1, 0)
					+ h.v * Geom.read(g.tc[u], g.tcType[u], c, h.i2, 0)) + g.tcBias[u * 3];
			ri.t[u] = sc * (w0 * Geom.read(g.tc[u], g.tcType[u], c, h.i0, 1)
					+ h.u * Geom.read(g.tc[u], g.tcType[u], c, h.i1, 1)
					+ h.v * Geom.read(g.tc[u], g.tcType[u], c, h.i2, 1)) + g.tcBias[u * 3 + 1];
		}
	}
}
