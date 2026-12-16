/* SPDX-License-Identifier: MIT */
package fw89.midp;

import javax.microedition.m3g.Transform;

/*
 * test/java/m3g.jar on the host's JDK (test_m3g_java.py): loads the JNI build of the M3G
 * renderer, runs the MIDlet through the application manager and writes the screen as PPM
 * pictures while it runs.
 *
 * Usage: M3gHost <libm3g.so> <m3g.jar> <out dir>
 */
public class M3gHost {
	public static void main(String[] args) throws Exception {
		System.load(args[0]);
		matrices();
		javax.microedition.m3g.SkinningChecks.check();
		javax.microedition.m3g.DrawChecks.check();
		javax.microedition.m3g.GraphChecks.check();
		final String jar = args[1];
		Thread vm = new Thread() {
			public void run() {
				Midp.main(new String[] {"m3g", jar});
			}
		};
		vm.start();
		int n = 0;
		while (vm.isAlive() && n < 60) {
			vm.join(1000);
			ppm(args[2] + "/m3g-" + (n < 10 ? "0" : "") + n + ".ppm", Native.frame,
			                  Native.SCREEN_W, Native.SCREEN_H);
			n++;
		}
		System.exit(vm.isAlive() ? 1 : 0);
	}

	private static void matrices() {
		/* All rows have length two and are pairwise orthogonal. */
		float[] a = {1, 1, 1, 1, 1, -1, 1, -1, -1, -1, 1, 1, 1, -1, -1, 1};
		float[] b = new float[16];
		Transform t = new Transform();
		t.set(a);
		t.invert();
		t.get(b);
		for (int i = 0; i < 16; i++)
			if (b[i] != a[i % 4 * 4 + i / 4] / 4f)
				throw new AssertionError("inverse entry " + i);
		t.set(a);
		t.postMultiply(t);
		t.get(b);
		for (int i = 0; i < 16; i++) {
			float expected = 0;
			for (int k = 0; k < 4; k++)
				expected += a[i / 4 * 4 + k] * a[k * 4 + i % 4];
			if (b[i] != expected)
				throw new AssertionError("aliased product entry " + i);
		}
		System.arraycopy(a, 0, a, 4, 4);
		t.set(a);
		try {
			t.invert();
			throw new AssertionError("singular inverse");
		} catch (ArithmeticException expected) {
			t.get(b);
			if (!java.util.Arrays.equals(a, b))
				throw new AssertionError("singular input changed");
		}
	}

	static void ppm(String path, int[] rgb, int w, int h) throws java.io.IOException {
		java.io.FileOutputStream f = new java.io.FileOutputStream(path);
		f.write(("P6\n" + w + " " + h + "\n255\n").getBytes());
		byte[] b = new byte[w * h * 3];
		for (int i = 0; i < w * h; i++) {
			b[i * 3] = (byte) (rgb[i] >> 16);
			b[i * 3 + 1] = (byte) (rgb[i] >> 8);
			b[i * 3 + 2] = (byte) rgb[i];
		}
		f.write(b);
		f.close();
	}
}
