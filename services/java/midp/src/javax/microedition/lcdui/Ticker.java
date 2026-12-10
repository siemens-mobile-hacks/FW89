/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

/* A line of text at the top of a Screen (drawn by the screen). */
public class Ticker {
	String text;

	public Ticker(String str) {
		if (str == null)
			throw new NullPointerException();
		text = str;
	}

	public void setString(String str) {
		if (str == null)
			throw new NullPointerException();
		text = str;
	}

	public String getString() {
		return text;
	}
}
