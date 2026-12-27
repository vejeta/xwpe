/* test_winlife_poison.c -- the poison on a window that ended (we_winkind.c).
 * Built with -fsanitize=address, because the poison is a sanitizer feature
 * and the plain unit (test_winkind) cannot see it.  Exit status 77 (skipped)
 * when this build has no sanitizer.
 *
 * What the user gets behind each row: a window that was closed is poisoned
 * until the editor's loop turns, so any code that still reads it is reported
 * with a stack by the test layer, instead of silently reading another
 * window's memory; and the one question that is always legal, whether the
 * window is still open, does not trip it.
 *
 *  L0a  reading a field of an ended window is reported as a use after poison;
 *  L0b  closing an ended window again and asking is_open are not reported;
 *  L0c  after the reap nothing is left to report.
 *
 * Each row runs in a child, because the first report ends the process.  The
 * parent reads what the child wrote on its error output.
 */
#include <stdio.h>
#include "linebuf.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>

#include "../edit.h"
#include "../we_winkind.h"
#include "../we_sanitize.h"

#define EXIT_SKIPPED 77
#define REPORT_SIZE 8192
#define POISON_REPORT "use-after-poison"
#define SANITIZER_MARK "AddressSanitizer"

/* No leak report (the rows end on purpose with a window on the desk), and an
   ordinary exit after a report so the parent can read it. */
const char *__asan_default_options(void)
{
 return("detect_leaks=0:abort_on_error=0");
}

static int fails;
static ECNT desk;
static FENSTER *clipboard;
static FENSTER *window;

static void chk(const char *what, int ok)
{
 if (!ok)
 {
  printf("FAIL: %s\n", what);
  fails++;
 }
}

/**
 * chk_names - Check that @report names @function in its stack.
 *
 * Which frames a sanitizer can name depends on the system's symbolizer: gcc's
 * runtime on FreeBSD without procfs names none at all, every frame is a
 * module and an offset.  A report with no named frame ("#0 0x... in name")
 * cannot be asked for this one, and the row says so; the poison itself is
 * held by the other checks.  Where any frame is named, @function has to be.
 */
static void chk_names(const char *what, const char *report, const char *function)
{
 int found = strstr(report, function) != NULL;

 if (strstr(report, " in ") == NULL)
 {
  printf("note: %s: not asked, this sanitizer names no function\n", what);
  return;
 }
 chk(what, found);
 if (!found)
  printf("the report was:\n%s\n", report);
}

/* A desk of the clipboard and one window on it, both from the allocator. */
static void desk_make(void)
{
 memset(&desk, 0, sizeof(desk));
 clipboard = calloc(1, sizeof(FENSTER));
 window = calloc(1, sizeof(FENSTER));
 clipboard->ed = &desk;
 window->ed = &desk;
 window->dtmd = DTMD_NORMAL;
 window->winnum = 1;
 desk.f[0] = clipboard;
 desk.f[1] = window;
 desk.edt[1] = 1;
 desk.mxedt = 1;
}

/* Child row L0a: end the window, then read it. */
static int child_read_ended(void)
{
 volatile int number;

 desk_make();
 (void)e_window_close(window);
 number = window->winnum;
 (void)number;
 return(0);
}

/* Child row L0b: end it, close it again, ask whether it is open. */
static int child_judge_ended(void)
{
 desk_make();
 (void)e_window_close(window);
 if (e_window_close(window) != WPE_CLOSE_GONE)
  return(1);
 if (e_window_is_open(&desk, window))
  return(2);
 return(0);
}

/* Child row L0c: end it and reap: the address is freed, never read. */
static int child_reap_ended(void)
{
 desk_make();
 (void)e_window_close(window);
 e_window_reap(&desk);
 return(0);
}

/* Child row L0d: memory for the ended list is out.  The window is kept and
   counted, and after the reap a read of it is still the poison's report, not
   a read of freed memory. */
static int child_lost_window(void)
{
 volatile int number;

 desk_make();
 e_window_park_failure_force(1);
 (void)e_window_close(window);
 e_window_reap(&desk);
 if (e_window_ended_lost() != 1)
  return(1);
 number = window->winnum;
 (void)number;
 return(0);
}

/* Run @row in a child; return its exit status (or -1 for a signal) and its
   error output in @report. */
static int run_row(int (*row)(void), char *report, size_t size)
{
 int fd[2];
 int status;
 ssize_t got;
 size_t used = 0;
 pid_t pid;

 report[0] = '\0';
 if (pipe(fd) != 0)
  return(-1);
 pid = fork();
 if (pid == 0)
 {
  close(fd[0]);
  dup2(fd[1], STDERR_FILENO);
  _exit(row());
 }
 close(fd[1]);
 while (used + 1 < size && (got = read(fd[0], report + used, size - used - 1)) > 0)
  used += (size_t)got;
 report[used] = '\0';
 close(fd[0]);
 if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status))
  return(-1);
 return(WEXITSTATUS(status));
}

int main(void)
{
#if !defined(WPE_WINDOW_POISON)
 printf("test_winlife_poison: skipped, not built with a sanitizer\n");
 return(EXIT_SKIPPED);
#else
 char report[REPORT_SIZE];
 int status;

 status = run_row(child_read_ended, report, sizeof(report));
 chk("L0a the read of an ended window ends the child", status != 0);
 chk("L0a the report names a use after poison", strstr(report, POISON_REPORT) != NULL);
 chk("L0a the report is the sanitizer's", strstr(report, SANITIZER_MARK) != NULL);
 chk_names("L0a the stack names the row's own function", report, "child_read_ended");

 status = run_row(child_judge_ended, report, sizeof(report));
 chk("L0b judging an ended window ends cleanly", status == 0);
 chk("L0b and reports nothing", strstr(report, SANITIZER_MARK) == NULL);

 status = run_row(child_reap_ended, report, sizeof(report));
 chk("L0c the reap ends cleanly", status == 0);
 chk("L0c and reports nothing", strstr(report, SANITIZER_MARK) == NULL);

 status = run_row(child_lost_window, report, sizeof(report));
 chk("L0d the read of a kept window ends the child", status != 0);
 chk("L0d it is the poison that reports, not freed memory",
     strstr(report, POISON_REPORT) != NULL && strstr(report, "heap-use-after-free") == NULL);
 chk_names("L0d the lost window was counted before the read", report, "child_lost_window");

 if (fails == 0)
  printf("test_winlife_poison: all checks passed\n");
 else
  printf("test_winlife_poison: %d check(s) failed\n", fails);
 return(fails == 0 ? 0 : 1);
#endif
}
