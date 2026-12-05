/* we_rundir.c -- the editor's temporary folder of a run (see we_rundir.h). */
#include <errno.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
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
#include "we_treedrop.h"

/** The name of the folder. */
#define RUN_FOLDER_LEAF        "xwpe_XXXXXX"

/** The lines the UI trace carries. */
#define RUN_TRACE_FOLDER_FMT   "run folder %s"
#define RUN_TRACE_REFUSED_FMT  "run folder: TMPDIR refused (%s), using %s"
#define RUN_TRACE_FAILED_FMT   "run folder: %s cannot hold it (%s), using %s"
#define RUN_TRACE_LOST_FMT     "run folder: could not be removed: %s"

/** What the editor tells the user when something of the folder stayed. */
#define RUN_STAY_FMT           "xwpe: the temporary folder could not be removed: %s\n"

/** The permission bits the folder was made with (mkdtemp). */
#define RUN_FOLDER_MODE        0700

/* What a signal handler may read about the folder: the maker's pid, and the
   flag that says the pid and the name are written.  The flag is set last, so
   a handler that runs before the folder exists (the signals are armed first)
   sees none.  Both are volatile so that the compiler cannot move the flag's
   store before the pid's or the name's, and the fence keeps the processor in
   the same order; the flag is a sig_atomic_t, the only kind of object C
   defines for a handler to read. */
static volatile pid_t run_maker_pid;
static volatile sig_atomic_t run_published;

/* The folder as it was made: its path (the handler form reads it), and its
   device and inode, which the orderly removal checks so that a link or another
   folder put at the name is never removed. */
static char run_path_made[WPE_PATH_SIZE];
static dev_t run_dev_made;
static ino_t run_ino_made;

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
 wpe_tree_identity(path, &run_dev_made, &run_ino_made);
 if (wpe_path_copy(run_path_made, sizeof run_path_made, path) != 0)
  run_path_made[0] = '\0';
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

/**
 * wpe_run_folder_end - Remove the editor's temporary folder, at the last step
 * of the editor's end.
 *
 * The user's scratch files go with the editor however it ends in orderly
 * code: a quit, a kill, a logout, a closed terminal window or a lost display.
 * It runs after the teardown has ended the debugger, the language server and
 * the assistant's commands, so none of them writes into a folder that is
 * going.  Only the process that made the folder removes it: a forked child
 * that inherited the name never removes its parent's folder.  The name is
 * cleared when it is done, so a late caller (the exit handler of the sandbox
 * owner, which runs after exit) gets no path into a folder that is gone.
 * Something that stayed is told on the terminal, which is the shell's again
 * by now, and the next start is not asked to look for it (that is the sweep's
 * job).  Idempotent.
 */
void wpe_run_folder_end(void)
{
 char lost[WPE_PATH_SIZE];

 if (!run_published || getpid() != run_maker_pid)
  return;
 lost[0] = '\0';
 if (wpe_tree_drop(run_path_made, run_dev_made, run_ino_made, RUN_FOLDER_MODE,
                   WPE_TREE_DROP_MAX, lost, sizeof lost) < 0)
 {
  wpe_ui_trace(RUN_TRACE_LOST_FMT, lost);
  fprintf(stderr, RUN_STAY_FMT, lost);
 }
 run_published = 0;
 wpe_run_dir_set(NULL);
}

/**
 * wpe_run_folder_end_from_handler - From a signal handler: remove the folder
 * if it is empty.
 *
 * For the ends that cannot wait for the orderly one (a second signal, a
 * crash, a display that is gone in the middle of an end).  A plain session's
 * folder is empty, so the user gets the same result as from the orderly end;
 * a folder with something in it is left, harmlessly.  Only rmdir and getpid
 * are called: both are async-signal-safe.  A handler that runs before the
 * folder exists, in a forked child, or after the orderly end finds nothing
 * published and does nothing.
 */
void wpe_run_folder_end_from_handler(void)
{
 if (!run_published || getpid() != run_maker_pid)
  return;
 rmdir(run_path_made);
}
