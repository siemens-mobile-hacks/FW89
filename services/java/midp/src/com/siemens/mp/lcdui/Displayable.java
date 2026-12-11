/* SPDX-License-Identifier: MIT */
package com.siemens.mp.lcdui;

import javax.microedition.lcdui.Image;

/* The Siemens API's title bar extras: FW89's screens have no icon or right-hand text in their
   title, and no pop-up style, so these change nothing. */
public class Displayable {
	private Displayable() {
	}

	public static void setHeadlineIcon(javax.microedition.lcdui.Displayable d, Image icon) {
	}

	public static void setHeadlineRightText(javax.microedition.lcdui.Displayable d, String text) {
	}

	public static void setPopupFlag(javax.microedition.lcdui.Displayable d, boolean popup) {
	}
}
