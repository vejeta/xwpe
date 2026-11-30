/* test_rowfind_fold.c -- unit test for the case fold of Find
 * (we_rowfind_fold.h), the table that says which characters are one letter
 * when "Case sensitive" is off.
 *
 * What the user sees behind each group:
 *  - a letter whose capital takes more bytes than itself (the Kelvin sign,
 *    the German capital sharp s, the long s) is found from either case;
 *  - the dotted capital I and the dotless small i are found by i and I, in
 *    every locale;
 *  - Find gives the same hits on every system, because the fold is carried
 *    in the source: the line "fold: ..." printed below must read the same on
 *    Linux, macOS and the BSDs.
 *
 * The table is the only thing under test.  No locale is set and no case
 * function of the C library is called: a fold that came from the library would
 * differ between systems, which is the defect this table exists to remove.
 */
#include <stdint.h>
#include <stdio.h>
#include "linebuf.h"

#include "../we_rowfind.h"
#include "../we_rowfind_fold.h"

#define SCALAR_COUNT 0x110000
#define SURROGATE_FIRST 0xD800
#define SURROGATE_LAST 0xDFFF
#define ASCII_LIMIT 0x80
#define FNV64_OFFSET UINT64_C(0xCBF29CE484222325)
#define FNV64_PRIME UINT64_C(0x100000001B3)
#define BYTE_MASK 0xFF
#define BITS_PER_BYTE 8
#define VALUE_BYTES 4

#define LATIN_E_ACUTE 0xE9
#define LATIN_CAPITAL_E_ACUTE 0xC9
#define LATIN_SHARP_S 0xDF
#define CAPITAL_SHARP_S 0x1E9E
#define LONG_S 0x17F
#define KELVIN_SIGN 0x212A
#define ANGSTROM_SIGN 0x212B
#define LATIN_A_RING 0xE5
#define OHM_SIGN 0x2126
#define GREEK_SMALL_OMEGA 0x3C9
#define MICRO_SIGN 0xB5
#define GREEK_SMALL_MU 0x3BC
#define GREEK_FINAL_SIGMA 0x3C2
#define GREEK_SMALL_SIGMA 0x3C3
#define DOTTED_CAPITAL_I 0x130
#define DOTLESS_SMALL_I 0x131
#define CAPITAL_A_STROKE 0x23A
#define SMALL_A_STROKE_UP 0x2C65
#define CAPITAL_SWASH_TAIL_UP 0x2C7F
#define SMALL_SWASH_TAIL 0x240

static int fails;

/** Count a failed row and say which. */
static void chk_int(const char *what, long got, long want)
{
 if (got != want)
 {
  printf("FAIL: %s: got %ld want %ld\n", what, got, want);
  fails++;
 }
}

/** The bytes of the UTF-8 form of a scalar value. */
static int utf8_len(int cp)
{
 if (cp < 0x80)
  return 1;
 if (cp < 0x800)
  return 2;
 if (cp < 0x10000)
  return 3;
 return 4;
}

/** True when the fold takes another number of UTF-8 bytes than its source. */
static int fold_changes_length(int cp, int image)
{
 return utf8_len(cp) != utf8_len(image);
}

/** Add the four bytes of a value, little endian, to an FNV-1a digest. */
static uint64_t digest_add(uint64_t digest, uint32_t value)
{
 int i;

 for (i = 0; i < VALUE_BYTES; i++)
 {
  digest ^= (value >> (i * BITS_PER_BYTE)) & BYTE_MASK;
  digest *= FNV64_PRIME;
 }
 return digest;
}

/** True for the code points that are no scalar value. */
static int is_surrogate(int cp)
{
 return cp >= SURROGATE_FIRST && cp <= SURROGATE_LAST;
}

/**
 * walk_every_scalar - Count the folds and digest them by asking the lookup.
 * @count: receives the characters with another fold.
 * @changing: receives those whose fold changes the UTF-8 length.
 * @digest: receives the FNV-1a digest of the (character, fold) pairs.
 *
 * Asking the lookup for every scalar, and not reading the array, is what makes
 * this an independent check of the header's own numbers.
 */
static void walk_every_scalar(int *count, int *changing, uint64_t *digest)
{
 int cp;

 *count = 0;
 *changing = 0;
 *digest = FNV64_OFFSET;
 for (cp = 0; cp < SCALAR_COUNT; cp++)
 {
  int image;

  if (is_surrogate(cp))
   continue;
  image = wpe_rowfind_fold(cp);
  if (image == cp)
   continue;
  (*count)++;
  if (fold_changes_length(cp, image))
   (*changing)++;
  *digest = digest_add(*digest, (uint32_t)cp);
  *digest = digest_add(*digest, (uint32_t)image);
 }
}

/** The digest line: the same text on every system, or the table differs. */
static void row_digest_matches_header(void)
{
 int count, changing;
 uint64_t digest;

 walk_every_scalar(&count, &changing, &digest);
 printf("fold: Unicode %s, %d folds, %d change length, digest 0x%016llX\n",
        WPE_ROWFIND_FOLD_UNICODE_VERSION, count, changing,
        (unsigned long long)digest);
 chk_int("count of folds", count, WPE_ROWFIND_FOLD_COUNT);
 chk_int("count of length changing folds", changing,
         WPE_ROWFIND_FOLD_COUNT_LENGTH_CHANGING);
 if (digest != WPE_ROWFIND_FOLD_DIGEST)
 {
  printf("FAIL: digest 0x%016llX, header says 0x%016llX\n",
         (unsigned long long)digest,
         (unsigned long long)WPE_ROWFIND_FOLD_DIGEST);
  fails++;
 }
}

/** Find reads a folded character as itself, whatever character it is. */
static void row_fold_is_idempotent_for_every_scalar(void)
{
 int cp, bad = 0;

 for (cp = 0; cp < SCALAR_COUNT; cp++)
 {
  int image = wpe_rowfind_fold(cp);

  if (wpe_rowfind_fold(image) != image)
   bad++;
 }
 chk_int("scalars whose fold is not a fixed point", bad, 0);
}

/** Every image is a scalar value and none is a stand-in for a stray byte. */
static void row_images_are_characters(void)
{
 size_t i;
 int bad = 0;

 for (i = 0; i < WPE_ROWFIND_FOLD_TABLE_SIZE; i++)
 {
  int image = (int)wpe_rowfind_fold_table[i].image;
  int source = (int)wpe_rowfind_fold_table[i].cp;

  if (image >= SCALAR_COUNT || is_surrogate(image))
   bad++;
  if (image >= WPE_ROWFIND_STANDIN_BASE && image <= WPE_ROWFIND_STANDIN_BAD_GLYPH)
   bad++;
  if (source >= WPE_ROWFIND_STANDIN_BASE && source <= WPE_ROWFIND_STANDIN_BAD_GLYPH)
   bad++;
 }
 chk_int("images that are no character or are a stand-in", bad, 0);
}

/** The binary search needs the table in strict order and with no no-op row. */
static void row_table_is_sorted_and_has_no_noop(void)
{
 size_t i;
 int unsorted = 0, noop = 0, ascii = 0;

 for (i = 0; i < WPE_ROWFIND_FOLD_TABLE_SIZE; i++)
 {
  if (i > 0 && wpe_rowfind_fold_table[i].cp <= wpe_rowfind_fold_table[i - 1].cp)
   unsorted++;
  if (wpe_rowfind_fold_table[i].cp == wpe_rowfind_fold_table[i].image)
   noop++;
  if (wpe_rowfind_fold_table[i].cp < ASCII_LIMIT)
   ascii++;
 }
 chk_int("table rows out of order", unsorted, 0);
 chk_int("table rows that fold to themselves", noop, 0);
 chk_int("ASCII rows in the table (folded inline)", ascii, 0);
}

/** ASCII: A to Z fold to a to z in every locale, and only those. */
static void row_ascii_folds_by_its_own_rule(void)
{
 int cp, bad = 0, images_outside_a_to_z = 0;
 size_t i;

 for (cp = 0; cp < ASCII_LIMIT; cp++)
 {
  int want = cp;

  if (cp >= 'A' && cp <= 'Z')
   want = cp - 'A' + 'a';
  if (wpe_rowfind_fold(cp) != want)
   bad++;
 }
 chk_int("ASCII characters folded wrongly", bad, 0);
 for (i = 0; i < WPE_ROWFIND_FOLD_TABLE_SIZE; i++)
 {
  int image = (int)wpe_rowfind_fold_table[i].image;

  if (image < ASCII_LIMIT && !(image >= 'a' && image <= 'z'))
   images_outside_a_to_z++;
 }
 chk_int("ASCII images that are not a to z", images_outside_a_to_z, 0);
 chk_int("capital I", wpe_rowfind_fold('I'), 'i');
}

/** The folds a user meets: a letter and its capital take another length. */
static void row_length_changing_folds(void)
{
 chk_int("capital sharp s", wpe_rowfind_fold(CAPITAL_SHARP_S), LATIN_SHARP_S);
 chk_int("sharp s stays", wpe_rowfind_fold(LATIN_SHARP_S), LATIN_SHARP_S);
 chk_int("Kelvin sign", wpe_rowfind_fold(KELVIN_SIGN), 'k');
 chk_int("Angstrom sign", wpe_rowfind_fold(ANGSTROM_SIGN), LATIN_A_RING);
 chk_int("Ohm sign", wpe_rowfind_fold(OHM_SIGN), GREEK_SMALL_OMEGA);
 chk_int("A with stroke folds to the 3 byte small letter",
         wpe_rowfind_fold(CAPITAL_A_STROKE), SMALL_A_STROKE_UP);
 chk_int("the 3 byte small letter stays", wpe_rowfind_fold(SMALL_A_STROKE_UP),
         SMALL_A_STROKE_UP);
 chk_int("swash tail capital folds to the 2 byte small letter",
         wpe_rowfind_fold(CAPITAL_SWASH_TAIL_UP), SMALL_SWASH_TAIL);
 chk_int("the 2 byte small letter stays", wpe_rowfind_fold(SMALL_SWASH_TAIL),
         SMALL_SWASH_TAIL);
 chk_int("A with stroke changes length",
         fold_changes_length(CAPITAL_A_STROKE, SMALL_A_STROKE_UP), 1);
 chk_int("capital sharp s changes length",
         fold_changes_length(CAPITAL_SHARP_S, LATIN_SHARP_S), 1);
 chk_int("e acute and its capital keep their length",
         fold_changes_length(LATIN_CAPITAL_E_ACUTE, LATIN_E_ACUTE), 0);
}

/** The long s, the micro sign and the final sigma stay with their letters. */
static void row_letters_that_are_not_a_round_trip(void)
{
 chk_int("capital E acute", wpe_rowfind_fold(LATIN_CAPITAL_E_ACUTE), LATIN_E_ACUTE);
 chk_int("e acute stays", wpe_rowfind_fold(LATIN_E_ACUTE), LATIN_E_ACUTE);
 chk_int("long s", wpe_rowfind_fold(LONG_S), 's');
 chk_int("micro sign", wpe_rowfind_fold(MICRO_SIGN), GREEK_SMALL_MU);
 chk_int("final sigma", wpe_rowfind_fold(GREEK_FINAL_SIGMA), GREEK_SMALL_SIGMA);
}

/** The dotted capital I and the dotless i are i, in every locale. */
static void row_dotted_and_dotless_i_stay_with_i(void)
{
 chk_int("dotted capital I", wpe_rowfind_fold(DOTTED_CAPITAL_I), 'i');
 chk_int("dotless small i", wpe_rowfind_fold(DOTLESS_SMALL_I), 'i');
 chk_int("I", wpe_rowfind_fold('I'), 'i');
 chk_int("i", wpe_rowfind_fold('i'), 'i');
}

/** What is no character, or is a stand-in for a stray byte, is never folded. */
static void row_no_character_is_never_folded(void)
{
 int cp, bad = 0;

 for (cp = WPE_ROWFIND_STANDIN_BASE; cp <= WPE_ROWFIND_STANDIN_BAD_GLYPH; cp++)
  if (wpe_rowfind_fold(cp) != cp)
   bad++;
 chk_int("stand-ins that fold", bad, 0);
 chk_int("negative", wpe_rowfind_fold(-1), -1);
 chk_int("surrogate", wpe_rowfind_fold(SURROGATE_FIRST), SURROGATE_FIRST);
 chk_int("above the last scalar", wpe_rowfind_fold(SCALAR_COUNT),
         SCALAR_COUNT);
 chk_int("NUL", wpe_rowfind_fold(0), 0);
}

int main(void)
{
 row_digest_matches_header();
 row_fold_is_idempotent_for_every_scalar();
 row_images_are_characters();
 row_table_is_sorted_and_has_no_noop();
 row_ascii_folds_by_its_own_rule();
 row_length_changing_folds();
 row_letters_that_are_not_a_round_trip();
 row_dotted_and_dotless_i_stay_with_i();
 row_no_character_is_never_folded();
 if (fails != 0)
 {
  printf("test_rowfind_fold: %d failed\n", fails);
  return 1;
 }
 printf("test_rowfind_fold: all rows passed\n");
 return 0;
}
