/* SPDX-License-Identifier: MIT */
package java.lang;

public final class String implements CharSequence {
	public String() {}
	public String(String value) {}
	public String(char[] value) {}
	public String(char[] value, int offset, int count) {}
	public String(byte[] bytes, int offset, int length, int hibyte) {}
	public String(byte[] bytes, int hibyte) {}
	public String(byte[] bytes) {}
	public String(byte[] bytes, int offset, int length) {}
	public int length() { return 0; }
	public char charAt(int index) { return 0; }
	public CharSequence subSequence(int start, int end) { return null; }
	public void getChars(int srcBegin, int srcEnd, char[] dst, int dstBegin) {}
	public byte[] getBytes() { return null; }
	public String(byte[] bytes, String enc) throws java.io.UnsupportedEncodingException {}
	public byte[] getBytes(String enc) throws java.io.UnsupportedEncodingException { return null; }
	public boolean equals(Object anObject) { return false; }
	public boolean equalsIgnoreCase(String anotherString) { return false; }
	public int compareTo(String anotherString) { return 0; }
	public int compareTo(Object o) { return 0; }
	public boolean regionMatches(int toffset, String other, int ooffset, int len) { return false; }
	public boolean regionMatches(boolean ignoreCase, int toffset, String other, int ooffset, int len) { return false; }
	public boolean startsWith(String prefix) { return false; }
	public boolean startsWith(String prefix, int toffset) { return false; }
	public boolean endsWith(String suffix) { return false; }
	public int hashCode() { return 0; }
	public int indexOf(int ch) { return -1; }
	public int indexOf(int ch, int fromIndex) { return -1; }
	public int lastIndexOf(int ch) { return -1; }
	public int lastIndexOf(int ch, int fromIndex) { return -1; }
	public int indexOf(String str) { return -1; }
	public int indexOf(String str, int fromIndex) { return -1; }
	public int lastIndexOf(String str) { return -1; }
	public int lastIndexOf(String str, int fromIndex) { return -1; }
	public String substring(int beginIndex) { return null; }
	public String substring(int beginIndex, int endIndex) { return null; }
	public String concat(String str) { return null; }
	public String replace(char oldChar, char newChar) { return null; }
	public String toLowerCase() { return null; }
	public String toUpperCase() { return null; }
	public String trim() { return null; }
	public String toString() { return this; }
	public char[] toCharArray() { return null; }
	public static String valueOf(Object obj) { return null; }
	public static String valueOf(char[] data) { return null; }
	public static String valueOf(char[] data, int offset, int count) { return null; }
	public static String copyValueOf(char[] data, int offset, int count) { return null; }
	public static String copyValueOf(char[] data) { return null; }
	public static String valueOf(boolean b) { return null; }
	public static String valueOf(char c) { return null; }
	public static String valueOf(int i) { return null; }
	public static String valueOf(long l) { return null; }
	public static String valueOf(float f) { return null; }
	public static String valueOf(double d) { return null; }
	public String intern() { return null; }
}
