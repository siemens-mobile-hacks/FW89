/* SPDX-License-Identifier: MIT */
package fw89.midp;

import javax.microedition.lcdui.Canvas;

/*
 * The key codes a MIDlet gets (doc/java.md, "Key codes"; D73). MIDP fixes the digits, * and #
 * only; the soft keys and the joystick have each maker's own negative codes, and a game
 * compares with the codes of the phone it was written for. A suite gets one set for its run:
 * the one its code compares with (Native.keyScan), else its vendor API's, else the Siemens
 * phones' own, which FW89 runs on. A FW89-Keys property (manifest or .jad: siemens, nokia,
 * motorola) overrides the choice.
 */
public final class Keys {
	public static final int SIEMENS = 0, NOKIA = 1, MOTOROLA = 2;
	private static final String[] NAMES = {"siemens", "nokia", "motorola"};
	public static final String NAME_SIEMENS = "siemens";

	/* The roles of the event (enum fw89_role in sdk/include/fw89/input.h). */
	public static final int ROLE_SOFT_LEFT = 1, ROLE_SOFT_RIGHT = 2, ROLE_CENTER = 3, ROLE_UP = 4,
	        ROLE_DOWN = 5, ROLE_LEFT = 6, ROLE_RIGHT = 7, ROLE_VOLUME_UP = 12, ROLE_VOLUME_DOWN = 13,
	        ROLE_SEND = 14;

	/* Per set: left soft, right soft, up, down, left, right, select (the joystick's centre), send,
	   volume up, volume down (0: the set has no code for it, the MIDlet does not get it). The
	   Siemens set is the stock S75's and EL71's (doc/java-siemens-keys.md). */
	private static final int[][] SETS = {
	        {-1, -4, -59, -60, -61, -62, -26, -11, -13, -14},
	        {-6, -7, -1, -2, -3, -4, -5, -10, 0, 0},
	        {-21, -22, -1, -6, -2, -5, -20, -10, 0, 0},
	};
	private static final int SOFT_L = 0, SOFT_R = 1, UP = 2, DOWN = 3, LEFT = 4, RIGHT = 5, SELECT = 6,
	        SEND = 7, VOL_UP = 8, VOL_DOWN = 9;
	/* The stock Siemens phones' names (getKeyName), in SETS' order. */
	private static final String[] SIEMENS_NAMES = {"Softkey 1", "Softkey 4", "NAVI-UP", "NAVI-DOWN",
	        "NAVI-LEFT", "NAVI-RIGHT", "NAVI-CENTER", "Start", "Vol. Up", "Vol. Down"};
	private static final String[] NAMES_OTHER = {"Left soft key", "Right soft key", "Up", "Down",
	        "Left", "Right", "Select", "Send", "Volume up", "Volume down"};

	/* The game action of each digit key, and the digit of each game action's other key. */
	private static final int[] DIGIT_GAMES = {0, Canvas.GAME_A, Canvas.UP, Canvas.GAME_B,
	        Canvas.LEFT, Canvas.FIRE, Canvas.RIGHT, Canvas.GAME_C, Canvas.DOWN, Canvas.GAME_D};

	private static int set = SIEMENS;
	private static int[] codes = SETS[SIEMENS];

	private Keys() {
	}

	public static int set() {
		return set;
	}

	public static String setName() {
		return NAMES[set];
	}

	public static void use(int s) {
		set = s;
		codes = SETS[s];
	}

	/*
	 * Suites that get the Siemens set whatever their classes show (D73): Bombus and its mods
	 * (vendor "Evgs...") compare with Nokia's codes too, but take their Siemens key profile once
	 * com.siemens.OSVersion has a value, where -4 is the right soft key, not RIGHT (D68).
	 */
	public static boolean knownSiemens(String midletClass, String vendor) {
		return vendor != null && vendor.trim().startsWith("Evgs") &&
		        ("midlet.Bombus".equals(midletClass) || "midlet.BombusMod".equals(midletClass));
	}

	/* The set for a suite: its FW89-Keys property, else what its classes show (keyScan's bits). */
	public static int choose(int scan, String property) {
		if (property != null) {
			for (int i = 0; i < NAMES.length; i++)
				if (NAMES[i].equalsIgnoreCase(property.trim()))
					return i;
		}
		if (scan < 0)
			return SIEMENS;
		int keys = scan & 7;
		if ((keys & 1) != 0)
			return SIEMENS; /* also when it knows the others' (it handles them all) */
		/*
		 * A suite of the Siemens API and no other maker's was written for Siemens phones, which
		 * gave it the Siemens codes; its -6/-7 or -20..-22 are something else (D73).
		 */
		if ((scan & 0xF0) == 0x10)
			return SIEMENS;
		if ((keys & 2) != 0)
			return NOKIA;
		if ((keys & 4) != 0)
			return MOTOROLA;
		if ((scan & 0x10) != 0)
			return SIEMENS;
		if ((scan & (0x20 | 0x80)) != 0)
			return NOKIA;
		if ((scan & 0x40) != 0)
			return MOTOROLA;
		return SIEMENS;
	}

	public static int softLeft() {
		return codes[SOFT_L];
	}

	public static int softRight() {
		return codes[SOFT_R];
	}

	public static boolean isSoft(int keyCode) {
		return keyCode == codes[SOFT_L] || keyCode == codes[SOFT_R];
	}

	/* The key code of an event of javad: a digit (100 *, 101 #, -1 none) or a role. */
	public static int code(int digit, int role) {
		if (digit >= 0 && digit <= 9)
			return Canvas.KEY_NUM0 + digit;
		if (digit == 100)
			return Canvas.KEY_STAR;
		if (digit == 101)
			return Canvas.KEY_POUND;
		switch (role) {
			case ROLE_SOFT_LEFT:
				return codes[SOFT_L];
			case ROLE_SOFT_RIGHT:
				return codes[SOFT_R];
			case ROLE_CENTER:
				return codes[SELECT];
			case ROLE_UP:
				return codes[UP];
			case ROLE_DOWN:
				return codes[DOWN];
			case ROLE_LEFT:
				return codes[LEFT];
			case ROLE_RIGHT:
				return codes[RIGHT];
			case ROLE_SEND:
				return codes[SEND];
			case ROLE_VOLUME_UP:
				return codes[VOL_UP];
			case ROLE_VOLUME_DOWN:
				return codes[VOL_DOWN];
			default:
				return 0;
		}
	}

	/* MIDP's getGameAction: the joystick and the digits 1-9. The stock Siemens phones also
	   give FIRE for their soft keys. */
	public static int gameAction(int keyCode) {
		if (keyCode >= Canvas.KEY_NUM0 && keyCode <= Canvas.KEY_NUM9)
			return DIGIT_GAMES[keyCode - Canvas.KEY_NUM0];
		if (keyCode >= 0)
			return 0;
		if (keyCode == codes[UP])
			return Canvas.UP;
		if (keyCode == codes[DOWN])
			return Canvas.DOWN;
		if (keyCode == codes[LEFT])
			return Canvas.LEFT;
		if (keyCode == codes[RIGHT])
			return Canvas.RIGHT;
		if (keyCode == codes[SELECT] || set == SIEMENS && isSoft(keyCode))
			return Canvas.FIRE;
		return 0;
	}

	/* MIDP's getKeyCode: the joystick's code for its actions, a digit for A to D. */
	public static int keyCode(int gameAction) {
		switch (gameAction) {
			case Canvas.UP:
				return codes[UP];
			case Canvas.DOWN:
				return codes[DOWN];
			case Canvas.LEFT:
				return codes[LEFT];
			case Canvas.RIGHT:
				return codes[RIGHT];
			case Canvas.FIRE:
				return codes[SELECT];
			case Canvas.GAME_A:
				return Canvas.KEY_NUM1;
			case Canvas.GAME_B:
				return Canvas.KEY_NUM3;
			case Canvas.GAME_C:
				return Canvas.KEY_NUM7;
			case Canvas.GAME_D:
				return Canvas.KEY_NUM9;
			default:
				throw new IllegalArgumentException();
		}
	}

	public static String name(int keyCode) {
		if (keyCode >= Canvas.KEY_NUM0 && keyCode <= Canvas.KEY_NUM9)
			return String.valueOf((char)keyCode);
		if (keyCode == Canvas.KEY_STAR)
			return "*";
		if (keyCode == Canvas.KEY_POUND)
			return "#";
		String[] names = set == SIEMENS ? SIEMENS_NAMES : NAMES_OTHER;
		for (int i = 0; i < codes.length; i++)
			if (codes[i] != 0 && keyCode == codes[i])
				return names[i];
		/* MIDP would throw IllegalArgumentException; games print the name of any key. */
		return String.valueOf(keyCode);
	}
}
