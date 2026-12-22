/* test_tool_say.c -- unit test for the helper that runs a test's external
 * tool and says why it failed (test_tool_say.h).  The commands are run by
 * the helper under its own bound; the test waits for nothing.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "testdir.h"
#include "test_tool_say.h"

#define WHY_SIZE 4096
#define TIMEOUT_S 1

static int failures;

static void check(const char *name, int ok, const char *why)
{
 if (ok)
  printf("PASS: %s\n", name);
 else
 {
  printf("FAIL: %s\n  message was: %s\n", name, why);
  failures++;
 }
}

int main(void)
{
 char dir[TEST_DIR_PATH_SIZE];
 char why[WHY_SIZE];
 int rc;

 if (test_dir_make(dir, sizeof(dir), "xwpe-toolsay-") != 0)
  return 1;

 rc = tool_say_run(dir, TIMEOUT_S, "sh -c 'exec sleep 5'", why, sizeof(why));
 check("a tool that outlives its bound fails", rc != 0, why);
 check("the message says it timed out after the bound",
       strstr(why, "timed out after 1 s") != NULL, why);

 rc = tool_say_run(dir, TIMEOUT_S,
                   "sh -c 'echo starting; echo compile error at line 7; exit 3'",
                   why, sizeof(why));
 check("a tool that fails with output fails", rc != 0, why);
 check("the message says the exit status", strstr(why, "exit status 3") != NULL, why);
 check("the message shows the last line of the output",
       strstr(why, "compile error at line 7") != NULL, why);
 check("a failure is not called a timeout", strstr(why, "timed out") == NULL, why);

 rc = tool_say_run(dir, TIMEOUT_S, "sh -c 'kill -TERM $$'", why, sizeof(why));
 check("a tool ended by a signal fails", rc != 0, why);
 check("the message names the signal", strstr(why, "signal 15") != NULL, why);

 rc = tool_say_run(dir, TIMEOUT_S,
                   "sh -c 'i=0; while [ $i -lt 100 ]; do echo line$i; i=$((i+1)); done; exit 2'",
                   why, sizeof(why));
 check("a long output is cut to its tail",
       rc != 0 && strstr(why, "line99") != NULL && strstr(why, "line0\n") == NULL
       && strstr(why, "line91") == NULL && strstr(why, "line92") != NULL, why);

 rc = tool_say_run(dir, TIMEOUT_S, "sh -c 'exit 4'", why, sizeof(why));
 check("a tool with no output says so", rc != 0 && strstr(why, "(no output)") != NULL, why);

 rc = tool_say_run(dir, TIMEOUT_S, "sh -c 'echo fine'", why, sizeof(why));
 check("a tool that succeeds returns 0 and no message", rc == 0 && why[0] == '\0', why);

 test_dir_remove_tree(dir);
 return failures + test_dir_failures;
}
