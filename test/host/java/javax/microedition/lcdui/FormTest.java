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
		press(Keys.softRight(), 1);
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

	private static int count(int rgb) {
		int n = 0;
		for (int i = 0; i < d.screen.length; i++)
			if ((d.screen[i] & 0xffffff) == rgb)
				n++;
		return n;
	}

	private static void fields() {
		int line = Font.getDefaultFont().getHeight();
		String text = "";
		for (int i = 0; i < 20; i++)
			text += "a long text ";
		String[][] cases = {{null, ""}, {"Name", ""}, {null, "abc"}, {"Name", text}};
		for (int i = 0; i < cases.length; i++) {
			Form f = new Form("f");
			TextField field = new TextField(cases[i][0], cases[i][1], 300, 0);
			/* The first one has the focus, which colours its row: the other must show without. */
			f.append(new TextField(null, "", 5, 0));
			f.append(field);
			show(f);
			int w = f.width(), box = field.height(f, w) - field.labelHeight(f, w);
			check("a text field is a framed line, " + cases[i][0] + " " + cases[i][1].length(), box == line + 3 &&
			        count(0x808080) == 2 * (2 * w + 2 * line), box + " " + count(0x808080));
		}
	}

	/* Whether the line above the soft keys ends with MARK and has nothing else there. */
	private static boolean marked(TextBox box, String mark) {
		show(box);
		for (int i = mark.equals("123") ? 2 : 1; i > 0; i--)
			press(Canvas.KEY_POUND, 1);
		Font f = Font.getDefaultFont();
		int w = f.stringWidth(mark) + 2, h = f.getHeight(), y = box.contentTop() + box.contentHeight() - h;
		Image want = Image.createImage(w, h);
		want.getGraphics().drawString(mark, 0, 0, Graphics.TOP | Graphics.LEFT);
		for (int i = 0; i < w * h; i++)
			if (((d.screen[(y + i / w) * d.sw + d.sw - w + i % w] ^ want.px[i]) & 0xffffff) != 0)
				return false;
		return true;
	}

	private static void modes() {
		int star = Canvas.KEY_STAR, pound = Canvas.KEY_POUND, two = Canvas.KEY_NUM2, three = Canvas.KEY_NUM3;
		String digits = typed(0, new int[] {pound, pound, two, Canvas.KEY_NUM0, two, Canvas.KEY_NUM7}),
		        mixed = typed(0, new int[] {two, pound, pound, two, two, pound, three});
		check("the digits stay until the next #", digits.equals("2027") && mixed.equals("a22d"), digits + " " + mixed);
		String one = typed(0, new int[] {pound, two, three, two}), all = typed(0, new int[] {pound, two, pound, three, two}),
		        number = typed(TextField.NUMERIC, new int[] {two, pound, two});
		check("# is one capital, after a capital all of them, and never deletes", one.equals("Ada") &&
		        all.equals("ADA") && number.equals("22"), one + " " + all + " " + number);
		String signs = typed(0, new int[] {two, star, star, star, two}),
		        rest = typed(0, new int[] {Canvas.KEY_NUM1, Canvas.KEY_NUM0, two});
		check("* gives signs, 1 a space and 0 a stop", signs.equals("a&a") && rest.equals(" .a"), signs + "," + rest);
		TextBox held = new TextBox("", "", 9, 0), phone = new TextBox("", "", 9, TextField.PHONENUMBER);
		for (int i = 0; i < 2; i++) {
			show(i == 0 ? held : phone);
			press(i == 0 ? two : Canvas.KEY_NUM0, 1);
			d.handleEvent(3, i == 0 ? two : Canvas.KEY_NUM0);
			d.handleEvent(3, i == 0 ? two : Canvas.KEY_NUM0);
		}
		check("a held key is its digit, or a number's +", held.getString().equals("2") &&
		        phone.getString().equals("+"), held.getString() + " " + phone.getString());
		for (int i = 0; i < 2; i++) {
			String mark = i == 0 ? "Abc" : "123";
			TextBox full = new TextBox("t", lines(60), 1000, 0);
			full.addCommand(new Command("c", Command.OK, 1));
			check("the text box shows its mode, " + mark, marked(new TextBox(null, "", 9, 0), mark) &&
			        marked(new TextBox("t", "secret", 9, TextField.PASSWORD), mark) && marked(full, mark), "");
		}
	}

	/* A MIDlet's own box with commands: only the right soft key can delete. */
	private static void clearing() {
		final Object[] got = new Object[1];
		TextBox box = new TextBox("t", "ab", 9, 0);
		Command back = new Command("Back", Command.BACK, 2);
		box.addCommand(new Command("OK", Command.OK, 1));
		box.addCommand(back);
		box.setCommandListener(new CommandListener() {
			public void commandAction(Command c, Displayable s) {
				got[0] = c;
			}
		});
		show(box);
		boolean label = box.rightLabel().equals("Clear");
		press(Keys.softRight(), 1);
		label &= box.getString().equals("a");
		for (int i = 0; i < 3; i++)
			d.handleEvent(3, Keys.softRight());
		d.handleEvent(2, Keys.softRight());
		check("Clear deletes in a box with commands", label && box.size() == 0 && got[0] == null, box.getString());
		label = box.rightLabel().equals("Back");
		press(Keys.softRight(), 1);
		check("and leaves it once it is empty", label && got[0] == back, box.rightLabel());
		TextBox read = new TextBox("t", "ab", 9, TextField.UNEDITABLE);
		read.addCommand(new Command("OK", Command.OK, 1));
		read.addCommand(back);
		check("text to read has no Clear", read.rightLabel().equals("Back"), read.rightLabel());
	}

	private static void russianLetters() {
		int two = Canvas.KEY_NUM2, three = Canvas.KEY_NUM3, pound = Canvas.KEY_POUND;
		System.setProperty("fw89.input", "ru");
		try {
			String text = typed(0, new int[] {pound, two, three, three, three, two}),
			        mail = typed(TextField.EMAILADDR, new int[] {two}), word = typed(TextField.PASSWORD, new int[] {two});
			check("the input language's letters", text.equals("Аёа") && mail.equals("a") && word.equals("a"),
			        text + " " + mail + " " + word);
			check("and its mode", marked(new TextBox(null, "", 9, 0), "Абв"), "");
		} finally {
			System.getProperties().remove("fw89.input");
		}
	}

	private static void russian() {
		List two = new List("", Choice.IMPLICIT);
		two.addCommand(new Command("a", Command.SCREEN, 1));
		two.addCommand(new Command("b", Command.SCREEN, 2));
		String english = two.leftLabel(), wide = "";
		System.setProperty("com.siemens.language", "ru");
		try {
			TextBox editor = new TextBox(new TextField("", "", 9, 0), two);
			String[] words = {two.leftLabel(), editor.okCommand.label, editor.clearCommand.label};
			check("the library's soft keys speak Russian", english.equals("Menu") && words[0].equals("Меню") &&
			        words[1].equals("ОК") && words[2].equals("Стереть"), words[0] + " " + words[1] + " " + words[2]);
			/* Two labels share the width of the smallest screen, 130 pixels (Display.drawSoftkeys). */
			for (int i = 0; i < words.length; i++)
				if (Font.getDefaultFont().stringWidth(words[i]) > 130 / 2 - 4)
					wide += words[i] + " ";
			check("they fit on 130 pixels", wide.length() == 0, wide);
		} finally {
			System.getProperties().remove("com.siemens.language");
		}
	}

	private static void pictures() {
		Image wide = Image.createImage(Display.instance().sw + 20, 10);
		Graphics g = wide.getGraphics();
		g.setColor(0xff0000);
		g.fillRect(0, 0, wide.getWidth(), 10);
		show(new Alert("", "x", wide, null));
		check("an alert's picture wider than the screen is cut", count(0xff0000) == d.sw * 10, "" + count(0xff0000));
	}

	/* The screen with a text box of these constraints, the caret at its end. */
	private static int[] boxed(String text, int constraints) {
		show(new TextBox("", text, 20, constraints));
		return (int[])d.screen.clone();
	}

	private static void editor() {
		TextField field = new TextField("name", "abc", 20, 0);
		Form f = new Form("f");
		f.append(field);
		show(f);
		press(FIRE, 1);
		TextBox box = (TextBox)d.getCurrent();
		int left = 0, right = 0;
		for (int y = d.sh - Font.getDefaultFont().getHeight(); y < d.sh; y++)
			for (int x = 0; x < d.sw; x++)
				if ((d.screen[y * d.sw + x] & 0xffffff) == 0) {
					left += x < d.sw / 2 ? 1 : 0;
					right += x < d.sw / 2 ? 0 : 1;
				}
		check("the field editor's soft keys have labels", left > 10 && right > 10 && box.leftLabel().equals("OK"),
		        left + " " + right);
		press(Keys.softRight(), 1);
		press(Keys.softLeft(), 1);
		check("the right one clears, the left one ends the editing", d.getCurrent() == f &&
		        field.getString().equals("ab"), field.getString());

		press(FIRE, 1);
		f.delete(0);
		press(Keys.softLeft(), 1);
		boolean removed = d.getCurrent() == f;
		f.append(field);
		press(FIRE, 1);
		field.setMaxSize(1);
		press(Keys.softLeft(), 1);
		check("the editing ends whatever became of the field", removed && d.getCurrent() == f &&
		        field.getString().equals("a"), removed + " " + field.getString());

		check("a password is hidden", java.util.Arrays.equals(boxed("secret", TextField.PASSWORD),
		        boxed("******", 0)), "");
		show(new TextBox("", "", 20, TextField.PASSWORD));
		press(Canvas.KEY_NUM2, 1);
		int[] choosing = (int[])d.screen.clone();
		show(new TextBox("", "", 20, 0));
		press(Canvas.KEY_NUM2, 1);
		check("but the letter being chosen", java.util.Arrays.equals(choosing, d.screen), "");

		box = new TextBox("", "b", 20, 0);
		box.insert("c", 99);
		box.insert("a", -1);
		field = new TextField("", "b", 20, 0);
		field.insert("c", 99);
		field.insert("a", -1);
		check("insert() outside the text", box.getString().equals("abc") && box.getCaretPosition() == 1 &&
		        field.getString().equals("abc"), box.getString() + " " + field.getString());

		box = new TextBox("", "", 20, 0);
		show(box);
		press(Canvas.KEY_NUM2, 1);
		box.setString("hello");
		press(Canvas.KEY_NUM2, 1);
		check("a new text keeps its last letter", box.getString().equals("helloa"), box.getString());
	}

	private static void additions() {
		ChoiceGroup group = new ChoiceGroup(null, Choice.EXCLUSIVE);
		Form f = new Form("f");
		f.append(group);
		show(f);
		int[] empty = (int[])d.screen.clone();
		group.append("one", null);
		boolean asked = d.hasWork();
		while (d.hasWork())
			d.runWork();
		check("a choice added to a shown group appears and takes the focus", asked && f.focus == 0 &&
		        !java.util.Arrays.equals(empty, d.screen), asked + " " + f.focus);

		String text = "word word word word word word word word word word word word word word";
		Image icon = Image.createImage(100, 10);
		group = new ChoiceGroup(null, Choice.EXCLUSIVE, new String[] {text}, new Image[] {icon});
		int w = f.width(), need = Screen.drawWrapped(Item.dummyGraphics(), text, 0, 0, w - 14 - 102,
		        Integer.MAX_VALUE);
		check("a choice's row holds the text beside its icon", group.rowHeight(0, w) == need,
		        group.rowHeight(0, w) + " " + need);

		int thrown = 0;
		for (int i = 0; i < 3; i++) {
			try {
				if (i == 0)
					f.append((Item)null);
				else if (i == 1)
					f.insert(0, null);
				else
					f.set(0, null);
			} catch (NullPointerException e) {
				thrown++;
			}
		}
		check("a form takes no null item", thrown == 3 && f.size() == 1 && f.get(0) != null && f.get(0).form == f,
		        thrown + " " + f.size());

		Image bar = Image.createImage(100, 20);
		new Gauge(null, false, 60000000, 30000000).paint(null, bar.getGraphics(), 0, 0, 100, false);
		int ink = 0;
		for (int x = 0; x < 100; x++)
			ink += (bar.px[5 * 100 + x] & 0xffffff) == 0 ? 1 : 0;
		check("a gauge of millions shows its half", ink == 46, "" + ink);

		final StringBuffer log = new StringBuffer();
		CustomItem cells = new CustomItem(null) {
			private int cell = -1;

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

			protected boolean traverse(int dir, int vw, int vh, int[] vis) {
				log.append(dir == Canvas.DOWN ? "down " : dir == Canvas.UP ? "up " : "none ");
				return ++cell < 2;
			}

			protected void traverseOut() {
				log.append("out ");
				cell = -1;
			}
		};
		f = new Form("f");
		f.append(new TextField("a", "", 5, 0));
		f.append(cells);
		f.append(new TextField("b", "", 5, 0));
		show(f);
		press(DOWN, 1);
		boolean told = f.focus == 1 && log.toString().equals("down ");
		press(DOWN, 1);
		boolean inside = f.focus == 1;
		press(DOWN, 1);
		check("a custom item hears the focus enter, move and leave", told && inside && f.focus == 2 &&
		        log.toString().equals("down down down out "), f.focus + " " + log);
		log.setLength(0);
		d.setCurrentItem(cells);
		while (d.hasWork())
			d.runWork();
		f.delete(1);
		while (d.hasWork())
			d.runWork();
		Form first = new Form("f");
		first.append(cells);
		show(first);
		check("also without a key", log.toString().equals("none out none "), "" + log);
	}

	public static int run() {
		Display before = Display.instance();
		for (int i = 0; i < 17; i++) {
			try {
				if (i == 0)
					choices();
				else if (i == 11)
					fields();
				else if (i == 12)
					modes();
				else if (i == 13)
					russian();
				else if (i == 14)
					pictures();
				else if (i == 15)
					clearing();
				else if (i == 16)
					russianLetters();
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
				else if (i == 9)
					editor();
				else if (i == 10)
					additions();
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
