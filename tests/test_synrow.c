/*
 * test_synrow.c -- the row walker of we_synrow.c, alone.
 *
 * Two parts.
 *
 *  1. A table: for a language rule, the state a row starts in and the text of
 *     the row, the class of every byte (T text, K keyword or operator, C
 *     constant, D directive, M comment) and the state the next row starts in.
 *     The rules are literals (the C and C++ rules the editor carries, and a
 *     few written here), so the rows do not move when syntax_def changes.
 *     Each expected value was derived from the rules the painter had before
 *     the walker existed; a row marked "new" is behaviour only the walker
 *     defines.
 *
 *  2. A fuzz: random rows made from each shipped language's own delimiters,
 *     read by the real syntax_def parser (WeSyntax.c, with the stubs of
 *     tests/stub_synrow_parser.c) from $XWPE_LIB or the current directory.
 *     Every row is copied into a heap block of exactly its length, so the
 *     sanitizer build reports any read past the row.  Stepping every byte
 *     must end in the state wpe_syn_row_end gives, and every class must be one
 *     of the five.
 *
 * Returns 0 when every row holds.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "linebuf.h"
#include "../we_synrow.h"
#include "../WeExpArr.h"

extern WpeSyntaxRule WpeCSyntaxRule, WpeCxxSyntaxRule;
extern int stub_syntax_errors;

static int failures = 0;
static int checks = 0;

/** The letter of a class, for a row's expected string. */
static char class_letter(WpeSynClass c)
{
 static const char letters[] = "TKCDM";

 if ((int)c < 0 || (int)c >= (int)(sizeof letters - 1))
  return '?';
 return letters[c];
}

/**
 * copy_exact - A heap copy of @len bytes with nothing after them.
 * The walk reads inside the row or the sanitizer says where it did not.
 */
static unsigned char *copy_exact(const char *text, int len)
{
 unsigned char *row = malloc(len ? (size_t)len : 1);

 if (!row)
  exit(EXIT_FAILURE);
 if (len)
  memcpy(row, text, (size_t)len);
 return row;
}

/**
 * walk_classes - Walk one row byte by byte.
 * @rule/@text/@len/@start: the row; @out: room for len+1 letters.
 * Return: the state the row hands on, as the walk's end gives it.
 */
static WpeSynState walk_classes(const WpeSyntaxRule *rule, const char *text,
                                int len, WpeSynState start, char *out)
{
 unsigned char *row = copy_exact(text, len);
 WpeSynWalk w;
 WpeSynState end;
 int i;

 wpe_syn_walk_begin(&w, rule, row, len, start);
 for (i = 0; i < len; i++)
  out[i] = class_letter(wpe_syn_walk_step(&w));
 out[len] = '\0';
 end = wpe_syn_walk_end(&w);
 if (end != wpe_syn_row_end(rule, row, len, start)) {
  printf("FAIL: walk end and wpe_syn_row_end differ on \"%s\"\n", text);
  failures++;
 }
 free(row);
 return end;
}

/** The rules written here, so the table does not follow syntax_def. */
static const unsigned char *basic_words[] = { (const unsigned char *)"PRINT", NULL };
static const unsigned char *long_ops[] = { (const unsigned char *)"<=", (const unsigned char *)"==", NULL };

/** BASIC: no case, REM is a comment word, an underscore continues a row (and
 *  quotes nothing). */
static WpeSyntaxRule rule_basic;
/** Operators of two characters, and a language with a comment column. */
static WpeSyntaxRule rule_longops;
/** A begin marker and no end marker (what IDL's and SuperMongo's entries were). */
static WpeSyntaxRule rule_noend;
/** Fortran: a continued row has a mark in column 6, C or * in column 1 is a comment. */
static WpeSyntaxRule rule_fortran;

static void init_rules(void)
{
 memset(&rule_basic, 0, sizeof rule_basic);
 rule_basic.reserved_word = (unsigned char **)basic_words;
 rule_basic.single_operator = (unsigned char *)"+-=";
 rule_basic.begin_comment = (unsigned char *)"";
 rule_basic.end_comment = (unsigned char *)"";
 rule_basic.line_comment = (unsigned char *)"REM";
 rule_basic.special_comment = (unsigned char *)"";
 rule_basic.string_constant = '"';
 rule_basic.continue_char = '_';
 rule_basic.insensitive = 1;
 rule_basic.continue_column = -1;
 rule_basic.comment_column = 1000;
 rule_basic.special_column = -1;

 memset(&rule_longops, 0, sizeof rule_longops);
 rule_longops.long_operator = (unsigned char **)long_ops;
 rule_longops.single_operator = (unsigned char *)"<=";
 rule_longops.begin_comment = (unsigned char *)"";
 rule_longops.end_comment = (unsigned char *)"";
 rule_longops.line_comment = (unsigned char *)"";
 rule_longops.special_comment = (unsigned char *)"";
 rule_longops.continue_column = -1;
 rule_longops.comment_column = 4;
 rule_longops.special_column = -1;

 memset(&rule_noend, 0, sizeof rule_noend);
 rule_noend.single_operator = (unsigned char *)"";
 rule_noend.begin_comment = (unsigned char *)"#";
 rule_noend.end_comment = (unsigned char *)"";
 rule_noend.line_comment = (unsigned char *)"";
 rule_noend.special_comment = (unsigned char *)"";
 rule_noend.string_constant = '"';
 rule_noend.continue_column = -1;
 rule_noend.comment_column = 1000;
 rule_noend.special_column = -1;

 memset(&rule_fortran, 0, sizeof rule_fortran);
 rule_fortran.single_operator = (unsigned char *)"=+";
 rule_fortran.begin_comment = (unsigned char *)"";
 rule_fortran.end_comment = (unsigned char *)"";
 rule_fortran.line_comment = (unsigned char *)"";
 rule_fortran.special_comment = (unsigned char *)"C*";
 rule_fortran.string_constant = '\'';
 rule_fortran.continue_column = 5;
 rule_fortran.comment_column = 1000;
 rule_fortran.special_column = 0;
}

/** Row states by the names the table uses. */
#define S0 0
#define S_STRING 1
#define S_CHAR 2
#define S_BLOCK 4
#define S_DIR 5
/** The "inside a directive" bit; only a walk's start honours it today. */
#define S_BLOCK_IN_DIR (4 | 0x100)

typedef struct {
 const char *name;
 const WpeSyntaxRule *rule;
 int start;
 const char *text;
 int len;               /* -1: strlen(text) */
 const char *classes;   /* NULL: only the end state is checked */
 int end;
} Row;

/* R1-R6 are the character-constant rows: a quote inside a character constant
 * must not open a string, so the comment opened after it is still seen.  The
 * rest pin the walk's other rules. */
static const Row rows[] = {
 /* R1 */ { "R1 quote in a char constant", &WpeCSyntaxRule, S0,
  "char q = '\"'; /* opened", -1, "KKKKTTTKTCCCKTMMMMMMMMM", S_BLOCK },
 /* R2 */ { "R2 char constant then a string", &WpeCSyntaxRule, S0,
  "char q = '\"'; char *s = \"a\"; /* opened", -1,
  "KKKKTTTKTCCCKTKKKKTKTTKTCCCKTMMMMMMMMM", S_BLOCK },
 /* R3 */ { "R3 escaped quote constant", &WpeCSyntaxRule, S0,
  "char a = '\\''; /* opened", -1, "KKKKTTTKTCCCCKTMMMMMMMMM", S_BLOCK },
 /* R4 */ { "R4 escaped backslash constant", &WpeCSyntaxRule, S0,
  "char b = '\\\\'; /* opened", -1, "KKKKTTTKTCCCCKTMMMMMMMMM", S_BLOCK },
 /* R5 */ { "R5 slash in a char constant", &WpeCSyntaxRule, S0,
  "int c = '/' * 2; /* opened", -1, "KKKTTTKTCCCTKTCKTMMMMMMMMM", S_BLOCK },
 /* R6 */ { "R6 apostrophe in a directive", &WpeCSyntaxRule, S0,
  "#error don't /* opened", -1, "DDDDDDDDDDDDDMMMMMMMMM", S_BLOCK },

 /* words, numbers, operators */
 { "keywords and numbers", &WpeCSyntaxRule, S0, "int x1 = 0x1F;", -1,
  "KKKTTTTKTCCCCK", S0 },
 { "a digit that ends a name is text", &WpeCSyntaxRule, S0, "a1 b2", -1,
  "TTTTT", S0 },
 { "line comment", &WpeCxxSyntaxRule, S0, "x = 1; // c", -1, "TTKTCKTMMMM", S0 },
 { "block comment in one row", &WpeCSyntaxRule, S0, "a /* b */ c", -1,
  "TTMMMMMMMTT", S0 },
 { "slash star slash is not closed", &WpeCSyntaxRule, S0, "/*/ x", -1,
  "MMMMM", S_BLOCK },
 { "empty row, code", &WpeCSyntaxRule, S0, "", -1, "", S0 },
 { "empty row, comment", &WpeCSyntaxRule, S_BLOCK, "", -1, "", S_BLOCK },

 /* what a row starts inside of */
 { "string from the row above", &WpeCSyntaxRule, S_STRING, "abc\" x", -1,
  "CCCCTT", S0 },
 { "char constant from the row above", &WpeCSyntaxRule, S_CHAR, "ab' x", -1,
  "CCCTT", S0 },
 { "comment from the row above closes", &WpeCSyntaxRule, S_BLOCK, "x */ y", -1,
  "MMMMTT", S0 },
 { "directive from the row above", &WpeCSyntaxRule, S_DIR, "a /* b", -1,
  "DDMMMM", S_BLOCK },
 { "directive, comment closes into code (as the painter did)",
  &WpeCSyntaxRule, S_DIR, "a /* b */ c", -1, "DDMMMMMMMDD", S0 },
 { "new: comment inside a directive closes into the directive",
  &WpeCSyntaxRule, S_BLOCK_IN_DIR, "x */ y", -1, "MMMMDD", S0 },
 { "a state nobody hands on is the start", &WpeCSyntaxRule, 3, "ab", -1,
  "TT", S0 },
 { "a damaged state is the start", &WpeCSyntaxRule, 0x7777, "ab", -1,
  "TT", S0 },

 /* what is handed on: block comments always, the rest by the continue rule */
 { "open comment is handed on", &WpeCSyntaxRule, S0, "a /* b", -1, "TTMMMM", S_BLOCK },
 { "string, no continue", &WpeCSyntaxRule, S0, "s = \"abc", -1, "TTKTCCCC", S0 },
 { "string, backslash continues", &WpeCSyntaxRule, S0, "s = \"abc \\", -1,
  "TTKTCCCCCC", S_STRING },
 { "string, escaped backslash does not", &WpeCSyntaxRule, S0, "s = \"abc \\\\", -1,
  "TTKTCCCCCCC", S0 },
 { "char constant, backslash continues", &WpeCSyntaxRule, S0, "c = 'a \\", -1,
  "TTKTCCCC", S_CHAR },
 { "directive, backslash continues", &WpeCSyntaxRule, S0, "#define X \\", -1,
  "DDDDDDDDDDD", S_DIR },
 { "directive, no continue", &WpeCSyntaxRule, S0, "#define X", -1,
  "DDDDDDDDD", S0 },
 { "line comment is never handed on", &WpeCxxSyntaxRule, S0, "// c \\", -1,
  "MMMMMM", S0 },
 { "underscore continues nothing when it quotes nothing", &rule_basic, S0,
  "x = \"abc _", -1, "TTKTCCCCCC", S0 },
 { "a continue column hands on an open string", &rule_fortran, S0,
  "      x = 'abc", -1, "TTTTTTTTKTCCCC", S_STRING },

 /* comment words, the case rule, operators */
 { "REM is a comment, any case", &rule_basic, S0, "rem hello", -1,
  "MMMMMMMMM", S0 },
 { "REM inside a name is not", &rule_basic, S0, "remark", -1, "TTTTTT", S0 },
 { "reserved word, any case", &rule_basic, S0, "print x", -1, "KKKKKTT", S0 },
 { "two-character operator", &rule_longops, S0, "a<=b", -1, "TKKT", S0 },
 { "comment column", &rule_longops, S0, "a<=bc", -1, "TKKTM", S0 },
 { "special column makes the row a comment", &rule_fortran, S0, "C note", -1,
  "MMMMMM", S0 },
 { "special column, any other byte is code", &rule_fortran, S0, "X C", -1,
  "TTT", S0 },

 /* R20: reads outside the row or the rule are bounded */
 { "R20 begin marker with no end marker", &rule_noend, S0, "a # b", -1,
  "TTMMM", S_BLOCK },
 { "R20 the same comment never closes", &rule_noend, S_BLOCK, "b # c", -1,
  "MMMMM", S_BLOCK },
 /* A NUL byte is also the byte a rule uses for "no string / no character
  constant", so it opens one, as it always did; the rows pin that nothing is
  read past the empty delimiters and the state handed on. */
 { "R20 empty delimiters and a NUL byte", &rule_longops, S0, "a\0b", 3,
  NULL, S0 },
 { "R20 NUL byte, empty comment delimiter", &rule_noend, S0, "\0x", 2,
  NULL, S0 },
 { "R20 delimiter longer than what is left", &WpeCSyntaxRule, S0, "a /", -1,
  "TTK", S0 },
 { "R20 end delimiter cut by the row's end", &WpeCSyntaxRule, S_BLOCK, "a *", -1,
  "MMM", S_BLOCK },
 { "R20 line comment cut by the row's end", &WpeCxxSyntaxRule, S0, "a /", -1,
  "TTK", S0 },
 { "R20 word at the row's end", &rule_basic, S0, "re", -1, "TT", S0 },
 { "R20 comment word at the row's end", &rule_basic, S0, "x rem", -1,
  "TTMMM", S0 }
};

/**
 * run_row - Check one table row.
 * @r: the row.
 */
static void run_row(const Row *r)
{
 int len = r->len < 0 ? (int)strlen(r->text) : r->len;
 char *out = malloc((size_t)len + 1);
 WpeSynState end;

 if (!out)
  exit(EXIT_FAILURE);
 end = walk_classes(r->rule, r->text, len, r->start, out);
 checks++;
 if (r->classes && strcmp(out, r->classes) != 0) {
  printf("FAIL: %s\n   classes %s\n  expected %s\n", r->name, out, r->classes);
  failures++;
 }
 if (end != r->end) {
  printf("FAIL: %s: handed on %d, expected %d\n", r->name, end, r->end);
  failures++;
 }
 free(out);
}

/**
 * check_continues - The rule for a row that follows a row that left a state.
 * @rule/@text/@len/@ends_line/@want: the row and the answer.
 */
static void check_continues(const char *name, const WpeSyntaxRule *rule,
                            const char *text, int ends_line, int want)
{
 int len = (int)strlen(text);
 unsigned char *row = copy_exact(text, len);
 int got = wpe_syn_row_continues(rule, row, len, ends_line);

 checks++;
 if (got != want) {
  printf("FAIL: %s: continues %d, expected %d\n", name, got, want);
  failures++;
 }
 free(row);
}

/** The rows of wpe_syn_row_continues. */
static void run_continues(void)
{
 check_continues("no column: always", &WpeCSyntaxRule, "", 1, 1);
 check_continues("mark in the column continues", &rule_fortran, "     &abc", 1, 1);
 check_continues("blank in the column starts afresh", &rule_fortran, "      abc", 1, 0);
 check_continues("shorter than the column continues", &rule_fortran, "abc", 1, 1);
 check_continues("the line break is a blank", &rule_fortran, "abcde", 1, 0);
 check_continues("a wrapped segment has no break", &rule_fortran, "abcde", 0, 1);
}

/** A small deterministic generator, so a failure repeats. */
static unsigned long seed_state = 12345UL;

static unsigned next_random(unsigned n)
{
 seed_state = seed_state * 1103515245UL + 12345UL;
 return (unsigned)((seed_state >> 16) & 0x7fffU) % n;
}

#define FUZZ_ALPHABET_MAX 256
#define FUZZ_ROW_MAX 48
#define FUZZ_ROWS_PER_START 300

/**
 * add_text - Put the bytes of a rule's string in the alphabet.
 * @a/@n: the alphabet and its size; @s: a rule string, may be NULL.
 */
static void add_text(unsigned char *a, int *n, const unsigned char *s)
{
 for (; s && *s && *n < FUZZ_ALPHABET_MAX; s++)
  a[(*n)++] = *s;
}

/**
 * add_byte - Put one byte in the alphabet unless it is the NUL a rule uses
 * for "none".
 */
static void add_byte(unsigned char *a, int *n, unsigned char c)
{
 if (c && *n < FUZZ_ALPHABET_MAX)
  a[(*n)++] = c;
}

/**
 * build_alphabet - The bytes a rule's rows are made from: its delimiters,
 * operators, quoting characters, the first letters of its words, and the
 * plain bytes that tell words from blanks.
 * @rule: a language; @a: room for FUZZ_ALPHABET_MAX bytes.
 * Return: how many bytes.
 */
static int build_alphabet(const WpeSyntaxRule *rule, unsigned char *a)
{
 static const unsigned char plain[] = "aZ_09 .\t\\\"'/*#";
 int n = 0;
 int i;

 add_text(a, &n, rule->begin_comment);
 add_text(a, &n, rule->end_comment);
 add_text(a, &n, rule->line_comment);
 add_text(a, &n, rule->special_comment);
 add_text(a, &n, rule->single_operator);
 add_byte(a, &n, rule->string_constant);
 add_byte(a, &n, rule->char_constant);
 add_byte(a, &n, rule->preproc_cmd);
 add_byte(a, &n, rule->quoting_char);
 add_byte(a, &n, rule->continue_char);
 add_text(a, &n, plain);
 for (i = 0; rule->reserved_word && rule->reserved_word[i] && i < 40; i++)
  if (i % 3 == 0)
   add_byte(a, &n, rule->reserved_word[i][0]);
 for (i = 0; rule->long_operator && rule->long_operator[i] && i < 10; i++)
  add_text(a, &n, rule->long_operator[i]);
 return n;
}

/**
 * fuzz_row - Walk one generated row every way the owner offers and compare.
 * @rule/@row/@len/@start: the row.
 */
static void fuzz_row(const WpeSyntaxRule *rule, const unsigned char *row_text,
                     int len, WpeSynState start)
{
 unsigned char *row = copy_exact((const char *)row_text, len);
 WpeSynWalk w;
 WpeSynState end;
 int i;

 wpe_syn_walk_begin(&w, rule, row, len, start);
 for (i = 0; i < len; i++) {
  WpeSynClass c = wpe_syn_walk_step(&w);

  if ((int)c < 0 || (int)c > (int)WPE_SYN_COMMENT) {
   printf("FAIL: fuzz: class %d out of range\n", (int)c);
   failures++;
  }
 }
 if (wpe_syn_walk_step(&w) != wpe_syn_walk_rest(&w)) {
  printf("FAIL: fuzz: the step after the last byte is not the rest class\n");
  failures++;
 }
 end = wpe_syn_walk_end(&w);
 checks++;
 if (end != wpe_syn_row_end(rule, row, len, start)) {
  printf("FAIL: fuzz: stepping every byte ended in %d, wpe_syn_row_end gives %d\n",
         end, wpe_syn_row_end(rule, row, len, start));
  failures++;
 }
 (void)wpe_syn_row_continues(rule, row, len, 1);
 (void)wpe_syn_row_continues(rule, row, len, 0);
 free(row);
}

/**
 * fuzz_rule - Random rows from one rule's alphabet, from every state a row
 * can start in.
 * @rule: a shipped language.
 */
static void fuzz_rule(const WpeSyntaxRule *rule)
{
 static const int starts[] = { S0, S_STRING, S_CHAR, S_BLOCK, S_DIR };
 unsigned char alphabet[FUZZ_ALPHABET_MAX];
 unsigned char row[FUZZ_ROW_MAX];
 int n = build_alphabet(rule, alphabet);
 unsigned s;
 int r, i, len;

 if (n == 0)
  return;
 for (s = 0; s < sizeof starts / sizeof starts[0]; s++)
  for (r = 0; r < FUZZ_ROWS_PER_START; r++) {
   len = (int)next_random(FUZZ_ROW_MAX + 1);
   for (i = 0; i < len; i++)
    row[i] = alphabet[next_random((unsigned)n)];
   fuzz_row(rule, row, len, starts[s]);
  }
}

/**
 * run_fuzz - Fuzz every language the shipped syntax_def holds.
 * Return: how many rules were fuzzed.
 */
static int run_fuzz(void)
{
 static ECNT cnt;
 int rules = 0;
 int i;

 WpeSyntaxReadFile(&cnt);
 if (!WpeSyntaxDef || stub_syntax_errors) {
  printf("FAIL: the shipped syntax_def did not load\n");
  failures++;
  return 0;
 }
 for (i = 0; i < WpeExpArrayGetSize(WpeSyntaxDef); i++) {
  fuzz_rule(WpeSyntaxDef[i]->syntax_rule);
  rules++;
 }
 fuzz_rule(&WpeCSyntaxRule);
 fuzz_rule(&WpeCxxSyntaxRule);
 return rules + 2;
}

int main(void)
{
 unsigned i;
 int rules;

 init_rules();
 for (i = 0; i < sizeof rows / sizeof rows[0]; i++)
  run_row(&rows[i]);
 run_continues();
 rules = run_fuzz();
 if (rules == 0 && failures == 0)
  failures++;
 printf("test_synrow: %d table and fuzz checks, %d rules fuzzed, %d failures\n",
        checks, rules, failures);
 return failures ? 1 : 0;
}
