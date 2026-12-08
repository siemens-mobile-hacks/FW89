/* SPDX-License-Identifier: MIT */
package java.lang;

public final class StringBuffer implements CharSequence {
	public StringBuffer() {}
	public StringBuffer(int length) {}
	public StringBuffer(String str) {}
	public int length() { return 0; }
	public char charAt(int index) { return 0; }
	public CharSequence subSequence(int start, int end) { return null; }
	public void getChars(int srcBegin, int srcEnd, char[] dst, int dstBegin) {}
	public void setCharAt(int index, char ch) {}
	public StringBuffer append(Object obj) { return this; }
	public StringBuffer append(String str) { return this; }
	public StringBuffer append(CharSequence s) { return this; }
	public StringBuffer append(CharSequence s, int start, int end) { return this; }
	public StringBuffer append(char[] str) { return this; }
	public StringBuffer append(char[] str, int offset, int len) { return this; }
	public StringBuffer append(boolean b) { return this; }
	public StringBuffer append(char c) { return this; }
	public StringBuffer append(int i) { return this; }
	public StringBuffer append(long lng) { return this; }
	public StringBuffer append(float f) { return this; }
	public StringBuffer append(double d) { return this; }
	public StringBuffer delete(int start, int end) { return this; }
	public StringBuffer deleteCharAt(int index) { return this; }
	public StringBuffer replace(int start, int end, String str) { return this; }
	public String substring(int start) { return null; }
	public String substring(int start, int end) { return null; }
	public StringBuffer insert(int index, char[] str, int offset, int len) { return this; }
	public StringBuffer insert(int offset, Object obj) { return this; }
	public StringBuffer insert(int offset, String str) { return this; }
	public StringBuffer insert(int offset, char[] str) { return this; }
	public StringBuffer insert(int offset, CharSequence s) { return this; }
	public StringBuffer insert(int dstOffset, CharSequence s, int start, int end) { return this; }
	public StringBuffer insert(int offset, boolean b) { return this; }
	public StringBuffer insert(int offset, char c) { return this; }
	public StringBuffer insert(int offset, int i) { return this; }
	public StringBuffer insert(int offset, long l) { return this; }
	public StringBuffer insert(int offset, float f) { return this; }
	public StringBuffer insert(int offset, double d) { return this; }
	public StringBuffer reverse() { return this; }
	public String toString() { return null; }
	public void setLength(int newLength) {}
	public int indexOf(String str) { return -1; }
	public int indexOf(String str, int fromIndex) { return -1; }
	public int lastIndexOf(String str) { return -1; }
	public int lastIndexOf(String str, int fromIndex) { return -1; }
	public int capacity() { return 0; }
	public void ensureCapacity(int minimumCapacity) {}
	public void trimToSize() {}
	public char[] getValue() { return null; }
}
