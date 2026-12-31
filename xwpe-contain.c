/* xwpe-contain.c -- the first process of an assistant command's sandbox.
 *
 * The editor starts a command through bwrap (and pasta); bwrap makes this
 * program the sandbox's process number 1 and this program starts the command.
 * What the wrappers cannot do, this does:
 *
 *  - the command runs in a process group of its own and is reaped here, so
 *    the sandbox ends the moment it does and nothing the command left behind
 *    outlives it (a process number 1 that ends takes every other process of
 *    its namespace with it);
 *  - the editor's polite end of a command reaches it: a signal sent to the
 *    wrapper would end the sandbox at once, so the editor writes the signal's
 *    number on the channel (the standard input) and this program sends it to
 *    the command's group;
 *  - the command's exact wait status goes back over the channel: the wrapper's
 *    own exit status says "exit 139" for a command that died of a signal, and
 *    the editor reports how the command really ended;
 *  - when the editor closes its end of the channel (it died, or gave the
 *    command up) the command's group is ended with SIGKILL.
 *
 * Plain C and the system only: the program runs inside the sandbox, before
 * the restrictions of a later layer, and must not need anything of the editor.
 * The protocol is in we_contain_proto.h.
 *
 * Before it runs the command it puts the profile's restrictions on itself
 * (Landlock and seccomp, we_contain_lock.h), so the command and everything it
 * starts inherits them and none of them can be lifted.  A command that cannot
 * be held is not run.
 *
 * Usage: xwpe-contain --stage2 [lock options] -- PROGRAM [ARGUMENT...]
 *        xwpe-contain --probe [--abi-max N]
 *        xwpe-contain --workspace DIR [lane options] -- PROGRAM [ARGUMENT...]
 *        xwpe-contain --keep GROUP        (xwpe-keep.c, outside any sandbox)
 *
 * The last form is the command line the evaluation lanes use (we_contain_face.h):
 * it holds PROGRAM by the owner of the assistant's own commands (we_contain.c),
 * which starts this same program as its stage 2.  The other two forms are what
 * runs inside a sandbox and need nothing of the editor.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "we_contain_lock.h"
#include "we_contain_proto.h"
#include "we_pin.h"
#include "we_platform.h"
#ifdef WPE_CONTAIN_FACE
#include "we_contain_face.h"
#include "we_gitcopy.h"
#include "we_gitfront.h"
#include "we_path.h"
#include "we_treedrop.h"

#define HELPER_SWEEP_MODE 0700          /* the bits of the folders --sweep is asked to remove */
#define HELPER_SWEEP_NICE 19
#define HELPER_SWEEP_FDS  65536L        /* the descriptors looked at when the system names no limit */
#endif

#define HELPER_USAGE "usage: xwpe-contain --stage2 [--fs] [--ro PATH]... [--rw PATH]... [--net-off] [--no-unix] [--err-out|--err-null|--err-own] -- PROGRAM [ARGUMENT...]\n" \
                     "       xwpe-contain --probe\n"
#define HELPER_STATUS_SHIFT 8           /* where a wait status keeps the exit number */
#define HELPER_REPORT_RD 0              /* the exec report pipe: the helper's end */
#define HELPER_REPORT_WR 1              /* ... and the command process's end */
#define HELPER_SIGNAL_EXIT_BASE 128     /* a shell's exit number for a command ended by a signal */
#define HELPER_READ_MAX 32              /* control bytes read at once */
#define HELPER_PROBE_LINE_MAX 512       /* the probe's one line */
#define HELPER_NULL_DEVICE "/dev/null"
#define HELPER_SAY_CHANGED "xwpe-contain: a place was replaced after it was planned, so nothing is run: "
#define HELPER_SAY_NO_ABSTRACT "xwpe-contain: the desktop's sockets could not be closed to the engine, so nothing is run\n"
#define HELPER_SAY_NO_ROOM "xwpe-contain: the planned places cannot all be held open at once, so nothing is run\n"
#define HELPER_FDS_SPARE 64             /* descriptors besides the places: standard ones, channel, ruleset, canaries */
#define HELPER_PLACE_SAME    0          /* helper_place_open: the planned place, held open */
#define HELPER_PLACE_CHANGED 1          /* ... gone, a link the user could have made, or another identity */
#define HELPER_PLACE_NO_ROOM 2          /* ... not opened: no descriptor was left */
#define HELPER_KEPT_MIN 3               /* the kept copy of the helper stream lies above the standard three */
#define HELPER_MARKS_MAX 100000         /* the most lines --say-mark writes */
#define HELPER_WORDS_STDERR (-1)        /* the helper's words go to the descriptor 2 it was started with */
#define HELPER_WORDS_NONE (-2)          /* ... or nowhere: the stream could not be kept apart from the command */

/* What the command's standard error is made. */
#define HELPER_ERR_KEEP 0               /* as it was started with (a helper run by hand) */
#define HELPER_ERR_OUT  1               /* a copy of its standard output */
#define HELPER_ERR_NULL 2               /* /dev/null */
#define HELPER_ERR_OWN  3               /* as it was started with, after the mark: the editor reads it */

/* The options of the helper's own streams (we_contain_proto.h). */
typedef struct {
 int err;                               /* HELPER_ERR_* */
 long marks;                            /* lines --say-mark writes on the helper stream */
} HelperStreams;

/* The places the editor planned (--same entries, "DEV:INO:PATH"), as the command line gave them, and
   the descriptor each was opened with when it was compared: the rules of the profile are made on them. */
typedef struct {
 const char **entry;                    /* each points into argv */
 WpeLockPinned *opened;                 /* the place of each entry and its descriptor, -1 when not opened */
 int n;
 int no_room;                           /* 1 when an entry could not be opened for want of a descriptor */
 struct rlimit limit;                   /* the soft and hard limit on descriptors the helper was started with */
 int raised;                            /* 1 when the soft limit was raised to hold the places */
 int hold;                              /* --hold: wait for the editor's order after the checks */
 int exec_only;                         /* --exec: after the checks, become the program (a hosted engine) */
 int no_abstract;                       /* --no-abstract: it reaches no abstract socket made outside the sandbox */
 int parent_first;                      /* --parent-first: the editor is process 1, not an orphan's adopter */
 int layer_held;                        /* --layer-lock: the lock is held, so everything ends before this does */
} HelperPlaces;

static volatile sig_atomic_t helper_child_ended;
static int helper_words_fd = HELPER_WORDS_STDERR;   /* where helper_say writes: see helper_command_streams */

/** helper_on_child - SIGCHLD: wake the wait; the status is read in the loop. */
static void helper_on_child(int sig)
{
 (void)sig;
 helper_child_ended = 1;
}

/**
 * helper_write_all - Write a whole text to a descriptor, or give up.
 * @fd, @text, @len: where and what.
 */
static void helper_write_all(int fd, const char *text, size_t len)
{
 ssize_t n;

 while (len > 0) {
  n = write(fd, text, len);
  if (n < 0 && errno == EINTR)
   continue;
  if (n <= 0)
   return;
  text += n;
  len -= (size_t)n;
 }
}

/**
 * helper_say - The one place the helper writes its own words.
 * @text: a sentence of the helper's (a usage line, why a command was not run).
 *
 * These words are the helper's, not the command's: on a start the editor
 * makes, the editor learns what happened from the channel (typed words, see
 * we_contain_proto.h) and writes the sentence of the result itself.  What
 * lands here is the helper stream: the editor reads it apart from the
 * command's output and puts it in its trace, and whoever runs the helper by
 * hand reads it on their terminal.  In the command's own process the stream
 * is the copy helper_command_streams kept, not descriptor 2 (which by then
 * is the command's).
 */
static void helper_say(const char *text)
{
 if (helper_words_fd == HELPER_WORDS_NONE)
  return;
 helper_write_all(helper_words_fd == HELPER_WORDS_STDERR ? STDERR_FILENO : helper_words_fd,
                  text, strlen(text));
}

/**
 * helper_say_marks - Say the fixed test line @count times on the helper stream.
 * @count: how many lines (the seam of a test that proves the sandbox's own
 * words stay out of a result; 0 says nothing).
 *
 * Written before the command starts, by the helper itself, so a row can tell
 * the stream the editor reads apart from the command's output.
 */
static void helper_say_marks(long count)
{
 long i;

 for (i = 0; i < count; i++)
  helper_say(WPE_CONTAIN_MARK_LINE);
}


/**
 * helper_command_streams - In the command's own process, before it becomes the
 * program: keep the helper stream apart and give the command its standard error.
 * @streams: the options the editor gave.
 *
 * What the user gets: the command's result holds what the command and its own
 * processes wrote, never a word of the network wrapper, the namespaces or the
 * helper.  The helper stream (descriptor 2 as the helper was started) is kept
 * as a close-on-exec copy, so the program never has it and a failed exec is
 * still said on it; the command's descriptor 2 is then the copy of its output
 * (--err-out) or /dev/null (--err-null).  With --err-own the command keeps
 * descriptor 2, which the editor reads, and the mark written here tells it
 * that what follows is the command's.  With no option nothing changes.
 * Only this function and helper_say write descriptor 2.
 */
static void helper_command_streams(const HelperStreams *streams)
{
 int kept, sink;

 static const char mark = WPE_CONTAIN_ERRORS_MARK;

 if (streams->err == HELPER_ERR_KEEP)
  return;
 if (streams->err == HELPER_ERR_OWN) {
  helper_write_all(STDERR_FILENO, &mark, 1);
  return;
 }
 kept = fcntl(STDERR_FILENO, F_DUPFD, HELPER_KEPT_MIN);
 if (kept >= 0 && fcntl(kept, F_SETFD, FD_CLOEXEC) == 0) {
  helper_words_fd = kept;
 } else {
  if (kept >= 0)
   close(kept);
  helper_words_fd = HELPER_WORDS_NONE;
 }
 sink = streams->err == HELPER_ERR_NULL ? open(HELPER_NULL_DEVICE, O_WRONLY) : STDOUT_FILENO;
 if (sink < 0)
  close(STDERR_FILENO);          /* no /dev/null: no standard error, never the helper stream */
 else
  dup2(sink, STDERR_FILENO);
 if (sink > STDERR_FILENO)
  close(sink);
}

/**
 * helper_tell - Put one typed word on the channel to the editor.
 * @word: STARTED, NORUN|errno or REFUSED|holds (we_contain_proto.h), or a
 * command's wait status.
 */
static void helper_tell(int word)
{
 helper_write_all(WPE_CONTAIN_CHANNEL_FD, (const char *)&word, sizeof word);
}

/**
 * helper_say_no_run - Say why the command could not be run.
 * @prog: the program; @err: the errno.
 *
 * The same words the editor's own children use, so whoever runs the helper
 * by hand reads "cannot run X: No such file or directory".
 */
static void helper_say_no_run(const char *prog, int err)
{
 helper_say(WPE_CONTAIN_SAY_NO_RUN);
 helper_say(prog);
 helper_say(WPE_CONTAIN_SAY_NO_RUN_END);
 helper_say(strerror(err));
 helper_say("\n");
}

/**
 * helper_no_new_privs - Tell the system the command may never gain privileges.
 *
 * The editor sets this before it starts the sandbox, but it cannot for the
 * network wrapper: pasta fails to start its command ("Operation not
 * permitted") once the flag is set on it, so for the open network the flag is
 * set here, on the one process that is about to become the command.  A system
 * without the call has no such protection and the report says so.
 */
static void helper_no_new_privs(void)
{
 (void) wpe_platform_no_new_privs();
}

/**
 * helper_run_command - In the new process: become the command.
 * @argv: the command and its arguments; @orig: the signal mask to restore;
 * @report: the write end of the exec report pipe (close-on-exec);
 * @streams: what the command's standard error is made.
 *
 * Its own process group, no input (the editor's channel is not the command's
 * stdin), the default signals, its own standard error (the helper stream goes
 * aside first); then exec.  A successful exec closes @report, which is how the
 * helper learns the command started; a failed one writes the errno on it
 * first.  Does not return.
 */
static void helper_run_command(char **argv, const sigset_t *orig, int report,
                               const HelperStreams *streams)
{
 int nul, err;

 setpgid(0, 0);
 signal(SIGCHLD, SIG_DFL);
 signal(SIGPIPE, SIG_DFL);
 sigprocmask(SIG_SETMASK, orig, NULL);
 nul = open("/dev/null", O_RDONLY);
 if (nul >= 0) {
  dup2(nul, STDIN_FILENO);
  if (nul != STDIN_FILENO)
   close(nul);
 }
 helper_no_new_privs();
 helper_command_streams(streams);
 execv(argv[0], argv);
 err = errno;
 helper_write_all(report, (const char *)&err, sizeof err);   /* first: independent of what fd 2 is */
 helper_say_no_run(argv[0], err);
 _exit(WPE_CONTAIN_HELPER_EXEC_FAILED);
}

/**
 * helper_exec_errno - Learn from the report pipe whether the exec worked.
 * @report: the helper's end, read until the command process closes its end.
 * Return: 0 when the command was executed (the pipe closed with nothing on
 * it), else the errno the failed exec wrote.
 */
static int helper_exec_errno(int report)
{
 int err = 0;
 ssize_t n;

 do
  n = read(report, &err, sizeof err);
 while (n < 0 && errno == EINTR);
 if (n != (ssize_t)sizeof err)
  return 0;
 return err;
}

/**
 * helper_report_open - Make the pipe on which the command process reports a
 * failed exec.
 * @report: receives both ends, each close-on-exec.
 * Return: 0, or the errno of the failure.
 */
static int helper_report_open(int report[2])
{
 if (pipe(report) < 0)
  return errno;
 fcntl(report[HELPER_REPORT_RD], F_SETFD, FD_CLOEXEC);
 fcntl(report[HELPER_REPORT_WR], F_SETFD, FD_CLOEXEC);
 return 0;
}

/**
 * helper_command_started - After the fork: become the command, or learn
 * whether it was executed.
 * @command: what fork() returned; @report: the exec report pipe; @argv: the
 * command and its arguments; @orig: the signal mask outside the wait;
 * @streams: what the command's standard error is made.
 * Return: 0 when the command is running, else the errno of the failed fork or
 * exec (the failed command process is reaped here).  In the new process it
 * does not return.
 */
static int helper_command_started(pid_t command, const int report[2], char **argv, const sigset_t *orig,
                                  const HelperStreams *streams)
{
 int err, st;

 if (command < 0) {
  err = errno;
  close(report[HELPER_REPORT_RD]);
  close(report[HELPER_REPORT_WR]);
  return err;
 }
 if (command == 0) {
  close(report[HELPER_REPORT_RD]);
  helper_run_command(argv, orig, report[HELPER_REPORT_WR], streams);
 }
 close(report[HELPER_REPORT_WR]);
 setpgid(command, command);   /* both sides: the group exists before any order */
 err = helper_exec_errno(report[HELPER_REPORT_RD]);
 close(report[HELPER_REPORT_RD]);
 if (err)
  while (waitpid(command, &st, 0) < 0 && errno == EINTR)
   ;
 else if (streams->err == HELPER_ERR_OWN)
  helper_words_fd = HELPER_WORDS_NONE;   /* the stream is the command's from its mark on */
 return err;
}

/**
 * helper_order - Act on the bytes the editor wrote.
 * @pgid: the command's group; @open: set to 0 when the editor closed the channel.
 *
 * A byte is a signal number for the command's group; the end of the channel
 * is the editor's death or its giving the command up, and ends the group.
 */
static void helper_order(pid_t pgid, int *open_channel)
{
 unsigned char bytes[HELPER_READ_MAX];
 ssize_t n, i;

 n = read(WPE_CONTAIN_CHANNEL_FD, bytes, sizeof bytes);
 if (n < 0 && (errno == EINTR || errno == EAGAIN))
  return;
 if (n <= 0) {
  *open_channel = 0;
  (void)wpe_procid_kill(-pgid, SIGKILL);
  return;
 }
 for (i = 0; i < n; i++)
  if (bytes[i] > 0 && bytes[i] < NSIG)
   kill(-pgid, bytes[i]);
}

/**
 * helper_reap - Collect every ended process of the sandbox.
 * @command: the command's process; @status: receives its wait status.
 * Return: 1 once the command itself has ended.
 *
 * As the first process of the sandbox this also adopts and reaps whatever the
 * command left behind.
 */
static int helper_reap(pid_t command, int *status)
{
 pid_t pid;
 int st, done = 0;

 while ((pid = waitpid(-1, &st, WNOHANG)) > 0)
  if (pid == command) {
   *status = st;
   done = 1;
  }
 return done;
}

/* The channel is a fixed low descriptor, so it always fits a select set. */
typedef char helper_channel_fits_select[WPE_CONTAIN_CHANNEL_FD < FD_SETSIZE ? 1 : -1];

static void helper_replay_early(pid_t pgid);

/**
 * helper_wait - Wait for the command, passing the editor's orders on.
 * @command: its process; @orig: the signal mask outside the wait.
 * Return: its wait status.
 *
 * The wait unblocks the signals of @orig only while it sleeps, so a child
 * that ends or an order that arrives between the reap and the wait is never
 * lost.  pselect is POSIX, so this runs on macOS and the BSDs as well.
 * A closed channel is not put in the set: only a signal wakes the wait.
 * Readable, hang-up and error all make the channel readable here, and
 * helper_order reads which of them it was.
 */
static int helper_wait(pid_t command, const sigset_t *orig)
{
 fd_set readable;
 int status = 0, open_channel = 1;

 helper_replay_early(command);
 for (;;) {
  helper_child_ended = 0;
  if (helper_reap(command, &status))
   return status;
  FD_ZERO(&readable);
  if (open_channel)
   FD_SET(WPE_CONTAIN_CHANNEL_FD, &readable);
  if (pselect(WPE_CONTAIN_CHANNEL_FD + 1, &readable, NULL, NULL, NULL, orig) > 0
      && open_channel && FD_ISSET(WPE_CONTAIN_CHANNEL_FD, &readable))
   helper_order(command, &open_channel);
 }
}

/**
 * helper_exit_code - The exit number that stands for a wait status.
 * @status: the command's.
 * Return: its exit number, or what a shell gives a command ended by a signal.
 */
static int helper_exit_code(int status)
{
 if (WIFEXITED(status))
  return WEXITSTATUS(status);
 if (WIFSIGNALED(status))
  return HELPER_SIGNAL_EXIT_BASE + WTERMSIG(status);
 return 1;
}

/**
 * helper_probe - Say what this helper will restrict, and nothing else.
 * @argc, @argv: the command line after --probe; only --abi-max is read.
 * Return: 0, or 2 for a word that is not an option.
 *
 * The editor asks once per session, through the real helper, so what it tells
 * the user ("landlock=11") is what the helper does inside the sandbox, not
 * what a header says.  What it prints is measured: the helper puts the profile
 * of the step without bubblewrap on a child of its own and tries to break each
 * hold (we_contain_lock.c), so a kernel whose version promises a right that
 * does not work reads as not holding it.  --abi-max N caps the answer the way
 * it caps the restriction: it masks what this kernel has, it is not an older
 * kernel.
 */
static int helper_probe(int argc, char **argv)
{
 WpeLockProfile lock;
 WpeLockResult result;
 char line[HELPER_PROBE_LINE_MAX];
 int i = 2, rc = 0;

 memset(&lock, 0, sizeof lock);
 while (i < argc && rc == 0)
  if (wpe_lock_option(&lock, argv, argc, &i) <= 0)
   rc = 2;
 lock.step = WPE_STEP_NOBWRAP;      /* the profile every start without bubblewrap asks: the files, no network */
 lock.fs = 1;
 lock.net_off = 1;
 if (rc == 0) {
  wpe_lock_measure(&lock, &result);
  wpe_lock_probe_line(&lock, &result, line, sizeof line);
  fputs(line, stdout);
  if (lock.verbose)
   fputs(result.canaries, stdout);
 }
 wpe_lock_profile_free(&lock);
 return rc;
}

/**
 * helper_streams_option - Read one of the helper's own stream options.
 * @streams: receives it; @argv, @argc: the command line; @i: where the word
 * is, moved past what was read.
 * Return: 1 when the word was one (and was read), 0 when it is not one of
 * these, -1 for one with a missing or bad number.
 */
static int helper_streams_option(HelperStreams *streams, char **argv, int argc, int *i)
{
 char *end;
 long marks;

 if (strcmp(argv[*i], WPE_CONTAIN_OPT_ERR_OUT) == 0 || strcmp(argv[*i], WPE_CONTAIN_OPT_ERR_NULL) == 0) {
  streams->err = strcmp(argv[*i], WPE_CONTAIN_OPT_ERR_OUT) == 0 ? HELPER_ERR_OUT : HELPER_ERR_NULL;
  (*i)++;
  return 1;
 }
 if (strcmp(argv[*i], WPE_CONTAIN_OPT_ERR_OWN) == 0) {
  streams->err = HELPER_ERR_OWN;
  (*i)++;
  return 1;
 }
 if (strcmp(argv[*i], WPE_CONTAIN_OPT_SAY_MARK) != 0)
  return 0;
 if (*i + 1 >= argc)
  return -1;
 marks = strtol(argv[*i + 1], &end, 10);
 if (*end != '\0' || marks < 0 || marks > HELPER_MARKS_MAX)
  return -1;
 streams->marks = marks;
 *i += 2;
 return 1;
}

/**
 * helper_same_option - Read one --same entry: a place the editor planned.
 * @places: receives it; @argv, @argc: the command line; @i: where the word is, moved past what was read.
 * Return: 1 when the word was one (and was read), 0 when it is not one, -1 for one that is no entry
 * or past the most the channel's word can number.
 */
static int helper_same_option(HelperPlaces *places, char **argv, int argc, int *i)
{
 if (strcmp(argv[*i], WPE_CONTAIN_OPT_SAME) != 0)
  return 0;
 if (*i + 1 >= argc || places->n >= WPE_CONTAIN_SAME_MAX || !wpe_pin_entry_path(argv[*i + 1]))
  return -1;
 places->entry[places->n++] = argv[*i + 1];
 *i += 2;
 return 1;
}

/**
 * helper_exec_option - Read the --exec word (after the checks the helper becomes the program) or --no-abstract.
 * @places: receives it; @argv: the command line; @i: where the word is, moved past it.
 * Return: 1 when the word was one of them, 0 when it is another.
 */
static int helper_exec_option(HelperPlaces *places, char **argv, int *i)
{
 if (strcmp(argv[*i], WPE_CONTAIN_OPT_NO_ABSTRACT) == 0) {
  places->no_abstract = 1;
  *i += 1;
  return 1;
 }
 if (strcmp(argv[*i], WPE_CONTAIN_OPT_EXEC) != 0)
  return 0;
 places->exec_only = 1;
 *i += 1;
 return 1;
}

/* The signal bytes that came with the order, kept for the command's group. */
static unsigned char helper_early[HELPER_READ_MAX];
static int helper_early_n;

/**
 * helper_hold_option - Read the --hold word: the start waits for the editor's order.
 * @places: receives it; @argv: the command line; @i: where the word is, moved past it.
 * Return: 1 when the word was --hold, 0 when it is another.
 */
static int helper_hold_option(HelperPlaces *places, char **argv, int *i)
{
 if (strcmp(argv[*i], WPE_CONTAIN_OPT_HOLD) != 0)
  return 0;
 places->hold = 1;
 *i += 1;
 return 1;
}

/**
 * helper_parent_option - Read the --parent-first word: the editor is process 1 itself.
 * @places: receives it; @argv: the command line; @i: where the word is, moved past it.
 * Return: 1 when the word was --parent-first, 0 when it is another.
 */
static int helper_parent_option(HelperPlaces *places, char **argv, int *i)
{
 if (strcmp(argv[*i], WPE_CONTAIN_OPT_PARENT_FIRST) != 0)
  return 0;
 places->parent_first = 1;
 *i += 1;
 return 1;
}

/**
 * helper_layer_option - Read --layer-lock PATH and take the shared lock on PATH.
 * @places: receives that it is held; @argv, @argc: the command line; @i: where the word is, moved past both.
 * Return: 1 when the word was --layer-lock and the lock is held, 0 when it is another, -1 when it cannot be.
 *
 * What the user gets: the downloads of the session are mounted by one sandbox at a time.  The descriptor
 * is close-on-exec and this process is not dumpable, so no command can close it or give the lock up.
 */
static int helper_layer_option(HelperPlaces *places, char **argv, int argc, int *i)
{
 int fd;

 if (strcmp(argv[*i], WPE_CONTAIN_OPT_LAYER_LOCK) != 0)
  return 0;
 if (*i + 1 >= argc)
  return -1;
 wpe_platform_not_dumpable();
 fd = open(argv[*i + 1], O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
 if (fd < 0 || flock(fd, LOCK_SH | LOCK_NB) != 0)
  return -1;
 places->layer_held = 1;
 *i += 2;
 return 1;
}

#ifdef WPE_CONTAIN_FACE
/**
 * helper_sweep_apart - Leave the editor's session and keep none of its streams and descriptors.
 * @keep: the one descriptor that stays.
 *
 * What the user gets: the removal outlives the editor and holds nothing of it: no terminal, no lock, no pipe.
 */
static void helper_sweep_apart(int keep)
{
 long fd, most = sysconf(_SC_OPEN_MAX);
 int nul;

 setsid();
 nul = open("/dev/null", O_RDWR);
 if (nul >= 0) {
  dup2(nul, STDIN_FILENO);
  dup2(nul, STDOUT_FILENO);
  dup2(nul, STDERR_FILENO);
 }
 if (most < 0 || most > HELPER_SWEEP_FDS)
  most = HELPER_SWEEP_FDS;
 for (fd = STDERR_FILENO + 1; fd < most; fd++)
  if (fd != keep)
   close((int)fd);
}

/** helper_sweep_alone - The process that removes @path and ends; it says one byte on @said once it stands apart. */
static void helper_sweep_alone(const char *path, dev_t dev, ino_t ino, int said)
{
 char lost[WPE_PATH_SIZE];

 helper_sweep_apart(said);
 if (chdir("/") != 0 || write(said, "", 1) != 1)
  _exit(EXIT_FAILURE);
 close(said);
 (void)setpriority(PRIO_PROCESS, 0, HELPER_SWEEP_NICE);   /* the user's own work comes first */
 _exit(wpe_tree_drop(path, dev, ino, HELPER_SWEEP_MODE, LONG_MAX, lost, sizeof lost, NULL) < 0);
}

/**
 * helper_sweep - `--sweep DEV INO PATH`: start the removal of a folder of the editor's and answer at once.
 * Return: 0 when the removing process runs on its own, else 1.
 *
 * What the user gets: a folder with more entries than the editor removes while he waits still leaves
 * memory, also when he has quit meanwhile.
 */
static int helper_sweep(int argc, char **argv)
{
 int said[2];
 char byte;
 pid_t pid;

 if (argc != 5 || pipe(said) != 0)
  return 1;
 pid = fork();
 if (pid == 0) {
  close(said[0]);
  helper_sweep_alone(argv[4], (dev_t)strtoull(argv[2], NULL, 10), (ino_t)strtoull(argv[3], NULL, 10), said[1]);
 }
 close(said[1]);
 return pid > 0 && read(said[0], &byte, 1) == 1 ? 0 : 1;
}
#endif

/**
 * helper_wait_go -Tell the editor the sandbox is ready and wait for its one order.
 * Return: 1 for GO; 0 for ABORT, for the end of the channel (the editor is gone) or a failed write.
 *
 * What the user gets: an overlay's lower folder, which no check inside the sandbox can identify, is
 * watched by the editor until this word, so a folder swapped on the way to it never shows another
 * folder: the command is not run.  A byte that is a signal number before the order is the user's Esc
 * or Ctrl-C for a command that does not exist yet: the start ends, as with ABORT.  One that came
 * with the order, after it, is the command's.  Nothing is waited for with a clock: the editor decides
 * or goes, and the end of the channel is the same as ABORT.
 */
static int helper_wait_go(void)
{
 unsigned char bytes[HELPER_READ_MAX];
 ssize_t n, i, k;
 int word = WPE_CONTAIN_READY_FLAG;

 if (write(WPE_CONTAIN_CHANNEL_FD, &word, sizeof word) != (ssize_t)sizeof word)
  return 0;
 for (;;) {
  n = read(WPE_CONTAIN_CHANNEL_FD, bytes, sizeof bytes);
  if (n < 0 && errno == EINTR)
   continue;
  if (n <= 0)
   return 0;
  for (i = 0; i < n; i++) {
   if (bytes[i] == WPE_CONTAIN_ORDER_ABORT)
    return 0;
   if (bytes[i] > 0 && bytes[i] < NSIG)
    return 0;                           /* the user's Esc or Ctrl-C before the command existed: the start ends */
   if (bytes[i] != WPE_CONTAIN_ORDER_GO)
    continue;
   for (k = i + 1; k < n && helper_early_n < HELPER_READ_MAX; k++)   /* a signal that came with the order is the command's */
    if (bytes[k] > 0 && bytes[k] < NSIG)
     helper_early[helper_early_n++] = bytes[k];
   return 1;
  }
 }
}

/**
 * helper_replay_early - Send the signals that arrived with the editor's go to the command's group.
 * @pgid: the command's group.
 *
 * What the user gets: an Esc that reached the helper in the same breath as the go still ends the
 * command, as it would have had the command been there to read it.
 */
static void helper_replay_early(pid_t pgid)
{
 int i;

 for (i = 0; i < helper_early_n; i++)
  kill(-pgid, helper_early[i]);
 helper_early_n = 0;
}

/**
 * helper_read_profile - Read the restrictions that precede the "--".
 * @argc, @argv: the command line; @lock: receives the profile; @streams:
 * receives the stream options; @places: receives the places the editor
 * planned (its entry list is allocated here); @first: receives the index of
 * the command's first word.
 * Return: 0, or -1 for a word that is no option or a missing command.
 */
static int helper_read_profile(int argc, char **argv, WpeLockProfile *lock, HelperStreams *streams,
                               HelperPlaces *places, int *first)
{
 int i = 2, mine;

 memset(lock, 0, sizeof *lock);
 memset(streams, 0, sizeof *streams);
 memset(places, 0, sizeof *places);
 places->entry = calloc((size_t)argc, sizeof *places->entry);
 places->opened = calloc((size_t)argc, sizeof *places->opened);
 if (!places->entry || !places->opened)
  return -1;
 while (i < argc && strcmp(argv[i], WPE_CONTAIN_HELPER_SEP) != 0) {
  mine = helper_streams_option(streams, argv, argc, &i);
  if (mine == 0)
   mine = helper_same_option(places, argv, argc, &i);
  if (mine == 0)
   mine = helper_hold_option(places, argv, &i);
  if (mine == 0)
   mine = helper_exec_option(places, argv, &i);
  if (mine == 0)
   mine = helper_parent_option(places, argv, &i);
  if (mine == 0)
   mine = helper_layer_option(places, argv, argc, &i);
  if (mine < 0)
   return -1;
  if (mine == 0 && wpe_lock_option(lock, argv, argc, &i) <= 0)
   return -1;
 }
 if (i + 1 >= argc)
  return -1;
 *first = i + 1;
 return 0;
}

/**
 * helper_place_open - Open one --same entry the way the editor did, and compare it with the plan.
 * @entry: "DEV:INO:PATH"; @fd: receives the descriptor of the place when it is the planned one.
 * Return: HELPER_PLACE_CHANGED when the place, opened inside the sandbox the way the editor opened it
 * (we_pin.h), is gone, is a link the user could have made, or has another device or inode;
 * HELPER_PLACE_NO_ROOM when no descriptor was left to open it, which says nothing of the place;
 * HELPER_PLACE_SAME when it is the same (@fd is then open and close-on-exec, the helper's to keep and
 * to close).
 */
static int helper_place_open(const char *entry, int *fd)
{
 unsigned long long want_dev, want_ino;
 const char *path;
 struct stat st;
 int opened;

 if (!wpe_pin_entry_split(entry, &want_dev, &want_ino, &path))
  return HELPER_PLACE_CHANGED;
 opened = wpe_pin_open(path);
 if (opened < 0 && (errno == EMFILE || errno == ENFILE))
  return HELPER_PLACE_NO_ROOM;
 if (opened < 0)
  return HELPER_PLACE_CHANGED;
 if (fstat(opened, &st) != 0 || (unsigned long long)st.st_dev != want_dev ||
     (unsigned long long)st.st_ino != want_ino) {
  close(opened);
  return HELPER_PLACE_CHANGED;
 }
 *fd = opened;
 return HELPER_PLACE_SAME;
}

/**
 * helper_room_for_places - Let this process hold every planned place open at once.
 * @places: the --same entries; their count decides the room, and the limit the helper was started
 * with is kept in @places to be given back.
 *
 * What the user gets: a view with more folders than the soft limit on open descriptors leaves room
 * for still starts, and no unchanged folder is called replaced because a descriptor ran out.  The
 * soft limit is raised only as far as the hard one allows, and only when the places need it.
 */
static void helper_room_for_places(HelperPlaces *places)
{
 struct rlimit want;
 rlim_t need = (rlim_t)places->n + HELPER_FDS_SPARE;

 places->raised = 0;
 if (getrlimit(RLIMIT_NOFILE, &places->limit) != 0)
  return;
 if (places->limit.rlim_cur == RLIM_INFINITY || places->limit.rlim_cur >= need)
  return;
 want = places->limit;
 want.rlim_cur = need;
 if (want.rlim_max != RLIM_INFINITY && want.rlim_cur > want.rlim_max)
  want.rlim_cur = want.rlim_max;
 places->raised = setrlimit(RLIMIT_NOFILE, &want) == 0;
}

/**
 * helper_room_give_back - Put back the soft limit on open descriptors the helper was started with.
 * @places: what helper_room_for_places kept.
 *
 * What the user gets: the command runs with the limit the user's session gave it, not the room the
 * helper took to hold the places.  Called once the places are closed, before the command exists.
 */
static void helper_room_give_back(const HelperPlaces *places)
{
 if (places->raised)
  setrlimit(RLIMIT_NOFILE, &places->limit);
}

/**
 * helper_close_places - Close every descriptor the places were opened with.
 * @places: the --same entries, opened or not.
 *
 * What the user gets: no descriptor of a host folder outlives the rules made on it, so none can reach
 * the command.
 */
static void helper_close_places(HelperPlaces *places)
{
 int i;

 for (i = 0; i < places->n; i++) {
  if (places->opened[i].fd >= 0)
   close(places->opened[i].fd);
  places->opened[i].fd = -1;
 }
}

/**
 * helper_first_changed - Open every planned place and find the first that is not what it was planned to be.
 * @places: the --same entries; each place that is the planned one gets its descriptor in @places->opened.
 * Return: its number in the editor's list, or -1 when every place is the same.  The descriptors stay
 * open: the rules of the profile are made on them (WpeLockProfile.pinned), never from the path again.
 * A place that could not be opened for want of a descriptor ends the look too, with @places->no_room
 * set: it was not found changed.
 */
static int helper_first_changed(HelperPlaces *places)
{
 int i, rc;

 for (i = 0; i < places->n; i++) {
  places->opened[i].path = wpe_pin_entry_path(places->entry[i]);
  places->opened[i].fd = -1;
 }
 for (i = 0; i < places->n; i++) {
  rc = helper_place_open(places->entry[i], &places->opened[i].fd);
  if (rc != HELPER_PLACE_SAME) {
   helper_close_places(places);
   places->no_room = rc == HELPER_PLACE_NO_ROOM;
   return i;
  }
 }
 return -1;
}

/**
 * helper_become_program - After the checks of a hosted engine's start: become the program.
 * @places: the --same entries, opened; @argv: the program and its words.
 *
 * What the user gets: the engine starts as the very process bubblewrap and pasta wait for, with the
 * descriptors, environment and signals it would have had without the check, and no descriptor of a
 * folder.  Return: only when the program could not be executed, the helper's exit status for that.
 */
static int helper_become_program(HelperPlaces *places, char **argv)
{
 int err;

 helper_close_places(places);
 helper_room_give_back(places);
 execv(argv[0], argv);
 err = errno;
 helper_say_no_run(argv[0], err);
 return WPE_CONTAIN_HELPER_EXEC_FAILED;
}

/**
 * helper_give_up_no_room - End without running the command: the planned places could not all be
 * held open, so they could not all be compared.
 *
 * What the user gets: the start says it could not run the command for want of open files, never that
 * a folder nobody touched was replaced.
 */
static int helper_give_up_no_room(const HelperPlaces *places)
{
 helper_say(HELPER_SAY_NO_ROOM);
 if (!places->exec_only)       /* a hosted engine has no channel: its standard input is its own */
  helper_tell(WPE_CONTAIN_NORUN_FLAG | (EMFILE & WPE_CONTAIN_NORUN_ERRNO_MASK));
 return WPE_CONTAIN_HELPER_EXEC_FAILED;
}

/**
 * helper_give_up_changed - End without running the command: a place was replaced after the plan.
 * @places: the --same entries; @which: the number of the one that differs.
 *
 * What the user gets: a command that is never shown another folder.  The channel gets the CHANGED
 * word with the number, and the editor writes the sentence that names the folder; the helper's own
 * words, with the place, go to the helper stream for the trace.
 */
static int helper_give_up_changed(const HelperPlaces *places, int which)
{
 helper_say(HELPER_SAY_CHANGED);
 helper_say(wpe_pin_entry_path(places->entry[which]));
 helper_say("\n");
 if (!places->exec_only)
  helper_tell(WPE_CONTAIN_CHANGED_FLAG | (which & WPE_CONTAIN_CHANGED_MASK));
 return WPE_CONTAIN_HELPER_LOCK_FAILED;
}

/**
 * helper_say_not_held - Say on the command's output which holds are missing.
 * @missing: them, as words.
 *
 * The model reads it as the tool's result: which wall this system lacks, so a
 * refusal is not mistaken for the command's own failure.
 */
static void helper_say_not_held(const char *missing)
{
 helper_say(WPE_CONTAIN_SAY_NOT_HELD);
 helper_say(missing);
 helper_say(WPE_CONTAIN_SAY_NOT_HELD_END);
}

/**
 * helper_restrict - Put the profile's restrictions on this process, and so on
 * the command it starts.
 * @lock: the profile; @result: receives what was held.  Return: 0, or -1
 * after saying why on the command's output: a command that cannot be held is
 * not run un-held.  The holds that were missing are in @result->missing.
 */
static int helper_restrict(const WpeLockProfile *lock, WpeLockResult *result)
{
 int rc = wpe_lock_apply(lock, result);

 if (rc == 0)
  return 0;
 if (rc == WPE_LOCK_NOT_HELD)
  helper_say_not_held(result->missing_text);
 else
  helper_say(WPE_CONTAIN_SAY_NO_LOCK);
 return -1;
}

/**
 * helper_give_up - End without running the command, and say so on the channel.
 * @missing: the holds that were missing (0 for a layer that failed to load).
 *
 * The channel gets a status no command can have (we_contain_proto.h), not the
 * exit number 126: a command that exits 126 is a command, and the editor must
 * be able to tell it from a start that was refused, so that only a real
 * refusal makes it forget what it learned about this system.  The reason was
 * already said on the helper's stream; the editor writes the sentence of the
 * result from the holds on the channel.
 */
static int helper_give_up(unsigned missing)
{
 helper_tell(WPE_CONTAIN_REFUSED_FLAG | (int)(missing & WPE_CONTAIN_REFUSED_HOLDS_MASK));
 return WPE_CONTAIN_HELPER_LOCK_FAILED;
}

/**
 * helper_may_end_everything - May this helper signal every process it can reach?
 * @step: the profile's step; @held: what apply proved on this helper;
 * @start_parent: the parent's number recorded when the helper started.
 * Return: 1 or 0.  Asked at the command's end, so a parent that went away
 * while the command ran is seen.
 *
 * Protects the user's other programs and their desktop: kill(-1) goes to
 * everything the sender may signal, so it is sent only when this very helper
 * showed, with a witness made before its restrictions, that a signal to a
 * process outside is refused to it, and never from a helper that has lost the
 * parent it started with.  An orphan is adopted by the first process or by a
 * user subreaper (a desktop session), so the test is that the parent is still
 * the recorded one, not that its number is above 1.  @parent_first: the editor
 * said that it is the first process itself.
 */
static int helper_may_end_everything(int step, const WpeLockResult *held, pid_t start_parent,
                                     const HelperPlaces *places)
{
 /* A held layer, this program the sandbox's first: the kernel gives a first process's locks up before it
    ends the others, so they are ended while the lock is still held.  Nothing outside can be reached. */
 if (places->layer_held && getpid() == 1)
  return 1;
 return wpe_contain_end_all_allowed(step, held->held, held->witnessed, (int)getppid(), (int)start_parent,
                                    places->parent_first);
}

/**
 * helper_end_everything - End every process of this helper's domain but itself.
 *
 * Only for the step without namespaces, and only where helper_may_end_everything
 * says so: the signal reaches the command's own processes (and nothing the
 * user runs outside, which the scope hides), so a command that started its own
 * session and kept running does not outlive the command's end and the user's
 * look at what it changed.  The helper is their subreaper: each one that dies
 * is reaped here, and the wait ends when none is left.
 */
static void helper_end_everything(void)
{
 int st;

 do {
  kill(-1, SIGKILL);
  while (waitpid(-1, &st, 0) > 0 || errno == EINTR)
   ;
 } while (errno != ECHILD);
}

#ifdef WPE_CONTAIN_FACE
/**
 * helper_become_git - Bound over a session's git: ask the editor for a line that writes held settings,
 * else become the real git, words and name unchanged.
 */
static int helper_become_git(int argc, char **argv)
{
 const char *real = wpe_gitfront_real();
 const int status = argc ? wpe_gitfront_asked(argc, argv) : -1;

 if (status >= 0)
  return status;
 if (real)
  execv(real, argv);
 return wpe_gitfront_say_unstarted(real);
}
#endif

int main(int argc, char **argv)
{
 struct sigaction sa;
 sigset_t block, orig;
 WpeLockProfile lock;
 WpeLockResult held;
 HelperStreams streams;
 HelperPlaces places;
 pid_t command;
 const pid_t start_parent = getppid();   /* before anything can orphan this helper */
 int status, first = 0, step, err, report[2], changed;

 /* Before anything else is read: the keeper is started beside every command
    of the assistant's and needs nothing of what follows. */
 if (argc >= 2 && strcmp(argv[1], WPE_CONTAIN_HELPER_KEEP) == 0)
  return wpe_keep_main(argc, argv);
#ifdef WPE_CONTAIN_FACE
 int hook;

 if (argc >= 2 && strcmp(argv[1], WPE_CONTAIN_HELPER_SWEEP) == 0)
  return helper_sweep(argc, argv);
 if (argc >= 1 && wpe_gitfront_wanted(argv[0]))
  return helper_become_git(argc, argv);
 if (argc >= 1 && (hook = wpe_gitcopy_hook(argv)) != 0)
  return hook;
 if (wpe_face_wanted(argc, argv))
  return wpe_face_main(argc, argv);     /* a lane's command line: the same owner as the editor's */
#endif
 if (argc >= 2 && strcmp(argv[1], WPE_LOCK_OPT_PROBE) == 0)
  return helper_probe(argc, argv);
 if (argc < 4 || strcmp(argv[1], WPE_CONTAIN_HELPER_STAGE2) != 0 ||
     helper_read_profile(argc, argv, &lock, &streams, &places, &first) != 0) {
  helper_say(HELPER_USAGE);
  return 2;
 }
 /* The command runs as the same user: it must not be able to read this
    process's memory or attach to it (the channel to the editor and the
    group's end are its own). */
 wpe_platform_not_dumpable();
 /* First of all, before the restrictions and before any place is read: the sandbox is finished, and
    each place it shows must be the folder the editor planned. */
 helper_room_for_places(&places);
 changed = helper_first_changed(&places);
 if (changed >= 0 && places.no_room)
  return helper_give_up_no_room(&places);
 if (changed >= 0)
  return helper_give_up_changed(&places, changed);
 if (places.exec_only && places.no_abstract && wpe_lock_scope_abstract() < 0) {
  helper_say(HELPER_SAY_NO_ABSTRACT);
  return WPE_CONTAIN_HELPER_LOCK_FAILED;
 }
 if (places.exec_only)
  return helper_become_program(&places, argv + first);
 /* An overlay's lower folder is held by the editor's watch until it says go: nothing is restricted
    and nothing is run before that. */
 if (places.hold && !helper_wait_go()) {
  helper_close_places(&places);
  return WPE_CONTAIN_HELPER_LOCK_FAILED;
 }
 /* The rules of the profile are made on the descriptors just compared, so nothing is resolved again
    between the comparison and the rule; they are closed before the command exists. */
 lock.pinned = places.opened;
 lock.npinned = (size_t)places.n;
 err = helper_restrict(&lock, &held);
 helper_close_places(&places);
 helper_room_give_back(&places);
 free(places.entry);
 free(places.opened);
 if (err != 0)
  return helper_give_up(held.missing);
 step = lock.step;
 signal(SIGPIPE, SIG_IGN);   /* an editor that is gone must not end the report half-written */
 helper_say_marks(streams.marks);
 memset(&sa, 0, sizeof sa);
 sa.sa_handler = helper_on_child;
 sigemptyset(&sa.sa_mask);
 sigaction(SIGCHLD, &sa, NULL);
 sigemptyset(&block);
 sigaddset(&block, SIGCHLD);
 sigprocmask(SIG_BLOCK, &block, &orig);
 wpe_lock_profile_free(&lock);
 err = helper_report_open(report);
 if (err == 0) {
  command = fork();
  err = helper_command_started(command, report, argv + first, &orig, &streams);
 }
 if (err != 0) {
  helper_tell(WPE_CONTAIN_NORUN_FLAG | (err & WPE_CONTAIN_NORUN_ERRNO_MASK));
  return WPE_CONTAIN_HELPER_EXEC_FAILED;
 }
 helper_tell(WPE_CONTAIN_STARTED_FLAG);
 status = helper_wait(command, &orig);
 if (helper_may_end_everything(step, &held, start_parent, &places))
  helper_end_everything();
 helper_tell(status);
 return helper_exit_code(status);
}
