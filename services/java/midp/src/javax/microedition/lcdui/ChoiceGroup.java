/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

import java.util.Vector;
import fw89.midp.Keys;

/* FW89's choice group (doc/java.md): the choices one below the other, each with a radio
   button (EXCLUSIVE, POPUP) or a check box (MULTIPLE); up and down move the mark in the group,
   Fire toggles the marked one. */
public class ChoiceGroup extends Item implements Choice {
	private final Vector fonts = new Vector();
	Vector strings = new Vector(), images = new Vector(), selected = new Vector();
	int type;

	public ChoiceGroup(String label, int choiceType) {
		this.label = label;
		type = checkType(choiceType);
	}

	public ChoiceGroup(String label, int choiceType, String[] stringElements, Image[] imageElements) {
		this(label, choiceType);
		for (int i = 0; i < stringElements.length; i++)
			append(stringElements[i], imageElements == null ? null : imageElements[i]);
	}

	private static int checkType(int t) {
		if (t != EXCLUSIVE && t != MULTIPLE && t != POPUP)
			throw new IllegalArgumentException();
		return t;
	}

	public int append(String stringPart, Image imagePart) {
		strings.addElement(stringPart);
		images.addElement(imagePart);
		fonts.addElement(null);
		selected.addElement(first() ? Boolean.TRUE : Boolean.FALSE);
		added();
		return strings.size() - 1;
	}

	/* The first choice makes the group one that takes its form's focus. */
	private void added() {
		if (form != null)
			form.itemFocusable(this);
		repaint();
	}

	/* The first element of a group that selects one is it. */
	private boolean first() {
		return type != MULTIPLE && selected.isEmpty();
	}

	public void insert(int elementNum, String stringPart, Image imagePart) {
		strings.insertElementAt(stringPart, elementNum);
		images.insertElementAt(imagePart, elementNum);
		fonts.insertElementAt(null, elementNum);
		selected.insertElementAt(first() ? Boolean.TRUE : Boolean.FALSE, elementNum);
		added();
	}

	public void delete(int elementNum) {
		strings.removeElementAt(elementNum);
		images.removeElementAt(elementNum);
		fonts.removeElementAt(elementNum);
		selected.removeElementAt(elementNum);
		if (type != MULTIPLE && getSelectedIndex() < 0 && !selected.isEmpty())
			selected.setElementAt(Boolean.TRUE, Math.min(elementNum, selected.size() - 1));
		repaint();
	}

	public void deleteAll() {
		strings.removeAllElements();
		images.removeAllElements();
		fonts.removeAllElements();
		selected.removeAllElements();
		repaint();
	}

	public void set(int elementNum, String stringPart, Image imagePart) {
		strings.setElementAt(stringPart, elementNum);
		images.setElementAt(imagePart, elementNum);
		repaint();
	}

	public int size() {
		return strings.size();
	}

	public String getString(int elementNum) {
		return (String)strings.elementAt(elementNum);
	}

	public Image getImage(int elementNum) {
		return (Image)images.elementAt(elementNum);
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
		repaint();
	}

	public void setSelectedFlags(boolean[] selectedArray) {
		if (type != MULTIPLE) {
			for (int i = 0; i < selected.size() && i < selectedArray.length; i++)
				if (selectedArray[i]) {
					setSelectedIndex(i, true);
					return;
				}
			if (!selected.isEmpty())
				setSelectedIndex(0, true);
			return;
		}
		for (int i = 0; i < selected.size() && i < selectedArray.length; i++)
			selected.setElementAt(selectedArray[i] ? Boolean.TRUE : Boolean.FALSE, i);
		repaint();
	}

	public Font getFont(int elementNum) {
		Font font = (Font)fonts.elementAt(elementNum);
		return font == null ? Font.getDefaultFont() : font;
	}

	public void setFont(int elementNum, Font font) {
		fonts.setElementAt(font, elementNum);
		repaint();
	}

	public void setFitPolicy(int fitPolicy) {
	}

	public int getFitPolicy() {
		return 0;
	}

	public void setSelectCommand(Command command) {
	}

	boolean focusable() {
		return strings.size() > 0 || super.focusable();
	}

	/* Where choice i's text starts, behind its button and its image. */
	private int textLeft(int i) {
		Image img = (Image)images.elementAt(i);
		return 14 + (img == null ? 0 : img.getWidth() + 2);
	}

	private int textHeight(int i, int w) {
		Graphics measure = Item.dummyGraphics();
		Font saved = measure.getFont();
		measure.setFont(getFont(i));
		int h = Screen.drawWrapped(measure, getString(i), 0, 0, w - textLeft(i), Integer.MAX_VALUE);
		measure.setFont(saved);
		return h;
	}

	int rowHeight(int i, int w) {
		Image img = (Image)images.elementAt(i);
		return img == null ? textHeight(i, w) : Math.max(textHeight(i, w), img.getHeight());
	}

	/* Where choice i starts, from the item's top. */
	int rowTop(int i, int w) {
		int y = labelHeight(null, w);
		for (int k = 0; k < i; k++)
			y += rowHeight(k, w);
		return y;
	}

	int height(Form form, int w) {
		return rowTop(strings.size(), w) + 2;
	}

	int choice; /* the marked choice while the item is the form's focus */

	/* The marked choice, after deletions too. */
	int marked() {
		return choice >= 0 && choice < strings.size() ? choice : 0;
	}

	void paint(Form form, Graphics g, int x, int y, int w, boolean focused) {
		if (label != null)
			y = Screen.drawWrapped(g, label, x, y, w, Integer.MAX_VALUE);
		Font f = g.getFont();
		for (int i = 0; i < strings.size(); i++) {
			int rh = rowHeight(i, w);
			Image img = (Image)images.elementAt(i);
			if (focused && i == marked()) {
				g.setColor(0xd0e0ff);
				g.fillRect(x, y, w, rh);
			}
			g.setColor(0);
			g.drawRect(x + 2, y + 1, 6, 6);
			if (((Boolean)selected.elementAt(i)).booleanValue()) {
				if (type == MULTIPLE) {
					g.drawLine(x + 3, y + 4, x + 5, y + 7);
					g.drawLine(x + 5, y + 7, x + 8, y + 2);
				} else {
					g.fillRect(x + 4, y + 3, 3, 3);
				}
			}
			int tx = x + textLeft(i);
			if (img != null)
				g.drawImage(img, x + 14, y, Graphics.TOP | Graphics.LEFT);
			g.setFont(getFont(i));
			Screen.drawWrapped(g, (String)strings.elementAt(i), tx, y, x + w - tx, rh);
			y += rh;
		}
		g.setFont(f);
	}

	boolean key(Form form, int type, int keyCode, int game) {
		int n = strings.size();
		if (type != 1 && type != 3 || n == 0)
			return false;
		choice = marked();
		if (game == Canvas.UP && choice > 0) {
			choice--;
			return true;
		}
		if (game == Canvas.DOWN && choice < n - 1) {
			choice++;
			return true;
		}
		if (type == 1 && (game == Canvas.FIRE || keyCode == Keys.softLeft())) {
			if (this.type == MULTIPLE)
				setSelectedIndex(choice, !isSelected(choice));
			else
				setSelectedIndex(choice, true);
			notifyChanged();
			return true;
		}
		return super.key(form, type, keyCode, game);
	}
}
