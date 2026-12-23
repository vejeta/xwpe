/* test_shown.c -- unit test for the cell rule of the shown form (we_shown.h).
 *
 * What the user sees behind each group:
 *  - a character that reorders the text around it (a right-to-left
 *    override, an isolate, a direction mark, the byte order mark) is drawn as
 *    the replacement character, never as itself;
 *  - every other character, a frame code and a blank, stays what it is, and
 *    so does a cell handle past the last code point;
 *  - the characters that must keep their look (the zero-width joiner and
 *    non-joiner, a combining accent) are not in the set.
 * Always runs; run it under ASan+UBSan too.
 */
#include <stdio.h>

#include "linebuf.h"
#include "../we_shown.h"

#define CODE_NEXT_LINE 0
#define CODE_ZWNJ 0x200c
#define CODE_ZWJ 0x200d
#define CODE_ACUTE 0x0301
#define CODE_LETTER 'a'
#define CODE_CJK 0x65e5

static int fails;

static void chk_int(const char *what, long got, long want)
{
 if (got != want) {
  printf("FAIL: %s: got %ld want %ld\n", what, got, want);
  fails++;
 }
}

/** Every bidirectional control and the byte order mark has the stand-in. */
static void test_format_chars_become_the_stand_in(void)
{
 static const int controls[] = {
  0x202a, 0x202b, 0x202c, 0x202d, 0x202e, 0x2066, 0x2067, 0x2068, 0x2069,
  0x200e, 0x200f, 0x061c, 0xfeff
 };
 size_t i;

 for (i = 0; i < sizeof controls / sizeof controls[0]; i++)
  chk_int("a control is the stand-in", wpe_shown_cell_char(controls[i]),
          WPE_SHOWN_CELL_STAND_IN);
}

/** What is not in the set is drawn as it is. */
static void test_other_characters_stay(void)
{
 static const int kept[] = {
  CODE_NEXT_LINE, CODE_LETTER, ' ', CODE_ZWNJ, CODE_ZWJ, CODE_ACUTE,
  CODE_CJK, 0x2029, 0x202f, 0x2065, 0x206a
 };
 size_t i;

 for (i = 0; i < sizeof kept / sizeof kept[0]; i++)
  chk_int("a plain character stays", wpe_shown_cell_char(kept[i]), kept[i]);
 chk_int("a frame code stays", wpe_shown_cell_char(-1), -1);
}

/* A cell may hold a value past the last code point: a handle that names a
   letter with its marks.  The first such value and a far one. */
#define CELL_HANDLE_FIRST 0x110000
#define CELL_HANDLE_FAR   0x7fffff00
#define CODE_RLO          0x202e

/** A value past Unicode is a cell's handle, not a character: kept as it is,
    so a letter drawn with its marks is never turned into the stand-in. */
static void test_a_cell_handle_stays(void)
{
 chk_int("the first handle stays", wpe_shown_cell_char(CELL_HANDLE_FIRST),
         CELL_HANDLE_FIRST);
 chk_int("a handle whose low bits name a control stays",
         wpe_shown_cell_char(CELL_HANDLE_FIRST + CODE_RLO),
         CELL_HANDLE_FIRST + CODE_RLO);
 chk_int("a far handle stays", wpe_shown_cell_char(CELL_HANDLE_FAR),
         CELL_HANDLE_FAR);
}

/** The stand-in is not itself replaced, and takes one column (one cell). */
static void test_the_stand_in_is_one_column(void)
{
 int cols;
 int cp;

 chk_int("the stand-in is not in the set",
         wpe_shown_is_format_char(WPE_SHOWN_CELL_STAND_IN), 0);
 chk_int("the stand-in's bytes", e_utf8_glyph_at(
          (const unsigned char *)"\xef\xbf\xbd", 3, &cp, &cols), 3);
 chk_int("the stand-in's character", cp, WPE_SHOWN_CELL_STAND_IN);
 chk_int("the stand-in's columns", cols, 1);
}

#define PRINTED_MAX 128

/** A name with a title sequence and a colour sequence reaches a terminal as
 * text: no ESC byte and no BEL, and the sequence is spelled ^[ and ^G. */
static void test_a_printed_name_holds_no_control_byte(void)
{
 static const char name[] = "a \033]0;OWNED\007\033[31m b.c\tz";
 char got[PRINTED_MAX];
 FILE *out = tmpfile();
 size_t n;

 if (out == NULL) {
  puts("FAIL: no scratch file");
  fails++;
  return;
 }
 wpe_print_shown_units(out, name);
 fflush(out);
 rewind(out);
 n = fread(got, 1, sizeof got - 1, out);
 got[n] = '\0';
 fclose(out);
 chk_int("no ESC byte is printed", strchr(got, '\033') != NULL, 0);
 chk_int("no BEL byte is printed", strchr(got, '\007') != NULL, 0);
 chk_int("no tab is printed", strchr(got, '\t') != NULL, 0);
 chk_int("the escape is spelled", strstr(got, "^[]0;OWNED^G^[[31m b.c z") != NULL, 1);
}

int main(void)
{
 test_a_printed_name_holds_no_control_byte();
 test_format_chars_become_the_stand_in();
 test_other_characters_stay();
 test_a_cell_handle_stays();
 test_the_stand_in_is_one_column();
 if (fails)
  return 1;
 puts("test_shown: ok");
 return 0;
}
