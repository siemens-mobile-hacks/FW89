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

	/* The rows of the screen, from its content's top, that have the mark's colour at their left. */
	private static int marked(Form f) {
		int first = -1;
		for (int y = f.contentTop(); y < d.sh && first < 0; y++)
			if ((d.screen[y * d.sw + 2] & 0xffffff) == 0xd0e0ff)
				first = y - f.contentTop();
		return first;
	}

	private static void labels() {
		Screen[] screens = {new Form("f"), new List("l", Choice.IMPLICIT, abc(3), null), new TextBox("t", "", 9, 0)};
		for (int i = 0; i < screens.length; i++) {
			screens[i].addCommand(new Command("Open", Command.OK, 1));
			screens[i].addCommand(new Command("Back", Command.BACK, 1));
			show(screens[i]);
			int ink = 0;
			for (int p = d.sw * (d.sh - screens[i].softkeyHeight()); p < d.screen.length; p++)
				ink += (d.screen[p] & 0xffffff) == 0 ? 1 : 0;
			check("the soft keys' labels are painted, " + i, ink > 20, "" + ink);
		}
	}

	private static void groups() {
		String[] abc = {"a", "b", "c"};
		ChoiceGroup one = new ChoiceGroup(null, Choice.EXCLUSIVE, abc, null),
		        many = new ChoiceGroup(null, Choice.MULTIPLE, abc, null);
		Form f = new Form("f");
		f.append(one);
		f.append(many);
		show(f);
		int row = Font.getDefaultFont().getHeight();
		int start = marked(f);
		press(DOWN, 2);
		int third = marked(f);
		press(FIRE, 1);
		check("a group's third choice is marked and chosen", one.getSelectedIndex() == 2 && start == 0 && third == 2 * row,
		        one.getSelectedIndex() + " " + start + " " + third);
		press(DOWN, 2);
		press(FIRE, 1);
		boolean ticked = many.isSelected(1) && f.focus == 1;
		press(FIRE, 1);
		check("a check box is ticked and unticked", ticked && !many.isSelected(1), "" + ticked);
		press(UP, 2);
		check("up enters a group at its last choice", f.focus == 0 && one.marked() == 2, f.focus + " " + one.marked());

		String[] rows = new String[60];
		for (int i = 0; i < rows.length; i++)
			rows[i] = "row " + i;
		ChoiceGroup tall = new ChoiceGroup("label", Choice.EXCLUSIVE, rows, null);
		f = new Form("f");
		f.append(tall);
		f.append(lines(60));
		show(f);
		int seen = 0;
		for (int i = 1; i < rows.length; i++) {
			press(DOWN, 1);
			seen += tall.marked() == i && marked(f) >= 0 ? 1 : 0;
		}
		check("a tall group's mark stays in view", seen == rows.length - 1, "" + seen);
		int at = f.scrollY;
		press(DOWN, 45);
		int far = f.scrollY;
		press(UP, 1);
		check("text below a group is scrolled by lines", far > at + 40 * row && f.scrollY == far - row, at + " " + far +
		        " " + f.scrollY);

		f = new Form("f");
		TextField top = new TextField("top", "", 5, 0), last = new TextField("last", "", 5, 0);
		f.append(top);
		f.append(lines(60));
		f.append(last);
		show(f);
		d.setCurrentItem(last);
		while (d.hasWork())
			d.runWork();
		check("setCurrentItem brings the item into view", f.scrollY > 40 * row, "" + f.scrollY);
	}

	private static void custom() {
		final StringBuffer log = new StringBuffer();
		CustomItem item = new CustomItem(null) {
			protected int getMinContentWidth() {
				return 10;
			}

			protected int getMinContentHeight() {
				return 10;
			}

			protected int getPrefContentWidth(int h) {
				return 10;
			}

			protected int getPrefContentHeight(int w) {
				return 10;
			}

			protected void paint(Graphics g, int w, int h) {
			}

			protected void keyPressed(int k) {
				log.append("press ");
			}

			protected void keyReleased(int k) {
				log.append("release ");
			}

			protected void showNotify() {
				log.append("show ");
			}

			protected void hideNotify() {
				log.append("hide ");
			}
		};
		Form f = new Form("f");
		f.append(item);
		f.append(lines(60));
		show(f);
		d.handleEvent(2, FIRE);
		press(FIRE, 1);
		d.handleEvent(2, FIRE);
		press(DOWN, 20);
		press(UP, 20);
		d.setCurrent(new Form("other"));
		d.runWork();
		check("a custom item hears its releases and its visibility", log.toString().equals(
		        "show press release hide show hide "), log.toString());
	}

	private static void texts() {
		StringBuffer b = new StringBuffer("first\n");
		for (int i = 0; i < 60; i++)
			b.append("line ").append(i).append('\n');
		TextBox box = new TextBox("help", b.toString(), 9999, TextField.UNEDITABLE);
		show(box);
		int[] top = (int[])d.screen.clone();
		show(new TextBox("help", "first\n", 9999, TextField.UNEDITABLE));
		int row = Font.getDefaultFont().getHeight() * d.sw, from = d.sw * box.contentTop();
		boolean first = true;
		for (int i = from; i < from + row; i++)
			first &= i % d.sw >= d.sw - 2 || top[i] == d.screen[i];
		show(box);
		press(DOWN, 1);
		boolean moved = !java.util.Arrays.equals(top, d.screen);
		press(DOWN, 200);
		int[] end = (int[])d.screen.clone();
		press(UP, 200);
		check("a text to read starts at its first line and scrolls", first && moved && !java.util.Arrays.equals(top, end) &&
		        java.util.Arrays.equals(top, d.screen), first + " " + moved);

		box = new TextBox("", "abc\nde\nfgh", 99, 0);
		show(box);
		int up = Keys.keyCode(Canvas.UP), down = Keys.keyCode(Canvas.DOWN);
		press(up, 1);
		int second = box.getCaretPosition();
		press(up, 2);
		int start = box.getCaretPosition();
		press(down, 1);
		check("up and down move the caret by lines", second == 6 && start == 2 && box.getCaretPosition() == 6,
		        second + " " + start + " " + box.getCaretPosition());
		StringBuffer w = new StringBuffer();
		for (int i = 0; i < 200; i++)
			w.append('w');
		box = new TextBox("", w.toString(), 300, 0);
		show(box);
		int presses = 0;
		for (int before = -1; box.getCaretPosition() != before; presses++) {
			before = box.getCaretPosition();
			press(up, 1);
		}
		check("the caret crosses wrapped lines", presses > 5 && box.getCaretPosition() < 30, presses + " " +
		        box.getCaretPosition());

		box = new TextBox("", "xyz", 3, 0);
		show(box);
		press(FIRE, 2);
		boolean kept = box.getString().equals("xyz");
		box = new TextBox("", "abcdef", 9, 0);
		show(box);
		box.setMaxSize(3);
		press(Canvas.KEY_POUND, 1);
		check("a full box keeps its text, a cut one its caret", kept && box.getString().equals("ab"), kept + " " +
		        box.getString());

		final Object[] got = new Object[1];
		TextField field = new TextField("ro", "text", 20, TextField.UNEDITABLE);
		Command go = new Command("Go", Command.ITEM, 1);
		field.setDefaultCommand(go);
		field.setItemCommandListener(new ItemCommandListener() {
			public void commandAction(Command c, Item i) {
				got[0] = c;
			}
		});
		Form f = new Form("f");
		f.append(field);
		show(f);
		press(FIRE, 1);
		check("FIRE on a field to read runs its command", got[0] == go && d.getCurrent() == f, "");

		Image red = Image.createImage(20, 20), blue = Image.createImage(20, 20);
		Graphics g = red.getGraphics();
		g.setColor(0xff0000);
		g.fillRect(0, 0, 20, 20);
		show(new List("", Choice.IMPLICIT, abc(3), new Image[] {red, blue, blue}));
		int n = 0;
		for (int i = 0; i < d.screen.length; i++)
			if ((d.screen[i] & 0xffffff) == 0xff0000)
				n++;
		check("a list's rows are as high as their images", n == 400, "" + n);
	}

	private static String[] abc(int n) {
		String[] s = new String[n];
		for (int i = 0; i < n; i++)
			s[i] = "" + (char)('a' + i);
		return s;
	}

	private static void sizes() {
		int m = Integer.MAX_VALUE;
		Image im = Image.createImage(50, 50);
		Graphics g = im.getGraphics();
		g.setClip(5, 5, m, m);
		boolean clip = g.getClipWidth() == 45 && g.getClipHeight() == 45;
		g.translate(3, 3);
		g.clipRect(5, 5, m, m);
		clip &= g.getClipWidth() == 42;
		g.setColor(0xff0000);
		g.fillRect(7, 7, m, m);
		clip &= (im.px[49 * 50 + 49] & 0xffffff) == 0xff0000;
		final int[] painted = {0};
		Canvas c = new Canvas() {
			protected void paint(Graphics g) {
				painted[0] = g.getClipWidth();
			}
		};
		show(c);
		c.repaint(9, 9, 1, 1);
		c.repaint(5, 5, m, m);
		d.runWork();
		check("a size of MAX_VALUE reaches the edge", clip && painted[0] == d.sw - 5, clip + " " + painted[0]);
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
		for (int i = 0; i < 9; i++) {
			try {
				if (i == 0)
					choices();
				else if (i == 1)
					forms();
				else if (i == 2)
					items();
				else if (i == 3)
					numbers();
				else if (i == 4)
					groups();
				else if (i == 8)
					labels();
				else if (i == 5)
					custom();
				else if (i == 6)
					texts();
				else
					sizes();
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
