/* SPDX-License-Identifier: MIT */
/*
 * A CLDC program for the phone's VM (doc/java.md): no MIDP, only java.lang and the CLDC
 * classes, so it runs wherever the CLDC HotSpot VM does. Prints lines the test matches and
 * what its properties are. Built into test/java/hello-cldc.jar by tools/java/build_midlets.py.
 */
import java.security.MessageDigest;
import java.security.DigestException;
import java.security.NoSuchAlgorithmException;

public class HelloCLDC extends java.io.ByteArrayOutputStream {
	/* Exercise both symbolic owners for a protected field in another package. */
	private static int value = 42;

	boolean receivers() {
		write(value);
		if (count != 1 || super.buf[0] != value)
			return false;
		super.count = 0;
		return size() == 0;
	}

	public static void main(String[] args) {
		StringBuffer line = new StringBuffer();
		System.out.println("HelloCLDC: start");
		long t = System.currentTimeMillis();
		int sum = 0;
		for (int i = 0; i < 200000; i++) {
			sum += i % 7;
		}
		line.append("HelloCLDC: sum ").append(sum).append(" in ");
		line.append(System.currentTimeMillis() - t).append(" ms");
		System.out.println(line.toString());
		line.setLength(0);
		Runtime rt = Runtime.getRuntime();
		line.append("HelloCLDC: free ").append(rt.freeMemory());
		line.append(" of ").append(rt.totalMemory());
		System.out.println(line.toString());
		line.setLength(0);
		/* Several heaps' worth of arrays nobody keeps: the collector has to run. */
		int[] last = null;
		for (int round = 0; round < 4; round++) {
			for (int i = 0; i < 300; i++) {
				int[] a = new int[2048];
				a[0] = i;
				last = i == 299 ? a : last;
			}
		}
		line.append("HelloCLDC: free ").append(rt.freeMemory()).append(" after gc, kept ");
		line.append(last[0]);
		System.out.println(line.toString());
		line.setLength(0);
		line.append("HelloCLDC: configuration ").append(System.getProperty("microedition.configuration"));
		System.out.println(line.toString());
		line.setLength(0);
		line.append("HelloCLDC: platform ").append(System.getProperty("microedition.platform"));
		System.out.println(line.toString());
		line.setLength(0);
		line.append("HelloCLDC: encoding ").append(System.getProperty("microedition.encoding"));
		line.append(" locale ").append(System.getProperty("microedition.locale"));
		line.append(" OSVersion ").append(System.getProperty("com.siemens.OSVersion"));
		System.out.println(line.toString());
		Thread current = Thread.currentThread();
		line.setLength(0);
		line.append("HelloCLDC: thread ").append(current.getName()).append(" priority ");
		line.append(current.getPriority());
		System.out.println(line.toString());
		try {
			Thread.sleep(100);
		} catch (InterruptedException e) {
			System.out.println("HelloCLDC: interrupted");
		}
		StringBuffer sb = new StringBuffer("HelloCLDC: sqrt 2 = ");
		sb.append(Math.sqrt(2.0));
		System.out.println(sb.toString());
		sb.setLength(0);
		sb.append("HelloCLDC: ");
		sb.append("string".toUpperCase());
		System.out.println(sb.toString());
		/* UTF-8 (phoneME patch 0011): "Привет" is 12 bytes and comes back the same. */
		try {
			String hello = "Привет";
			byte[] utf8 = hello.getBytes("UTF-8");
			sb.setLength(0);
			sb.append("HelloCLDC: utf-8 ").append(utf8.length).append(' ');
			sb.append(new String(utf8, "UTF-8").equals(hello));
		} catch (java.io.UnsupportedEncodingException e) {
			sb.setLength(0);
			sb.append("HelloCLDC: utf-8 unsupported");
		}
		System.out.println(sb.toString());
		System.out.println(appendTest() ? "HelloCLDC: append ok" : "HelloCLDC: append failed");
		try {
			Class.forName("javax.microedition.io.CommConnection");
			Class.forName("javax.microedition.io.HttpsConnection");
			Class.forName("javax.microedition.io.SecurityInfo");
			Class.forName("javax.microedition.io.PushRegistry");
			Class.forName("javax.microedition.io.SecureConnection");
			Class.forName("javax.microedition.pki.Certificate");
			System.out.println("HelloCLDC: io ok");
		} catch (ClassNotFoundException missing) {
			System.out.println("HelloCLDC: missing interface");
		}
		System.out.println(resources() ? "HelloCLDC: resources ok" : "HelloCLDC: resources failed");
		System.out.println(digests() ? "HelloCLDC: digests ok" : "HelloCLDC: digests failed");
		System.out.println(new HelloCLDC().receivers() ? "HelloCLDC: receivers ok" : "HelloCLDC: receivers failed");
		System.out.println("HelloCLDC: exit 0");
	}

	private static boolean resources() {
		try {
			Class owner = Class.forName("HelloCLDC");
			String[] names = {"/META-INF/MANIFEST.MF", "META-INF/MANIFEST.MF",
			                  "/META-INF//./a/../MANIFEST.MF"};
			for (int i = 0; i < names.length; i++) {
				java.io.InputStream in = owner.getResourceAsStream(names[i]);
				if (in == null)
					return false;
				/* The compressed manifest is buffered after the first read. */
				int length = in.available();
				if (in.read() != 'M' || in.available() != length - 1)
					return false;
				in.mark(length);
				byte[] rest = new byte[length - 1];
				if (in.read(rest) != rest.length || in.read() != -1)
					return false;
				System.gc();
				in.reset();
				for (int j = 0; j < rest.length; j++)
					if (in.read() != (rest[j] & 255))
						return false;
				if (in.available() != 0 || in.read() != -1 || in.read() != -1)
					return false;
				in.close();
			}
			return owner.getResourceAsStream("/../META-INF/MANIFEST.MF") == null &&
			        owner.getResourceAsStream("/HelloCLDC.class") == null;
		} catch (Exception failed) {
			return false;
		}
	}

	private static boolean matches(MessageDigest hash, String expected) throws DigestException {
		int n = expected.length() / 2;
		byte[] out = new byte[n + 2];
		if (hash.digest(out, 1, n) != n || out[0] != 0 || out[n + 1] != 0)
			return false;
		String hex = "0123456789abcdef";
		for (int i = 0; i < n; i++) {
			int b = out[i + 1] & 255;
			if (expected.charAt(2 * i) != hex.charAt(b >> 4) ||
			        expected.charAt(2 * i + 1) != hex.charAt(b & 15))
				return false;
		}
		return true;
	}

	private static boolean digests() {
		try {
			byte[] src = {0, 97, 98, 99, 0};
			MessageDigest a = MessageDigest.getInstance("sha-1");
			MessageDigest b = MessageDigest.getInstance("SHA-256");
			a.update(src, 1, 1);
			b.update(src, 0, 5);
			b.reset();
			b.update(src, 1, 3);
			a.update(src, 2, 2);
			try {
				a.digest(src, 0, 5);
				return false;
			} catch (DigestException expected) {
			}
			try {
				b.update(src, 4, 2);
				return false;
			} catch (ArrayIndexOutOfBoundsException expected) {
			}
			if (!matches(a, "a9993e364706816aba3e25717850c26c9cd0d89d") ||
			        !matches(b, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") ||
			        !matches(a, "da39a3ee5e6b4b0d3255bfef95601890afd80709"))
				return false;
			try {
				MessageDigest.getInstance("missing");
				return false;
			} catch (NoSuchAlgorithmException expected) {
				return true;
			}
		} catch (Exception failed) {
			return false;
		}
	}

	/* append(String) has an ARM fast path. A writer must still wait when
	   another thread owns the buffer, even when capacity is sufficient. */
	private static final class Writer extends Thread {
		final StringBuffer target = new StringBuffer(32);
		volatile boolean entered;

		public void run() {
			entered = true;
			target.append("worker");
		}
	}

	private static boolean appendTest() {
		Writer w = new Writer();
		try {
			synchronized (w.target) {
				w.start();
				for (int k = 0; k < 100 && !w.entered; k++)
					Thread.sleep(10);
				Thread.sleep(60);
				if (!w.entered || w.target.length() != 0)
					return false;
				w.target.append("owner:");
			}
			w.join();
		} catch (InterruptedException e) {
			return false;
		}
		if (!"owner:worker".equals(w.target.toString()))
			return false;
		String part = "x\u4e16\u754cy".substring(1, 3);
		StringBuffer b = new StringBuffer(6);
		if (b.append("") != b)
			return false;
		b.append((String)null).append(part);
		String snapshot = b.toString();
		System.gc();
		b.append(snapshot);
		return "null\u4e16\u754c".equals(snapshot) && "null\u4e16\u754cnull\u4e16\u754c".equals(b.toString());
	}
}
