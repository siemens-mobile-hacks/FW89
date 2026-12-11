/* SPDX-License-Identifier: MIT */
package com.siemens.mp.misc;

/*
 * The Siemens API's text conversions: the GSM 7-bit default alphabet of 3GPP TS 23.038, one
 * byte per character (a character it lacks becomes '?'). The "ExEn" ones are taken as Latin-1.
 */
public class StringConverter {
	private static final String GSM = "@£$¥èéùìòÇ\nØø\rÅå"
	        + "Δ_ΦΓΛΩΠΨΣΘΞ\u001bÆæßÉ"
	        + " !\"#¤%&'()*+,-./0123456789:;<=>?"
	        + "¡ABCDEFGHIJKLMNOPQRSTUVWXYZÄÖÑÜ§"
	        + "¿abcdefghijklmnopqrstuvwxyzäöñüà";

	public StringConverter() {
	}

	public static byte[] Unicode2GSM(String s) {
		byte[] out = new byte[s.length()];
		for (int i = 0; i < out.length; i++) {
			int k = GSM.indexOf(s.charAt(i));
			out[i] = (byte)(k < 0 ? '?' : k);
		}
		return out;
	}

	public static String GSM2Unicode(byte[] b) {
		StringBuffer sb = new StringBuffer(b.length);
		for (int i = 0; i < b.length; i++)
			sb.append(GSM.charAt(b[i] & 0x7f));
		return sb.toString();
	}

	public static byte[] StringToGsmTerminated(String s, int length) {
		byte[] g = Unicode2GSM(s);
		byte[] out = new byte[Math.max(length, 1)];
		System.arraycopy(g, 0, out, 0, Math.min(g.length, out.length - 1));
		return out;
	}

	public static String GsmTerminatedToString(byte[] b) {
		int n = 0;
		while (n < b.length && b[n] != 0)
			n++;
		byte[] g = new byte[n];
		System.arraycopy(b, 0, g, 0, n);
		return GSM2Unicode(g);
	}

	public static byte[] StringToExEnTerminated(String s, int length) {
		byte[] out = new byte[Math.max(length, 1)];
		for (int i = 0; i < s.length() && i < out.length - 1; i++) {
			char c = s.charAt(i);
			out[i] = (byte)(c < 256 ? c : '?');
		}
		return out;
	}

	public static String ExEnTerminatedToString(byte[] b) {
		StringBuffer sb = new StringBuffer();
		for (int i = 0; i < b.length && b[i] != 0; i++)
			sb.append((char)(b[i] & 255));
		return sb.toString();
	}
}
