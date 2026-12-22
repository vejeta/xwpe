/* we_rundir.c -- the editor's temporary folder of a run (see we_rundir.h). */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "we_fmt.h"
#include "we_journal.h"
#include "we_paint.h"
#include "we_path.h"
#include "we_places.h"
#include "we_rundir.h"
#include "we_startplan.h"
#include "we_treedrop.h"
#include "we_write.h"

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

/** The folder's name: this prefix and the six characters mkdtemp fills in. */
#define RUN_FOLDER_PREFIX      "xwpe_"

/** The record of a folder (see we_journal.h): its place in the state folder, its kind and the
 * lines after the owner line.  A record is "head, owner, folder <path> <dev> <ino>, END 3". */
#define RUN_RECORD_SUB         "run"
#define RUN_RECORD_KIND        "run"
#define RUN_RECORD_VERSION     "1"
#define RUN_RECORD_TAG         "folder"
#define RUN_RECORD_END         "END 3"
#define RUN_RECORD_LEAF_FMT    "run-%ld-%llu"   /* the journal's "<word>-<pid>-<number>"; the folder's inode is the number */
#define RUN_RECORD_LINES       4
#define RUN_RECORD_FOLDER_LINE 2
#define RUN_RECORD_END_LINE    3
#define RUN_RECORD_WORDS       4

/** What the trace says about the record and the sweep.  Nothing here reaches the screen:
 * the sweep runs while the editor paints its first window. */
#define RUN_TRACE_NO_RECORD_FMT "run folder: no record kept (%s): a kill would leave the folder until it is removed by hand"
#define RUN_TRACE_NO_LOCK_FMT   "run folder: not locked (%s)"
#define RUN_TRACE_KEPT_FMT      "run folder: %s left as it is (%s)"
#define RUN_TRACE_SWEEP_FMT     "run folder: %s"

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

/* The folder held open with a lock for as long as this editor lives (close-on-exec, so
   no program the editor starts keeps it), and the record that names the folder.  The lock
   is what tells a later start that the editor is still running, from any pid namespace and
   whatever a restart did to the pids; the record is what tells it which folder to look at. */
static int run_lock_fd = -1;
static char run_record_path[WPE_PATH_SIZE];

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
 * run_folder_open - Open a folder by its name without following a link.
 * @path: the folder.
 * Return: the descriptor (close-on-exec), or -1.
 */
static int run_folder_open(const char *path)
{
 return open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

/**
 * run_lock_take - Hold the folder locked for as long as this editor runs.
 * @path: the folder just made.
 *
 * A later start learns from the lock that the editor is still there, which no pid can say
 * across pid namespaces or after a restart that gave the pid to another program.  A folder
 * that cannot be locked (a file system with no locks) only costs the sweep its proof, and
 * the sweep then leaves the folder alone.
 */
static void run_lock_take(const char *path)
{
 int fd = run_folder_open(path);

 if (fd < 0) {
  wpe_ui_trace(RUN_TRACE_NO_LOCK_FMT, strerror(errno));
  return;
 }
 if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
  wpe_ui_trace(RUN_TRACE_NO_LOCK_FMT, strerror(errno));
  close(fd);
  return;
 }
 run_lock_fd = fd;
}

/**
 * run_record_text - The text of the record of a folder.
 * @path: the folder; @dev, @ino: its identity; @text, @n: receive the text.
 * Return: 0, or -1 when it does not fit or this editor cannot name itself.
 */
static int run_record_text(const char *path, dev_t dev, ino_t ino, char *text, size_t n)
{
 char owner[WPE_JOURNAL_OWNER_MAX], word[WPE_PATH_SIZE * 3];

 wpe_journal_owner_put(owner, sizeof owner);
 if (owner[0] == '\0' || wpe_journal_word_put(word, sizeof word, path, strlen(path)) == 0)
  return -1;
 return wpe_fmt_whole(text, n, WPE_JOURNAL_MAGIC " " RUN_RECORD_KIND " " RUN_RECORD_VERSION "\n%s\n"
                      RUN_RECORD_TAG " %s %llu %llu\n" RUN_RECORD_END "\n", owner, word,
                      (unsigned long long)dev, (unsigned long long)ino) == WPE_FMT_OK ? 0 : -1;
}

/**
 * run_record_path_make - Where the record of this editor's folder lies: its own name in the state folder's `run`.
 * @out, @n: receive the record's path.
 * Return: 0, or -1 when there is no state folder (no home) or the name does not fit.
 */
static int run_record_path_make(char *out, size_t n)
{
 WpeOwnDir d;
 WpeWriteOutcome o;
 char leaf[WPE_PATH_SIZE];

 if (wpe_own_dir(WPE_OWN_STATE, RUN_RECORD_SUB, WPE_OWN_MAKE, &d, &o) != 0)
  return -1;
 if (WPE_FMT_WHOLE(leaf, RUN_RECORD_LEAF_FMT, (long)getpid(), (unsigned long long)run_ino_made) != WPE_FMT_OK)
  return -1;
 return wpe_path_join(out, n, d.path, leaf);
}

/**
 * run_record_write - Put the record of the folder on the disk, whole.
 * @path: the folder just made and locked.
 *
 * A start that cannot write it (no home folder, a full disk) goes on: the folder is still
 * removed at every orderly end, only the removal after a kill is lost for this run.
 */
static void run_record_write(const char *path)
{
 char text[WPE_PATH_SIZE * 4];

 run_record_path[0] = '\0';
 if (run_record_text(path, run_dev_made, run_ino_made, text, sizeof text) != 0 ||
     run_record_path_make(run_record_path, sizeof run_record_path) != 0 ||
     wpe_journal_write_whole(run_record_path, text, strlen(text)) != 0) {
  wpe_ui_trace(RUN_TRACE_NO_RECORD_FMT, strerror(errno));
  run_record_path[0] = '\0';
 }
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
 run_lock_take(path);
 run_record_write(path);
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
 * by now, and its record stays, so the next start's sweep tries again.  Idempotent.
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
 else if (run_record_path[0] != '\0')
  wpe_journal_remove(run_record_path);
 run_record_path[0] = '\0';
 if (run_lock_fd >= 0)
  close(run_lock_fd);
 run_lock_fd = -1;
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

/** run_name_char_is_made - Is @c one of the letters and digits mkdtemp fills a name with (in any locale)? */
static int run_name_char_is_made(char c)
{
 return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/**
 * run_name_is_a_run_folder - Is @path the name of a folder this editor makes?
 * @path: a path from a record.
 * Return: 1 for an absolute path with no empty, "." or ".." part whose last part is the prefix
 * and six letters or digits, else 0.
 *
 * A record that was cut, forged or written by something else names no folder the sweep will
 * look at: it is judged by its shape before any file is opened.
 */
static int run_name_is_a_run_folder(const char *path)
{
 const char *part = path + 1, *end;
 const char *leaf;
 size_t i, prefix = strlen(RUN_FOLDER_PREFIX);

 if (path[0] != '/')
  return 0;
 for (; *part; part = end + (*end == '/')) {
  end = strchr(part, '/');
  if (end == NULL)
   end = part + strlen(part);
  if (end == part || (end - part == 1 && part[0] == '.') || (end - part == 2 && part[0] == '.' && part[1] == '.'))
   return 0;
  if (*end == '\0')
   break;
 }
 leaf = strrchr(path, '/') + 1;
 if (strncmp(leaf, RUN_FOLDER_PREFIX, prefix) != 0 || strlen(leaf) != strlen(RUN_FOLDER_LEAF))
  return 0;
 for (i = prefix; leaf[i]; i++)
  if (!run_name_char_is_made(leaf[i]))
   return 0;
 return 1;
}

/**
 * run_record_parse - Read the folder a record names, strictly.
 * @text: the record (cut in place); @path, @n: receive the folder; @dev, @ino: its identity.
 * Return: 0, or -1 for a record that is not exactly four lines of the kind's grammar.
 */
static int run_record_parse(char *text, char *path, size_t n, dev_t *dev, ino_t *ino)
{
 char *lines[RUN_RECORD_LINES + 1], *w[RUN_RECORD_WORDS + 1];
 unsigned long long d, i;
 size_t at = 0, count = 0;

 while (text[at] && count <= RUN_RECORD_LINES) {
  lines[count++] = text + at;
  while (text[at] && text[at] != '\n')
   at++;
  if (text[at] == '\n')
   text[at++] = '\0';
 }
 if (count != RUN_RECORD_LINES || strcmp(lines[RUN_RECORD_END_LINE], RUN_RECORD_END) != 0 ||
     wpe_journal_split(lines[RUN_RECORD_FOLDER_LINE], w, RUN_RECORD_WORDS + 1) != RUN_RECORD_WORDS ||
     strcmp(w[0], RUN_RECORD_TAG) != 0 || wpe_journal_u(w[2], &d) != 0 || wpe_journal_u(w[3], &i) != 0 ||
     wpe_journal_word_decode(w[1]) == (size_t)-1 || wpe_path_copy(path, n, w[1]) != 0 ||
     !run_name_is_a_run_folder(path))
  return -1;
 *dev = (dev_t)d;
 *ino = (ino_t)i;
 return 0;
}

/**
 * run_folder_is_gone - Does the name lead to nothing, or to something that is not a folder?
 * @path: the folder's name, after an open that never follows a link failed.
 * Return: 1 when nothing or a link or a file stands there, 0 for a folder that cannot be opened.
 */
static int run_folder_is_gone(const char *path)
{
 struct stat st;

 if (lstat(path, &st) != 0)
  return errno == ENOENT || errno == ENOTDIR;
 return !S_ISDIR(st.st_mode);
}

/**
 * run_folder_may_be_ours - Is this open folder the user's own, with the mode the editor makes it with?
 * @st: the open folder's facts.
 *
 * A folder of another user, or with another mode, is never locked or touched.  Whether it is the very
 * folder the record names (device and inode) is judged by wpe_tree_drop, the one place that compares them.
 */
static int run_folder_may_be_ours(const struct stat *st)
{
 return S_ISDIR(st->st_mode) && st->st_uid == getuid() && (st->st_mode & 07777) == RUN_FOLDER_MODE;
}

/**
 * run_folder_reclaim - Remove the folder of an editor that is gone, once it is certain.
 * @path: the folder; @dev, @ino: its identity from the record.
 * Return: WPE_JOURNAL_DONE when the folder is gone or was never the one made (a link, another
 * folder, another user's), WPE_JOURNAL_KEEP when it may still be in use or something stayed.
 *
 * The folder is opened without following a link, compared with the record, and locked: an
 * editor that runs holds the lock, so a start that cannot take it leaves the folder.  A
 * start that cannot lock (no lock on that file system) leaves it too: in doubt it stays.
 */
static int run_folder_reclaim(const char *path, dev_t dev, ino_t ino)
{
 char lost[WPE_PATH_SIZE];
 struct stat st;
 int fd = run_folder_open(path), rc;

 if (fd < 0)
  return run_folder_is_gone(path) ? WPE_JOURNAL_DONE : WPE_JOURNAL_KEEP;
 if (fstat(fd, &st) != 0 || !run_folder_may_be_ours(&st)) {
  close(fd);
  return WPE_JOURNAL_DONE;
 }
 if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
  wpe_ui_trace(RUN_TRACE_KEPT_FMT, path, strerror(errno));
  close(fd);
  return WPE_JOURNAL_KEEP;
 }
 lost[0] = '\0';
 rc = wpe_tree_drop(path, dev, ino, RUN_FOLDER_MODE, WPE_TREE_DROP_MAX, lost, sizeof lost);
 close(fd);
 if (rc < 0) {
  wpe_ui_trace(RUN_TRACE_LOST_FMT, lost);
  return WPE_JOURNAL_KEEP;
 }
 return WPE_JOURNAL_DONE;
}

/**
 * run_folder_replay - The `run` kind: remove what an editor that ended without its end left.
 * @text: the record's bytes.  Called only for a record whose writer is not running.
 *
 * A record that does not parse removes nothing and goes: it names no folder of ours.
 */
static int run_folder_replay(const char *path, char *text, size_t len, WpeJournalSay say, void *data)
{
 char folder[WPE_PATH_SIZE];
 dev_t dev;
 ino_t ino;

 (void)path;
 (void)len;
 (void)say;
 (void)data;
 if (run_record_parse(text, folder, sizeof folder, &dev, &ino) != 0)
  return WPE_JOURNAL_DONE;
 return run_folder_reclaim(folder, dev, ino);
}

/** run_sweep_say - A line of the journal's walk, into the trace: the start says nothing on the screen. */
static void run_sweep_say(const char *line, void *data)
{
 (void)data;
 wpe_ui_trace(RUN_TRACE_SWEEP_FMT, line);
}

/**
 * wpe_run_folders_sweep - See we_rundir.h.
 *
 * What the user gets: after a kill, a crash or a power loss the next start takes the
 * leftover folder away, with nothing said and nothing slower to feel (one small folder
 * is read).  With no state folder there is nothing to read.
 */
void wpe_run_folders_sweep(void)
{
 WpeOwnDir d;
 WpeWriteOutcome o;

 if (wpe_own_dir(WPE_OWN_STATE, RUN_RECORD_SUB, WPE_OWN_LOOK, &d, &o) != 0)
  return;
 wpe_journal_kind(RUN_RECORD_KIND, run_folder_replay);
 wpe_journal_replay_all(d.path, run_sweep_say, NULL);
}
