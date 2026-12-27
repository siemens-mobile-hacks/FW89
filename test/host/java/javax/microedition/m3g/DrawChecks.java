/* SPDX-License-Identifier: MIT */
package javax.microedition.m3g;

import java.util.Arrays;

/* Compare packed state shared by submeshes with independent render calls. */
public class DrawChecks {
	public static void check() {
		Graphics3D g = Graphics3D.getInstance();
		Image2D image = new Image2D(Image2D.RGB, 96, 96);
		Camera camera = new Camera();
		VertexBuffer v = new VertexBuffer();
		VertexArray p = new VertexArray(4, 3, 1);
		p.set(0, 4, new byte[] {-1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0});
		v.setPositions(p, .7f, null);
		VertexArray n = new VertexArray(4, 3, 1);
		n.set(0, 4, new byte[] {0, 0, 127, 0, 0, 127, 0, 0, 127, 0, 0, 127});
		v.setNormals(n);
		Appearance a = new Appearance();
		a.setMaterial(new Material());
		IndexBuffer[] triangles = {
			new TriangleStripArray(0, new int[] {3}),
			new TriangleStripArray(new int[] {2, 1, 3}, new int[] {3})
		};
		Light sun = new Light(), ambient = new Light();
		sun.setMode(Light.DIRECTIONAL);
		sun.setScope(1);
		ambient.setMode(Light.AMBIENT);
		ambient.setScope(2);
		g.addLight(sun, null);
		g.addLight(ambient, null);
		g.setCamera(camera, null);
		g.bindTarget(image);
		try {
			int[] previous = null;
			for (int frame = 0; frame < 2; frame++) {
				camera.setPerspective(55 + frame * 10, 1, 1, 10);
				sun.setColor(frame == 0 ? 0xff0000 : 0x00ff00);
				Group group = new Group();
				Transform[] poses = {new Transform(), new Transform()};
				for (int i = 0; i < 2; i++) {
					Mesh m = new Mesh(v, triangles, new Appearance[] {a, a});
					m.setScope(1 << i);
					m.setTranslation(i == 0 ? -.85f : .85f, 0, -4);
					m.setOrientation(20 * i + frame * 15, 0, 1, 0);
					m.getCompositeTransform(poses[i]);
					group.addChild(m);
				}
				g.clear(null);
				g.render(group, null);
				int[] grouped = (int[]) image.px.clone();
				if (Arrays.equals(previous, grouped))
					throw new AssertionError("frame state");
				previous = grouped;
				g.clear(null);
				for (int i = 0; i < poses.length; i++)
					for (int j = 0; j < triangles.length; j++)
						g.render(v, triangles[j], a, poses[i], 1 << i);
				if (!Arrays.equals(grouped, image.px))
					throw new AssertionError("per-mesh state");
			}
			worldLighting(g, image, camera, sun, v, triangles[0]);
		} finally {
			g.releaseTarget();
			g.resetLights();
			g.setCamera(null, null);
		}
	}

	/* Compare a world with immediate draws as the same mesh gains and loses lighting. */
	private static void worldLighting(Graphics3D g, Image2D image, Camera camera, Light sun,
			VertexBuffer vertices, IndexBuffer triangle) {
		World world = new World();
		world.addChild(camera);
		world.setActiveCamera(camera);
		Group lights = new Group();
		lights.addChild(sun);
		world.addChild(lights);
		Group group = new Group();
		group.setTranslation(.25f, 0, -3);
		Appearance app = new Appearance();
		Mesh mesh = new Mesh(vertices, triangle, app);
		mesh.setScope(1);
		group.addChild(mesh);
		world.addChild(group);
		Transform pose = new Transform();
		group.getCompositeTransform(pose);
		int[] previous = null;
		for (int i = 0; i < 3; i++) {
			app.setMaterial(i == 1 ? new Material() : null);
			g.render(world);
			int[] frame = (int[]) image.px.clone();
			if (Arrays.equals(previous, frame))
				throw new AssertionError("material change");
			previous = frame;
			g.clear(null);
			g.render(vertices, triangle, app, pose, 1);
			if (!Arrays.equals(frame, image.px))
				throw new AssertionError("world lighting");
		}
	}
}
