/* SPDX-License-Identifier: MIT */
package com.siemens.mp.misc;

/* The Siemens API's formatted debug output, to the console. */
public class DebugPrint {
	public DebugPrint() {
	}

	public void print(String s) {
		System.out.println(s);
	}

	public void print(String s, int a) {
		System.out.println(s + " " + a);
	}

	public void print(String s, int a, int b) {
		System.out.println(s + " " + a + " " + b);
	}

	public void print(String s, int a, int b, int c) {
		System.out.println(s + " " + a + " " + b + " " + c);
	}
}
