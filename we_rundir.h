/* we_rundir.h -- the one owner of the editor's temporary folder of a run.

   Made at the start below $TMPDIR (else /tmp), named once for the rest of the
   editor, and the single place the answer to "where do the editor's scratch
   files go" comes from.  Everything the editor writes for its own use during
   a run (the debugger's pipes and script, a print copy, a man page, the
   sandbox's rooms) lies below it.

   Plain C with the trace and the places owner only, so a unit test links it
   with we_places.c, we_path.c and a stand-in for the trace. */
#ifndef WE_RUNDIR_H
#define WE_RUNDIR_H

#include <stddef.h>
#include <sys/types.h>

/* Make the folder (mode 0700, a fresh name), name it for wpe_run_dir and for
   the debug folders, and say "run folder <path>" in the UI trace.  A $TMPDIR
   that is unusable or unsafe is not an error: the folder is made below /tmp
   and the trace says why.  0, or -1 when no folder could be made (the start
   fails). */
int wpe_run_folder_begin(void);

/* The line to tell the user when TMPDIR could not hold the folder and it was made elsewhere (what TMPDIR
   said, why, where, what to do).  0 with the line, -1 when there is nothing to say. */
int wpe_run_folder_trouble(char *buf, size_t n);

/* The sentence for a start that could not make its folder anywhere: the folder that refused, the
   reason, what to do.  0 with it, -1 when it could not be made. */
int wpe_run_folder_failure(char *buf, size_t n);

/* "<run folder>/<leaf>" into @buf.  0, or -1 when there is no folder (before
   the begin, or in a test that made none) or the path does not fit. */
int wpe_run_path(char *buf, size_t n, const char *leaf);

/* Remove the folder and everything in it, and clear its name.  Called once,
   as the last step of the editor's end (e_exit_session in we_unix.c), after
   the teardown.  Does nothing in a process that did not make the folder, when
   none was made, or when it already ran.  The sandbox owner's exit handler
   (contain_at_exit) runs after this and finds no run folder: the name is
   cleared. */
void wpe_run_folder_end(void);

/* The same for a signal handler: rmdir of the folder when it is empty, and
   nothing else.  Async-signal-safe. */
void wpe_run_folder_end_from_handler(void);

/* For an end that was asked for and is cut short (a signal or a lost display
   the editor could not serve in time), from a handler too: the folder and
   everything in it, by a child, in a few seconds at most. */
void wpe_run_folder_end_cut_short(void);

/* At a start: remove the folders that editors which ended without their end
   (a kill, a crash, a power loss) left behind, and the records that name them.
   Only a folder that a record of an editor that is gone names, that is still
   the folder that editor made (same device and inode, the user's own, mode
   0700), that was recorded on this machine, and that no running editor holds,
   is removed; a record of another version or machine is left; a link, another
   folder, a folder of a running editor (also one in another pid namespace) or
   a record that does not parse is left alone.  Nothing is found by a pattern,
   so a folder an older editor made without a record stays.  Silent: what could
   not be done goes to the UI trace. */
void wpe_run_folders_sweep(void);

/* The most entries one start removes, counted over all the leftover folders it finds.  What is beyond
   stays with its record and the next start goes on, so a start never waits long before the first paint. */
#define WPE_RUN_SWEEP_DROP_MAX 10000

/* The process that made the folder, or 0 when none was made. */
pid_t wpe_run_folder_maker(void);

#endif
