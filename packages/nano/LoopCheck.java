/* SPDX-License-Identifier: MIT */
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;
import javax.microedition.midlet.MIDlet;

public final class LoopCheck extends MIDlet {
	private int value = 7;

	private int scaled() { return value * 3; }
	private static int sub(int a, int b) { return a - b; }

	private static class Entry {
		int amount;
		Entry next;

		Entry(int amount, Entry next) {
			this.amount = amount;
			this.next = next;
		}

		int read() { return amount; }
	}

	private static final class Offset extends Entry {
		Offset(int amount) { super(amount, null); }
		int read() { return amount + 4; }
	}

	private static int reduce(Entry first, Entry second, int limit) {
		int result = 0;
		for (int i = 0; i < limit; i++)
			result = sub(result, (i & 3) == 0 ? first.read() : second.read());
		return result;
	}

	private static boolean calls() {
		Entry second = new Offset(-20);
		Entry first = new Entry(1000, second);
		if (reduce(first, second, 1200000) != -285600000)
			return false;
		first.amount = -300;
		second.amount = 13;
		if (reduce(second, first, 12000) != 2649000)
			return false;
		for (int i = 0; i < 100; i++) {
			Entry e = new Entry(i, second);
			Offset offset = new Offset(-i);
			if (e.next != second || e.read() != i || offset.read() != 4 - i)
				return false;
		}
		Entry tail = first;
		for (int i = 0; i < 500; i++)
			tail = new Entry(i, tail);
		for (int i = 499; i >= 0; i--) {
			if (tail.amount != i)
				return false;
			tail = tail.next;
		}
		return tail == first && first.next == second && second.next == null;
	}

	/* Drop the previous chain often enough to keep the live set small
	 * while allocating across collection and scheduling boundaries. */
	private static boolean allocations() {
		Entry tail = null;
		int sum = 0;
		for (int i = 0; i < 180000; i++) {
			tail = new Entry(i * 3 - 7, (i & 31) == 0 ? null : tail);
			sum += tail.amount;
		}
		if (sum != 1353829744)
			return false;
		for (int i = 179999; i >= (179999 & ~31); i--) {
			if (tail == null || tail.amount != i * 3 - 7)
				return false;
			tail = tail.next;
		}
		return tail == null;
	}

	private static int charSum(String text) {
		int sum = 0;
		for (int i = 0; i < text.length(); i++)
			sum += text.charAt(i);
		return sum;
	}

	private static boolean characters() {
		char[] chars = { 'a', 'b', 'c', 'd', '\uffff' };
		String fromChars = new String(chars);
		chars[0] = 'z';
		for (int i = 0; i < 100; i++) {
			if (charSum("0123456789") != 525 || charSum(fromChars) != 65929 ||
					charSum("0123") != 198 || charSum("") != 0)
				return false;
		}
		StringBuffer b = new StringBuffer(1);
		if (b.toString().length() != 0)
			return false;
		b.append('a').append(123).append('\u03a9');
		String copy = b.toString();
		b.setCharAt(0, 'z');
		if (!copy.equals("a123\u03a9") || !b.toString().equals("z123\u03a9"))
			return false;
		String s = "0123456789\u03a9";
		int sum = 0;
		for (int i = 0; i < s.length(); i++)
			sum += s.charAt(i);
		if (sum != 1462)
			return false;
		int i = 0;
		try {
			for (; i <= s.length(); i++)
				sum -= s.charAt(i);
			return false;
		} catch (StringIndexOutOfBoundsException expected) {
			return i == 11 && sum == 0;
		}
	}

	/* Results checked on the host JVM. Exercise both slots of a long across
	 * scheduling slices, including wrapped products and masked shift counts. */
	private static boolean wide() {
		long x = -0x4fedcba987654321L;
		for (int i = -7000; i < 7000; i++)
			x = (x * 1099511628211L + i) ^ (x >> 13) ^ (x >>> i);
		if (x != 5374349535618600241L)
			return false;
		long bits = 0;
		int small = 0;
		for (long i = -512; i < 512; i++) {
			bits = (bits << 7) | (i & 127L);
			small = small * 17 - (int)(bits >>> 32);
		}
		return bits == 8642944073719578495L && small == -1886123324;
	}

	private static boolean wideCarry(int limit) {
		long value = -1234;
		for (int i = -20000; i < limit; i++)
			value = value * 1099511628211L + i / 7 - (value >> 13) + (value >>> 17);
		return value == -9141379058013273337L;
	}

	private static boolean arithmetic() {
		int x = 0x80000000;
		int sum = 0;
		long bits = -3;
		for (int i = 0; i < 20000; i++) {
			sum = sum * 31 + x / 7 + x % 7;
			bits = (bits * 31 + x / 7) ^ (bits >> 7) ^ (bits >>> 37);
			x += 1000003;
		}
		return sum == 509149396 && bits == 4753039353921719876L;
	}

	private static boolean divisors(int w, int h) {
		int x = 0x80000000;
		int sum = 0;
		for (int i = 0; i < 4096; i++) {
			sum += x % w + x / h;
			x += 819301;
		}
		if (sum != -1720719386)
			return false;
		int d = 256;
		try {
			while (d >= 0) {
				sum += 512 / d;
				d--;
			}
			return false;
		} catch (ArithmeticException expected) {
			return d == 0 && sum == -1720716362;
		}
	}

	private static boolean roots() {
		long[] inputs = { 0, 0x8000000000000000L, 1, 0xfffffffffffffL, 0x10000000000000L,
			0x4000000000000000L, 0x400fffffffffffffL, 0x7fefffffffffffffL, 0x7ff0000000000000L };
		long[] expected = { 0, 0x8000000000000000L, 0x1e60000000000000L, 0x1fffffffffffffffL,
			0x2000000000000000L, 0x3ff6a09e667f3bcdL, 0x3fffffffffffffffL,
			0x5fefffffffffffffL, 0x7ff0000000000000L };
		for (int i = 0; i < inputs.length; i++) {
			double value = Double.longBitsToDouble(inputs[i]);
			if (Double.doubleToLongBits(Math.sqrt(value)) != expected[i])
				return false;
		}
		return true;
	}

	private static boolean floating() {
		float single = 0;
		double twice = 0;
		for (int i = 1; i <= 4096; i++) {
			single += i / 4.0f;
			twice += Math.sqrt(i * i) * 0.5;
		}
		if (single != 2097664.0f || twice != 4195328.0)
			return false;
		for (int i = 10; i >= -1; i--)
			twice = Math.sqrt(i);
		return twice != twice;
	}

	/* Multiple scheduling slices, including a continue in the outer loop. */
	private static boolean nested() {
		int sum = 0;
		for (int row = 0; row < 512; row++) {
			if ((row & 1) == 0)
				continue;
			for (int col = 0; col < row; col++)
				sum += row - col;
		}
		if (sum != 11217536)
			return false;

		int[] data = new int[5003];
		int at = 0;
		int writes = 0;
		try {
			for (int row = 0; row < 200; row++) {
				for (int col = 0; col < 35; col++) {
					writes++;
					data[at] = row;
					at++;
				}
			}
			return false;
		} catch (ArrayIndexOutOfBoundsException expected) {
			return at == 5003 && writes == 5004 && data[5002] == 142 && data[34] == 0 && data[35] == 1;
		}
	}

	private boolean check() {
		if (!calls() || !allocations() || !characters() || !wide() || !wideCarry(20000) ||
				!arithmetic() || !divisors(240, 320) || !roots() || !floating() || !nested())
			return false;
		StringBuffer digits = new StringBuffer();
		digits.append(-2147483648).append(0).append(2147483647);
		if (!digits.toString().equals("-214748364802147483647"))
			return false;
		String text = "x\u03a9";
		if (text.length() != 2 || text.charAt(1) != 0x3a9)
			return false;
		try {
			text.charAt(-1);
			return false;
		} catch (StringIndexOutOfBoundsException expected) {}
		int[] a = new int[4096];
		int scale = 0x40000001;
		for (int i = 0; i < a.length; i++)
			a[i] = i * scale;
		int sum = 0;
		for (int i = a.length - 1; i >= 0; i--)
			sum += a[i];
		if (sum != 8386560 || a[3] != 0xc0000003 || sub(scaled(), value) != 14)
			return false;
		boolean[] flags = new boolean[513];
		for (int i = 0; i < flags.length; i += 3)
			flags[i] = true;
		for (int i = 0; i < flags.length; i++)
			if (flags[i] != (i % 3 == 0))
				return false;
		int count = 0;
		for (int i = 0; i < flags.length; i++) {
			if (!flags[i])
				continue;
			count++;
		}
		if (count != 171)
			return false;
		int stop = 0;
		int delta = 0;
		while (stop < 12000) {
			if (stop == 9999)
				break;
			delta += (stop & 1) == 0 ? 1 : -1;
			stop++;
		}
		if (stop != 9999 || delta != 1)
			return false;
		int index = 0;
		try {
			for (; index <= a.length; index++)
				a[index] = index;
			return false;
		} catch (ArrayIndexOutOfBoundsException expected) {
			if (index != a.length || a[index - 1] != index - 1)
				return false;
		}
		try {
			for (index = 64; index >= -1; index--)
				a[index] = 23;
			return false;
		} catch (ArrayIndexOutOfBoundsException expected) {
			return index == -1 && a[0] == 23 && a[65] == 65;
		}
	}

	private static boolean drawing() {
		Image src = Image.createImage(16, 1);
		Graphics paint = src.getGraphics();
		for (int i = 0; i < 16; i++) {
			paint.setColor(i * 0x10101);
			paint.fillRect(i, 0, 1, 1);
		}
		Image dst = Image.createImage(16, 1);
		Graphics g = dst.getGraphics();
		int i = 0;
		try {
			for (; i < 32; i++)
				g.drawRegion(src, i, 0, 1, 1, 0, i, 0, Graphics.TOP | Graphics.LEFT);
			return false;
		} catch (IllegalArgumentException expected) {
			if (i != 16)
				return false;
		}
		int[] pixels = new int[16];
		dst.getRGB(pixels, 0, 16, 0, 0, 16, 1);
		for (i = 0; i < 16; i++)
			if ((pixels[i] & 0xffffff) != i * 0x10101)
				return false;
		return true;
	}

	protected void startApp() {
		System.out.println(check() && drawing() ? "LoopCheck passed" : "LoopCheck failed");
	}
	protected void pauseApp() {}
	protected void destroyApp(boolean unconditional) {}
}
