/* SPDX-License-Identifier: MIT */
package java.lang;

public final class Character {
	public static final Class TYPE;
	public static final int MIN_RADIX;
	public static final int MAX_RADIX;
	public static final char MIN_VALUE;
	public static final char MAX_VALUE;
	static { TYPE = null; MIN_RADIX = 2; MAX_RADIX = 36; MIN_VALUE = 0; MAX_VALUE = 0; }
	public Character(char value) {}
	public char charValue() { return 0; }
	public static Character valueOf(char c) { return null; }
	public static int charCount(int codePoint) { return 1; }
	public static boolean isDigit(char ch) { return false; }
	public static boolean isLetter(char ch) { return false; }
	public static boolean isLetterOrDigit(char ch) { return false; }
	public static boolean isUpperCase(char ch) { return false; }
	public static boolean isLowerCase(char ch) { return false; }
	public static boolean isWhitespace(char ch) { return false; }
	public static boolean isSpaceChar(char ch) { return false; }
	public static boolean isDefined(char ch) { return false; }
	public static boolean isJavaIdentifierStart(char ch) { return false; }
	public static boolean isJavaIdentifierPart(char ch) { return false; }
	public static boolean isISOControl(char c) { return false; }
	public static char toUpperCase(char ch) { return 0; }
	public static char toLowerCase(char ch) { return 0; }
	public static int digit(char ch, int radix) { return -1; }
	public static char forDigit(int digit, int radix) { return 0; }
	public static int getNumericValue(char ch) { return -1; }
	public static String toString(char c) { return null; }
	public int hashCode() { return 0; }
	public boolean equals(Object obj) { return false; }
	public int compareTo(Character anotherCharacter) { return 0; }
	public String toString() { return null; }
}
