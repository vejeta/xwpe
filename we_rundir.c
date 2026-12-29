/* we_rundir.c -- the editor's temporary folder of a run (see we_rundir.h). */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "we_fmt.h"
#include "we_journal.h"
#include "we_paint.h"
#include "we_path.h"
#include "we_places.h"
#include "we_platform.h"
#include "we_rundir.h"
#include "we_shown.h"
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

/** What the user reads when TMPDIR could not hold the folder (the editor goes on, in the folder named last)
 * and when no folder could be made at all (the editor ends).  Each says the folder, the reason and the way out. */
#define RUN_TROUBLE_FMT        "TMPDIR %s: %s. Using %s; set TMPDIR to a folder you can write, with room."
#define RUN_FAILURE_FMT        "xwpe: cannot make its temporary folder in %s: %s. " \
                               "Free some room there, or set TMPDIR to a folder you can write."
#define RUN_FAILURE_UNKNOWN    "xwpe: cannot make its temporary folder. Set TMPDIR to a folder you can write, with room."
static char run_trouble[WPE_PATH_SIZE * 2];
static char run_failure[WPE_PATH_SIZE * 2];

/** What the editor tells the user when something of the folder stayed. */
#define RUN_STAY_HEAD          "xwpe: the temporary folder could not be removed: "

/** The permission bits the folder was made with (mkdtemp). */
#define RUN_FOLDER_MODE        0700

/** The bits a folder is recognised by: a setgid TMPDIR gives the new folder 2700, which is the same folder. */
#define RUN_FOLDER_MODE_BITS   0777

/** The words a host name is read into. */
#define RUN_HOST_SIZE          256

/** The folder's name: this prefix and the six characters mkdtemp fills in. */
#define RUN_FOLDER_PREFIX      "xwpe_"

/** The record of a folder (see we_journal.h): its place in the state folder, its kind and the
 * lines after the owner line.  A record is "head, owner, folder <path> <dev> <ino> <host>, END 3":
 * the host is the machine's name, so that a start on another machine that shares the home leaves
 * the folder alone (a boot id says "restarted" and "another machine" in the same words). */
#define RUN_RECORD_SUB         "run"
#define RUN_RECORD_KIND        "run"
#define RUN_RECORD_VERSION     "1"
#define RUN_RECORD_VERSION_NO  1UL
#define RUN_RECORD_TAG         "folder"
#define RUN_RECORD_END         "END 3"
#define RUN_RECORD_LEAF_FMT    "run-%ld-%llu"   /* the journal's "<word>-<pid>-<number>"; the folder's inode is the number */
#define RUN_RECORD_LINES       4
#define RUN_RECORD_FOLDER_LINE 2
#define RUN_RECORD_END_LINE    3
#define RUN_RECORD_WORDS       5
#define RUN_RECORD_HOST_WORD   4

/** What the trace says about the record and the sweep.  Nothing here reaches the screen:
 * the sweep runs while the editor paints its first window. */
#define RUN_TRACE_NO_RECORD_FMT "run folder: no record kept (%s): a kill would leave the folder until it is removed by hand"
#define RUN_TRACE_NO_LOCK_FMT   "run folder: not locked (%s)"
#define RUN_TRACE_KEPT_FMT      "run folder: %s left as it is (%s)"
#define RUN_TRACE_SWEEP_FMT     "run folder: %s"
#define RUN_TRACE_VERSION_FMT   "run folder: a record of version %lu left as it is"
#define RUN_TRACE_HOST_FMT      "run folder: %s left as it is (the record is of another machine or of one that cannot be named)"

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
 * Return: 1 when the lock is held, 0 when it could not be taken (then no record is written: a record
 * without a lock can only mislead a start in another pid namespace).
 */
static int run_lock_take(const char *path)
{
 int fd = run_folder_open(path);

 if (fd < 0) {
  wpe_ui_trace(RUN_TRACE_NO_LOCK_FMT, strerror(errno));
  return 0;
 }
 if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
  wpe_ui_trace(RUN_TRACE_NO_LOCK_FMT, strerror(errno));
  close(fd);
  return 0;
 }
 run_lock_fd = fd;
 return 1;
}

/**
 * run_host_get - The name of this machine.
 * @host, @n: receive it.
 * Return: 0, or -1 (and an empty name) when it cannot be read or does not fit.
 */
static int run_host_get(char *host, size_t n)
{
 host[0] = '\0';
 if (gethostname(host, n) != 0 || memchr(host, '\0', n) == NULL || host[0] == '\0') {
  host[0] = '\0';
  return -1;
 }
 return 0;
}

/**
 * run_record_text - The text of the record of a folder.
 * @path: the folder; @dev, @ino: its identity; @text, @n: receive the text.
 * Return: 0, or -1 when it does not fit or this editor cannot name itself.
 */
static int run_record_text(const char *path, dev_t dev, ino_t ino, char *text, size_t n)
{
 char owner[WPE_JOURNAL_OWNER_MAX], word[WPE_PATH_SIZE * 3], host[RUN_HOST_SIZE], host_word[RUN_HOST_SIZE * 3];

 wpe_journal_owner_put(owner, sizeof owner);
 (void)run_host_get(host, sizeof host);       /* a name that cannot be read is written empty: a later start leaves the folder */
 if (owner[0] == '\0' || wpe_journal_word_put(word, sizeof word, path, strlen(path)) == 0 ||
     wpe_journal_word_put(host_word, sizeof host_word, host, strlen(host)) == 0)
  return -1;
 return wpe_fmt_whole(text, n, WPE_JOURNAL_MAGIC " " RUN_RECORD_KIND " " RUN_RECORD_VERSION "\n%s\n"
                      RUN_RECORD_TAG " %s %llu %llu %s\n" RUN_RECORD_END "\n", owner, word,
                      (unsigned long long)dev, (unsigned long long)ino, host_word) == WPE_FMT_OK ? 0 : -1;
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
 * removed at every orderly end, only the removal after a kill is lost for this run.  It is not
 * flushed to the disk: it is written at every start, a flush is felt, and a power loss that
 * loses it costs only a leftover folder.
 */
static void run_record_write(const char *path)
{
 char text[WPE_PATH_SIZE * 4];

 run_record_path[0] = '\0';
 if (run_record_text(path, run_dev_made, run_ino_made, text, sizeof text) != 0 ||
     run_record_path_make(run_record_path, sizeof run_record_path) != 0 ||
     wpe_journal_write_unflushed(run_record_path, text, strlen(text)) != 0) {
  wpe_ui_trace(RUN_TRACE_NO_RECORD_FMT, strerror(errno));
  run_record_path[0] = '\0';
 }
}

/* The bytes of each path in the sentence: the whole line stays under what a kept notice holds, so the
   words after the paths (the reason and what to do) are never what is cut. */
#define RUN_TROUBLE_NAMED_MAX 110
#define RUN_TROUBLE_USED_MAX  50
#define RUN_UTF8_CONTINUE_MASK 0xC0     /* the bits that tell a continuation byte of a letter ... */
#define RUN_UTF8_CONTINUE      0x80     /* ... from the first byte of one */

/**
 * run_path_middle - Copy @path, cut in its middle with a mark when it is longer than @max bytes.
 * @out: room for @max bytes and the mark; @path: the path; @max: the most bytes of it that show.
 *
 * The start of a path says which folder it is under and its end which one it is, so the middle goes.
 */
static void run_path_middle(char *out, size_t n, const char *path, size_t max)
{
 size_t len = strlen(path), head, from;

 if (len <= max || n < max + sizeof WPE_FMT_CUT_MARK) {
  (void)wpe_fmt_shown(out, n, "%s", path);
  return;
 }
 head = (size_t)wpe_fmt_cut_len(path, max / 2);          /* a letter is never split at either cut */
 from = len - (max - max / 2);
 while (path[from] != '\0' && ((unsigned char)path[from] & RUN_UTF8_CONTINUE_MASK) == RUN_UTF8_CONTINUE)
  from++;
 (void)wpe_fmt_shown(out, n, "%.*s%s%s", (int)head, path, WPE_FMT_CUT_MARK, path + from);
}

/**
 * run_trouble_note - Keep what the user has to be told when the folder is not made where TMPDIR names.
 * @named: the folder TMPDIR named (or the base that could not hold it); @why: the reason, in words;
 * @used: the folder the editor made it in instead.
 */
static void run_trouble_note(const char *named, const char *why, const char *used)
{
 char named_shown[RUN_TROUBLE_NAMED_MAX + sizeof WPE_FMT_CUT_MARK];
 char used_shown[RUN_TROUBLE_USED_MAX + sizeof WPE_FMT_CUT_MARK];

 run_path_middle(named_shown, sizeof named_shown, named ? named : "", RUN_TROUBLE_NAMED_MAX);
 run_path_middle(used_shown, sizeof used_shown, used ? used : "", RUN_TROUBLE_USED_MAX);
 if (WPE_FMT_WHOLE(run_trouble, RUN_TROUBLE_FMT, named_shown, why ? why : "", used_shown) != WPE_FMT_OK)
  run_trouble[0] = '\0';
}

/**
 * run_tried_note - Keep the last folder the editor tried to make its folder in, and why it could not.
 * @base: the folder; @err: the errno of the refusal.
 */
static void run_tried_note(const char *base, int err)
{
 if (WPE_FMT_WHOLE(run_failure, RUN_FAILURE_FMT, base, strerror(err)) != WPE_FMT_OK)
  run_failure[0] = '\0';
}

/**
 * wpe_run_folder_trouble - The line to tell the user when TMPDIR could not hold the folder.
 * @buf/@n: receive it.
 * Return: 0 with the line, -1 when nothing needs saying.
 *
 * What the user gets: a TMPDIR that names no folder, or one he cannot write or that is full, no
 * longer sends his scratch files to /tmp in silence: the line names what TMPDIR said, why it was not
 * used, where the folder is made instead, and what to do.
 */
int wpe_run_folder_trouble(char *buf, size_t n)
{
 if (run_trouble[0] == '\0')
  return -1;
 return wpe_fmt_shown(buf, n, "%s", run_trouble) == WPE_FMT_FAILED ? -1 : 0;
}

/**
 * wpe_run_folder_failure - The sentence for an editor that cannot make its folder anywhere.
 * @buf/@n: receive it.
 * Return: 0 with the sentence, -1 when it could not be made.
 *
 * What the user gets: the folder that refused, the system's reason and what to do, where there was
 * a bare "Xwpe: : Read-only file system" with no folder in it.
 */
int wpe_run_folder_failure(char *buf, size_t n)
{
 if (run_failure[0] == '\0')
  return wpe_fmt_whole(buf, n, "%s", RUN_FAILURE_UNKNOWN) == WPE_FMT_OK ? 0 : -1;
 return wpe_fmt_whole(buf, n, "%s", run_failure) == WPE_FMT_OK ? 0 : -1;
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
 {
  wpe_ui_trace(RUN_TRACE_REFUSED_FMT, why, base);
  run_trouble_note(wpe_tmp_named(), why, base);
 }
 if (run_folder_make_in(base, path, sizeof path) != 0)
 {
  int why = errno;

  run_tried_note(base, why);
  if (strcmp(base, fallback) == 0)
   return -1;
  wpe_ui_trace(RUN_TRACE_FAILED_FMT, base, strerror(why), fallback);
  run_trouble_note(base, strerror(why), fallback);
  if (run_folder_make_in(fallback, path, sizeof path) != 0)
  {
   run_tried_note(fallback, errno);
   return -1;
  }
 }
 run_folder_publish(path);
 if (run_lock_take(path))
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
                   WPE_TREE_DROP_MAX, lost, sizeof lost, NULL) < 0)
 {
  wpe_ui_trace(RUN_TRACE_LOST_FMT, lost);
  fputs(RUN_STAY_HEAD, stderr);
  wpe_print_shown_units(stderr, lost);    /* names a program chose */
  fputc('\n', stderr);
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
 * For the end of a crash, whose memory may be damaged (an end that was asked
 * for has wpe_run_folder_end_cut_short).  A plain session's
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

#if WPE_HAS_ASYNC_FORK
/* How long the child of an end that is cut short has for the folder. */
#define RUN_CUT_SHORT_S 3

/**
 * run_folder_drop_alone - In the child: remove the folder and its record, and end.
 *
 * The code the signal interrupted may hold a lock the walk needs (the memory
 * owner's): the alarm then ends the child, and the folder is left to the
 * sweep of the next start as it always was.  A signal sent to the whole group
 * meanwhile does not run the editor's own handlers here.
 */
static void run_folder_drop_alone(void)
{
 char lost[WPE_PATH_SIZE];
 sigset_t bell;

 signal(SIGTERM, SIG_IGN);
 signal(SIGHUP, SIG_IGN);
 signal(SIGALRM, SIG_DFL);
 sigemptyset(&bell);
 sigaddset(&bell, SIGALRM);
 pthread_sigmask(SIG_UNBLOCK, &bell, NULL);
 alarm(RUN_CUT_SHORT_S);
 if (wpe_tree_drop(run_path_made, run_dev_made, run_ino_made, RUN_FOLDER_MODE,
                   WPE_TREE_DROP_MAX, lost, sizeof lost, NULL) >= 0 &&
     run_record_path[0] != '\0')
  wpe_journal_remove(run_record_path);
 _exit(0);
}
#endif

/**
 * wpe_run_folder_end_cut_short - Remove the folder at an end that was asked
 * for and could not take the orderly way, with whatever is in it.
 *
 * What the user gets: a logout or a "kill" on a machine so busy that the
 * editor is ended by its own clock leaves no copies of the user's files in
 * the temporary folder until the next start.  The walk is no work for a
 * signal handler, so a child does it and the editor waits for the child,
 * which has a few seconds.  Once in the editor's life: the clock of the
 * terminal's release may come back here.
 */
void wpe_run_folder_end_cut_short(void)
{
#if WPE_HAS_ASYNC_FORK
 static volatile sig_atomic_t tried = 0;
 pid_t pid;

 if (!run_published || getpid() != run_maker_pid || tried)
  return;
 tried = 1;
 if (rmdir(run_path_made) == 0)
  return;                       /* it was empty, as a plain session's is */
 pid = _Fork();
 if (pid == 0)
  run_folder_drop_alone();
 while (pid > 0 && waitpid(pid, NULL, 0) < 0 && errno == EINTR)
  ;
#else
 wpe_run_folder_end_from_handler();
#endif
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
 * @text: the record (cut in place); @path, @n: receive the folder; @dev, @ino: its identity;
 * @host, @hn: receive the machine that wrote it (empty when it could not name itself).
 * Return: 0, or -1 for a record that is not exactly four lines of the kind's grammar.
 */
static int run_record_parse(char *text, char *path, size_t n, dev_t *dev, ino_t *ino, char *host, size_t hn)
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
     !run_name_is_a_run_folder(path) || wpe_journal_word_decode(w[RUN_RECORD_HOST_WORD]) == (size_t)-1 ||
     wpe_path_copy(host, hn, w[RUN_RECORD_HOST_WORD]) != 0)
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
 return S_ISDIR(st->st_mode) && st->st_uid == getuid() && (st->st_mode & RUN_FOLDER_MODE_BITS) == RUN_FOLDER_MODE;
}

/* What is left of this start's bound of entries to remove, for all the folders it finds. */
static long run_sweep_left;
#define RUN_SWEEP_SPENT "this start has removed its share, the next goes on"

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
 long used = 0;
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
 if (run_sweep_left <= 0) {
  wpe_ui_trace(RUN_TRACE_KEPT_FMT, path, RUN_SWEEP_SPENT);
  close(fd);
  return WPE_JOURNAL_KEEP;
 }
 lost[0] = '\0';
 rc = wpe_tree_drop(path, dev, ino, RUN_FOLDER_MODE, run_sweep_left, lost, sizeof lost, &used);
 close(fd);
 run_sweep_left -= used;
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
 * A record of another version is left as it is, whatever it holds: it is not judged by this
 * version's rules.  A record of this version that does not parse removes nothing and goes: it names
 * no folder of ours.  A record of another machine, or of one that could not name itself, or a start
 * on a machine that cannot name itself, leaves the folder and the record: the lock cannot say
 * on every file system that a folder is held by an editor of a machine that shares it.  On this
 * machine the lock is the judge.
 */
static int run_folder_replay(const char *path, char *text, size_t len, WpeJournalSay say, void *data)
{
 char folder[WPE_PATH_SIZE], kind[WPE_JOURNAL_KIND_MAX], boot[WPE_JOURNAL_BOOT_MAX], theirs[RUN_HOST_SIZE], mine[RUN_HOST_SIZE];
 unsigned long version = 0;
 unsigned long long pid;
 WpeProcidStart start;
 dev_t dev;
 ino_t ino;

 (void)path;
 (void)len;
 (void)say;
 (void)data;
 if (wpe_journal_head(text, kind, sizeof kind, &version, &pid, &start, boot, sizeof boot) && version != RUN_RECORD_VERSION_NO) {
  wpe_ui_trace(RUN_TRACE_VERSION_FMT, version);
  return WPE_JOURNAL_KEEP;
 }
 if (run_record_parse(text, folder, sizeof folder, &dev, &ino, theirs, sizeof theirs) != 0)
  return WPE_JOURNAL_DONE;
 if (run_host_get(mine, sizeof mine) != 0 || strcmp(mine, theirs) != 0) {
  wpe_ui_trace(RUN_TRACE_HOST_FMT, folder);
  return WPE_JOURNAL_KEEP;
 }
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
 run_sweep_left = WPE_RUN_SWEEP_DROP_MAX;
 wpe_journal_kind(RUN_RECORD_KIND, run_folder_replay);
 wpe_journal_replay_all(d.path, run_sweep_say, NULL);
}
