/* test_checkheader.c                                     */
/* Copyright (C) 2026 Juan Manuel Mendez Rey              */
/* This is free software; you can redistribute it and/or  */
/* modify it under the terms of the                       */
/* GNU General Public License, see the file COPYING.      */

/* Which headers F9 looks at (we_headers.c, the editor's own look).  Each row
   writes a source, looks at it and compares the headers met, in their order. */

#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include "../we_headers.h"
#include "../we_progname.h"
#include "testdir.h"
#include "test_watchdog.h"

#define GUARD_S 60             /* a pipe opened by mistake hangs no longer than this */

static int tests_run = 0;
static int tests_passed = 0;

/* The fixtures live in a folder of the test's own working folder, which the user running the test owns.  A
   fixed name under /tmp belonged to whoever ran the test first: a folder of another user made every
   later run fail to open its files, and the missing file was written to as NULL. */
#define TDIR "xwpe_chktest.d"

#define MET_ROOM 1024
#define TEXT_ROOM 8192
#define LONG_BLANKS 300        /* more than a short line buffer holds */
#define LONG_LINE 10001        /* pairs of characters, more than any line buffer holds */

static char met[MET_ROOM];     /* the headers of the last look, a blank between two */
static int met_stop_after;     /* the save refuses the header after so many, or 0 */
static int met_count;

/** meet - The save of the look: note the header, write nothing. */
static int meet(void *who, const char *header)
{
 size_t have = strlen(met);

 (void)who;
 snprintf(met + have, sizeof met - have, "%s%s", have ? " " : "", header);
 met_count++;
 return met_stop_after && met_count >= met_stop_after ? -1 : 0;
}

static unsigned long long look_states;

/** look - Look at @source with the compile's @words; the number not read. */
static int look(const char *source, char *const *words, int n)
{
 WpeHeadersAsk ask;

 ask.words = words;
 ask.nwords = n;
 ask.save = meet;
 ask.silent = NULL;           /* no mount here falls silent */
 ask.who = NULL;
 ask.known = NULL;
 ask.answered = 0;
 met[0] = '\0';
 met_count = 0;
 look_states = WPE_HASH_START;
 return wpe_headers_look(source, &ask, &look_states);
}

static void check(const char *name, int ok)
{
 tests_run++;
 if (ok) { tests_passed++; printf("  PASS: %s\n", name); }
 else printf("  FAIL: %s (met \"%s\")\n", name, met);
}

static void write_file(const char *path, const char *content)
{
 FILE *f = fopen(path, "w");

 if (f == NULL)
 {
  printf("  FAIL: cannot write %s: %s\n", path, strerror(errno));
  exit(1);
 }
 fputs(content, f);
 fclose(f);
}

static void make_folder(const char *path)
{
 if (mkdir(path, 0755) != 0)
 {
  printf("  FAIL: cannot make %s: %s\n", path, strerror(errno));
  exit(1);
 }
}

static void setup_fixtures(void)
{
 if (chdir(TDIR) == 0 && chdir("..") != 0)
  exit(1);
 (void)test_dir_remove_tree(TDIR);
 make_folder(TDIR);
 if (chdir(TDIR) != 0)
 {
  printf("  FAIL: cannot enter %s: %s\n", TDIR, strerror(errno));
  exit(1);
 }
 make_folder("inc");
 make_folder("sys");
 make_folder("sub");
 write_file("real.h", "int x;\n");
 write_file("fake.h", "int fake;\n");
 write_file("guarded.h", "#ifndef GUARDED_H\n#define GUARDED_H\n#include \"real.h\"\n#endif\n");
 write_file("inc/i.h", "#include \"beside.h\"\n");
 write_file("inc/beside.h", "int b;\n");
 write_file("inc/both.h", "int i;\n");
 write_file("sys/both.h", "int s;\n");
 write_file("sub/real.h", "int sub;\n");
 write_file("self.h", "#include \"self.h\"\n");
 write_file("inc/next.h", "#include_next <next.h>\n");
 write_file("sys/next.h", "int n;\n");
}

typedef struct {
 const char *name;     /* what the row says      */
 const char *source;   /* the text of t.c        */
 const char *want;     /* the headers met        */
} LookRow;

static const LookRow rows[] = {
 { "a header in a line comment is not followed",
   "#include \"real.h\"\n// #include \"fake.h\"\n", "real.h" },
 { "a header in a block comment is not followed",
   "/* #include \"fake.h\" */\n#include \"real.h\"\n", "real.h" },
 { "nor one in a comment of several lines",
   "/*\n * #include \"fake.h\"\n#include \"fake.h\"\n */\n#include \"real.h\"\n", "real.h" },
 { "a comment closed at the line's start ends there",
   "/* text\n*/\n#include \"real.h\"\n", "real.h" },
 { "an include behind a comment is followed",
   "/**/ /* a */ # /* b */\n/***/ #include \"real.h\"\n", "real.h" },
 { "#if 0 hides a header",
   "#if 0\n#include \"fake.h\"\n#endif\n#include \"real.h\"\n", "real.h" },
 { "the #else of #if 0 does not",
   "#if 0\n#include \"fake.h\"\n#else\n#include \"real.h\"\n#endif\n", "real.h" },
 { "nor does its #elif",
   "#if 0\n#include \"fake.h\"\n#elif X\n#include \"real.h\"\n#endif\n", "real.h" },
 { "#if 0 hides what is inside of it",
   "#if 0\n#ifdef S\n#include \"fake.h\"\n#else\n#include \"fake.h\"\n#endif\n#endif\n#include \"real.h\"\n", "real.h" },
 { "a condition that only begins with 0 hides nothing",
   "#if 0 || X\n#include \"real.h\"\n#endif\n", "real.h" },
 { "#ifdef hides nothing, as no symbol is known",
   "#ifdef S\n#include \"fake.h\"\n#endif\n#include \"real.h\"\n", "fake.h real.h" },
 { "a guard hides nothing, and the header's own headers are met",
   "#include \"guarded.h\"\n", "guarded.h real.h" },
 { "the system's headers are not met",
   "#include <stdio.h>\n#include <stdlib.h>\n", "" },
 { "a source with no header meets none",
   "int main(void) { return 0; }\n", "" },
 { "a header that is not there is met under its name",
   "#include \"none.h\"\n", "none.h" },
 { "#elifdef and #elifndef end what #if 0 hides",
   "#if 0\n#elifdef X\n#include \"real.h\"\n#endif\n#if 0\n#elifndef X\n#include \"fake.h\"\n#endif\n", "real.h fake.h" },
 { "a comment that begins behind code hides its lines",
   "int x; /* old:\n#if 0\n#include \"fake.h\"\n*/\n#include \"real.h\"\n", "real.h" },
 { "a slash and a star in a text begin no comment",
   "char *s = \"/*\"; int c = '\"';\n#include \"real.h\"\n", "real.h" },
 { "nor in a text of several lines",
   "const char *s = u8R\"x(\n/* )\" )y\"\n)x\";\n#include \"real.h\"\n", "real.h" },
 { "nor in a header's name",
   "#include <sys/*.h>\n#include \"real.h\"\n", "real.h" },
 { "an include line may go on in the next",
   "#include \\\n\"real.h\"\n#inc\\\r\nlude \"fake.h\"\r\n", "real.h fake.h" },
 { "a line comment may too",
   "// text \\\n#include \"fake.h\"\n#include \"real.h\"\n", "real.h" },
 { "a mark before the first line hides nothing",
   "\xEF\xBB\xBF#include \"real.h\"\n", "real.h" },
 { "a last line with no end is read",
   "int x;\n#include \"real.h\"", "real.h" },
 { "#import and #embed read a file",
   "#import \"real.h\"\nchar b[] = {\n#embed \"fake.h\"\n};\n", "real.h fake.h" },
 { "a header named by a macro is met",
   "#define OTHER \"fake.h\"\n#define H NAMED\n#include H\n#define NAMED \"real.h\"\n", "real.h" },
 { "macros that name each other end",
   "#define A B\n#define B A\n#include A\n#include \"real.h\"\n", "real.h" },
 { "a header that includes itself is read once",
   "#include \"self.h\"\n#include \"real.h\"\n", "self.h real.h" },
 { "blanks behind the \\ still join two lines",
   "#include \\ \t\n\"real.h\"\n", "real.h" },
 { "%: is another spelling of #",
   "%:include \"real.h\"\n", "real.h" },
 { "a ' between digits begins no text",
   "int n = 1'000; /* old:\n#if 0\n*/\n#include \"real.h\"\n", "real.h" },
};

static void test_rows(void)
{
 size_t k;

 for (k = 0; k < sizeof rows / sizeof rows[0]; k++)
 {
  write_file("t.c", rows[k].source);
  check(rows[k].name, look("t.c", NULL, 0) == 0 && !strcmp(met, rows[k].want));
 }
}

static void test_a_long_line(void)
{
 char text[TEXT_ROOM];

 snprintf(text, sizeof text, "#include %*s\"real.h\"\n", LONG_BLANKS, "");
 write_file("t.c", text);
 (void)look("t.c", NULL, 0);
 check("a long include line is read whole", !strcmp(met, "real.h"));
}

/** test_what_leaves_a_doubt - Lines the look cannot follow: the source is compiled. */
static void test_what_leaves_a_doubt(void)
{
 write_file("t.c", "#define NAME(x) <x>\n#include NAME(real.h)\n");
 check("a macro with arguments leaves a doubt", look("t.c", NULL, 0) != 0);
 write_file("t.c", "#define H NAME(real.h)\n#include H\n");
 check("so does one behind another macro", look("t.c", NULL, 0) != 0);
 write_file("t.c", "char *s = R\"(/*\";\n#include \"real.h\"\n");
 check("so does a raw string with no end", look("t.c", NULL, 0) != 0);
 write_file("t.c", "#define F(x) x\nint a = F(1);\n#include \"real.h\"\n");
 check("a macro no include line names leaves none", look("t.c", NULL, 0) == 0);
}

/** test_a_link_to_a_header - Its text is looked at from each folder it is named in. */
static void test_a_link_to_a_header(void)
{
 make_folder("far");
 write_file("far/up.h", "#include \"near.h\"\n");
 write_file("far/near.h", "int f;\n");
 write_file("near.h", "int n;\n");
 if (symlink("far/up.h", "up.h") != 0 || symlink(".", "loop") != 0)
  exit(1);
 write_file("t.c", "#include \"up.h\"\n#include \"far/up.h\"\n");
 (void)look("t.c", NULL, 0);
 check("what stands beside the link and beside the file is met",
       strstr(met, " near.h") && strstr(met, "far/near.h"));
 write_file("round.h", "#include \"loop/round.h\"\n");
 write_file("t.c", "#include \"round.h\"\n");
 (void)look("t.c", NULL, 0);
 check("a folder that leads to itself ends the look", met_count == 2);
}

#define HEADERS_PAIRED 12
#define HEADER_NAME_ROOM 32
#define A_SECOND 1700000000

/** date_header - Give the header @name the date @when and @part of a second. */
static void date_header(const char *name, time_t when, long part)
{
 struct timespec times[2] = { { when, part }, { when, part } };

 if (utimensat(AT_FDCWD, name, times, 0) != 0)
  exit(1);
}

/** hash_now - The hash of a look at t.c. */
static unsigned long long hash_now(void)
{
 (void)look("t.c", NULL, 0);
 return look_states;
}

/** date_pair - Date two of the headers of a pair, and have t.c include both. */
static unsigned long long date_pair(const char *a, const char *b, long part)
{
 char text[2 * HEADER_NAME_ROOM + 32];

 snprintf(text, sizeof text, "#include \"%s\"\n#include \"%s\"\n", a, b);
 write_file("t.c", text);
 date_header(a, A_SECOND, part);
 date_header(b, A_SECOND, part);
 return hash_now();
}

/** test_two_headers_changed_together - Their changes do not cancel in the hash. */
static void test_two_headers_changed_together(void)
{
 char names[HEADERS_PAIRED][HEADER_NAME_ROOM];
 int i, k, same = 0;

 for (i = 0; i < HEADERS_PAIRED; i++)
 {
  snprintf(names[i], sizeof names[i], "pair%d.h", i);
  write_file(names[i], "int x;\n");
 }
 for (i = 0; i < HEADERS_PAIRED; i++)
  for (k = 0; k < i; k++)
   same += date_pair(names[i], names[k], 5) == date_pair(names[i], names[k], 6);
 check("two headers a little newer always give another hash", same == 0);
}

/** test_two_names_of_one_file - Which name is met first does not count. */
static void test_two_names_of_one_file(void)
{
 unsigned long long before;

 if (symlink("real.h", "also.h") != 0)
  exit(1);
 write_file("t.c", "#include \"real.h\"\n#include \"also.h\"\n");
 before = hash_now();
 write_file("t.c", "#include \"also.h\"\n#include \"real.h\"\n");
 check("two names of one file give one hash in any order", hash_now() == before);
}

static int saves_left;         /* how often write_header still finds an edit */

/** write_header - A save that writes real.h, once. */
static int write_header(void *who, const char *header)
{
 (void)who;
 if (strcmp(header, "real.h") || saves_left-- <= 0)
  return 0;
 write_file("real.h", "#include \"fake.h\"\nint saved_now;\n");
 return 1;
}

/** test_looks_that_share - The sources of one build: the same answer as without sharing. */
static void test_looks_that_share(void)
{
 WpeHeadersKnown *known = NULL;
 WpeHeadersAsk ask = { NULL, 0, write_header, NULL, NULL, &known };
 unsigned long long shared = WPE_HASH_START, alone = WPE_HASH_START, first = WPE_HASH_START;

 write_file("t.c", "#include \"guarded.h\"\n#include \"fake.h\"\n");
 write_file("u.c", "#include \"real.h\"\n");
 saves_left = 1;
 (void)wpe_headers_look("t.c", &ask, &first);
 (void)wpe_headers_look("u.c", &ask, &shared);
 wpe_headers_forget(&known);
 (void)wpe_headers_look("u.c", &ask, &alone);
 check("a header read for another source gives the same hash", shared == alone);
 alone = WPE_HASH_START;
 wpe_headers_forget(&known);
 (void)wpe_headers_look("t.c", &ask, &alone);
 check("a save in the look gives the hash of the next one", first == alone);
 wpe_headers_forget(&known);
 write_file("real.h", "int x;\n");
}

#define WORDS(w) (w), (int)(sizeof (w) / sizeof (w)[0])

static void test_folders_of_the_compile(void)
{
 static char *const none[] = { "gcc", "-c" };
 static char *const joined[] = { "gcc", "-Iinc" };
 static char *const apart[] = { "gcc", "-I", "inc" };
 static char *const order[] = { "gcc", "-isystem", "sys", "-Iinc" };
 static char *const twice[] = { "gcc", "-I./sys", "-Iinc", "-isystem", "sys" };
 static char *const quote[] = { "gcc", "-Iinc", "-iquote", "sys" };
 static char *const before[] = { "gcc", "-include", "inc/beside.h" };
 static char *const attached[] = { "gcc", "-includeinc/beside.h" };
 static char *const both[] = { "gcc", "-Iinc", "-Isys" };
 static char *const defined[] = { "gcc", "-DCONF=\"real.h\"" };

 write_file("t.c", "#include \"i.h\"\n");
 (void)look("t.c", WORDS(none));
 check("a header of no folder keeps its name", !strcmp(met, "i.h"));
 (void)look("t.c", WORDS(joined));
 check("-Iinc is searched", !strcmp(met, "inc/i.h inc/beside.h"));
 (void)look("t.c", WORDS(apart));
 check("-I inc is searched", !strcmp(met, "inc/i.h inc/beside.h"));
 write_file("t.c", "#include <both.h>\n");
 (void)look("t.c", WORDS(order));
 check("-I is searched before -isystem", !strcmp(met, "inc/both.h"));
 (void)look("t.c", WORDS(quote));
 check("-iquote is not for <name>", !strcmp(met, "inc/both.h"));
 (void)look("t.c", WORDS(twice));
 check("a folder of -I that is one of -isystem too has the later place", strstr(met, "inc/both.h") != NULL);
 write_file("t.c", "#include \"both.h\"\n");
 (void)look("t.c", WORDS(quote));
 check("-iquote is searched before -I", !strcmp(met, "sys/both.h"));
 write_file("sub/t.c", "#include \"real.h\"\n");
 (void)look("sub/t.c", WORDS(joined));
 check("the source's own folder is searched first", !strcmp(met, "sub/real.h"));
 write_file("t.c", "int x;\n");
 (void)look("t.c", WORDS(before));
 check("a header of -include is met", !strcmp(met, "inc/beside.h"));
 (void)look("t.c", WORDS(attached));
 check("so is one written right behind it", !strcmp(met, "inc/beside.h"));
 write_file("t.c", "#include <next.h>\n");
 (void)look("t.c", WORDS(both));
 check("#include_next leads to the next folder's", strstr(met, "sys/next.h") != NULL);
 write_file("t.c", "#include CONF\n");
 (void)look("t.c", WORDS(defined));
 check("a header named by -D is met", !strcmp(met, "real.h"));
}

/** test_folders_of_the_environment - The compiler reads these as folders too. */
static void test_folders_of_the_environment(void)
{
 static char *const system[] = { "gcc", "-isystem", "sys" };
 static char *const user[] = { "gcc", "-Isys" };

 write_file("t.c", "#include <both.h>\n");
 setenv("CPATH", "none:inc", 1);
 (void)look("t.c", WORDS(system));
 check("CPATH is searched before -isystem", !strcmp(met, "inc/both.h"));
 (void)look("t.c", WORDS(user));
 check("and behind -I", !strcmp(met, "sys/both.h"));
 write_file("t.c", "#include <real.h>\n");
 setenv("CPATH", "none:", 1);
 (void)look("t.c", NULL, 0);
 check("an empty name in it is the working folder", !strcmp(met, "./real.h"));
 unsetenv("CPATH");
 setenv("C_INCLUDE_PATH", "sub", 1);
 (void)look("t.c", NULL, 0);
 check("C_INCLUDE_PATH is searched", !strcmp(met, "sub/real.h"));
 unsetenv("C_INCLUDE_PATH");
}

/** test_odd_bytes - A NUL byte and a line of any length hide nothing below them. */
static void test_odd_bytes(void)
{
 static const char nul[] = "/* a\0 */\n#include \"real.h\"\n";
 FILE *f = fopen("t.c", "w");
 int i;

 if (!f)
  exit(1);
 fwrite(nul, 1, sizeof nul - 1, f);
 fclose(f);
 (void)look("t.c", NULL, 0);
 check("a NUL byte in a comment hides nothing", !strcmp(met, "real.h"));
 if ((f = fopen("t.c", "w")) == NULL)
  exit(1);
 for (i = 0; i < LONG_LINE; i++)
  fputs(i ? "* " : "/*", f);
 fputs("*/\n#include \"real.h\"\n", f);
 fclose(f);
 (void)look("t.c", NULL, 0);
 check("nor does a comment line of any length", !strcmp(met, "real.h"));
}

static void test_states(void)
{
 unsigned long long first;

 write_file("t.c", "#include \"real.h\"\n#include \"late.h\"\n");
 (void)look("t.c", NULL, 0);
 first = look_states;
 (void)look("t.c", NULL, 0);
 check("nothing changed gives one hash", look_states == first);
 write_file("real.h", "int longer_than_before;\n");
 (void)look("t.c", NULL, 0);
 check("a changed header gives another", look_states != first);
 first = look_states;
 write_file("late.h", "int late;\n");
 (void)look("t.c", NULL, 0);
 check("so does a header made later", look_states != first);
}

static void test_a_refused_save_ends_the_look(void)
{
 write_file("t.c", "#include \"real.h\"\n#include \"fake.h\"\n");
 met_stop_after = 1;
 (void)look("t.c", NULL, 0);
 met_stop_after = 0;
 check("after a No no other header is asked about", !strcmp(met, "real.h"));
}

static void test_a_header_that_cannot_be_read(void)
{
 write_file("t.c", "#include \"pipe.h\"\n");
 if (mkfifo("pipe.h", 0600) != 0)
 {
  printf("  SKIP: no pipe can be made here: %s\n", strerror(errno));
  return;
 }
 check("a pipe under a header's name is counted, not read", look("t.c", NULL, 0) == 1);
}

/** same - Look at t.c with two commands: the same headers, in the same order? */
static int same(char *const *words, int n, char *const *as, int m)
{
 char first[MET_ROOM];

 (void)look("t.c", as, m);
 snprintf(first, sizeof first, "%s", met);
 (void)look("t.c", words, n);
 return !strcmp(first, met);
}

/** test_long_options - The long spellings count as the short ones. */
static void test_long_options(void)
{
 static char *const folder[] = { "gcc", "-Iinc" };
 static char *const folder_long[] = { "gcc", "--include-directory=inc" };
 static char *const folder_apart[] = { "gcc", "--include-directory", "inc" };
 static char *const after[] = { "gcc", "-idirafter", "inc" };
 static char *const after_long[] = { "gcc", "--include-directory-after=inc" };
 static char *const file[] = { "gcc", "-include", "real.h" };
 static char *const file_long[] = { "gcc", "--include=real.h" };
 static char *const file_apart[] = { "gcc", "--include", "real.h" };
 static char *const macros[] = { "gcc", "-imacros", "real.h" };
 static char *const macros_long[] = { "gcc", "--imacros=real.h" };
 static char *const define[] = { "gcc", "-DH=\"real.h\"" };
 static char *const define_long[] = { "gcc", "--define-macro=H=\"real.h\"" };

 write_file("t.c", "#include \"i.h\"\n");
 check("--include-directory=", same(WORDS(folder_long), WORDS(folder)));
 check("--include-directory and the next word", same(WORDS(folder_apart), WORDS(folder)));
 check("--include-directory-after=", same(WORDS(after_long), WORDS(after)));
 write_file("t.c", "int x;\n");
 check("--include=", same(WORDS(file_long), WORDS(file)) && !strcmp(met, "real.h"));
 check("--include and the next word", same(WORDS(file_apart), WORDS(file)));
 check("--imacros=", same(WORDS(macros_long), WORDS(macros)) && !strcmp(met, "real.h"));
 write_file("t.c", "#include H\n");
 check("--define-macro=", same(WORDS(define_long), WORDS(define)) && !strcmp(met, "real.h"));
}

/** test_words_for_the_preprocessor - Words the driver hands on. */
static void test_words_for_the_preprocessor(void)
{
 static char *const folder[] = { "gcc", "-Wp,-Iinc" };
 static char *const file[] = { "gcc", "-Wp,-include,real.h" };
 static char *const handed[] = { "gcc", "-Xpreprocessor", "-include", "-Xpreprocessor", "real.h" };

 write_file("t.c", "#include \"i.h\"\n");
 (void)look("t.c", WORDS(folder));
 check("-Wp,-Iinc is searched", !strcmp(met, "inc/i.h inc/beside.h"));
 write_file("t.c", "int x;\n");
 (void)look("t.c", WORDS(file));
 check("-Wp,-include,FILE is met", !strcmp(met, "real.h"));
 (void)look("t.c", WORDS(handed));
 check("so is one behind -Xpreprocessor", !strcmp(met, "real.h"));
}

/** test_a_response_file - The words of @file count, also of one inside it. */
static void test_a_response_file(void)
{
 static char *const one[] = { "gcc", "@flags" };
 static char *const nested[] = { "gcc", "@outer" };
 static char *const round[] = { "gcc", "@round" };
 static char *const gone[] = { "gcc", "@nothing", "-Iinc" };
 static char *const folder[] = { "gcc", "@inc" };
 static char *const pipe_[] = { "gcc", "@pipe.flags" };
 static char *const big[] = { "gcc", "@big" };
 static char *const many[] = { "gcc", "@many" };
 char *text;
 size_t i, size = (size_t)2 << 20;

 make_folder("with blank");
 write_file("with blank/q.h", "int q;\n");
 write_file("flags", "-Iinc\n\t-I 'with blank'  -Dunused=\\\"x\\\"\n");
 write_file("t.c", "#include \"i.h\"\n#include <q.h>\n");
 check("a response file leaves no doubt", look("t.c", WORDS(one)) == 0);
 check("its folders are searched, a quoted one too",
       strstr(met, "inc/i.h") && strstr(met, "with blank/q.h"));
 check("the file is met itself", strstr(met, "flags") != NULL);
 write_file("outer", "@flags\n");
 (void)look("t.c", WORDS(nested));
 check("so is what a file inside a file names", strstr(met, "inc/i.h") && strstr(met, "flags"));
 write_file("t.c", "#include \"i.h\"\n");
 write_file("round", "-Iinc @round @round\n");
 check("a file that names itself leaves a doubt", look("t.c", WORDS(round)) != 0);
 check("a missing one is met under its name, with no doubt",
       look("t.c", WORDS(gone)) == 0 && strstr(met, "nothing") && strstr(met, "inc/i.h"));
 write_file("t.c", "int x;\n");
 check("a folder as one leaves a doubt", look("t.c", WORDS(folder)) != 0);
 if (mkfifo("pipe.flags", 0600) == 0)
  check("a pipe as one is not read", look("t.c", WORDS(pipe_)) != 0);
 if ((text = malloc(size + 1)) == NULL)
  exit(1);
 memset(text, ' ', size);
 text[size] = '\0';
 write_file("big", text);
 check("one over the size bound leaves a doubt", look("t.c", WORDS(big)) != 0);
 for (i = 0; i < 100000; i += 2)
  memcpy(text + i, "a ", 2);
 text[i] = '\0';
 write_file("many", text);
 check("one with too many words leaves a doubt", look("t.c", WORDS(many)) != 0);
 free(text);
}

/** test_a_response_file_changes - Its own change counts as a header's. */
static void test_a_response_file_changes(void)
{
 static char *const one[] = { "gcc", "@changes" };
 unsigned long long first, second;

 write_file("changes", "-Iinc\n");
 write_file("t.c", "int x;\n");
 (void)look("t.c", WORDS(one));
 first = look_states;
 write_file("changes", "-Iinc -Isys\n");
 (void)look("t.c", WORDS(one));
 second = look_states;
 check("a changed response file gives a new hash", first != second);
 if (unlink("changes") != 0)
  exit(1);
 (void)look("t.c", WORDS(one));
 check("so does a removed one", look_states != second);
}

/** test_a_package_takes_the_users_header - A macro's header the package includes. */
static void test_a_package_takes_the_users_header(void)
{
 static char *const found[] = { "gcc", "-isystem", "/usr/include", "-Iinc", "-DCONF=<beside.h>" };
 static char *const unfound[] = { "gcc", "-Iinc", "-DCONF=<beside.h>" };
 static char *const quoted[] = { "gcc", "-DCONF=\"real.h\"" };

 write_file("t.c", "#include <stdio.h>\n");
 (void)look("t.c", WORDS(found));
 check("the header of -D is met beside a package's header", strstr(met, "inc/beside.h") != NULL);
 (void)look("t.c", WORDS(unfound));
 check("so it is beside one of the compiler's own folders", strstr(met, "inc/beside.h") != NULL);
 (void)look("t.c", WORDS(quoted));
 check("so is a quoted one", strstr(met, "real.h") != NULL);
 write_file("own.h", "#define OWN \"real.h\"\n");
 write_file("t.c", "#include \"own.h\"\n#include <stdio.h>\n");
 (void)look("t.c", NULL, 0);
 check("so is a macro of the user's header", strstr(met, "real.h") != NULL);
 write_file("t.c", "int x;\n");
 (void)look("t.c", WORDS(unfound));
 check("without a package's header it is not", strstr(met, "beside.h") == NULL);
}

/** test_a_macro_that_names_no_header - A string that is no header's name. */
static void test_a_macro_that_names_no_header(void)
{
 static char *const words[] = { "gcc", "-DPROG=\"demo\"" };
 unsigned long long first;

 write_file("demo", "one\n");
 write_file("t.c", "#include <stdio.h>\n");
 (void)look("t.c", WORDS(words));
 first = look_states;
 write_file("demo", "one and two\n");
 (void)look("t.c", WORDS(words));
 check("the change of a file a string names changes nothing",
       first == look_states && strstr(met, "demo") == NULL);
}

int main(void)
{
 test_watchdog_arm("test_checkheader", GUARD_S);
 setup_fixtures();

 test_rows();
 test_a_long_line();
 test_what_leaves_a_doubt();
 test_a_link_to_a_header();
 test_two_headers_changed_together();
 test_two_names_of_one_file();
 test_looks_that_share();
 test_folders_of_the_compile();
 test_folders_of_the_environment();
 test_odd_bytes();
 test_states();
 test_a_refused_save_ends_the_look();
 test_a_header_that_cannot_be_read();
 test_long_options();
 test_words_for_the_preprocessor();
 test_a_response_file();
 test_a_response_file_changes();
 test_a_package_takes_the_users_header();
 test_a_macro_that_names_no_header();

 printf("\n%d/%d tests passed\n", tests_passed, tests_run);
 if (chdir("..") == 0)
  (void)test_dir_remove_tree(TDIR);
 return tests_passed == tests_run ? 0 : 1;
}
