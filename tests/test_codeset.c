/* test_codeset.c -- unit test for the letters of an 8-bit codeset
 * (we_codeset.c).
 *
 * Runs in the C locale and asks by codeset name, in the spellings glibc and
 * macOS give, so it says the same on every system whatever locales are there
 * and whatever a wchar_t is.  A build without iconv has no answer to test.
 */
#include <stdio.h>
#include "linebuf.h"

#include "../we_codeset.h"

#define HIGH_FIRST   0x80
#define HIGH_BYTES   128
#define NO_LETTER    0xFFFD
#define UNTOUCHED    (-7)
#define SKIPPED      77

static int fails;

static void chk(const char *what, long got, long want)
{
	if (got != want) {
		printf("FAIL: %s: got %ld want %ld\n", what, got, want);
		fails++;
	}
}

/* One byte of one set, and the letter it is. */
static const struct {
	const char *codeset;
	int byte;
	int letter;
} known[] = {
	{ "ISO-8859-1", 0xE9, 0x00E9 },
	{ "ISO-8859-15", 0xA4, 0x20AC },     /* the euro sign, not U+00A4 */
	{ "ISO8859-15", 0xA4, 0x20AC },
	{ "KOI8-R", 0xD6, 0x0436 },          /* Cyrillic zhe, not U+00D6 */
	{ "ISO-8859-5", 0xD6, 0x0436 },
	{ "ISO8859-5", 0xD6, 0x0436 },
};

static void each_byte_is_the_letter_of_its_set(void)
{
	int letters[HIGH_BYTES];
	size_t i;

	for (i = 0; i < sizeof known / sizeof known[0]; i++) {
		chk(known[i].codeset, wpe_codeset_letters(known[i].codeset, HIGH_FIRST,
		    letters, HIGH_BYTES, NO_LETTER), 1);
		chk(known[i].codeset, letters[known[i].byte - HIGH_FIRST], known[i].letter);
	}
}

/* ISO-8859-7 has no letter at AE and FF. */
static void a_byte_without_a_letter_gets_the_callers_mark(void)
{
	int letters[HIGH_BYTES];

	chk("ISO-8859-7", wpe_codeset_letters("ISO-8859-7", HIGH_FIRST, letters,
	    HIGH_BYTES, NO_LETTER), 1);
	chk("ISO-8859-7 ff", letters[0xFF - HIGH_FIRST], NO_LETTER);
	chk("ISO-8859-7 e1 behind it", letters[0xE1 - HIGH_FIRST], 0x03B1);
}

static void an_unknown_set_leaves_the_table_alone(void)
{
	int letters[1] = { UNTOUCHED };

	chk("no such set", wpe_codeset_letters("NO-SUCH-SET", HIGH_FIRST, letters, 1,
	    NO_LETTER), 0);
	chk("no name", wpe_codeset_letters("", HIGH_FIRST, letters, 1, NO_LETTER), 0);
	chk("NULL name", wpe_codeset_letters(NULL, HIGH_FIRST, letters, 1, NO_LETTER), 0);
	chk("table untouched", letters[0], UNTOUCHED);
}

int main(void)
{
#ifndef HAVE_ICONV
	printf("SKIP: this build has no iconv\n");
	return SKIPPED;
#endif
	each_byte_is_the_letter_of_its_set();
	a_byte_without_a_letter_gets_the_callers_mark();
	an_unknown_set_leaves_the_table_alone();
	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("codeset: all passed\n");
	return 0;
}
