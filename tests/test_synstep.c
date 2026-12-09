/*
 * test_synstep.c -- the class each character of a source row gets
 * (we_synstep.c, e_syntax_step).
 *
 * One fixture per tricky case.  A row is shown as a string with one letter
 * per column and one more for the end of the row: T text, R reserved word,
 * O operator, N number, S string, C character constant, M comment, P
 * preprocessor line.  The mode a row ends in is carried into the next row,
 * as the editor does for the rows of a window.
 *
 * Returns 0 when every case gives the letters expected, 1 otherwise.
 */

#include <stdio.h>
#include <string.h>
#include "linebuf.h"

#include "we_synstep.h"

/** The letter of a class, in the order of enum WpeSynClass. */
static char letter(WpeSynClass cls)
{
 static const char L[] = "TRONSCMP";

 return L[(int) cls];
}

static unsigned char *C_RESERVED[] = {
 (unsigned char *) "if", (unsigned char *) "int", (unsigned char *) "return", NULL
};
static unsigned char *C_LONG_OPS[] = {
 (unsigned char *) "->", (unsigned char *) "<<", NULL
};

static WpeSyntaxRule c_rule(void)
{
 WpeSyntaxRule r;

 memset(&r, 0, sizeof r);
 r.reserved_word = C_RESERVED;
 r.long_operator = C_LONG_OPS;
 r.single_operator = (unsigned char *) "+-*/=<>;(){}";
 r.begin_comment = (unsigned char *) "/*";
 r.end_comment = (unsigned char *) "*/";
 r.line_comment = (unsigned char *) "//";
 r.string_constant = '"';
 r.char_constant = '\'';
 r.preproc_cmd = '#';
 r.quoting_char = '\\';
 r.continue_char = '\\';
 r.continue_column = -1;
 r.comment_column = 1000;
 r.special_column = -1;
 r.special_comment = (unsigned char *) "";
 return r;
}

/** Scan @row (of @len bytes, followed in memory by whatever @row holds) from
    column 0 to @len, entering with @mode; the letters go in @out (len + 1 of
    them and a NUL) and the mode the row ends in is the result. */
static int scan(const WpeSyntaxRule *rule, const char *row, int len, int mode,
                char *out)
{
 WpeSynState st;
 int n;
 int n_nd = (int) strlen((const char *) rule->end_comment) - 1;

 e_syntax_state_start(&st, mode);
 for (n = 0; n <= len; n++)
  out[n] = letter(e_syntax_step(rule, (const unsigned char *) row, len, n,
                                n_nd, &st));
 out[len + 1] = '\0';
 return st.mcsw;
}

static int failures;

static void expect(const char *what, const char *got, const char *want)
{
 if (strcmp(got, want) != 0)
 {
  fprintf(stderr, "FAIL: %s: got %s, want %s\n", what, got, want);
  failures++;
 }
}

static void expect_row(const char *what, const WpeSyntaxRule *rule,
                       const char *row, const char *want)
{
 char out[128];

 scan(rule, row, (int) strlen(row), 0, out);
 expect(what, out, want);
}

static void test_plain_code(const WpeSyntaxRule *r)
{
 expect_row("reserved word, name, number, operator", r, "int x = 42;",
            "RRRTTTOTNNOT");
 expect_row("reserved word inside a name is text", r, "print iffy",
            "TTTTTTTTTTT");
 expect_row("number glued to a name is text", r, "a3 3.14x",
            "TTTNNNNNT");
 expect_row("long operator then single operator", r, "p->q", "TOOTT");
}

/* A mark of two characters whose second character is not there. */
static void test_mark_at_row_end(const WpeSyntaxRule *r)
{
 char out[128];
 const char buf[] = "x/*";

 expect_row("a lone slash at the end is an operator", r, "a /", "TTOT");
 expect_row("a begin mark at the end opens a comment", r, "x /*", "TTMMM");
 /* The row is 2 bytes long inside a longer buffer: the byte after it is not
    the row's, so the slash cannot open a comment. */
 scan(r, buf, 2, 0, out);
 expect("the scan stops at the row's length", out, "TOT");
}

/* The preprocessor character counts anywhere on the row. */
static void test_preproc_mid_row(const WpeSyntaxRule *r)
{
 expect_row("preprocessor character in the middle of a row", r,
            "x = 1; #define", "TTOTNOTPPPPPPPP");
 expect_row("a comment inside a preprocessor line returns to it", r,
            "#if /* x */ y", "PPPPMMMMMMMPPP");
}

static void test_strings(const WpeSyntaxRule *r)
{
 expect_row("an escaped quote does not close the string", r,
            "\"a\\\"b\" c", "SSSSSSTTT");
 expect_row("a character constant", r, "'a' b", "CCCTTT");
 expect_row("a string still open at the end of the row", r, "\"ab",
            "SSSS");
}

static void test_comments_across_rows(const WpeSyntaxRule *r)
{
 char out[128];
 int mode;

 mode = scan(r, "/* a", 4, 0, out);
 expect("block comment opens", out, "MMMMM");
 mode = scan(r, "b */ c", 6, mode, out);
 expect("block comment closes on the next row", out, "MMMMTTT");
 (void) mode;
 /* The end mark may not overlap the begin mark. */
 expect_row("slash star slash stays a comment", r, "/*/", "MMMM");
 expect_row("line comment", r, "x // y", "TTMMMMM");
 mode = scan(r, "\"ab", 3, 0, out);
 scan(r, "cd\" x", 5, mode, out);
 expect("a string carried to the next row", out, "SSSTTT");
}

static void test_insensitive_and_columns(const WpeSyntaxRule *base)
{
 static unsigned char *words[] = {
  (unsigned char *) "BEGIN", (unsigned char *) "END", NULL
 };
 WpeSyntaxRule r = *base;

 r.reserved_word = words;
 r.insensitive = 1;
 r.long_operator = NULL;
 expect_row("reserved word in any case", &r, "Begin x", "RRRRRTTT");
 expect_row("reserved word followed by an underscore is a name", &r,
            "end_x", "TTTTTT");

 r = *base;
 r.special_column = 0;
 r.special_comment = (unsigned char *) "C*";
 expect_row("special column starts a comment", &r, "C x", "MMMM");
 expect_row("another character in the special column does not", &r, "x c",
            "TTTT");

 r = *base;
 r.comment_column = 3;
 expect_row("comment column", &r, "ab cd", "TTTMMM");
}

int main(void)
{
 WpeSyntaxRule rule = c_rule();

 test_plain_code(&rule);
 test_mark_at_row_end(&rule);
 test_preproc_mid_row(&rule);
 test_strings(&rule);
 test_comments_across_rows(&rule);
 test_insensitive_and_columns(&rule);
 if (failures)
 {
  fprintf(stderr, "%d case(s) failed\n", failures);
  return 1;
 }
 printf("PASS: test_synstep\n");
 return 0;
}
