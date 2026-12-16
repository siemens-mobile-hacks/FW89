/* SPDX-License-Identifier: MIT */
package javax.microedition.lcdui;

public interface Choice {
	int EXCLUSIVE = 1;
	int MULTIPLE = 2;
	int IMPLICIT = 3;
	int POPUP = 4;

	int append(String stringPart, Image imagePart);

	void delete(int elementNum);

	int size();

	String getString(int elementNum);

	Image getImage(int elementNum);

	int getSelectedIndex();

	int getSelectedFlags(boolean[] selectedArray);

	void setSelectedIndex(int elementNum, boolean selected);

	void setSelectedFlags(boolean[] selectedArray);

	boolean isSelected(int elementNum);

	void insert(int elementNum, String stringPart, Image imagePart);

	void set(int elementNum, String stringPart, Image imagePart);

	Font getFont(int elementNum);

	void setFont(int elementNum, Font font);

	void deleteAll();

	void setFitPolicy(int fitPolicy);

	int getFitPolicy();

	void setSelectCommand(Command command);
}
