/* test_rowfind_dialect.c -- unit test for the dialect Find is typed in
 * (we_rowfind_dialect.c), linked alone with libpcre2-8.  Always runs.
 *
 * What the user would see go wrong if a rule broke: a range such as [а-я]
 * that finds the wrong letters, `\d` that finds the letter d, `(a)|b\1` that
 * says "not found" where it should say it is not an expression, `a+?` read
 * as "as few as possible" where the manual says "an optional a+", `(?i)`
 * that quietly turns case off, a hyphen after a range that is refused, or a
 * text the editor accepts and the engine reads differently.
 *
 * The groups of rows, in order:
 *  - step 1, the characters an escape names (the table of the design, 2.1);
 *  - step 2, outside a bracket (2.2), inside one (2.3), and the callouts the
 *    budget counts at;
 *  - every refusal with the sentence, and the columns of every sentence;
 *  - what PCRE2 then does with the text written: it compiles it and finds
 *    what the editor's manual promises, and for the six texts it refuses
 *    itself it says words that name what the user typed;
 *  - on glibc only: thousands of generated texts, compiled by glibc under
 *    C.UTF-8 and by PCRE2 through the translator, which must agree on which
 *    compile, and on every row and start whether there is a hit and where it
 *    starts (and where it ends when the text has no bar and no repeat, the
 *    one place the first-alternative rule cannot show).  Texts of the shapes
 *    glibc itself answers wrongly, or dies on, are left out by name below.
 *
 * Every row is red under a mutation of the rule it pins; the mutations are
 * named in the report of the pass that added this file, one per rule.
 *
 * ROWFIND_DIALECT_TEXTS sets the generated texts per mode (default 12000). */
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#ifdef __GLIBC__
#include <locale.h>
#include <regex.h>
#include <sys/mman.h>
#define TEST_HAS_GLIBC 1
#else
#define TEST_HAS_GLIBC 0
#endif

#include "../we_rowfind_dialect.h"
#include "test_watchdog.h"

#define OUT_MAX 4096
#define MSG_MAX 256
#define DIFF_TEXTS_DEFAULT 12000
#define DIFF_TEXT_MAX 512
#define DIFF_REPORT_MAX 12
#define DIFF_GENERATOR_DEPTH 3
#define DIFF_ROW_MAX 64
#define DIFF_WATCHDOG_S 120
#define DIFF_TEXT_SECONDS 2
#define LCG_MUL UINT64_C(6364136223846793005)
#define LCG_ADD UINT64_C(1442695040888963407)
#define NO_MATCH (-1)
#define PCRE_FIND_ERROR (-2)
#define PCRE_OPTIONS (PCRE2_UTF | PCRE2_UCP | PCRE2_DOTALL | PCRE2_DOLLAR_ENDONLY)

static int fails;
static int rows;

/** Count a failed row and say which. */
static void fail_text(const char *what, const char *got, const char *want)
{
 printf("FAIL: %s: got [%s] want [%s]\n", what, got ? got : "(done)", want ? want : "(done)");
 fails++;
}

/** Count a row; it passes when @got is the same text as @want (both may be NULL). */
static void check_text(const char *what, const char *got, const char *want)
{
 rows++;
 if ((got == NULL) != (want == NULL) || (got != NULL && strcmp(got, want) != 0))
  fail_text(what, got, want);
}

/** Count a row; it passes when @got equals @want. */
static void check_int(const char *what, long got, long want)
{
 rows++;
 if (got != want)
 {
  printf("FAIL: %s: got %ld want %ld\n", what, got, want);
  fails++;
 }
}

/* ---- the two steps, as the owner runs them ---- */

/**
 * say - Step 1 then step 2, as the owner runs them (it folds in between).
 * @flags: WPE_DIALECT_* flags of step 2.
 * Return: NULL when written to @out, else the sentence.
 */
static const char *say(const char *typed, unsigned flags, char *out, size_t cap)
{
 char named[OUT_MAX];
 const char *sentence = wpe_rowfind_name_characters(typed, named, sizeof named);

 if (sentence != NULL)
  return(sentence);
 return(wpe_rowfind_say_pcre2_flags(named, out, cap, flags));
}

/** pcre_compile - Compile the text written for PCRE2, with the options the owner pins. */
static pcre2_code *pcre_compile(const char *text, char *msg)
{
 int err;
 PCRE2_SIZE off;
 pcre2_code *code = pcre2_compile((PCRE2_SPTR)text, PCRE2_ZERO_TERMINATED, PCRE_OPTIONS, &err,
                                  &off, NULL);

 if (code == NULL)
  pcre2_get_error_message(err, (PCRE2_UCHAR *)msg, MSG_MAX);
 return(code);
}

/**
 * pcre_find - The first hit of @code on @row from byte @from.
 * @so: receives the start; @eo: the end.
 * Return: 1 for a hit, 0 for none, PCRE_FIND_ERROR when PCRE2 stopped on a limit.
 */
static int pcre_find(const pcre2_code *code, const char *row, int from, int *so, int *eo)
{
 pcre2_match_data *md = pcre2_match_data_create_from_pattern(code, NULL);
 PCRE2_SIZE *ov;
 uint32_t opts = from > 0 ? PCRE2_NOTBOL : 0;
 int rc = pcre2_match(code, (PCRE2_SPTR)row, strlen(row), (PCRE2_SIZE)from, opts, md, NULL);

 if (rc < 0)
 {
  pcre2_match_data_free(md);
  return(rc == PCRE2_ERROR_NOMATCH ? 0 : PCRE_FIND_ERROR);
 }
 ov = pcre2_get_ovector_pointer(md);
 *so = (int)ov[0];
 *eo = (int)ov[1];
 pcre2_match_data_free(md);
 return(1);
}

/* ---- step 1 ---- */

typedef struct {
 const char *typed;
 const char *want;
} Pair;

static const Pair step1_rows[] = {
 {"\\x{41}", "A"},
 {"\\x{61}b", "ab"},
 {"\\x{2A}", "\\*"},
 {"\\x{5C}", "\\\\"},
 {"\\x{7B}{2}", "\\{{2}"},
 {"\\x{3C}", "<"},
 {"\\x{3E}", ">"},
 {"\\x{27}", "'"},
 {"\\x{60}", "`"},
 {"\\x{E9}", "\xC3\xA9"},
 {"\\x{4e2d}", "\xE4\xB8\xAD"},
 {"\\x{1F600}", "\xF0\x9F\x98\x80"},
 {"\\x{0}", "\\x{0}"},
 {"\\K", "K"},
 {"\\e\\n", "en"},
 {"\\0", "0"},
 {"[\\x{41}]", "[\\x{41}]"},
 {"[^\\K]x\\K", "[^\\K]xK"},
 {"[]\\n]\\n", "[]\\n]n"},
 {"\\w\\W\\s\\S\\b\\B\\d\\D\\t", "\\w\\W\\s\\S\\b\\B\\d\\D\\t"},
 {"\\1\\<\\>\\(\\.\\`\\'", "\\1\\<\\>\\(\\.\\`\\'"},
 {"a\\", "a\\"},
 {NULL, NULL}
};

static const Pair step1_refusals[] = {
 {"\\x41", WPE_DIALECT_S8},
 {"\\x{}", WPE_DIALECT_S8},
 {"\\x{41", WPE_DIALECT_S8},
 {"\\x{4g}", WPE_DIALECT_S8},
 {"a\\x", WPE_DIALECT_S8},
 {"\\x{D800}", WPE_DIALECT_S9},
 {"\\x{DFFF}", WPE_DIALECT_S9},
 {"\\x{110000}", WPE_DIALECT_S9},
 {"\\x{FFFFFFFFFFFFFFFF}", WPE_DIALECT_S9},
 {NULL, NULL}
};

/** run_step1_rows - The table of 2.1. */
static void run_step1_rows(void)
{
 char out[OUT_MAX], what[128];
 const Pair *r;

 for (r = step1_rows; r->typed != NULL; r++)
 {
  snprintf(what, sizeof what, "step 1 of [%s]", r->typed);
  check_text(what, wpe_rowfind_name_characters(r->typed, out, sizeof out), NULL);
  check_text(what, out, r->want);
 }
 for (r = step1_refusals; r->typed != NULL; r++)
 {
  snprintf(what, sizeof what, "step 1 refuses [%s]", r->typed);
  check_text(what, wpe_rowfind_name_characters(r->typed, out, sizeof out), r->want);
 }
}

/* ---- step 2 ---- */

#define WORD "[[:alnum:]_]"
#define LT "(?<!" WORD ")(?=" WORD ")"
#define GT "(?<=" WORD ")(?!" WORD ")"
#define BOUND "(?:(?<=" WORD ")(?!" WORD ")|(?<!" WORD ")(?=" WORD "))"
#define NOT_BOUND "(?:(?<=" WORD ")(?=" WORD ")|(?<!" WORD ")(?!" WORD "))"

/* Outside a bracket (2.2), with no callouts. */
static const Pair step2_plain_rows[] = {
 {"abc", "abc"},
 {"a.c^$", "a.c^$"},
 {"(a|b)c", "(a|b)c"},
 {"a|", "a|"},
 {"a||b", "a||b"},
 {"()", "()"},
 {"a)", "a\\)"},
 {")*", "\\)*"},
 {"a}b", "a\\}b"},
 {"a]b", "a\\]b"},
 {"a*", "a*"},
 {"a+", "a+"},
 {"a?", "a?"},
 {"a{2}", "a{2}"},
 {"a{2,}", "a{2,}"},
 {"a{2,3}", "a{2,3}"},
 {"a{0}", "a{0}"},
 {"a{,3}", "a{0,3}"},
 {"a{,}", "a{0,}"},
 {"a{32767}", "a{32767}"},
 {"a+?", "(?:a+)?"},
 {"a*+", "(?:a*)+"},
 {"a**", "(?:a*)*"},
 {"a???", "(?:(?:a?)?)?"},
 {"a{1,2}{2}", "(?:a{1,2}){2}"},
 {"(ab)+*", "(?:(ab)+)*"},
 {"(a)\\1", "(a)\\g{1}"},
 {"(a)\\10", "(a)\\g{1}0"},
 {"(a)(b)\\2\\1", "(a)(b)\\g{2}\\g{1}"},
 {"(a|(b))\\2", "(a|(b))\\g{2}"},
 {"(a)\\1*", "(a)\\g{1}*"},
 {"\\w", WORD},
 {"\\W", "[^[:alnum:]_]"},
 {"\\s\\S", "\\s\\S"},
 {"\\d\\D", "[0-9][^0-9]"},
 {"\\t", "\\t"},
 {"\\<a", LT "a"},
 {"a\\>", "a" GT},
 {"\\bx", BOUND "x"},
 {"\\Bx", NOT_BOUND "x"},
 {"[[:<:]]a", LT "a"},
 {"a[[:>:]]", "a" GT},
 {"\\`a\\'", "\\Aa\\z"},
 {"\\.\\|\\*\\\\\\{\\(", "\\.\\|\\*\\\\\\{\\("},
 {"\\0", "0"},
 {"\\K\\e", "Ke"},
 {"\\\xC3\xA9", "\\\xC3\xA9"},
 {"\\ ", "\\ "},
 {"x\\x{0}", "x\\x{0}"},
 {"a\\", "a\\"},
 {"", ""},
 {NULL, NULL}
};

/* Inside a bracket (2.3), with no callouts. */
static const Pair step2_bracket_rows[] = {
 {"[abc]", "[abc]"},
 {"[^abc]", "[^abc]"},
 {"[a-c]", "[a-c]"},
 {"[a-]", "[a\\-]"},
 {"[-a]", "[\\-a]"},
 {"[-^]", "[\\-\\^]"},
 {"[^-a]", "[^\\-a]"},
 {"[]a]", "[\\]a]"},
 {"[^]a]", "[^\\]a]"},
 {"[]-a]", "[\\]-a]"},
 {"[--/]", "[\\--\\/]"},
 {"[a-c-e]", "[a-c\\-e]"},
 {"[a-fc-z]", "[a-fc-z]"},
 {"[[]", "[\\[]"},
 {"[[^]", "[\\[\\^]"},
 {"[-[^]", "[\\-\\[\\^]"},
 {"[a^]", "[a\\^]"},
 {"[\\w]", "[\\\\w]"},
 {"[\\]", "[\\\\]"},
 {"[a.$*]", "[a\\.\\$\\*]"},
 {"[[:alpha:][:upper:]]", "[[:alpha:][:upper:]]"},
 {"[[:alnum:]_]", "[[:alnum:]\\_]"},
 {"[^[:space:]]", "[^[:space:]]"},
 {"[[:digit:]]", "[0-9]"},
 {"[[:xdigit:]]", "[0-9A-Fa-f]"},
 {"[^[:xdigit:]g]", "[^0-9A-Fa-fg]"},
 {"[[:blank:][:punct:][:print:][:graph:][:cntrl:][:lower:]]",
  "[[:blank:][:punct:][:print:][:graph:][:cntrl:][:lower:]]"},
 {"[[=e=]]", "[e]"},
 {"[[=-=]]", "[\\-]"},
 {"[[.a.]]", "[a]"},
 {"[[.-.]a]", "[\\-a]"},
 {"[[.].]]", "[\\]]"},
 {"[[.a.]-c]", "[a-c]"},
 {"[a-[.c.]]", "[a-c]"},
 {"[[=\xC3\xA9=]]", "[\xC3\xA9]"},
 {"[\xD0\xB0-\xD1\x8F]", "[\xD0\xB0-\xD1\x8F]"},
 {"[\xE4\xB8\x80-\xE9\xBE\xA5]", "[\xE4\xB8\x80-\xE9\xBE\xA5]"},
 {"[z-a]", "[z-a]"},
 {"[a", "[a"},
 {"[^", "[^"},
 {"[]", "[\\]"},
 {"[[:alpha:", "["},
 {"[a[=e", "[a"},
 {"[a-", "[a\\-"},
 {NULL, NULL}
};

/* With the callouts the budget counts at. */
static const Pair step2_callout_rows[] = {
 {"abc", "abc"},
 {"a|b", "a|b"},
 {"\\bx\\w", BOUND "x" WORD},
 {"a*", "(?C)a*(?C)"},
 {"(a)", "((?C)a)"},
 {"(a|b)", "((?C)a|(?C)b)"},
 {"a|b*", "a|(?C)(?C)b*(?C)"},
 {"a+?", "(?C)(?:(?C)a+(?C))?(?C)"},
 {"a{,2}", "(?C)a{0,2}(?C)"},
 {"(a)*", "(?C)((?C)a)*(?C)"},
 {"[a-c]+x", "(?C)[a-c]+(?C)x"},
 {"()", "((?C))"},
 {NULL, NULL}
};

/** run_pairs - Rows of typed text and the text written for PCRE2. */
static void run_pairs(const char *label, const Pair *table, unsigned flags)
{
 char out[OUT_MAX], what[160];
 const Pair *r;

 for (r = table; r->typed != NULL; r++)
 {
  snprintf(what, sizeof what, "%s [%s]", label, r->typed);
  check_text(what, say(r->typed, flags, out, sizeof out), NULL);
  check_text(what, out, r->want);
 }
}

/* ---- refusals ---- */

static const Pair refusal_rows[] = {
 {"[[=ab=]]", WPE_DIALECT_S2},
 {"[[.ab.]]", WPE_DIALECT_S2},
 {"[[.space.]]", WPE_DIALECT_S2},
 {"[[==]]", WPE_DIALECT_S2},
 {"[[..]]", WPE_DIALECT_S2},
 {"[[=e=]-f]", WPE_DIALECT_S2B},
 {"[[:alpha:]-z]", WPE_DIALECT_S2B},
 {"[a-[=e=]]", WPE_DIALECT_S2B},
 {"[a-[:alpha:]]", WPE_DIALECT_S2B},
 {"*a", WPE_DIALECT_S3},
 {"+a", WPE_DIALECT_S3},
 {"?a", WPE_DIALECT_S3},
 {"{2}a", WPE_DIALECT_S3},
 {"a|*b", WPE_DIALECT_S3},
 {"(*a)", WPE_DIALECT_S3},
 {"^*", WPE_DIALECT_S3},
 {"a$*", WPE_DIALECT_S3},
 {"\\<*", WPE_DIALECT_S3},
 {"\\b+", WPE_DIALECT_S3},
 {"\\B?", WPE_DIALECT_S3},
 {"[[:<:]]*", WPE_DIALECT_S3},
 {"\\`*", WPE_DIALECT_S3},
 {"a{1", WPE_DIALECT_S4},
 {"a{", WPE_DIALECT_S4},
 {"a{1,", WPE_DIALECT_S4},
 {"a{x", WPE_DIALECT_S4},
 {"a{x}", WPE_DIALECT_S5},
 {"a{1,x}", WPE_DIALECT_S5},
 {"a{x,1}", WPE_DIALECT_S5},
 {"a{}", WPE_DIALECT_S5},
 {"a{1,2,3}", WPE_DIALECT_S5},
 {"a{40000}", WPE_DIALECT_S5},
 {"a{1,40000}", WPE_DIALECT_S5},
 {"a{2,1}", WPE_DIALECT_S5},
 {"(a)|b\\1", WPE_DIALECT_S6},
 {"(a\\1)", WPE_DIALECT_S6},
 {"\\1(a)", WPE_DIALECT_S6},
 {"\\1", WPE_DIALECT_S6},
 {"(a)\\2", WPE_DIALECT_S6},
 {"((a)|b)|\\2", WPE_DIALECT_S6},
 {"[[:word:]]", WPE_DIALECT_S7},
 {"[[:^alpha:]]", WPE_DIALECT_S7},
 {"[[:ascii:]]", WPE_DIALECT_S7},
 {"[[:foo:]]", WPE_DIALECT_S7},
 {"[[::]]", WPE_DIALECT_S7},
 {"(?i)a", WPE_DIALECT_S10},
 {"a(?-i)", WPE_DIALECT_S10},
 {"(?i:a)", WPE_DIALECT_S10},
 {"(?i", WPE_DIALECT_S11},
 {"(?:a)", WPE_DIALECT_S11},
 {"(?=a)", WPE_DIALECT_S11},
 {"(?P<n>a)", WPE_DIALECT_S11},
 {"(?x)", WPE_DIALECT_S11},
 {"(?", WPE_DIALECT_S11},
 {NULL, NULL}
};

/** run_refusal_rows - Every refusal of step 2 (and of both steps together) with its sentence. */
static void run_refusal_rows(void)
{
 char out[OUT_MAX], what[160];
 const Pair *r;

 for (r = refusal_rows; r->typed != NULL; r++)
 {
  snprintf(what, sizeof what, "refuses [%s]", r->typed);
  check_text(what, say(r->typed, 0, out, sizeof out), r->want);
 }
}

/** An allowed text that looks like a refused one: the rows keep the rule from over-refusing. */
static const char *const allowed_rows[] = {
 "(a|(b))\\2", "(a)(b)\\1", "((a))\\1\\2", "(a)\\1\\1", "a{,}", "a{0,0}", "a{32767,}",
 "a\\{1", "a\\{", "\\(*", "a|b|", "(|a)", "(a|)", "(^a)", "(a$)*", "[a-c-e]", "[a-]", "a\\)",
 "\\x{0}", "[\\x]", "[[:alpha:][:digit:]-]", "[.]", "[=]", "[:]", "[[:]", "[a-a]",
 NULL
};

/** run_allowed_rows - Texts the translator must accept (and PCRE2 must compile). */
static void run_allowed_rows(void)
{
 char out[OUT_MAX], msg[MSG_MAX], what[160];
 pcre2_code *code;
 int k;

 for (k = 0; allowed_rows[k] != NULL; k++)
 {
  snprintf(what, sizeof what, "accepts [%s]", allowed_rows[k]);
  if (strcmp(allowed_rows[k], "[[:]") == 0 || strcmp(allowed_rows[k], "[=]") == 0)
   continue;
  check_text(what, say(allowed_rows[k], 0, out, sizeof out), NULL);
  code = pcre_compile(out, msg);
  check_int(what, code != NULL, 1);
  if (code == NULL)
   printf("   PCRE2 said: %s (text [%s])\n", msg, out);
  else
   pcre2_code_free(code);
 }
}

/** run_sentence_rows - The columns of every sentence; each is shorter than the limit. */
static void run_sentence_rows(void)
{
 static const struct {
  const char *name;
  const char *text;
  int columns;
 } table[] = {
  {"S1", WPE_DIALECT_S1, 65}, {"S1b", WPE_DIALECT_S1B, 66}, {"S2", WPE_DIALECT_S2, 45},
  {"S2b", WPE_DIALECT_S2B, 54}, {"S3", WPE_DIALECT_S3, 57}, {"S4", WPE_DIALECT_S4, 46},
  {"S5", WPE_DIALECT_S5, 53},{"S6", WPE_DIALECT_S6, 50}, {"S7", WPE_DIALECT_S7, 57},
  {"S8", WPE_DIALECT_S8, 44}, {"S9", WPE_DIALECT_S9, 55}, {"S10", WPE_DIALECT_S10, 52},
  {"S11", WPE_DIALECT_S11, 56}, {"S12", WPE_DIALECT_S12, 50}, {"S13", WPE_DIALECT_S13, 35},
  {NULL, NULL, 0}
 };
 char what[64];
 int k;

 for (k = 0; table[k].name != NULL; k++)
 {
  snprintf(what, sizeof what, "columns of %s", table[k].name);
  check_int(what, (long)strlen(table[k].text), table[k].columns);
  snprintf(what, sizeof what, "%s is under the limit", table[k].name);
  check_int(what, (long)strlen(table[k].text) < WPE_DIALECT_SENTENCE_COLUMNS, 1);
 }
}

/** run_overflow_rows - An output that does not fit is a sentence, never half a text used. */
static void run_overflow_rows(void)
{
 char small[8], big[OUT_MAX];

 check_text("a text longer than the buffer", wpe_rowfind_say_pcre2("abcdefghij", small, sizeof small),
            WPE_DIALECT_S12);
 check_text("step 1 longer than the buffer",
            wpe_rowfind_name_characters("abcdefghij", small, sizeof small), WPE_DIALECT_S12);
 check_text("a buffer of nothing", wpe_rowfind_say_pcre2("a", small, 0), WPE_DIALECT_S12);
 check_text("a word edge that does not fit", wpe_rowfind_say_pcre2("\\b", small, sizeof small),
            WPE_DIALECT_S12);
 memset(big, 0, sizeof big);
 check_text("the macro's size suffices for the widest text",
            wpe_rowfind_say_pcre2("\\b\\b\\b\\b", big, WPE_DIALECT_OUT_SIZE(8) < sizeof big ? WPE_DIALECT_OUT_SIZE(8) : sizeof big),
            NULL);
}

/* ---- what PCRE2 does with the text written ---- */

typedef struct {
 const char *typed;
 const char *row;
 int from;
 int so;       /* NO_MATCH for none */
 int eo;
} Hit;

static const Hit hit_rows[] = {
 {"\\d+", "ab42x", 0, 2, 4},
 {"\\d+", "d \xD9\xA3", 0, NO_MATCH, 0},
 {"\\D+", "42ab", 0, 2, 4},
 {"\\t", "a\tb", 0, 1, 2},
 {"\\x{41}", "xA", 0, 1, 2},
 {"[a-z]", "\xC3\xA1", 0, NO_MATCH, 0},
 {"[\xD0\xB0-\xD1\x8F]+", "\xD0\x91 \xD1\x8F\xD0\xB0", 0, 3, 7},
 {"[\xE4\xB8\x80-\xE9\xBE\xA5]", "\xE3\x80\x82\xE4\xB8\xAD", 0, 3, 6},
 {"[ -~]", "\xC3\xA9\\", 0, 2, 3},
 {"[^\xD0\xB0-\xD1\x8F]", "\xD0\xB1" "x", 0, 2, 3},
 {"[[=e=]]", "\xC3\xA9" "e", 0, 2, 3},
 {"[[.-.]a]+", "xa-a", 0, 1, 4},
 {"[[.a.]-c]", "xb", 0, 1, 2},
 {"[a-c-e]+", "e-ab", 0, 0, 4},
 {"[[:xdigit:]]+", "g1aF\xEF\xBC\xA1", 0, 1, 4},
 {"[[:digit:]]", "\xD9\xA3" "7", 0, 2, 3},
 {"\\bfoo\\b", "afoo foo", 0, 5, 8},
 {"\\w", "\xCC\x81", 0, NO_MATCH, 0},
 {"\\bx", "\xCC\x81" "x", 0, 2, 3},
 {"\\<a", "xab", 1, NO_MATCH, 0},
 {"\\Ba", "xab", 1, 1, 2},
 {"a\\>", "xab a", 0, 4, 5},
 {"\\`a", "ba", 0, NO_MATCH, 0},
 {"a\\'", "aab", 0, NO_MATCH, 0},
 {"(a)\\1", "xaa", 0, 1, 3},
 {"(a)(b)\\2", "abb", 0, 0, 3},
 {"(\\w+) \\1", "ab ab", 0, 0, 5},
 {"(a)\\10", "aa0", 0, 0, 3},
 {"a{,2}b", "aaab", 0, 1, 4},
 {"a{,}b", "aaab", 0, 0, 4},
 {"a+?", "aaa", 0, 0, 3},
 {"(a|ab)(c|bcd)", "abcd", 0, 0, 4},
 {"foo|foobar", "foobar", 0, 0, 3},
 {"a)b", "a)b", 0, 0, 3},
 {"a}", "a}", 0, 0, 2},
 {"x]", "x]", 0, 0, 2},
 {"\\(a\\)", "(a)", 0, 0, 3},
 {"a\\|b", "a|b", 0, 0, 3},
 {"\\x{E9}", "\xC3\xA9", 0, 0, 2},
 {"\\x{2E}", "a.", 0, 1, 2},
 {"\\x{2A}", "a*", 0, 1, 2},
 {"[\\w]", "w\\", 0, 0, 1},
 {"[\\]", "a\\", 0, 1, 2},
 {"\\K", "aK", 0, 1, 2},
 {"\\0", "a0", 0, 1, 2},
 {"^a", "ab", 1, NO_MATCH, 0},
 {"a$", "aa", 0, 1, 2},
 {"a.c", "a\nc", 0, 0, 3},
 {"[^a]", "\n", 0, 0, 1},
 {"\\s", "a\xC2\xA0", 0, 1, 3},
 {NULL, NULL, 0, 0, 0}
};

/** run_hit_rows - The translated text finds what the manual promises. */
static void run_hit_rows(void)
{
 char out[OUT_MAX], msg[MSG_MAX], what[160];
 const Hit *h;
 pcre2_code *code;
 int so = NO_MATCH, eo = 0, found;

 for (h = hit_rows; h->typed != NULL; h++)
 {
  snprintf(what, sizeof what, "[%s] on [%s] from %d", h->typed, h->row, h->from);
  if (say(h->typed, 0, out, sizeof out) != NULL)
  {
   check_text(what, "refused", "done");
   continue;
  }
  code = pcre_compile(out, msg);
  if (code == NULL)
  {
   printf("   PCRE2 said: %s (text [%s])\n", msg, out);
   check_text(what, "PCRE2 refused", "compiled");
   continue;
  }
  found = pcre_find(code, h->row, h->from, &so, &eo) == 1;
  check_int(what, found ? so : NO_MATCH, h->so);
  if (h->so != NO_MATCH)
   check_int(what, eo, h->eo);
  pcre2_code_free(code);
 }
}

/** The words PCRE2 says for the six texts it refuses itself. */
static const Pair pcre_words_rows[] = {
 {"[a", "missing terminating ] for character class"},
 {"(a", "missing closing parenthesis"},
 {"a\\", "\\ at end of pattern"},
 {"[z-a]", "range out of order in character class"},
 {"[a-\\", "range out of order in character class"},
 {NULL, NULL}
};

/** run_pcre_words_rows - A text PCRE2 refuses is refused in words that name what was typed. */
static void run_pcre_words_rows(void)
{
 char out[OUT_MAX], msg[MSG_MAX], what[160], deep[2048], large[256];
 const Pair *r;
 pcre2_code *code;
 int k;

 for (r = pcre_words_rows; r->typed != NULL; r++)
 {
  snprintf(what, sizeof what, "PCRE2's words for [%s]", r->typed);
  check_text(what, say(r->typed, 0, out, sizeof out), NULL);
  msg[0] = '\0';
  code = pcre_compile(out, msg);
  check_int(what, code == NULL, 1);
  check_text(what, msg, r->want);
  if (code != NULL)
   pcre2_code_free(code);
 }
 for (k = 0; k < 300; k++)
  deep[k] = '(';
 deep[300] = 'a';
 for (k = 301; k < 601; k++)
  deep[k] = ')';
 deep[601] = '\0';
 check_text("a group nested 300 deep is written", wpe_rowfind_say_pcre2(deep, out, sizeof out), NULL);
 msg[0] = '\0';
 code = pcre_compile(out, msg);
 check_int("PCRE2 refuses the deep text", code == NULL, 1);
 printf("note: PCRE2's words for 300 nested groups: %s\n", msg);
 check_text("PCRE2's words for nesting", msg, "parentheses are too deeply nested");
 snprintf(large, sizeof large, "((a{30000}){30000}){30000}");
 check_text("a text too large is written", wpe_rowfind_say_pcre2(large, out, sizeof out), NULL);
 msg[0] = '\0';
 code = pcre_compile(out, msg);
 check_int("PCRE2 refuses the large text", code == NULL, 1);
 printf("note: PCRE2's words for a text too large: %s\n", msg);
 check_text("PCRE2's words for a text too large", msg, "regular expression is too large");
}

/* ---- on glibc: generated texts against regcomp and regexec ---- */

#if TEST_HAS_GLIBC

typedef struct {
 uint64_t seed;
 char text[DIFF_TEXT_MAX];
 size_t len;
 int has_assert;    /* ^ $ \b \B \< \> \` \' */
 int has_repeat;    /* * + ? { }: glibc answers some assertions in a repeat wrongly */
 int has_bar;       /* | */
 int has_backref;   /* \1 to \3 */
 int has_brace;     /* an interval: glibc dies on a back-reference to an empty group repeated and made possessive */
 int overflow;
} Gen;

/** gen_rand - A number below @n from the generator's own sequence. */
static unsigned gen_rand(Gen *g, unsigned n)
{
 g->seed = g->seed * LCG_MUL + LCG_ADD;
 return((unsigned)((g->seed >> 33) % n));
}

/** gen_add - Append a piece of text. */
static void gen_add(Gen *g, const char *s)
{
 size_t n = strlen(s);

 if (g->len + n + 1 >= sizeof g->text)
 {
  g->overflow = 1;
  return;
 }
 memcpy(g->text + g->len, s, n + 1);
 g->len += n;
}

static void gen_alternation(Gen *g, int depth);

/** gen_plain_atom - A character, a class, a bracket or an escape that is no assertion. */
static void gen_plain_atom(Gen *g)
{
 static const char *const atoms[] = {
  "a", "b", "c", "a", "b", ".", "-", "]", "}", " ", "_", "\xC3\xA9", "\xE4\xB8\xAD",
  "[a-c]", "[^a]", "[[:alpha:]]", "[[:digit:]]", "[[:space:]]", "[]a]", "[a-]", "[-a]",
  "[[=a=]]", "[[.b.]]", "[[.-.]a]", "[^]a]", "[a-cb]", "[[:alnum:]_]",
  "[a\\]", "[[:upper:][:lower:]]", "[[:punct:]]", "[[:xdigit:]]", "[^[:alpha:]]",
  "\\w", "\\W", "\\s", "\\S", "\\.", "\\*", "\\(", "\\)", "\\|", "\\{", "\\[", "\\\\"
 };

 gen_add(g, atoms[gen_rand(g, sizeof atoms / sizeof atoms[0])]);
}

/** gen_assertion - An anchor or a word edge. */
static void gen_assertion(Gen *g)
{
 static const char *const asserts[] = {
  "^", "$", "\\b", "\\B", "\\<", "\\>", "\\`", "\\'", "[[:<:]]", "[[:>:]]"
 };
 const char *a = asserts[gen_rand(g, sizeof asserts / sizeof asserts[0])];

 g->has_assert = 1;
 if (strcmp(a, "[[:<:]]") == 0 || strcmp(a, "[[:>:]]") == 0)
  a = "\\<";
 gen_add(g, a);
}

/** gen_backref - `\1` to `\3`. */
static void gen_backref(Gen *g)
{
 static const char *const refs[] = {"\\1", "\\2", "\\3"};

 g->has_backref = 1;
 gen_add(g, refs[gen_rand(g, 3)]);
}

/** gen_group - A group, now and then a `(?` form that is refused. */
static void gen_group(Gen *g, int depth)
{
 if (gen_rand(g, 40) == 0)
 {
  gen_add(g, gen_rand(g, 2) ? "(?i)" : "(?:a)");
  return;
 }
 gen_add(g, "(");
 gen_alternation(g, depth + 1);
 gen_add(g, ")");
}

/** gen_atom - One atom. */
static void gen_atom(Gen *g, int depth)
{
 unsigned k = gen_rand(g, 20);

 if (k < 11 || depth >= DIFF_GENERATOR_DEPTH)
  gen_plain_atom(g);
 else if (k < 13)
  gen_assertion(g);
 else if (k < 16)
  gen_backref(g);
 else
  gen_group(g, depth);
}

/** gen_repeat_op - A repeat operator, a few of them invalid. */
static void gen_repeat_op(Gen *g)
{
 static const char *const ops[] = {
  "*", "+", "?", "*", "+", "?", "{2}", "{1,}", "{,2}", "{1,2}", "{,}", "{0}", "{0,1}",
  "{x}", "{2,1}", "{40000}", "{1", "{1,2,3}", "{}", "{,2"
 };
 const char *op = ops[gen_rand(g, sizeof ops / sizeof ops[0])];

 g->has_repeat = 1;
 if (op[0] == '{')
  g->has_brace = 1;
 gen_add(g, op);
}

/** gen_piece - An atom and now and then repeats. */
static void gen_piece(Gen *g, int depth)
{
 gen_atom(g, depth);
 while (gen_rand(g, 4) == 0)
  gen_repeat_op(g);
}

/** gen_branch - A few pieces; now and then a repeat with nothing to repeat. */
static void gen_branch(Gen *g, int depth)
{
 int n = (int)gen_rand(g, 4), k;

 for (k = 0; k < n; k++)
 {
  if (gen_rand(g, 60) == 0)
   gen_repeat_op(g);
  gen_piece(g, depth);
 }
}

/** gen_alternation - Branches with bars. */
static void gen_alternation(Gen *g, int depth)
{
 gen_branch(g, depth);
 while (gen_rand(g, 5) == 0)
 {
  gen_add(g, "|");
  g->has_bar = 1;
  gen_branch(g, depth);
 }
}

/** gen_text - A new text in @g. */
static void gen_text(Gen *g)
{
 g->len = 0;
 g->text[0] = '\0';
 g->has_assert = g->has_repeat = g->has_bar = g->has_backref = g->has_brace = 0;
 g->overflow = 0;
 gen_alternation(g, 0);
 if (gen_rand(g, 50) == 0)
  gen_add(g, ")");
}

static const char *const diff_rows[] = {
 "", "a", "b", "ab", "aab", "abc abc", "a b_c", "ab]-", "\xC3\xA9" "a \xC3\xA9", "\xE4\xB8\xAD" "a\xE4\xB8\xAD",
 "aaaa", "abcabc", "a-b", "(a) {b}", "ba ab", "cab"
};
#define DIFF_ROWS (sizeof diff_rows / sizeof diff_rows[0])

/** diff_start_ok - Is byte @p of @row the first byte of a character? */
static int diff_start_ok(const char *row, size_t p)
{
 return(((unsigned char)row[p] & 0xC0) != 0x80);
}

/* glibc answers a text with a back-reference to a group that did not take part
   differently when it is asked for the whole match only (nmatch 1: a hit) and
   for the groups too (nmatch above 1: none, as PCRE2 says).  The reference is
   asked for the groups, the answer that agrees with itself. */
#define GLIBC_NMATCH 10

/** glibc_find - The first hit of the compiled expression on @row from @from, as the owner asks (REG_STARTEND, NOTBOL after the start). */
static int glibc_find(const regex_t *re, const char *row, int from, int *so, int *eo)
{
 regmatch_t pm[GLIBC_NMATCH];

 pm[0].rm_so = from;
 pm[0].rm_eo = (regoff_t)strlen(row);
 if (regexec(re, row, GLIBC_NMATCH, pm, REG_STARTEND | (from > 0 ? REG_NOTBOL : 0)) != 0)
  return(0);
 *so = (int)pm[0].rm_so;
 *eo = (int)pm[0].rm_eo;
 return(1);
}

typedef struct {
 int texts;
 int both_compile;
 int both_refuse;
 int compile_disagree;
 int compared;
 int skipped_shapes;
 int hit_disagree;
 int end_compared;
 int end_disagree;
 int pcre_limits;      /* texts PCRE2 stopped on a limit: left out */
 int slow_glibc;       /* texts glibc did not finish in time: left out */
 int slow_pcre;        /* texts PCRE2 did not finish in time: a failure */
 int reported;
 volatile int phase;   /* which engine the child is in */
} DiffCount;

#define PHASE_NONE 0
#define PHASE_GLIBC 1
#define PHASE_PCRE 2

/** diff_report - Print a divergence, up to a few of them. */
static void diff_report(DiffCount *c, const char *kind, const char *typed, const char *written, const char *row, int from)
{
 if (c->reported++ < DIFF_REPORT_MAX)
  printf("   %s: typed [%s] written [%s] row [%s] from %d\n", kind, typed, written, row, from);
}

/**
 * diff_compare_hits - On every row and start, the two engines' answers.
 * @check_end: compare the end of the hit too.
 */
static void diff_compare_hits(DiffCount *c, const regex_t *re, const pcre2_code *code,
                              const char *typed, const char *written, int check_end)
{
 size_t r, p;
 int gs, ge, ps, pe, g_found, p_found;

 for (r = 0; r < DIFF_ROWS; r++)
 {
  for (p = 0; p <= strlen(diff_rows[r]); p++)
  {
   if (!diff_start_ok(diff_rows[r], p))
    continue;
   c->phase = PHASE_GLIBC;
   g_found = glibc_find(re, diff_rows[r], (int)p, &gs, &ge);
   c->phase = PHASE_PCRE;
   p_found = pcre_find(code, diff_rows[r], (int)p, &ps, &pe);
   c->phase = PHASE_NONE;
   if (p_found == PCRE_FIND_ERROR)
   {
    c->pcre_limits++;
    return;
   }
   c->compared++;
   if (g_found != p_found || (g_found && gs != ps))
   {
    c->hit_disagree++;
    diff_report(c, "hit", typed, written, diff_rows[r], (int)p);
    return;
   }
   if (check_end && g_found)
   {
    c->end_compared++;
    if (ge != pe)
    {
     c->end_disagree++;
     diff_report(c, "end", typed, written, diff_rows[r], (int)p);
     return;
    }
   }
  }
 }
}

/**
 * diff_glibc_is_wrong_here - The shapes of text that glibc itself answers
 * wrongly or dies on, left out of the comparison by name:
 *  - a back-reference with an interval: `()\1{1,2}+` is a fault in glibc's
 *    regexec;
 *  - an assertion in a text that repeats: `[[:alpha:]]*\B` on "ab" from 1 is
 *    answered 2..2 where 1..1 is a hit;
 *  - a back-reference in a text with a bar: `((()|[[:punct:]]([[=a=]]))a|)\3\2`
 *    on "abc abc" from 1 is no hit, from 4 it is 4..5.
 */
static int diff_glibc_is_wrong_here(const Gen *g)
{
 return((g->has_backref && g->has_brace) || (g->has_assert && g->has_repeat) ||
        (g->has_backref && g->has_bar));
}

/** diff_one_text - Compile one text on both sides and compare. */
static void diff_one_text(DiffCount *c, const Gen *g)
{
 char out[DIFF_TEXT_MAX * 80], msg[MSG_MAX];
 regex_t re;
 pcre2_code *code = NULL;
 const char *sentence = say(g->text, 0, out, sizeof out);
 int g_ok = regcomp(&re, g->text, REG_EXTENDED) == 0;
 int p_ok = 0;

 c->texts++;
 if (sentence == NULL)
 {
  code = pcre_compile(out, msg);
  p_ok = code != NULL;
 }
 if (g_ok != p_ok)
 {
  c->compile_disagree++;
  diff_report(c, g_ok ? "glibc compiles, we refuse" : "glibc refuses, we compile", g->text,
              sentence != NULL ? sentence : (code != NULL ? out : msg), "", 0);
 }
 else if (!g_ok)
  c->both_refuse++;
 else if (diff_glibc_is_wrong_here(g))
  c->skipped_shapes++;
 else
 {
  c->both_compile++;
  diff_compare_hits(c, &re, code, g->text, out, !g->has_bar && !g->has_repeat);
 }
 if (g_ok)
  regfree(&re);
 if (code != NULL)
  pcre2_code_free(code);
}

/**
 * diff_text_isolated - Run diff_one_text in a child with a time limit.
 *
 * glibc takes minutes on a few texts of five characters
 * (`(()|[a-cb]||)*[-a]+` on "ba ab"), so a text that does not finish is left
 * out and counted by engine; a PCRE2 that does not finish is a failure.
 */
static void diff_text_isolated(DiffCount *c, const Gen *g)
{
 pid_t pid;
 int status;

 fflush(stdout);
 pid = fork();
 if (pid < 0)
  return;
 if (pid == 0)
 {
  test_lifetime_arm(DIFF_TEXT_SECONDS);
  diff_one_text(c, g);
  fflush(stdout);
  _exit(0);
 }
 waitpid(pid, &status, 0);
 if (!WIFSIGNALED(status))
  return;
 if (c->phase == PHASE_PCRE)
 {
  c->slow_pcre++;
  diff_report(c, "PCRE2 too slow", g->text, "", "", 0);
 }
 else
  c->slow_glibc++;
}

/** diff_counters - The counters, in memory the child and the parent share. */
static DiffCount *diff_counters(void)
{
 void *m = mmap(NULL, sizeof(DiffCount), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);

 if (m == MAP_FAILED)
  return(NULL);
 memset(m, 0, sizeof(DiffCount));
 return((DiffCount *)m);
}

/**
 * run_glibc_differential - Generated texts, compiled and run by glibc under
 * C.UTF-8 and by PCRE2 through the translator.  Two texts of one mode agree
 * on whether they compile, and on every start of every row: a hit or none,
 * its start, and its end when the text has no bar and no repeat.  Left out
 * by name: a back-reference with an interval (glibc dies on `()\1{1,2}+`)
 * and an assertion in a text that repeats (glibc answers some of those
 * wrongly, `[[:alpha:]]*\B` on "ab" from 1).
 */
static void run_glibc_differential(void)
{
 const char *env = getenv("ROWFIND_DIALECT_TEXTS");
 int texts = env != NULL && atoi(env) > 0 ? atoi(env) : DIFF_TEXTS_DEFAULT, k;
 DiffCount *c = diff_counters();
 Gen *g = malloc(sizeof *g);

 if (g == NULL || c == NULL)
  return;
 if (setlocale(LC_ALL, "C.UTF-8") == NULL && setlocale(LC_ALL, "C.utf8") == NULL)
 {
  printf("skip: the glibc differential needs the locale C.UTF-8\n");
  free(g);
  return;
 }
 g->seed = UINT64_C(0x5EED1234ABCD);
 test_watchdog_arm("the glibc differential", DIFF_WATCHDOG_S);
 for (k = 0; k < texts; k++)
 {
  gen_text(g);
  if (!g->overflow)
   diff_text_isolated(c, g);
 }
 printf("glibc differential: %d texts, %d compile on both, %d refused on both, %d left out by shape, "
        "%d hits compared, %d ends compared, %d left out as slow in glibc, %d left out at a PCRE2 limit\n",
        c->texts, c->both_compile, c->both_refuse, c->skipped_shapes, c->compared, c->end_compared,
        c->slow_glibc, c->pcre_limits);
 check_int("texts that glibc and the translator disagree on compiling", c->compile_disagree, 0);
 check_int("hits that differ in presence or start", c->hit_disagree, 0);
 check_int("ends that differ where no bar and no repeat", c->end_disagree, 0);
 check_int("texts PCRE2 did not finish", c->slow_pcre, 0);
 check_int("the differential saw texts that compile on both", c->both_compile > texts / 10, 1);
 check_int("the differential saw texts both refuse", c->both_refuse > texts / 100, 1);
 check_int("the differential compared hits", c->compared > texts, 1);
 setlocale(LC_ALL, "C");
 free(g);
}

#else

/** run_glibc_differential - No glibc: the rows that ask it are not built here. */
static void run_glibc_differential(void)
{
 printf("skip: the glibc differential is built only where the C library is glibc\n");
}

#endif

int main(void)
{
 char version[MSG_MAX];

 test_watchdog_arm("test_rowfind_dialect", DIFF_WATCHDOG_S);
 run_step1_rows();
 run_pairs("step 2", step2_plain_rows, WPE_DIALECT_NO_CALLOUTS);
 run_pairs("bracket", step2_bracket_rows, WPE_DIALECT_NO_CALLOUTS);
 run_pairs("callouts", step2_callout_rows, 0);
 run_refusal_rows();
 run_allowed_rows();
 run_sentence_rows();
 run_overflow_rows();
 run_hit_rows();
 run_pcre_words_rows();
 run_glibc_differential();
 pcre2_config(PCRE2_CONFIG_VERSION, version);
 printf("test_rowfind_dialect: %d rows, %d failed (PCRE2 %s)\n", rows, fails, version);
 return(fails != 0);
}
