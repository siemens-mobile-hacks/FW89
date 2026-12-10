/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public class List extends Screen implements Choice {
	public static final Command SELECT_COMMAND = null;
	public List(String title, int listType) {}
	public List(String title, int listType, String[] stringElements, Image[] imageElements) {}
	public int append(String stringPart, Image imagePart) { return 0; }
	public void insert(int elementNum, String stringPart, Image imagePart) {}
	public void delete(int elementNum) {}
	public void deleteAll() {}
	public void set(int elementNum, String stringPart, Image imagePart) {}
	public String getString(int elementNum) { return null; }
	public Image getImage(int elementNum) { return null; }
	public int getSelectedIndex() { return -1; }
	public void setSelectedIndex(int elementNum, boolean selected) {}
	public int getSelectedFlags(boolean[] selectedArray) { return 0; }
	public void setSelectedFlags(boolean[] selectedArray) {}
	public boolean isSelected(int elementNum) { return false; }
	public void setSelectCommand(Command command) {}
	public void removeCommand(Command cmd) {}
	public int size() { return 0; }
}
