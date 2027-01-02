/* SPDX-License-Identifier: MIT */
#include <stddef.h>
#include <string.h>

#include "ui/qwerty.h"

/* doc/hw/sgold-sk65.md facts 11-13: the stock's tables by the name of the key. */
static const char keys[] = "qwertyuiopasdfghjklzxcvbnm,.?-";

static const char *const latin[] = {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "a", "s", "d",
        "f", "g", "h", "j", "k", "l", "z", "x", "c", "v", "b", "n", "m", ",", ".", "?", "-"};
/* ? and - differ: the Russian keycaps have one key more for letters. */
static const char *const russian_ru[] = {"й", "ц", "у", "к", "е", "н", "г", "ш", "з", "х", "ф", "ы",
        "в", "а", "п", "р", "о", "л", "д", "я", "ч", "с", "м", "и", "т", "ь", "ю", ".", "б", "ж"};
/* FW89's own: no stock types Russian on the Latin keycaps. */
static const char *const russian_latin[] = {"й", "ц", "у", "к", "е", "н", "г", "ш", "з", "х", "ф",
        "ы", "в", "а", "п", "р", "о", "л", "д", "я", "ч", "с", "м", "и", "т", "ь", "б", "ю", "ж", NULL};
static const char *const symbols_latin[] = {"@", "$", "€", "£", "&", "#", "%", "/", "*", "=", "^", "§",
        "~", "<", ">", "(", ")", "-", "+", "\"", "'", "¡", "¿", "_", ";", ":", ",", ".", "!", NULL};
/* The same places under the other keycaps; , . ! ? are FW89's, for the marks the letters took. */
static const char *const symbols_ru[] = {"@", "$", "€", "£", "&", "#", "%", "/", "*", "=", "^", "§",
        "~", "<", ">", "(", ")", "-", "+", NULL, "\"", "'", "¡", "¿", "_", ";", ",", "!", ":", "?"};

#define COUNT (sizeof(latin) / sizeof(latin[0]))
_Static_assert(sizeof(keys) - 1 == COUNT && sizeof(russian_ru) == sizeof(latin) &&
                       sizeof(russian_latin) == sizeof(latin) && sizeof(symbols_latin) == sizeof(latin) &&
                       sizeof(symbols_ru) == sizeof(latin),
        "one entry per key");

const char *qw_text(int key, bool russian, bool keycaps_ru, bool symbol) {
	const char *at = key > 0 && key < 128 ? strchr(keys, key) : NULL;
	if (!at)
		return NULL;
	const char *const *table = symbol    ? keycaps_ru ? symbols_ru : symbols_latin
	                           : russian ? keycaps_ru ? russian_ru : russian_latin
	                                     : latin;
	return table[at - keys];
}

const char *qw_held(uint32_t c) {
	static const struct {
		uint16_t c;
		const char *held;
	} pairs[] = {{0x435, "ё"}, {0x448, "щ"}, {0x445, "ъ"}, {0x436, "э"}, {0x44C, "ъ"}, {'!', "?"}};
	for (unsigned i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++)
		if (pairs[i].c == c)
			return pairs[i].held;
	return NULL;
}
