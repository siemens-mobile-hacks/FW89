/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Vector;
import fw89.midp.Keys;

/*
 * FW89's list (doc/java.md): the choices one below the other with a radio button or a check
   box; Fire selects (and runs the select command or the default command when IMPLICIT), the
   soft keys the list's commands.
 */
public class List extends Screen implements Choice {
	public static final Command SELECT_COMMAND = new Command("Select", Command.SCREEN, 0);
	private final Vector fonts = new Vector();
	Vector strings = new Vector(), images = new Vector(), selected = new Vector();
	int type, fitPolicy, focus;
	Command selectCommand = SELECT_COMMAND;

	public List(String title, int listType) {
		setTitle(title);
		type = checkType(listType);
	}

	public List(String title, int listType, String[] stringElements, Image[] imageElements) {
		this(title, listType);
		for (int i = 0; i < stringElements.length; i++)
			append(stringElements[i], imageElements == null ? null : imageElements[i]);
	}

	private static int checkType(int t) {
		if (t != EXCLUSIVE && t != MULTIPLE && t != IMPLICIT)
			throw new IllegalArgumentException();
		return t;
	}

	public int append(String stringPart, Image imagePart) {
		strings.addElement(stringPart);
		images.addElement(imagePart);
		fonts.addElement(null);
		selected.addElement(first() ? Boolean.TRUE : Boolean.FALSE);
		repaintChrome();
		return strings.size() - 1;
	}

	/* The first element of a list that selects one is it. */
	private boolean first() {
		return type != MULTIPLE && selected.isEmpty();
	}

	public void insert(int elementNum, String stringPart, Image imagePart) {
		strings.insertElementAt(stringPart, elementNum);
		images.insertElementAt(imagePart, elementNum);
		fonts.insertElementAt(null, elementNum);
		selected.insertElementAt(first() ? Boolean.TRUE : Boolean.FALSE, elementNum);
		if (elementNum <= focus && selected.size() > 1)
			focus++;
		repaintChrome();
	}

	public void delete(int elementNum) {
		strings.removeElementAt(elementNum);
		images.removeElementAt(elementNum);
		fonts.removeElementAt(elementNum);
		selected.removeElementAt(elementNum);
		if (elementNum < focus || focus >= strings.size())
			focus = Math.max(0, focus - 1);
		if (type != MULTIPLE && getSelectedIndex() < 0 && !selected.isEmpty())
			selected.setElementAt(Boolean.TRUE, type == IMPLICIT ? focus :
			        Math.min(elementNum, selected.size() - 1));
		repaintChrome();
	}

	public void deleteAll() {
		strings.removeAllElements();
		images.removeAllElements();
		fonts.removeAllElements();
		selected.removeAllElements();
		focus = 0;
		repaintChrome();
	}

	public void set(int elementNum, String stringPart, Image imagePart) {
		strings.setElementAt(stringPart, elementNum);
		images.setElementAt(imagePart, elementNum);
		repaintChrome();
	}

	public String getString(int elementNum) {
		return (String)strings.elementAt(elementNum);
	}

	public Image getImage(int elementNum) {
		return (Image)images.elementAt(elementNum);
	}

	public int size() {
		return strings.size();
	}

	public int getSelectedIndex() {
		if (type == MULTIPLE)
			return -1;
		for (int i = 0; i < selected.size(); i++) {
			if (((Boolean)selected.elementAt(i)).booleanValue())
				return i;
		}
		return -1;
	}

	public int getSelectedFlags(boolean[] selectedArray) {
		int n = 0;
		for (int i = 0; i < selected.size() && i < selectedArray.length; i++) {
			selectedArray[i] = ((Boolean)selected.elementAt(i)).booleanValue();
			if (selectedArray[i])
				n++;
		}
		return n;
	}

	public boolean isSelected(int elementNum) {
		return ((Boolean)selected.elementAt(elementNum)).booleanValue();
	}

	public void setSelectedIndex(int elementNum, boolean isSelected) {
		if (type != MULTIPLE) {
			/* One is always selected (MIDP 2.0). */
			if (!isSelected && elementNum >= 0 && elementNum < selected.size())
				return;
			selected.elementAt(elementNum);
			for (int i = 0; i < selected.size(); i++)
				selected.setElementAt(Boolean.FALSE, i);
		}
		selected.setElementAt(isSelected ? Boolean.TRUE : Boolean.FALSE, elementNum);
		if (isSelected)
			focus = elementNum;
		repaintChrome();
	}

	public void setSelectedFlags(boolean[] selectedArray) {
		if (type != MULTIPLE) {
			for (int i = 0; i < selected.size() && i < selectedArray.length; i++) {
				if (selectedArray[i]) {
					setSelectedIndex(i, true);
					return;
				}
			}
			if (!selected.isEmpty())
				setSelectedIndex(0, true);
			return;
		}
		for (int i = 0; i < selected.size() && i < selectedArray.length; i++)
			selected.setElementAt(selectedArray[i] ? Boolean.TRUE : Boolean.FALSE, i);
		repaintChrome();
	}

	public Font getFont(int elementNum) {
		Font font = (Font)fonts.elementAt(elementNum);
		return font == null ? Font.getDefaultFont() : font;
	}

	public void setFont(int elementNum, Font font) {
		fonts.setElementAt(font, elementNum);
		repaintChrome();
	}

	public void setFitPolicy(int fitPolicy) {
		this.fitPolicy = fitPolicy;
	}

	public int getFitPolicy() {
		return fitPolicy;
	}

	public void setSelectCommand(Command command) {
		selectCommand = command;
	}

	void keyEvent(int ev, int keyCode) {
		if (ev != 1 && ev != 3)
			return;
		int game = Keys.gameAction(keyCode);
		int n = strings.size();
		if (n == 0)
			return;
		if (game == Canvas.UP || game == Canvas.DOWN) {
			focus = (focus + (game == Canvas.UP ? n - 1 : 1)) % n;
			/* An implicit list's selection is its focus. */
			if (type == IMPLICIT)
				setSelectedIndex(focus, true);
			repaintChrome();
			fw89Highlighted(focus);
		} else if (game == Canvas.FIRE && ev == 1) {
			if (type == MULTIPLE) {
				setSelectedIndex(focus, !isSelected(focus));
			} else {
				setSelectedIndex(focus, true);
			}
			if (type == IMPLICIT && selectCommand != null) {
				CommandListener l = listener;
				if (l != null)
					l.commandAction(selectCommand, this);
			}
		}
	}

	/* The highlighted element moved (com.siemens.mp.lcdui.XList tells its listener). */
	protected void fw89Highlighted(int index) {
	}

	int paintContent(Graphics g, int y, int h) {
		Font f = g.getFont();
		int w = getWidth();
		int top = 0;
		int row = f.getHeight() + 2;
		for (int i = 0; i < fonts.size(); i++) {
			row = Math.max(row, getFont(i).getHeight() + 2);
			Image img = (Image)images.elementAt(i);
			if (img != null)
				row = Math.max(row, img.getHeight() + 2);
		}
		if (focus * row + row > h)
			top = focus * row + row - h;
		if (strings.size() * row < h)
			top = 0;
		g.setClip(0, y, w, h);
		for (int i = 0; i < strings.size(); i++) {
			int iy = y + i * row - top;
			if (iy + row <= y)
				continue;
			if (iy >= y + h)
				break;
			g.setFont(getFont(i));
			if (i == focus) {
				g.setColor(0xd0e0ff);
				g.fillRect(0, iy, w, row);
			}
			g.setColor(0);
			if (type != IMPLICIT)
				g.drawRect(3, iy + 2, 7, 7);
			if (type != IMPLICIT && ((Boolean)selected.elementAt(i)).booleanValue()) {
				if (type == MULTIPLE) {
					g.drawLine(4, iy + 6, 6, iy + 9);
					g.drawLine(6, iy + 9, 10, iy + 3);
				} else {
					g.fillRect(5, iy + 4, 4, 4);
				}
			}
			int x = type == IMPLICIT ? 3 : 16;
			Image img = (Image)images.elementAt(i);
			if (img != null) {
				g.drawImage(img, x, iy + 1, Graphics.TOP | Graphics.LEFT);
				x += img.getWidth() + 2;
			}
			g.drawString(Screen.clip((String)strings.elementAt(i), g.getFont(), w - x - 2), x, iy + 1,
			        Graphics.TOP | Graphics.LEFT);
		}
		g.setClip(0, y, w, h);
		g.setFont(f);
		if (strings.size() * row > h) {
			int bar = Math.max(8, h * h / (strings.size() * row));
			int by = y + (h - bar) * top / (strings.size() * row - h);
			g.setColor(0x808080);
			g.fillRect(w - 2, by, 2, bar);
		}
		return y + h;
	}
}
