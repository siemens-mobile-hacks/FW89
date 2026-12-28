/* SPDX-License-Identifier: MIT */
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

	private static boolean characters() {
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

	private boolean check() {
		if (!calls() || !characters())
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

	protected void startApp() {
		System.out.println(check() ? "LoopCheck passed" : "LoopCheck failed");
	}
	protected void pauseApp() {}
	protected void destroyApp(boolean unconditional) {}
}
