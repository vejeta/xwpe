/* test_tool_say.h -- run an external build or setup tool for a test and say
 * why it failed.
 *
 * A test that needs a tool's own setup (a Scala build server's first
 * compile, `go mod init`) runs it before the part it measures.  Throwing the
 * tool's output away left a failure that read the same whether the tool ran
 * out of time on a loaded machine or stopped on an error of its own.  The
 * output goes to a file in the test's folder; on failure the caller gets one
 * message with the exit status decoded and the last lines of that output.
 *
 * Static inline, libc only.  Include <stdio.h>, <stdlib.h> and <string.h>
 * first.
 */
#ifndef TEST_TOOL_SAY_H
#define TEST_TOOL_SAY_H

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#define TOOL_SAY_LOG_NAME "/.tool-say.log"
#define TOOL_SAY_TAIL_LINES 8      /* last lines of the output a failure shows */
#define TOOL_SAY_TAIL_BYTES 2048   /* read at most this much from the end */
#define TOOL_SAY_PATH_SIZE 1024
#define TOOL_SAY_CMD_SIZE 2048
#define TOOL_SAY_TIMED_OUT 124     /* what timeout(1) exits with */
#define TOOL_SAY_SHELL_SIGNAL 128  /* a shell reports a signal as 128 + n */

/**
 * tool_say_tail - The last lines of a tool's output file.
 * @log: path of the output file.
 * @out: receives the lines, NUL ended, without the final newline.
 * @n: size of @out.
 *
 * What the user gets: a failed warm-up shows the compiler's last words, not
 * a screen of its start-up chatter.  At most TOOL_SAY_TAIL_LINES lines and
 * TOOL_SAY_TAIL_BYTES bytes.  An empty or missing file gives "(no output)".
 */
static inline void tool_say_tail(const char *log, char *out, size_t n)
{
 char buf[TOOL_SAY_TAIL_BYTES + 1];
 FILE *f = fopen(log, "r");
 size_t got = 0;
 char *start;
 int lines = 0;

 out[0] = '\0';
 if (f != NULL)
 {
  if (fseek(f, 0, SEEK_END) == 0)
  {
   long size = ftell(f);
   long from = size > TOOL_SAY_TAIL_BYTES ? size - TOOL_SAY_TAIL_BYTES : 0;

   if (size > 0 && fseek(f, from, SEEK_SET) == 0)
    got = fread(buf, 1, TOOL_SAY_TAIL_BYTES, f);
  }
  fclose(f);
 }
 buf[got] = '\0';
 while (got > 0 && (buf[got - 1] == '\n' || buf[got - 1] == '\r'))
  buf[--got] = '\0';
 if (got == 0)
 {
  snprintf(out, n, "(no output)");
  return;
 }
 start = buf + got;
 while (start > buf)
 {
  if (start[-1] == '\n' && ++lines == TOOL_SAY_TAIL_LINES)
   break;
  start--;
 }
 snprintf(out, n, "%s", start);
}

/**
 * tool_say_decode - Say how a tool ended, from system()'s status.
 * @status: the value system() returned.
 * @timeout_s: the bound the tool ran under.
 * @out: receives the words.
 * @n: size of @out.
 *
 * Exit 124 is "timed out after N s"; a signal is named; any other exit is
 * its number.  A shell reports a signalled child as 128 plus the number, so
 * that form is named too.
 */
static inline void tool_say_decode(int status, int timeout_s, char *out, size_t n)
{
 int code;

 if (status == -1)
  snprintf(out, n, "could not be started");
 else if (WIFSIGNALED(status))
  snprintf(out, n, "killed by signal %d (%s)", WTERMSIG(status),
           strsignal(WTERMSIG(status)));
 else
 {
  code = WEXITSTATUS(status);
  if (code == TOOL_SAY_TIMED_OUT)
   snprintf(out, n, "timed out after %d s", timeout_s);
  else if (code > TOOL_SAY_SHELL_SIGNAL)
   snprintf(out, n, "exit status %d (signal %d, %s)", code,
            code - TOOL_SAY_SHELL_SIGNAL,
            strsignal(code - TOOL_SAY_SHELL_SIGNAL));
  else
   snprintf(out, n, "exit status %d", code);
 }
}

/**
 * tool_say_run - Run a tool in a folder, bounded, keeping its output.
 * @dir: the test's folder; the tool runs there and its output is kept in
 * dir/.tool-say.log.
 * @timeout_s: how long the tool may take before it is ended.
 * @cmd: the tool and its arguments, as a shell words (no redirection).
 * @why: receives, on failure, how it ended and the last lines of its
 * output; empty on success.
 * @n: size of @why.
 *
 * What the user gets: a failing setup step says "timed out after 600 s" or
 * shows the compiler's error, so a loaded machine is told from a broken
 * project.  No retry and no wait: one run under one bound.
 * Return: 0 when the tool exited 0, 1 otherwise.
 */
static inline int tool_say_run(const char *dir, int timeout_s, const char *cmd,
                               char *why, size_t n)
{
 char line[TOOL_SAY_CMD_SIZE];
 char log[TOOL_SAY_PATH_SIZE];
 char how[160];
 char tail[TOOL_SAY_TAIL_BYTES + 1];
 int status;

 why[0] = '\0';
 snprintf(log, sizeof(log), "%s" TOOL_SAY_LOG_NAME, dir);
 snprintf(line, sizeof(line), "cd '%s' && timeout %d %s >'%s' 2>&1",
          dir, timeout_s, cmd, log);
 status = system(line);
 if (status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0)
  return 0;
 tool_say_decode(status, timeout_s, how, sizeof(how));
 tool_say_tail(log, tail, sizeof(tail));
 snprintf(why, n, "%s; last output:\n%s", how, tail);
 return 1;
}

/**
 * tool_say_report - Print the FAIL line of a step that ran a tool.
 * @step: what the test was doing, e.g. "scala-cli compile (warm-up)".
 * @why: the message tool_say_run filled.
 *
 * What the user gets: the line names the step, how the tool ended and its
 * last output, in one place for every test.
 * Return: 1, the failing result a test returns.
 */
static inline int tool_say_report(const char *step, const char *why)
{
 printf("FAIL: %s: %s\n", step, why);
 return 1;
}

#endif
