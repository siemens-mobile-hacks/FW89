/* SPDX-License-Identifier: MIT */
package com.siemens.mp.misc;

/* The Siemens API's debug output: to the console while on. */
public class Debug {
	private static boolean on = true;

	public static void on() {
		on = true;
	}

	public static void off() {
		on = false;
	}

	public static void set(int level) {
	}

	public static void breakpoint() {
	}

	public static void out(String s) {
		if (on)
			System.out.print(s);
	}

	public static void out(int level, String s) {
		out(s);
	}

	public static void outln(String s) {
		if (on)
			System.out.println(s);
	}

	public static void outln(int level, String s) {
		outln(s);
	}
}
