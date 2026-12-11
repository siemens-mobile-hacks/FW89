/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

import javax.microedition.lcdui.Image;

/* The Siemens API's menu theme: FW89's menus have no background picture. */
public class Menu {
	private Menu() {
	}

	public static Image getMenuBackgroundImage() {
		return null;
	}
}
