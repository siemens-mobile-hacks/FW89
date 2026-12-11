/* SPDX-License-Identifier: MIT */
/*
 * A CLDC program for the phone's VM (doc/java.md): no MIDP, only java.lang and the CLDC
 * classes, so it runs wherever the CLDC HotSpot VM does. Prints lines the test matches and
 * what its properties are. Built into test/java/hello-cldc.jar by tools/java/build_midlets.py.
 */
public class HelloCLDC {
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
		System.out.println("HelloCLDC: exit 0");
	}
}
