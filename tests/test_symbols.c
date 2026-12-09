/*
 * test_symbols.c -- the names the symbol scan lists (we_symbols.c).
 *
 * Two kinds of row:
 *
 *  - The language table.  The shipped syntax_def is read by the editor's own
 *    loader, and tests/symbols/languages.tsv must have one line for every
 *    group it holds and no line for a group it does not.  A line names a
 *    fixture, the names the scan must list from it in order, and, for a
 *    language the scan finds nothing in, why and which hint the box shows.
 *
 *  - The rules of the scan one at a time, each over a few rows of text read
 *    with the rule of the language that spells it that way.
 *
 *   test_symbols                      both, from $srcdir
 *   test_symbols LANGUAGES TSV LIBDIR only the table: TSV is the manifest and
 *                                     LIBDIR the folder holding the syntax_def
 *   test_symbols --list               print the key of every group
 *   test_symbols --dump EXT           print the rule of the group of EXT
 *
 * Returns 0 when every row holds, 1 otherwise.
 */

#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>

#include "Xwpe.h"
#include "WeExpArr.h"
#include "WeProg.h"
#include "we_grid.h"
#include "we_symbols.h"

/* What the loader and the formatting helpers it links need from the editor:
   the grid comes from we_grid.c, the rest is here. */
static char lib_dir_path[1024];
static int loader_errors;

int e_error(char *text, int sw, FARBE *f)
{
 (void) sw;
 (void) f;
 fprintf(stderr, "FAIL: the loader reported: %s\n", text);
 loader_errors++;
 return 0;
}

const char *e_lib_dir(void)
{
 return lib_dir_path;
}

static int failures;

static void fail(const char *what, const char *got, const char *want)
{
 fprintf(stderr, "FAIL: %s: got [%s], want [%s]\n", what, got, want);
 failures++;
}

static void expect(const char *what, const char *got, const char *want)
{
 if (strcmp(got, want) != 0)
  fail(what, got, want);
}

static void expect_int(const char *what, long got, long want)
{
 char a[32], b[32];

 if (got == want)
  return;
 snprintf(a, sizeof a, "%ld", got);
 snprintf(b, sizeof b, "%ld", want);
 fail(what, a, b);
}

/* ---------------------------------------------------------------------- */
/* Texts                                                                  */
/* ---------------------------------------------------------------------- */

#define MAX_ROWS 512
#define MAX_SYMS 256
#define NAMES_SIZE 2048

typedef struct {
 const char *row[MAX_ROWS];
 int len[MAX_ROWS];
 int n;
} TextRows;

/** Split @text into rows at its newlines, as the editor holds a file. */
static void text_split(TextRows *t, const char *text)
{
 const char *p = text;

 t->n = 0;
 while (*p && t->n < MAX_ROWS)
 {
  const char *e = strchr(p, '\n');
  int len = e ? (int) (e - p) : (int) strlen(p);

  t->row[t->n] = p;
  t->len[t->n] = len;
  t->n++;
  p += len;
  if (*p == '\n')
   p++;
 }
}

static const unsigned char *text_row(void *ud, int y, int *len)
{
 TextRows *t = ud;

 if (y < 0 || y >= t->n)
  return NULL;
 *len = t->len[y];
 return (const unsigned char *) t->row[y];
}

/** Scan @text with @rule into @out. Return the count. */
static size_t scan_text(const WpeSyntaxRule *rule, const char *text,
                        WpeSymbol *out, size_t max, int *cut)
{
 TextRows t;

 text_split(&t, text);
 return wpe_symbols_scan(rule, text_row, &t, t.n, out, max, cut);
}

/** The names of @n symbols, one space between, in @buf; "none" is not
    spelt: no names is the empty string. */
static void names_of(const WpeSymbol *s, size_t n, char *buf, size_t size)
{
 size_t i;

 buf[0] = '\0';
 for (i = 0; i < n; i++)
 {
  if (i)
   strncat(buf, " ", size - strlen(buf) - 1);
  strncat(buf, s[i].name, size - strlen(buf) - 1);
 }
}

/** The kinds of @n symbols, one space between. */
static void kinds_of(const WpeSymbol *s, size_t n, char *buf, size_t size)
{
 size_t i;

 buf[0] = '\0';
 for (i = 0; i < n; i++)
 {
  if (i)
   strncat(buf, " ", size - strlen(buf) - 1);
  strncat(buf, s[i].kind, size - strlen(buf) - 1);
 }
}

/** The rule of the group that has extension @ext, or NULL. */
static const WpeSyntaxRule *rule_for(const char *ext)
{
 int i, k;

 for (i = 0; i < WpeExpArrayGetSize(WpeSyntaxDef); i++)
  for (k = 0; k < WpeExpArrayGetSize(WpeSyntaxDef[i]->extension); k++)
   if (strcmp(WpeSyntaxDef[i]->extension[k], ext) == 0)
    return WpeSyntaxDef[i]->syntax_rule;
 return NULL;
}

/** Scan @text with the rule of @ext and compare the names listed with @want. */
static void expect_names(const char *what, const char *ext, const char *text,
                         const char *want)
{
 static WpeSymbol out[MAX_SYMS];
 char names[NAMES_SIZE];
 const WpeSyntaxRule *rule = rule_for(ext);
 size_t n;

 if (!rule)
 {
  fail(what, "no rule for the extension", ext);
  return;
 }
 n = scan_text(rule, text, out, MAX_SYMS, NULL);
 names_of(out, n, names, sizeof names);
 expect(what, names, want);
 wpe_symbols_free(out, n);
}

/** Like expect_names, for the kinds listed. */
static void expect_kinds(const char *what, const char *ext, const char *text,
                         const char *want)
{
 static WpeSymbol out[MAX_SYMS];
 char kinds[NAMES_SIZE];
 const WpeSyntaxRule *rule = rule_for(ext);
 size_t n;

 if (!rule)
 {
  fail(what, "no rule for the extension", ext);
  return;
 }
 n = scan_text(rule, text, out, MAX_SYMS, NULL);
 kinds_of(out, n, kinds, sizeof kinds);
 expect(what, kinds, want);
 wpe_symbols_free(out, n);
}

/* ---------------------------------------------------------------------- */
/* The language table (U1, U17)                                           */
/* ---------------------------------------------------------------------- */

#define FIELDS 5

typedef struct {
 char text[4096];
 char *f[FIELDS];
 int used;
} TsvLine;

/** Split a line at "|" into at most FIELDS fields; absent ones are "". */
static void tsv_split(TsvLine *l)
{
 char *p = l->text;
 int i;

 for (i = 0; i < FIELDS; i++)
 {
  char *bar = strchr(p, '|');

  l->f[i] = p;
  if (bar && i < FIELDS - 1)
  {
   *bar = '\0';
   p = bar + 1;
  }
  else
  {
   p += strlen(p);
  }
 }
}

/** The extensions of group @i as the loader holds them, joined by a space. */
static void group_key(int i, char *buf, size_t size)
{
 int k;

 buf[0] = '\0';
 for (k = 0; k < WpeExpArrayGetSize(WpeSyntaxDef[i]->extension); k++)
 {
  if (k)
   strncat(buf, " ", size - strlen(buf) - 1);
  strncat(buf, WpeSyntaxDef[i]->extension[k], size - strlen(buf) - 1);
 }
}

/** The whole file at @path in a new buffer, or NULL. */
static char *read_whole(const char *path)
{
 FILE *fp = fopen(path, "rb");
 long size;
 char *buf;

 if (!fp)
  return NULL;
 fseek(fp, 0, SEEK_END);
 size = ftell(fp);
 rewind(fp);
 buf = malloc((size_t) size + 1);
 if (buf && fread(buf, 1, (size_t) size, fp) != (size_t) size)
 {
  free(buf);
  buf = NULL;
 }
 if (buf)
  buf[size] = '\0';
 fclose(fp);
 return buf;
}

/** Check one line of the manifest against its group: the names the scan lists
    from the fixture, and the hint the rule gives. */
static void check_line(const TsvLine *l, const WpeSyntaxRule *rule,
                       const char *dir)
{
 static WpeSymbol out[MAX_SYMS];
 char path[1200];
 char names[NAMES_SIZE];
 char what[300];
 char *text;
 size_t n;
 int kindless = wpe_symbols_kindless(rule);

 snprintf(path, sizeof path, "%s/%s", dir, l->f[1]);
 text = read_whole(path);
 if (!text)
 {
  fail(l->f[0], "no fixture file", path);
  return;
 }
 n = scan_text(rule, text, out, MAX_SYMS, NULL);
 names_of(out, n, names, sizeof names);
 snprintf(what, sizeof what, "the names listed for %s", l->f[0]);
 if (strcmp(l->f[2], "none") == 0)
 {
  expect(what, names, "");
  snprintf(what, sizeof what, "the hint of %s (kind: the rule has no "
           "definition words, file: it has and none is here)", l->f[0]);
  expect(what, kindless ? "kind" : "file", l->f[4]);
  if (!l->f[3][0])
   fail(l->f[0], "a none line has no reason", "a reason");
 }
 else
 {
  expect(what, names, l->f[2]);
  snprintf(what, sizeof what, "%s lists names, so the rule has definition words",
           l->f[0]);
  expect_int(what, kindless, 0);
 }
 wpe_symbols_free(out, n);
 free(text);
}

/** Read the manifest and check every group against its line, and every line
    against a group.  Both ways fail by name. */
static void check_languages(const char *tsv_path)
{
 static TsvLine lines[64];
 int nlines = 0;
 char dir[1024];
 char *slash;
 FILE *fp = fopen(tsv_path, "r");
 int i, k;

 if (!fp)
 {
  fail("the language table", "cannot open", tsv_path);
  return;
 }
 snprintf(dir, sizeof dir, "%s", tsv_path);
 slash = strrchr(dir, '/');
 if (slash)
  *slash = '\0';
 else
  strcpy(dir, ".");
 while (nlines < 64 && fgets(lines[nlines].text, sizeof lines[nlines].text, fp))
 {
  char *nl = strchr(lines[nlines].text, '\n');

  if (nl)
   *nl = '\0';
  if (!lines[nlines].text[0] || lines[nlines].text[0] == '#')
   continue;
  tsv_split(&lines[nlines]);
  lines[nlines].used = 0;
  nlines++;
 }
 fclose(fp);
 for (i = 0; i < WpeExpArrayGetSize(WpeSyntaxDef); i++)
 {
  char key[512];
  int found = 0;

  group_key(i, key, sizeof key);
  for (k = 0; k < nlines; k++)
   if (strcmp(lines[k].f[0], key) == 0)
   {
    lines[k].used++;
    found++;
    check_line(&lines[k], WpeSyntaxDef[i]->syntax_rule, dir);
   }
  if (found != 1)
  {
   char msg[600];

   snprintf(msg, sizeof msg, "the group [%s] has %d lines in the table, want 1",
            key, found);
   fail("the language table", msg, "one line per group");
  }
 }
 for (k = 0; k < nlines; k++)
  if (!lines[k].used)
   fail("the language table", lines[k].f[0], "no line without a group");
}

/** Print the key of every group, for whoever writes the manifest. */
static void list_groups(void)
{
 int i;
 char key[512];

 for (i = 0; i < WpeExpArrayGetSize(WpeSyntaxDef); i++)
 {
  group_key(i, key, sizeof key);
  printf("%s\n", key);
 }
}

/** Print the rule of the group that has extension @ext as the loader holds it,
    for whoever writes a fixture for it. */
static void dump_rule(const char *ext)
{
 const WpeSyntaxRule *r = rule_for(ext);
 int k;

 if (!r)
 {
  printf("no group has %s\n", ext);
  return;
 }
 printf("single=[%s] begin=[%s] end=[%s] line=[%s] str=%c chr=%c pre=%c "
        "quote=%c ins=%d spc=%d cont=%d cmtcol=%d\nwords:",
        r->single_operator, r->begin_comment, r->end_comment, r->line_comment,
        r->string_constant ? r->string_constant : '-',
        r->char_constant ? r->char_constant : '-',
        r->preproc_cmd ? r->preproc_cmd : '-',
        r->quoting_char ? r->quoting_char : '-', r->insensitive ? 1 : 0,
        r->special_column, r->continue_column, r->comment_column);
 for (k = 0; r->reserved_word[k]; k++)
  printf(" %s", r->reserved_word[k]);
 printf("\nswitches=%u kindless=%d\n", wpe_symbols_switches(r),
        wpe_symbols_kindless(r));
}

/* ---------------------------------------------------------------------- */
/* The rules one at a time                                                */
/* ---------------------------------------------------------------------- */

/* U3: a word of the table counts only when the file's own rule reserves it. */
static void row_u3_not_reserved(void)
{
 expect_names("U3 def is no introducer in a file whose rule does not reserve it",
              ".c", "def foo(x);\nstruct s { int a; };\n", "s");
 expect_names("U3 the same word is one where the rule reserves it",
              ".py", "def foo(x):\n  pass\n", "foo");
}

/* U4a: a definition is listed, a prototype and a call are not. */
static void row_u4a_definition(void)
{
 expect_names("U4a a definition is listed, a prototype and a call are not", ".c",
              "int add(int a, int b)\n{\n return a + b;\n}\nint proto(int);\n"
              "int g(void)\n{\n call_me(1);\n return 0;\n}\n", "add g");
}

/* U4b: a method of a class in a namespace is listed, a statement of a body
   that looks like one is not. */
static void row_u4b_open_depth(void)
{
 expect_names("U4b a method of a class in a namespace is listed", ".C",
              "namespace ns {\nclass Box {\npublic:\n int get() { return v; }\n};\n}\n"
              "int run(int a) {\n inner(a) {\n }\n}\n", "ns Box get run");
}

/* U4c: what may stand between the ")" and the body's "{". */
static void row_u4c_after_the_parameters(void)
{
 expect_names("U4c const noexcept override final throw() -> T are passed over", ".C",
              "int a() const { }\nint b() noexcept { }\nint c() override { }\n"
              "int d() final { }\nvoid e() throw() { }\nauto f() -> int { }\n",
              "a b c d e f");
 expect_names("U4c a constructor with an initialiser list is listed", ".C",
              "B::B(int a) : v(a), w{0} { }\n", "B::B");
 expect_names("U4c throws X is passed over", ".java",
              "class Q {\n int g() throws IOException { }\n}\n", "Q g");
 expect_names("U4c = 0, = delete and a ; right after the parameters are no body",
              ".C", "class P {\n void a() = 0;\n void b() = delete;\n void c();\n};\n",
              "P");
}

/* U4d: an old-style definition is listed; an attribute that is no list of
   declarations is not read as one. */
static void row_u4d_old_style(void)
{
 expect_names("U4d an old-style definition is listed, its parameters are not", ".c",
              "int knr(a, b) int a; char *b;\n{\n return a;\n}\n", "knr");
 expect_names("U4d a prototype with an attribute does not take the next struct",
              ".c", "void f(void) ATTR;\nstruct s { int a; };\n", "s");
}

/* U4e: under a function word only the short form is read. */
static void row_u4e_short_form(void)
{
 expect_names("U4e under a function word a row's name( ) { is listed", ".sh",
              "cleanup() {\n echo hi\n}\n", "cleanup");
 expect_names("U4e under a function word if f(x) in {1, 2}: is not", ".py",
              "if f(x) in {1, 2}:\n  pass\n", "");
}

/* U7: a language that does not tell the case finds both spellings. */
static void row_u7_case(void)
{
 expect_names("U7 subroutine and SUBROUTINE, a rule that ignores case", ".f",
              "      subroutine foo(n)\n      SUBROUTINE BAR(n)\n", "foo BAR");
}

/* U8: what follows a type name decides whether it is a definition. */
static void row_u8_follower(void)
{
 expect_names("U8 a variable of a struct type is no definition", ".c",
              "struct stat st;\n", "");
 expect_names("U8 a template parameter is no definition, its function is", ".C",
              "template <class T>\nT id(T x) { return x; }\n", "id");
 expect_names("U8 a friend declaration is no definition", ".C",
              "class A {\n friend class X;\n};\n", "A");
 expect_names("U8 a forward declaration is no definition", ".c",
              "struct fwd;\n", "");
 expect_names("U8 a cast is no definition, its function is", ".c",
              "void f(void) { g((struct foo *)p); }\n", "f");
 expect_names("U8 a return type on its own row is no definition, its function is",
              ".C", "struct Big\n*make(void)\n{\n}\n", "make");
 expect_names("U8 a variable's type on its own row is no definition", ".c",
              "struct Big\nvar_x;\n", "");
 expect_names("U8 class K: is listed", ".py", "class K:\n  pass\n", "K");
 expect_names("U8 class W(Base): is listed", ".py", "class W(Base):\n  pass\n", "W");
 expect_names("U8 namespace App; is listed", ".php", "<?php\nnamespace App;\n",
              "App");
 expect_names("U8 class Inner at a row's end is listed", ".scala",
              "object M {\n  class Inner\n}\n", "M Inner");
 expect_names("U8 case class P(x: Int) is listed", ".scala",
              "case class P(x: Int)\n", "P");
}

/* U9: a word that is also an operator is no introducer inside an expression. */
static void row_u9_operator_word(void)
{
 expect_names("U9 n mod 2 lists nothing", ".p", "begin\n x := n mod 2;\nend.\n", "");
 expect_names("U9 x mod y lists nothing", ".p", "begin\n x := x mod y;\nend.\n", "");
 expect_names("U9 (a) mod b lists nothing", ".p", "begin\n(a) mod b;\nend.\n", "");
 expect_names("U9 -> impl Iterator<..> lists nothing", ".rs",
              "fn f() -> impl Iterator<Item = u8> {\n}\n", "f");
 expect_names("U9 mod inner { and pub(crate) mod m; are listed", ".rs",
              "mod inner {\n}\npub(crate) mod m;\n", "inner m");
}

/* U10: the word after `end` and the like is no definition. */
static void row_u10_not_a_definition(void)
{
 expect_names("U10 END SUBROUTINE FOO lists nothing", ".f",
              "      END SUBROUTINE FOO\n", "");
 expect_names("U10 end module m lists nothing", ".f90", "end module m\n", "");
 expect_names("U10 DECLARE SUB X lists nothing", ".bas", "DECLARE SUB X\n", "");
 expect_names("U10 using namespace std lists nothing", ".C",
              "using namespace std;\n", "");
}

/* U11: a type named before its word. */
static void row_u11_name_before(void)
{
 expect_names("U11 Rec = record, the field on the next row", ".p",
              "type\n  Rec = record\n    a: integer;\n  end;\n", "Rec");
 expect_names("U11 Rec = record, the field on the same row", ".p",
              "type Rec = record a: integer; end;\n", "Rec");
 expect_names("U11 TObj = class(TBase)", ".pp",
              "type\n  TObj = class(TBase)\n  end;\n", "TObj");
 expect_names("U11 type alone on its row gives no name", ".p", "type\n", "");
}

/** The first symbol of @text under @ext, copied to @s (its name is freed). */
static size_t first_symbol(const char *ext, const char *text, WpeSymbol *s)
{
 static WpeSymbol out[MAX_SYMS];
 const WpeSyntaxRule *rule = rule_for(ext);
 size_t n = rule ? scan_text(rule, text, out, MAX_SYMS, NULL) : 0;

 if (n)
 {
  *s = out[0];
  s->name = strdup(out[0].name);
 }
 wpe_symbols_free(out, n);
 return n;
}

/** The name, line, column and tail of the first symbol of @text under @ext. */
static void expect_place(const char *what, const char *ext, const char *text,
                         const char *name, int line, int col, int tail)
{
 WpeSymbol s;

 if (!first_symbol(ext, text, &s))
 {
  fail(what, "no symbol", name);
  return;
 }
 expect(what, s.name, name);
 expect_int(what, s.line, line);
 expect_int(what, s.col, col);
 expect_int(what, s.tail, tail);
 free(s.name);
}

/* U12: a qualified name is whole, and its column is the last part's. */
static void row_u12_whole_name(void)
{
 expect_place("U12 Foo::Bar", ".pl", "package Foo::Bar;\n", "Foo::Bar", 0, 13, 5);
 expect_place("U12 TObj.Hello", ".pp", "procedure TObj.Hello;\n", "TObj.Hello", 0,
              15, 5);
 expect_place("U12 a.b", ".java", "\npackage a.b;\n", "a.b", 1, 10, 2);
}

/* U16: a comment that opens on one row and closes on a later one hides the
   words inside it, with no state given by the caller. */
static void row_u16_comment_across_rows(void)
{
 expect_names("U16 a definition word inside a comment of three rows", ".c",
              "int x;\n/* start\n struct hidden { int a; };\n end */\n"
              "struct shown { int a; };\n", "shown");
}

/* D2: #define, plain and function-like, and only on a preprocessor row. */
static void row_d2_define(void)
{
 expect_names("D2 #define plain and function-like", ".c",
              "#define MAXN 10\n#  define FUNCMAC(x) ((x) + 1)\n", "MAXN FUNCMAC");
 expect_kinds("D2 the kind is macro", ".c", "#define MAXN 10\n", "macro");
 expect_names("D2 a define in a comment is no macro", ".c",
              "/* #define HIDDEN 1 */\n", "");
 expect_names("D2 define continued by a backslash lists the first name", ".c",
              "#define A(x) \\\n  ((x) + 1)\n#define B 2\n", "A B");
 expect_names("D2 another directive lists nothing", ".c", "#include <stdio.h>\n#if X\n",
              "");
 expect_names("D1 define is a word of the make group", ".mk",
              "define HELP\necho hi\nendef\n", "HELP");
}

/* The kinds the list shows are the word's own, or function. */
static void row_kinds(void)
{
 expect_kinds("the kind of each introducer", ".rs",
              "struct S { x: i32 }\nenum E { A }\ntrait T { }\nmod m { }\nfn f() { }\n",
              "struct enum trait module function");
 expect_kinds("the kind of a scope word", ".php", "<?php\nnamespace App;\n", "namespace");
}

/* The three switches come from the rule, never from a file name. */
static void row_switches(void)
{
 expect_int("switches of a C rule are T and A", wpe_symbols_switches(rule_for(".c")),
            WPE_SYMBOLS_SW_T | WPE_SYMBOLS_SW_A);
 expect_int("switches of a Python rule are F", wpe_symbols_switches(rule_for(".py")),
            WPE_SYMBOLS_SW_F);
 expect_int("switches of a Java rule are T", wpe_symbols_switches(rule_for(".java")),
            WPE_SYMBOLS_SW_T);
 expect_int("switches of a make rule are none", wpe_symbols_switches(rule_for(".mk")),
            0);
 expect_int("switches of a markup rule are none", wpe_symbols_switches(rule_for(".tex")),
            0);
}

static void run_rows(void)
{
 row_u3_not_reserved();
 row_u4a_definition();
 row_u4b_open_depth();
 row_u4c_after_the_parameters();
 row_u4d_old_style();
 row_u4e_short_form();
 row_u7_case();
 row_u8_follower();
 row_u9_operator_word();
 row_u10_not_a_definition();
 row_u11_name_before();
 row_u12_whole_name();
 row_u16_comment_across_rows();
 row_d2_define();
 row_kinds();
 row_switches();
}

/* ---------------------------------------------------------------------- */

/** Read the syntax_def in @libdir with the editor's loader, with no personal
    file of the user's to shadow it. */
static int load_syntax(const char *libdir)
{
 snprintf(lib_dir_path, sizeof lib_dir_path, "%s", libdir);
 setenv("HOME", "/nonexistent-xwpe-home", 1);
 unsetenv("XDG_CONFIG_HOME");
 WpeSyntaxReadFile(NULL);
 if (loader_errors || !WpeSyntaxDef || WpeExpArrayGetSize(WpeSyntaxDef) == 0)
 {
  fprintf(stderr, "FAIL: the syntax_def in %s did not load\n", libdir);
  return -1;
 }
 return 0;
}

int main(int argc, char **argv)
{
 const char *srcdir = getenv("srcdir") ? getenv("srcdir") : ".";
 char tsv[1024];

 if (argc == 4 && strcmp(argv[1], "LANGUAGES") == 0)
 {
  if (load_syntax(argv[3]))
   return 1;
  check_languages(argv[2]);
  return failures ? 1 : 0;
 }
 if (load_syntax(srcdir))
  return 1;
 if (argc == 2 && strcmp(argv[1], "--list") == 0)
 {
  list_groups();
  return 0;
 }
 if (argc == 3 && strcmp(argv[1], "--dump") == 0)
 {
  dump_rule(argv[2]);
  return 0;
 }
 snprintf(tsv, sizeof tsv, "%s/tests/symbols/languages.tsv", srcdir);
 check_languages(tsv);
 run_rows();
 if (failures)
  fprintf(stderr, "%d row(s) failed\n", failures);
 return failures ? 1 : 0;
}
