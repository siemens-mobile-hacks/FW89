/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import fw89.midp.Keys;

/* MIDP 2.0's rules for lists, forms and their items. Prints "ok" and "FAIL" lines as MidpTest
   does. */
public final class FormTest {
	private static int failures;
	private static Display d;

	private static void check(String name, boolean ok, String detail) {
		System.out.println((ok ? "ok " : "FAIL ") + name + (ok ? "" : ": " + detail));
		if (!ok)
			failures++;
	}

	private static void show(Displayable s) {
		Display.install(new Display());
		d = Display.instance();
		d.setCurrent(s);
		d.runWork();
	}

	private static void press(int key, int times) {
		for (int i = 0; i < times; i++) {
			d.handleEvent(1, key);
			while (d.hasWork())
				d.runWork();
		}
	}

	private static final int UP = Canvas.KEY_NUM2, DOWN = Canvas.KEY_NUM8, FIRE = Canvas.KEY_NUM5;

	private static void choices() {
		int[][] types = {{Choice.EXCLUSIVE, 0}, {Choice.EXCLUSIVE, 1}, {Choice.POPUP, 1}, {Choice.IMPLICIT, 0}};
		for (int i = 0; i < types.length; i++) {
			Choice c = types[i][1] == 1 ? (Choice)new ChoiceGroup("", types[i][0]) : new List("", types[i][0]);
			String name = "choice type " + types[i][0] + (types[i][1] == 1 ? " in a group" : " in a list");
			check(name + ", empty", c.getSelectedIndex() == -1, "");
			c.append("a", null);
			c.append("b", null);
			c.append("c", null);
			boolean first = c.getSelectedIndex() == 0;
			c.setSelectedIndex(0, false);
			first &= c.getSelectedIndex() == 0;
			c.setSelectedIndex(1, true);
			c.insert(0, "z", null);
			boolean kept = c.getSelectedIndex() == 2;
			c.delete(2);
			boolean again = c.getSelectedIndex() >= 0 && c.isSelected(c.getSelectedIndex());
			c.setSelectedFlags(new boolean[3]);
			again &= c.getSelectedIndex() == 0;
			c.delete(2);
			c.delete(1);
			c.delete(0);
			c.insert(0, "n", null);
			check(name, first && kept && again && c.getSelectedIndex() == 0, first + " " + kept + " " +
			        again + " " + c.getSelectedIndex());
		}
		Choice m = new List("", Choice.MULTIPLE);
		m.append("a", null);
		m.setSelectedIndex(0, true);
		m.setSelectedIndex(0, false);
		check("a multiple list may have none", !m.isSelected(0) && m.getSelectedIndex() == -1, "");

		final int[] chosen = {-2};
		List l = new List("", Choice.IMPLICIT, new String[] {"a", "b", "c"}, null);
		l.setCommandListener(new CommandListener() {
			public void commandAction(Command c, Displayable s) {
				chosen[0] = ((List)s).getSelectedIndex();
			}
		});
		l.addCommand(new Command("Open", Command.OK, 1));
		show(l);
		press(DOWN, 1);
		press(Keys.softLeft(), 1);
		check("an implicit list's command sees the focused row", chosen[0] == 1, "" + chosen[0]);
		press(DOWN, 1);
		l.delete(2);
		l.delete(1);
		l.delete(0);
		l.append("new", null);
		press(FIRE, 1);
		check("an emptied list takes FIRE again", chosen[0] == 0, "" + chosen[0]);
	}

	private static String lines(int n) {
		StringBuffer b = new StringBuffer();
		for (int i = 0; i < n; i++)
			b.append("line ").append(i).append('\n');
		return b.toString();
	}

	private static void forms() {
		Form f = new Form("help");
		f.append(lines(60));
		show(f);
		int[] top = (int[])d.screen.clone();
		press(DOWN, 1);
		int one = f.scrollY;
		press(DOWN, 100);
		int height = f.get(0).height(f, f.width());
		check("a text longer than the screen scrolls to its end", one == Font.getDefaultFont().getHeight() &&
		        f.scrollY == height - f.contentHeight(), one + " " + f.scrollY + " of " + height);
		press(UP, 100);
		check("and back", java.util.Arrays.equals(top, d.screen), "at " + f.scrollY);

		f = new Form("mixed");
		TextField a = new TextField("a", "", 9, 0), b = new TextField("b", "", 9, 0);
		f.append(a);
		f.append(lines(40));
		f.append(b);
		show(f);
		press(DOWN, 1);
		boolean skipped = f.focus != 0;
		press(DOWN, 60);
		check("the focus skips no text", !skipped, "");
		show(f);
		int presses = 0;
		while (f.focus != 2 && presses++ < 100)
			press(DOWN, 1);
		check("and reaches the item below it", f.focus == 2 && presses > 5, f.focus + " after " + presses);
		press(DOWN, 1);
		check("then starts over", f.focus == 0 && f.scrollY == 0, "" + f.focus);

		final Object[] got = new Object[2];
		ItemCommandListener items = new ItemCommandListener() {
			public void commandAction(Command c, Item item) {
				got[0] = c;
				got[1] = item;
			}
		};
		Command call = new Command("Call", Command.ITEM, 1), exit = new Command("Exit", Command.EXIT, 1);
		f = new Form("commands");
		StringItem s = new StringItem("number", "123");
		f.append("text");
		f.append(s);
		f.addCommand(exit);
		final Object[] screen = new Object[1];
		f.setCommandListener(new CommandListener() {
			public void commandAction(Command c, Displayable s) {
				screen[0] = c;
			}
		});
		s.addCommand(call);
		s.setItemCommandListener(items);
		show(f);
		press(Keys.softLeft(), 1);
		press(FIRE, 1);
		check("a text's command is reached by the menu", got[0] == call && got[1] == s && screen[0] == null,
		        "");
		press(Keys.softRight(), 1);
		check("the form's own too", screen[0] == exit, "");
		got[0] = null;
		s.setDefaultCommand(call);
		press(FIRE, 1);
		check("FIRE runs its default command", got[0] == call, "");

		f.delete(1);
		boolean joined = true;
		try {
			new Form("other", new Item[] {s});
		} catch (IllegalStateException e) {
			joined = false;
		}
		check("a deleted item joins another form", joined, "");

		f = new Form("title");
		f.append(new Spacer(1, 10));
		f.append(new CustomItem(null) {
			protected int getMinContentWidth() {
				return 10;
			}

			protected int getMinContentHeight() {
				return 400;
			}

			protected int getPrefContentWidth(int h) {
				return 10;
			}

			protected int getPrefContentHeight(int w) {
				return 400;
			}

			protected void paint(Graphics g, int w, int h) {
				g.setColor(0xff0000);
				g.fillRect(0, 0, w, h);
			}
		});
		show(f);
		press(DOWN, 4);
		boolean clean = f.scrollY > 0;
		for (int i = 0; i < d.sw * f.contentTop(); i++)
			clean &= (d.screen[i] & 0xffffff) != 0xff0000;
		check("a scrolled item stays off the title", clean, "at " + f.scrollY);
	}

	private static int ink(ImageItem item) {
		Image im = Image.createImage(60, 10);
		item.paint(null, im.getGraphics(), 0, 0, 60, false);
		for (int x = 0; x < 60; x++)
			if ((im.px[x] & 0xffffff) == 0x123456)
				return x;
		return -1;
	}

	private static void items() {
		Image im = Image.createImage(10, 10);
		Graphics g = im.getGraphics();
		g.setColor(0x123456);
		g.fillRect(0, 0, 10, 10);
		int l = ink(new ImageItem(null, im, Item.LAYOUT_LEFT, null)),
		        r = ink(new ImageItem(null, im, Item.LAYOUT_RIGHT, null)),
		        c = ink(new ImageItem(null, im, Item.LAYOUT_CENTER, null));
		check("image layouts", l == 0 && c == 25 && r == 50, l + " " + c + " " + r);

		String bad = null;
		try {
			Gauge gauge = new Gauge("", false, 10, 20);
			if (gauge.getValue() != 10)
				bad = "starts at " + gauge.getValue();
			gauge.setValue(-3);
			if (gauge.getValue() != 0)
				bad = "low " + gauge.getValue();
			gauge.setMaxValue(Gauge.INDEFINITE);
			if (gauge.getMaxValue() != -1 || gauge.getValue() != Gauge.CONTINUOUS_IDLE)
				bad = "indefinite " + gauge.getMaxValue() + " " + gauge.getValue();
			gauge.setMaxValue(5);
			if (gauge.getValue() != 0)
				bad = "definite again " + gauge.getValue();
		} catch (IllegalArgumentException e) {
			bad = e.toString();
		}
		check("a gauge keeps within its range", bad == null, bad);
	}

	private static String typed(int constraint, int[] keys) {
		TextBox box = new TextBox("", "", 9, constraint);
		show(box);
		for (int i = 0; i < keys.length; i++)
			press(keys[i], 1);
		return box.getString();
	}

	private static void numbers() {
		int star = Canvas.KEY_STAR, one = Canvas.KEY_NUM1;
		String n = typed(TextField.NUMERIC, new int[] {star, one, star}),
		        dec = typed(TextField.DECIMAL, new int[] {one, star, one, star}),
		        neg = typed(TextField.DECIMAL, new int[] {star, star, one, star}),
		        tel = typed(TextField.PHONENUMBER, new int[] {star, star, one, star});
		check("signs in number fields", n.equals("-1") && dec.equals("1.1") && neg.equals("-1.") &&
		        tel.equals("+1*"), n + " " + dec + " " + neg + " " + tel);
	}

	public static int run() {
		Display before = Display.instance();
		for (int i = 0; i < 4; i++) {
			try {
				if (i == 0)
					choices();
				else if (i == 1)
					forms();
				else if (i == 2)
					items();
				else
					numbers();
			} catch (RuntimeException e) {
				check("section " + i, false, e.toString());
			}
		}
		Display.install(before);
		return failures;
	}

	public static void main(String[] args) {
		System.exit(run());
	}
}
