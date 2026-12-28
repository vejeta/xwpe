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
 ask.who = NULL;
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

#define WORDS(w) (w), (int)(sizeof (w) / sizeof (w)[0])

static void test_folders_of_the_compile(void)
{
 static char *const none[] = { "gcc", "-c" };
 static char *const joined[] = { "gcc", "-Iinc" };
 static char *const apart[] = { "gcc", "-I", "inc" };
 static char *const order[] = { "gcc", "-isystem", "sys", "-Iinc" };
 static char *const quote[] = { "gcc", "-Iinc", "-iquote", "sys" };
 static char *const before[] = { "gcc", "-include", "inc/beside.h" };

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
 write_file("t.c", "#include \"both.h\"\n");
 (void)look("t.c", WORDS(quote));
 check("-iquote is searched before -I", !strcmp(met, "sys/both.h"));
 write_file("sub/t.c", "#include \"real.h\"\n");
 (void)look("sub/t.c", WORDS(joined));
 check("the source's own folder is searched first", !strcmp(met, "sub/real.h"));
 write_file("t.c", "int x;\n");
 (void)look("t.c", WORDS(before));
 check("a header of -include is met", !strcmp(met, "inc/beside.h"));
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

int main(void)
{
 test_watchdog_arm("test_checkheader", GUARD_S);
 setup_fixtures();

 test_rows();
 test_a_long_line();
 test_folders_of_the_compile();
 test_states();
 test_a_refused_save_ends_the_look();
 test_a_header_that_cannot_be_read();

 printf("\n%d/%d tests passed\n", tests_passed, tests_run);
 if (chdir("..") == 0)
  (void)test_dir_remove_tree(TDIR);
 return tests_passed == tests_run ? 0 : 1;
}
