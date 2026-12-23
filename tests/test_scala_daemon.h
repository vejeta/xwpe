/* test_scala_daemon.h -- a Scala test's own build server.
 *
 * scala-cli starts one Bloop daemon per user and every Scala test on the
 * machine connects to it.  That daemon keeps the CPU pinning and the load
 * of whoever started it, so a test run on other cores waits on a server
 * that is busy elsewhere, and it outlives the test that started it.  A
 * test that needs a build server gives it a folder of its own inside its
 * temporary project and ends it before the folder is removed.
 *
 * Static inline.  Include it after test_watchdog.h, with
 * TEST_WANT_CHILD_STATE defined (the end check uses test_wait_gone).
 */
#ifndef TEST_SCALA_DAEMON_H
#define TEST_SCALA_DAEMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "test_tool_say.h"

#define SCALA_DAEMON_SUBDIR "/.bloop-daemon"
#define SCALA_DAEMON_SETUP_S 300  /* a cold coursier cache downloads the build tool */
#define SCALA_DAEMON_WARM_S  600  /* cold server start plus the first compile */
#define SCALA_DAEMON_START "300s" /* the server's own start; the tool gives it 30 s, too few on a busy machine */
#define SCALA_DAEMON_EXIT_S 60  /* asking a running server to leave */
#define SCALA_DAEMON_GONE_MS 10000 /* how long its process may take to end */

/**
 * scala_daemon_setup_ide - Write the project's BSP connection file so the
 * build server it starts is the test's own.
 * @dir: the test's temporary project folder.
 *
 * The folder the server uses is recorded in the options file the
 * connection file points at, so Metals and the editor's own BSP start both
 * reach the same private server, not the user's shared one.
 * @why: receives, on failure, how the tool ended and its last output.
 * @n: size of @why.
 * Return: 0 when the file was written, non-zero otherwise.
 */
static inline int scala_daemon_setup_ide(const char *dir, char *why, size_t n)
{
 char cmd[1024];

 snprintf(cmd, sizeof(cmd),
          "scala-cli setup-ide . --bloop-daemon-dir '%s" SCALA_DAEMON_SUBDIR "'",
          dir);
 return tool_say_run(dir, SCALA_DAEMON_SETUP_S, cmd, why, n);
}

/**
 * scala_daemon_warm - Start the test's own build server and compile the
 * project once, before the measured part of the test begins.
 * @dir: the test's temporary project folder, already set up.
 *
 * A cold server and a first compile take minutes on a busy machine.  Done
 * here, under its own bound, the code lens and debug deadlines that follow
 * measure the editor's wait, not the build tool's start.
 * @why: receives, on failure, how the tool ended ("timed out after N s" or
 * its exit status) and the last lines of its output.
 * @n: size of @why.
 * Return: 0 when the project compiled, non-zero otherwise (the test fails
 * with its own message, it is never skipped).
 */
static inline int scala_daemon_warm(const char *dir, char *why, size_t n)
{
 char cmd[1024];

 snprintf(cmd, sizeof(cmd),
          "scala-cli compile . --bloop-startup-timeout " SCALA_DAEMON_START
          " --bloop-daemon-dir '%s" SCALA_DAEMON_SUBDIR "'",
          dir);
 return tool_say_run(dir, SCALA_DAEMON_WARM_S, cmd, why, n);
}

/**
 * scala_daemon_pid - The process id the test's build server wrote in its
 * folder.
 * @dir: the test's temporary project folder.
 * Return: the pid, or 0 when the folder has none (no server was started).
 */
static inline long scala_daemon_pid(const char *dir)
{
 char path[1024];
 FILE *f;
 long pid = 0;

 snprintf(path, sizeof(path), "%s" SCALA_DAEMON_SUBDIR "/pid", dir);
 f = fopen(path, "r");
 if (!f)
  return 0;
 if (fscanf(f, "%ld", &pid) != 1)
  pid = 0;
 fclose(f);
 return pid > 0 ? pid : 0;
}

/**
 * scala_daemon_stop - End the test's own build server, bounded, and prove
 * it is gone.
 * @dir: the test's temporary project folder.
 * Return: 0 when no server was started or it ended, 1 when it is still
 * alive after the exit (a message names it on stderr; the test fails).
 *
 * Call it on every exit path, before the folder is removed, so no server
 * is left running with its working folder gone.  It asks that one server
 * to leave through its own folder (the command needs `--power`, or the
 * tool refuses without a word); it never signals a process.
 */
static inline int scala_daemon_stop(const char *dir)
{
 char cmd[1024];
 long pid = scala_daemon_pid(dir);

 snprintf(cmd, sizeof(cmd),
          "timeout %d scala-cli --power bloop exit "
          "--bloop-daemon-dir '%s" SCALA_DAEMON_SUBDIR "' >/dev/null 2>&1",
          SCALA_DAEMON_EXIT_S, dir);
 if (system(cmd) != 0) { /* nothing was running, or it left on its own */ }
 if (pid == 0 || test_wait_gone((pid_t)pid, SCALA_DAEMON_GONE_MS))
  return 0;
 fprintf(stderr, "FAIL: the test's build server (pid %ld) is still alive "
         "after `bloop exit`\n", pid);
 return 1;
}

#endif
