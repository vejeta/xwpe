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
 expect_names("U4c throws A, B is a definition", ".java",
              "class Q {\n void g() throws A, B { }\n}\n", "Q g");
 expect_names("U4c a comma that no reserved word opened a list for ends the try", ".java",
              "class Q {\n void k() a, b { }\n}\n", "Q");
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
 expect_names("U4d an old-style definition with two names in a declaration", ".c",
              "int knr(a, b) int a, b;\n{\n return a;\n}\n", "knr");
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
 expect_names("U8 a variable of a struct type is no definition, the variable is listed",
              ".c", "struct stat st;\n", "st");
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
 expect_names("U8 a variable's type on its own row is no definition, the variable is",
              ".c", "struct Big\nvar_x;\n", "var_x");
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

/* U9b: the letters between the dots of a Fortran operator belong to the
   operator, so a name that touches one is not joined to it as a qualified
   name (f.eq.g is the name f and the operator .eq., not a name with parts). */
static void row_u9b_dotted_operator(void)
{
 expect_names("U9b function f.eq.g lists f", ".f90", "function f.eq.g\n", "f");
 expect_names("U9b program p.and.q lists p", ".f90", "program p.and.q\n", "p");
 expect_names("U9b the same in fixed form", ".f", "      FUNCTION F.EQ.G\n", "F");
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
              "struct shown { int a; };\n", "x shown");
}

/* U18: the first branch of a preprocessor group is read, the others are
   skipped to the matching #endif, so a block opened in both branches does
   not leave the walk a level deep. */
static void row_u18_preprocessor_groups(void)
{
 expect_names("U18 a block opened in both branches, a function after the group", ".c",
              "#ifdef A\nint f(int a) {\n#else\nint f(long a) {\n#endif\n"
              " return 0;\n}\nint after(void) { return 1; }\n", "f after");
 expect_names("U18 an elif branch and nested groups are skipped", ".c",
              "#if A\nint one(void) {\n#elif B\nint two(void) {\n#else\n"
              "#ifdef C\nint three(void) {\n#endif\n#endif\n}\nint four(void) { }\n",
              "one four");
 expect_names("U18 a define in a skipped branch is no macro", ".c",
              "#ifndef X\n#define SHOWN 1\n#else\n#define HIDDEN 2\n#endif\n", "SHOWN");
}

/* U19: a call-shaped row before a definition (an annotation, an attribute)
   does not hide it; the rows of a K&R declaration or of a throws list do not
   restart the try. */
static void row_u19_rows_before_a_definition(void)
{
 expect_names("U19 a Java annotation with arguments above a class", ".java",
              "@Table(name = \"users\")\npublic class User {\n public void get() { }\n}\n",
              "User get");
 expect_names("U19 a Java annotation above a method", ".java",
              "class C {\n @SuppressWarnings(\"unchecked\")\n public void m() { }\n}\n",
              "C m");
 expect_names("U19 an attribute on its own row above a C function", ".c",
              "__attribute__((noreturn))\nvoid die(void) {\n}\n", "die");
 expect_names("U19 K&R parameter rows still list the function", ".c",
              "int knr(a, b)\n int a;\n char *b;\n{\n return a;\n}\n", "knr");
 expect_names("U19 a throws row still lists the method", ".java",
              "class Q {\n int g()\n  throws IOException\n { }\n}\n", "Q g");
 expect_names("U19 a noexcept trailer on its own row still lists the function", ".cpp",
              "void f()\n  noexcept(true)\n{\n}\n", "f");
 expect_names("U19 a requires trailer on its own row still lists the function", ".cpp",
              "void h(int a)\n  requires(true)\n{\n}\n", "h");
 expect_names("U19 an attribute after the type words, name on the next row", ".c",
              "static void __attribute__((noreturn))\ndie(void)\n{\n}\n", "die");
 expect_names("U19 an attribute before the type, name on the next row", ".c",
              "static __attribute__((unused))\nint g(void)\n{\n}\n", "g");
 expect_names("U19 an annotation after the modifier of a method", ".java",
              "class C {\n public @Deprecated(since = \"9\")\n void m() { }\n}\n",
              "C m");
 expect_names("U19 a macro call among the type words, name on the next row", ".c",
              "int EXPORT(x)\nmain2(void)\n{\n}\n", "main2");
 expect_names("U19 a noexcept trailer after a type-first name", ".cpp",
              "void\nf()\n  noexcept(true)\n{\n}\n", "f");
 expect_names("U19 a requires trailer after a template head", ".cpp",
              "template <class T>\nvoid\nq(T a)\n  requires(true)\n{\n}\n", "q");
}

/* U20: a star before a name in a declaration list. */
static void row_u20_star_in_lists(void)
{
 expect_names("U20 K&R with two starred parameters lists the function only", ".c",
              "int k_two(a, b) char *a, *b; {\n}\n", "k_two");
 expect_names("U20 a global pointer list", ".c", "char **pp, *q;\n", "pp q");
}

/* U21: a Java enum is listed with its members. */
static void row_u21_java_enum(void)
{
 expect_names("U21 a Java enum and its constants", ".java",
              "enum Color { RED, GREEN }\n", "Color RED GREEN");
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

/** Row @y of a text of one-line definitions, `int f<y>(void) { }`. */
static const unsigned char *definition_row(void *ud, int y, int *len)
{
 static char buf[48];

 (void) ud;
 *len = snprintf(buf, sizeof buf, "int f%d(void) { }", y);
 return (const unsigned char *) buf;
}

/** Scan @rows definitions with room for WPE_SYMBOLS_MAX; check how many are
    kept and whether the list says it was cut. */
static void expect_cap(const char *what, int rows, size_t want_n, int want_cut,
                       const char *want_last)
{
 static WpeSymbol out[WPE_SYMBOLS_MAX];
 int cut = -1;
 size_t n = wpe_symbols_scan(rule_for(".c"), definition_row, NULL, rows, out,
                             WPE_SYMBOLS_MAX, &cut);

 expect_int(what, (long) n, (long) want_n);
 expect_int(what, cut, want_cut);
 if (n)
  expect(what, out[n - 1].name, want_last);
 wpe_symbols_free(out, n);
}

/* U5: the list stops at WPE_SYMBOLS_MAX and says it was cut. */
static void row_u5_cap(void)
{
 expect_cap("U5 one more definition than the cap is cut", WPE_SYMBOLS_MAX + 1,
            WPE_SYMBOLS_MAX, 1, "f1999");
 expect_cap("U5 exactly the cap is not cut", WPE_SYMBOLS_MAX,
            WPE_SYMBOLS_MAX, 0, "f1999");
}

/** Scan @rows definitions into an array that grows, with room for @max; check
    how many are kept, whether the list says it was cut and the last name. */
static void expect_grow_cap(const char *what, int rows, size_t max,
                            size_t want_n, int want_cut, const char *want_last)
{
 WpeSymbol *out = NULL;
 int cut = -1;
 size_t n = wpe_symbols_scan_grow(rule_for(".c"), definition_row, NULL, rows,
                                  &out, max, &cut);

 expect_int(what, (long) n, (long) want_n);
 expect_int(what, cut, want_cut);
 if (n)
  expect(what, out[n - 1].name, want_last);
 wpe_symbols_free(out, n);
 free(out);
}

/* U5b: the growing list keeps the name at index max - 1 and cuts the one at
   index max, across the sizes it doubles through. */
static void row_u5b_grow_cap(void)
{
 expect_grow_cap("U5b the name at max - 1 is kept", 6, 6, 6, 0, "f5");
 expect_grow_cap("U5b the name at max is cut", 7, 6, 6, 1, "f5");
 expect_grow_cap("U5b a cap past the first growth", 201, 200, 200, 1, "f199");
}

/** A symbol for the merge rows, its name in new memory. */
static WpeSymbol make_symbol(const char *name, int line, int col, int tail)
{
 WpeSymbol s;

 s.name = strdup(name);
 s.line = line;
 s.col = col;
 s.tail = tail;
 s.kind = "function";
 return s;
}

/** "name:line:col" of each of @n symbols, one space between. */
static void places_of(const WpeSymbol *s, size_t n, char *buf, size_t size)
{
 size_t i;
 char one[128];

 buf[0] = '\0';
 for (i = 0; i < n; i++)
 {
  snprintf(one, sizeof one, "%s%s:%d:%d", i ? " " : "", s[i].name, s[i].line,
           s[i].col);
  strncat(buf, one, size - strlen(buf) - 1);
 }
}

/** Merge @mine (@n rows) with @theirs (@m rows) under @max; compare the places
    and the cut flag. */
static void expect_merge(const char *what, WpeSymbol *mine, size_t n,
                         WpeSymbol *theirs, size_t m, size_t max,
                         const char *want, int want_cut)
{
 WpeSymbol room[8];
 char got[NAMES_SIZE];
 int cut = -1;
 size_t k;

 for (k = 0; k < n; k++)
  room[k] = mine[k];
 n = wpe_symbols_merge(room, n, theirs, m, max, &cut);
 places_of(room, n, got, sizeof got);
 expect(what, got, want);
 expect_int(what, cut, want_cut);
 wpe_symbols_free(room, n);
 wpe_symbols_free(theirs, m);
}

/* U6: the merge is sorted, keeps one row per line and name, the server's row
   wins, a scan row the server did not give stays, and a scan row the server
   named elsewhere (a doc comment's first line) is dropped. */
static void row_u6_merge(void)
{
 WpeSymbol mine[3];
 WpeSymbol theirs[3];

 mine[0] = make_symbol("foo", 2, 4, 0);
 mine[1] = make_symbol("zed", 9, 0, 0);
 theirs[0] = make_symbol("foo", 2, 0, 0);
 theirs[1] = make_symbol("bar", 1, 0, 0);
 expect_merge("U6 sorted, the server's row wins, a scan row it lacks stays", mine, 2,
              theirs, 2, 8, "bar:1:0 foo:2:0 zed:9:0", 0);
 mine[0] = make_symbol("get", 5, 4, 0);
 theirs[0] = make_symbol("get", 3, 4, 0);
 expect_merge("U6 a scan row the server named on another line is dropped", mine, 1,
              theirs, 1, 8, "get:3:4", 0);
 mine[0] = make_symbol("Box::put", 4, 7, 5);
 theirs[0] = make_symbol("Box::put(int)", 4, 9, 0);
 theirs[1] = make_symbol("Box::put(char)", 8, 9, 0);
 expect_merge("U6 two server rows of one name stay two, the scan row goes", mine, 1,
              theirs, 2, 8, "Box::put(int):4:9 Box::put(char):8:9", 0);
 mine[0] = make_symbol("a", 1, 0, 0);
 mine[1] = make_symbol("b", 2, 0, 0);
 mine[2] = make_symbol("c", 3, 0, 0);
 expect_merge("U6 past the cap the list is cut and says so", mine, 3, theirs, 0, 2,
              "a:1:0 b:2:0", 1);
}

/* U13: the alias form names what it defines, in each of its three shapes, and
   the declaration after it is still found. */
static void row_u13_alias(void)
{
 expect_names("U13 a function-pointer typedef, then a struct and a function", ".c",
              "typedef int (*cb_t)(int);\nstruct s2 { int a; };\n"
              "static int fn(void) { return 0; }\n", "cb_t s2 fn");
 expect_names("U13 a pointer to an array", ".c", "typedef int (*arr_t)[4];\n",
              "arr_t");
 expect_names("U13 a function type", ".c", "typedef int fn_t(int);\n", "fn_t");
 expect_names("U13 rule 2 names the word before the group, not each name", ".c",
              "typedef int fn_t(int), x;\n", "fn_t");
 expect_names("U13 rule 3 passes over a dimension", ".c",
              "typedef int vec_t[N];\n", "vec_t");
 expect_names("U13 an anonymous struct", ".c", "typedef struct { int a; } td_anon;\n",
              "td_anon");
 expect_names("U13 two names in one statement", ".c", "typedef T a_t, *a_p;\n",
              "a_t a_p");
 expect_names("U13 a tag and its name", ".c",
              "typedef struct tag_s {\n int a;\n} tag_t;\n", "tag_s tag_t");
 expect_kinds("U13 the kind is typedef", ".c", "typedef T a_t;\n", "typedef");
}

/* U14: a global is listed as a variable; an extern, a local, a prototype, a
   field and a forward declaration are not; a language without the alias word
   lists none. */
static void row_u14_variables(void)
{
 expect_names("U14 every shape of global", ".c",
              "int a;\nint b = 1;\nint c[3];\nchar *d;\nint e, *f, g[2] = {1, 2};\n"
              "static const int h = 4;\nstruct st v;\nstruct p { int x; } p1;\n"
              "const char *names[] = { \"a\", \"b\" };\n",
              "a b c d e f g h v p p1 names");
 expect_names("U14 not an extern, a prototype, a local, a field, a forward declaration",
              ".c",
              "extern int e1;\nint proto(int);\nstruct fwd;\nint fn(void)\n{\n"
              " int local;\n static int s2 = 1;\n return 0;\n}\n"
              "struct S {\n int f;\n};\n", "fn S");
 expect_names("U14 not an extern", ".c", "extern int e1;\n", "");
 expect_names("U14 not a prototype", ".c", "int proto(int);\n", "");
 expect_names("U14 not a local", ".c", "int fn(void)\n{\n int local;\n}\n", "fn");
 expect_names("U14 not a field", ".c", "struct S {\n int f;\n};\n", "S");
 expect_kinds("U14 the kind is variable", ".c", "int a;\n", "variable");
 expect_names("U14 a language with no alias word lists no variable", ".java",
              "int loose;\n", "");
}

/* U15: the members of an enum are constants, with a name or without one, and a
   struct's block lists none. */
static void row_u15_enum_members(void)
{
 expect_names("U15 an enum with a name", ".c",
              "enum color { RED, GREEN = 2, BLUE };\n", "color RED GREEN BLUE");
 expect_kinds("U15 the kinds", ".c", "enum color { RED, GREEN };\n",
              "enum constant constant");
 expect_names("U15 an enum with no name", ".c", "enum { A, B };\n", "A B");
 expect_names("U15 a struct's block lists no constant", ".c",
              "struct S { int x, y; };\n", "S");
 expect_names("U15 variants with a payload", ".rs",
              "enum E { A(i32), B { x: i32 }, C }\n", "E A B C");
 expect_names("U15 enum class with a base", ".C", "enum class Col : int { R, G };\n",
              "Col R G");
}

/* The kinds the list shows are the word's own, or function. */
static void row_kinds(void)
{
 expect_kinds("the kind of each introducer", ".rs",
              "struct S { x: i32 }\nenum E { A }\ntrait T { }\nmod m { }\nfn f() { }\n",
              "struct enum constant trait module function");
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
 row_u5_cap();
 row_u5b_grow_cap();
 row_u6_merge();
 row_u7_case();
 row_u8_follower();
 row_u9_operator_word();
 row_u9b_dotted_operator();
 row_u10_not_a_definition();
 row_u11_name_before();
 row_u12_whole_name();
 row_u13_alias();
 row_u14_variables();
 row_u15_enum_members();
 row_u16_comment_across_rows();
 row_u18_preprocessor_groups();
 row_u19_rows_before_a_definition();
 row_u20_star_in_lists();
 row_u21_java_enum();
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
