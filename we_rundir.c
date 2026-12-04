/* we_rundir.c -- the editor's temporary folder of a run (see we_rundir.h). */
#include <errno.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "we_paint.h"
#include "we_path.h"
#include "we_places.h"
#include "we_rundir.h"
#include "we_startplan.h"

/** The name of the folder. */
#define RUN_FOLDER_LEAF        "xwpe_XXXXXX"

/** The lines the UI trace carries. */
#define RUN_TRACE_FOLDER_FMT   "run folder %s"
#define RUN_TRACE_REFUSED_FMT  "run folder: TMPDIR refused (%s), using %s"
#define RUN_TRACE_FAILED_FMT   "run folder: %s cannot hold it (%s), using %s"

/* What a signal handler may read about the folder: the maker's pid, and the
   flag that says the pid and the name are written.  The flag is set last, so
   a handler that runs before the folder exists (the signals are armed first)
   sees none.  Both are volatile so that the compiler cannot move the flag's
   store before the pid's or the name's, and the fence keeps the processor in
   the same order; the flag is a sig_atomic_t, the only kind of object C
   defines for a handler to read. */
static volatile pid_t run_maker_pid;
static volatile sig_atomic_t run_published;

/**
 * run_folder_make_in - Make the folder below one base.
 * @base: the folder to make it in; @path/@n: receive the folder's path.
 * Return: 0, or -1 when the path does not fit or the folder cannot be made.
 */
static int run_folder_make_in(const char *base, char *path, size_t n)
{
 if (wpe_path_join(path, n, base, RUN_FOLDER_LEAF) != 0)
  return -1;
 if (mkdtemp(path) == NULL)
  return -1;
 return 0;
}

/**
 * run_folder_publish - Name the folder for the rest of the editor.
 * @path: the folder just made.
 *
 * The debug folders go below it and wpe_run_dir answers it.  The maker's
 * pid and the name are written first and the flag that says they are there
 * last, with a fence between.
 */
static void run_folder_publish(const char *path)
{
 run_maker_pid = getpid();
 wpe_startplan_debug_base_set(path);
 wpe_run_dir_set(path);
 atomic_signal_fence(memory_order_release);
 run_published = 1;
 wpe_ui_trace(RUN_TRACE_FOLDER_FMT, path);
}

/**
 * wpe_run_folder_begin - Make the editor's temporary folder for this run.
 *
 * A user who sets $TMPDIR gets the folder there, and a stale or unsafe
 * $TMPDIR never stops the editor from starting: it is made below /tmp and
 * the UI trace says so.
 */
int wpe_run_folder_begin(void)
{
 char base[WPE_PATH_SIZE], fallback[WPE_PATH_SIZE], path[WPE_PATH_SIZE];
 const char *why = NULL;
 int taken = wpe_tmp_base_why(base, sizeof base, &why);

 if (taken < 0 || wpe_tmp_fallback(fallback, sizeof fallback) != 0)
  return -1;
 if (taken == WPE_TMP_BASE_REFUSED)
  wpe_ui_trace(RUN_TRACE_REFUSED_FMT, why, base);
 if (run_folder_make_in(base, path, sizeof path) != 0)
 {
  int why = errno;

  if (strcmp(base, fallback) == 0)
   return -1;
  wpe_ui_trace(RUN_TRACE_FAILED_FMT, base, strerror(why), fallback);
  if (run_folder_make_in(fallback, path, sizeof path) != 0)
   return -1;
 }
 run_folder_publish(path);
 return 0;
}

/**
 * wpe_run_path - A file or folder inside the editor's temporary folder.
 * @leaf: its name below the folder.
 *
 * The one way to build such a path, so a path that does not fit is refused
 * and never cut into another file's.
 */
int wpe_run_path(char *buf, size_t n, const char *leaf)
{
 char dir[WPE_PATH_SIZE];

 if (!run_published || wpe_run_dir(dir, sizeof dir) != 0)
  return -1;
 return wpe_path_join(buf, n, dir, leaf);
}

/** wpe_run_folder_maker - The process that made the folder, or 0. */
pid_t wpe_run_folder_maker(void)
{
 return run_published ? run_maker_pid : 0;
}
