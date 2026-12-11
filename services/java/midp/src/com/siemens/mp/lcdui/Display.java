/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

/* The Siemens API's display colours: the theme's (com.siemens.mp.resource.Resource). */
public class Display {
	private Display() {
	}

	public static int getColor(int id) {
		return com.siemens.mp.resource.Resource.getColor(id);
	}
}
