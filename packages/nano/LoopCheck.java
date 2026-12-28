/* SPDX-License-Identifier: MIT */
import javax.microedition.midlet.MIDlet;

public final class LoopCheck extends MIDlet {
	private int value = 7;

	private int scaled() { return value * 3; }
	private static int sub(int a, int b) { return a - b; }

	private boolean check() {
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
