/*
 * test_syntax_counts.c -- A syntax_def with a bad count must not decide how
 * much memory the editor takes.
 *
 * Each row writes a small syntax_def whose first language is well formed and
 * whose second language carries one bad count (negative, or far too large),
 * points XWPE_LIB at it and reads it through the real parser (WeSyntax.c,
 * with the stubs of tests/stub_synrow_parser.c).  The row passes when the
 * parser gives the second language up with an error box, keeps the first
 * language, and ends normally.  Every row runs in a child process, so a
 * crash or a sanitizer report is a failed row and not the end of the test.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include "linebuf.h"
#include "../edit.h"
#include "../WeExpArr.h"

extern int stub_syntax_errors;

/** The language every file starts with; it must survive a bad second one. */
#define GOOD_ENTRY \
 ".c\n2\nif else\n1\n&&\n~ /* */ // NULL \"'#\\\\  -1 -1 1000\n\n"

/** The tail of a second language after its two counts, well formed. */
#define ENTRY_TAIL "~ /* */ // NULL \"'#\\\\  -1 -1 1000\n"

struct row {
 const char *name;
 const char *second;
};

static const struct row rows[] = {
 {"reserved count -2", ".h\n-2\n0\n" ENTRY_TAIL},
 {"reserved count -1", ".h\n-1\n0\n" ENTRY_TAIL},
 {"reserved count 2147483647", ".h\n2147483647\n0\n" ENTRY_TAIL},
 {"reserved count above the maximum", ".h\n100001\n0\n" ENTRY_TAIL},
 {"long operator count -2", ".h\n0\n-2\n" ENTRY_TAIL},
 {"long operator count 2147483647", ".h\n0\n2147483647\n" ENTRY_TAIL},
 {"extension count 2147483647", "2147483647\n.h\n0\n0\n" ENTRY_TAIL},
 {"reserved count is not a number", ".h\nxx\n0\n" ENTRY_TAIL},
 /* A column beyond what an int holds: scanf would turn 4294967295 into -1
    (every byte a comment) or another number the user never wrote. */
 {"special column beyond an int", ".h\n0\n0\n~ /* */ // NULL \"'#\\\\  4294967295 -1 1000\n"},
 {"continue column beyond an int", ".h\n0\n0\n~ /* */ // NULL \"'#\\\\  -1 4294967295 1000\n"},
 {"comment column beyond an int", ".h\n0\n0\n~ /* */ // NULL \"'#\\\\  -1 -1 4294967295\n"},
 {"comment column below an int", ".h\n0\n0\n~ /* */ // NULL \"'#\\\\  -1 -1 -2147483649\n"},
};

/**
 * write_file - Put the two languages in @dir/syntax_def.
 * Return: 1 on success.
 */
static int write_file(const char *dir, const char *second)
{
 char path[512];
 FILE *f;

 snprintf(path, sizeof path, "%s/syntax_def", dir);
 f = fopen(path, "w");
 if (f == NULL)
  return 0;
 fputs(GOOD_ENTRY, f);
 fputs(second, f);
 return fclose(f) == 0;
}

/**
 * run_row - Read the file once, in this process.
 * Return: 0 when the bad language was given up, the good one kept.
 */
static int run_row(void)
{
 static ECNT cnt;

 WpeSyntaxReadFile(&cnt);
 if (stub_syntax_errors < 1)
  return 2;
 if (!WpeSyntaxDef || WpeExpArrayGetSize(WpeSyntaxDef) != 1)
  return 3;
 return 0;
}

/** Run one row in a child; return its exit status, or -1 on a signal. */
static int run_row_child(const char *dir)
{
 int status;
 pid_t pid;

 fflush(NULL);
 pid = fork();
 if (pid == 0) {
  setenv("XWPE_LIB", dir, 1);
  _exit(run_row());
 }
 if (pid < 0 || waitpid(pid, &status, 0) < 0)
  return -1;
 return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int main(void)
{
 char dir[] = "/var/tmp/syntax-counts.XXXXXX";
 char path[512];
 size_t i;
 int failures = 0;

 if (mkdtemp(dir) == NULL) {
  perror("mkdtemp");
  return 1;
 }
 for (i = 0; i < sizeof rows / sizeof rows[0]; i++) {
  int res = write_file(dir, rows[i].second) ? run_row_child(dir) : -2;

  if (res != 0) {
   printf("FAIL: %s (result %d)\n", rows[i].name, res);
   failures++;
  } else {
   printf("PASS: %s\n", rows[i].name);
  }
 }
 snprintf(path, sizeof path, "%s/syntax_def", dir);
 unlink(path);
 rmdir(dir);
 return failures != 0;
}
