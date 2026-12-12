/* SPDX-License-Identifier: MIT */
/*
 * The VM's doubles and floats (doc/java.md "Doubles"): every operation of CLDC 1.1's Math,
 * Double and Float, the casts and the arithmetic bytecodes on edge cases, printed as bits
 * ("MathCLDC: <what> <hex>") or as strings ("MathCLDC: <what> =<string>").
 * test/emu/java_math.py compares the lines with the same class on the host's JDK.
 *
 * The work is done PASSES times: the first pass is interpreted, the later ones run in the
 * VM's compiler once it has taken the methods; every pass must give the first one's results.
 */
public class MathCLDC {
	static final int PASSES = 40;

	static final double[] D = {
		0.0, -0.0, 0.5, -0.5, 1.0, -1.0, 0.436, 1e-9, 2.0, 3.0, 10.0, 100.0, 1e6, 1e22,
		-7.25, 2.5, 3.141592653589793, 1.5707963267948966, 0.7853981633974483, 4.71238898,
		1.0e300, -1.0e-300, 4.9e-324, 2.2250738585072014E-308, 1.7976931348623157E308,
		123456789.125, -9.223372036854776E18, 9.3e18, 2147483647.5, -2147483648.75, -2147483647.5,
		Double.NaN, Double.POSITIVE_INFINITY, Double.NEGATIVE_INFINITY
	};
	static final float[] F = {
		0.0f, -0.0f, 0.5f, -1.0f, 0.1f, 3.4028235e38f, 1.4e-45f, 1.17549435E-38f, 16777217.0f,
		-2.5e9f, 6.02e23f, 2.71828f, Float.NaN, Float.POSITIVE_INFINITY, Float.NEGATIVE_INFINITY
	};
	static final long[] L = {
		0L, 1L, -1L, 9007199254740993L, -9223372036854775807L - 1L, 9223372036854775807L,
		0x7ff0000000000000L, 0x7ff8000000000000L, 0x3fe0000000000000L, 0x8000000000000001L,
		123456789012345L
	};
	/* No "NaN" or "Infinity": CLDC 1.1's parser refuses them (the JDK's takes them). */
	static final String[] S = {
		"0.1", "3.14159", "-2.5e-3", "1e308", "4.9e-324", "-0",
		"123456789.125", "1.7976931348623157E308", "2.2250738585072014E-308", "1E23", "0.3",
		" 42.5 ", "1e-400", "1e400", "6.02214076e23", "100"
	};

	static final String[] DOPS = {
		"sin", "cos", "tan", "sqrt", "ceil", "floor", "abs", "toRadians", "toDegrees", "neg",
		"add", "sub", "mul", "div", "rem", "min", "max", "d2l", "d2i", "d2f", "bits", "cmp",
		"Double", "hash", "sin2", "cos2", "tan2"
	};
	static final String[] FOPS = {
		"f2i", "f2l", "f2d", "fadd", "fmul", "fdiv", "frem", "fneg", "fabs", "fbits", "fcmp",
		"fmin", "fmax"
	};

	static double[] results;
	static String[] strings;
	static String[] names;
	static int count;
	static int scount;

	public static void main(String[] args) {
		long[] first = null;
		String[] firstStrings = null;
		int differ = 0;
		long t0 = 0, tLast = 0;
		for (int pass = 0; pass < PASSES; pass++) {
			long t = System.currentTimeMillis();
			compute(pass == 0);
			t = System.currentTimeMillis() - t;
			if (pass == 0) {
				t0 = t;
				first = new long[count];
				for (int i = 0; i < count; i++)
					first[i] = Double.doubleToLongBits(results[i]);
				firstStrings = new String[scount];
				System.arraycopy(strings, 0, firstStrings, 0, scount);
				continue;
			}
			tLast = t;
			for (int i = 0; i < count; i++) {
				if (Double.doubleToLongBits(results[i]) != first[i]) {
					if (differ++ < 20)
						report("pass differs", names[i], pass);
				}
			}
			for (int i = 0; i < scount; i++) {
				if (!strings[i].equals(firstStrings[i])) {
					if (differ++ < 20)
						report("pass differs", firstStrings[i], pass);
				}
			}
		}
		StringBuffer b = new StringBuffer();
		for (int i = 0; i < count; i++) {
			b.setLength(0);
			b.append("MathCLDC: ").append(names[i]).append(' ').append(hex(first[i]));
			System.out.println(b.toString());
		}
		for (int i = 0; i < scount; i++) {
			b.setLength(0);
			b.append("MathCLDC: ").append(firstStrings[i]);
			System.out.println(b.toString());
		}
		b.setLength(0);
		b.append("MathCLDC: ").append(count).append(" values, ").append(scount);
		b.append(" strings, ").append(PASSES).append(" passes, ").append(differ);
		b.append(" differ; first ").append(t0).append(" ms, last ").append(tLast).append(" ms");
		System.out.println(b.toString());
		System.out.println("MathCLDC: exit 0");
	}

	static void report(String what, String name, int pass) {
		StringBuffer b = new StringBuffer("MathCLDC: ");
		b.append(what).append(' ').append(name).append(" in pass ").append(pass);
		System.out.println(b.toString());
	}

	static String hex(long v) {
		StringBuffer b = new StringBuffer();
		for (int shift = 60; shift >= 0; shift -= 4)
			b.append("0123456789abcdef".charAt((int)(v >>> shift) & 15));
		return b.toString();
	}

	static void value(boolean named, String op, int i, double v) {
		if (named) {
			StringBuffer b = new StringBuffer(op);
			b.append('[').append(i).append(']');
			names[count] = b.toString();
		}
		results[count++] = v;
	}

	static void string(String op, int i, String s) {
		StringBuffer b = new StringBuffer(op);
		b.append('[').append(i).append("] =").append(s);
		strings[scount++] = b.toString();
	}

	static void compute(boolean named) {
		if (results == null) {
			results = new double[4096];
			strings = new String[512];
			names = new String[4096];
		}
		count = 0;
		scount = 0;
		for (int i = 0; i < D.length; i++) {
			for (int op = 0; op < DOPS.length; op++)
				value(named, DOPS[op], i, dop(op, D[i], D[(i + 7) % D.length]));
			string("Double.toString", i, Double.toString(D[i]));
			string("new Double", i, new Double(D[i]).toString());
		}
		for (int i = 0; i < F.length; i++) {
			for (int op = 0; op < FOPS.length; op++)
				value(named, FOPS[op], i, fop(op, F[i], F[(i + 5) % F.length]));
			string("Float.toString", i, Float.toString(F[i]));
		}
		for (int i = 0; i < L.length; i++) {
			value(named, "longBitsToDouble", i, Double.longBitsToDouble(L[i]));
			value(named, "l2d", i, (double)L[i]);
			value(named, "l2f", i, (float)L[i]);
			value(named, "i2d", i, (double)(int)L[i]);
			value(named, "i2f", i, (float)(int)L[i]);
			value(named, "intBitsToFloat", i, Float.intBitsToFloat((int)L[i]));
		}
		for (int i = 0; i < S.length; i++) {
			value(named, "parseDouble", i, parse(S[i], 0));
			value(named, "parseFloat", i, parse(S[i], 1));
			value(named, "valueOf", i, parse(S[i], 2));
		}
		/* Constants in the class file (ldc2_w) and the ROM's (Math.PI, Math.E). */
		value(named, "const", 0, 0.1);
		value(named, "const", 1, -1.0e-300);
		value(named, "const", 2, Math.PI);
		value(named, "const", 3, Math.E);
		value(named, "const", 4, 0.1f);
		/* A rotation as the M3G games compute their cameras. */
		double a = 0;
		double x = 1, y = 0;
		for (int k = 0; k < 36; k++) {
			a += Math.toRadians(10);
			double c = Math.cos(Math.toRadians(10)), s = Math.sin(Math.toRadians(10));
			double nx = x * c - y * s;
			y = x * s + y * c;
			x = nx;
		}
		value(named, "rotate", 0, x);
		value(named, "rotate", 1, y);
		value(named, "rotate", 2, a);
	}

	static double parse(String s, int how) {
		try {
			return how == 0 ? Double.parseDouble(s) : how == 1 ? Float.parseFloat(s)
				: Double.valueOf(s).doubleValue();
		} catch (NumberFormatException e) {
			return -12345.0;
		}
	}

	static double dop(int op, double x, double y) {
		switch (op) {
		case 0: return Math.sin(x);
		case 1: return Math.cos(x);
		case 2: return Math.tan(x);
		case 3: return Math.sqrt(x);
		case 4: return Math.ceil(x);
		case 5: return Math.floor(x);
		case 6: return Math.abs(x);
		case 7: return Math.toRadians(x);
		case 8: return Math.toDegrees(x);
		case 9: return -x;
		case 10: return x + y;
		case 11: return x - y;
		case 12: return x * y;
		case 13: return x / y;
		case 14: return x % y;
		case 15: return Math.min(x, y);
		case 16: return Math.max(x, y);
		case 17: return (long)x;
		case 18: return (int)x;
		case 19: return (float)x;
		case 20: return Double.longBitsToDouble(Double.doubleToLongBits(x) ^ 0x0123456789abcdefL);
		case 21: return (x < y ? 1 : 0) + (x > y ? 2 : 0) + (x == y ? 4 : 0) + (x != x ? 8 : 0);
		case 22: return (new Double(x).equals(new Double(y)) ? 1 : 0) + (new Double(x).equals(new Double(x)) ? 2 : 0);
		case 23: return new Double(x).hashCode();
		/* Large and negative arguments: the reduction by pi/2. */
		case 24: return Math.sin(x * 1e5 - 3);
		case 25: return Math.cos(-x * 77.5);
		case 26: return Math.tan(x * 0.25 + 1e-3);
		}
		return 0;
	}

	static double fop(int op, float x, float y) {
		switch (op) {
		case 0: return (int)x;
		case 1: return (long)x;
		case 2: return (double)x;
		case 3: return x + y;
		case 4: return x * y;
		case 5: return x / y;
		case 6: return x % y;
		case 7: return -x;
		case 8: return Math.abs(x);
		case 9: return Float.floatToIntBits(x);
		case 10: return (x < y ? 1 : 0) + (x > y ? 2 : 0) + (x == y ? 4 : 0) + (x != x ? 8 : 0);
		case 11: return Math.min(x, y);
		case 12: return Math.max(x, y);
		}
		return 0;
	}
}
