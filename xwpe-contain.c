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
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#include "we_contain_lock.h"
#include "we_contain_proto.h"
#include "we_platform.h"

#define HELPER_USAGE "usage: xwpe-contain --stage2 [--fs] [--ro PATH]... [--rw PATH]... [--net-off] [--no-unix] -- PROGRAM [ARGUMENT...]\n" \
                     "       xwpe-contain --probe\n"
#define HELPER_NO_LOCK "cannot hold the command: the restrictions could not be put on it, so it is not run\n"
#define HELPER_NOT_HELD "cannot hold the command: this system does not hold "
#define HELPER_NOT_HELD_END " for it (the sandbox's floor), so it is not run\n"
#define HELPER_STATUS_SHIFT 8           /* where a wait status keeps the exit number */
#define HELPER_NO_RUN "cannot run "
#define HELPER_NO_RUN_END ": "
#define HELPER_SIGNAL_EXIT_BASE 128     /* a shell's exit number for a command ended by a signal */
#define HELPER_READ_MAX 32              /* control bytes read at once */
#define HELPER_PROBE_LINE_MAX 512       /* the probe's one line */

static volatile sig_atomic_t helper_child_ended;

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
 * helper_say_no_run - Say on the command's output why it could not be run.
 * @prog: the program; @err: the errno.
 *
 * The same words the editor's own children use, so the model reads
 * "cannot run X: No such file or directory" whether or not a sandbox is there.
 */
static void helper_say_no_run(const char *prog, int err)
{
 const char *reason = strerror(err);

 helper_write_all(STDERR_FILENO, HELPER_NO_RUN, strlen(HELPER_NO_RUN));
 helper_write_all(STDERR_FILENO, prog, strlen(prog));
 helper_write_all(STDERR_FILENO, HELPER_NO_RUN_END, strlen(HELPER_NO_RUN_END));
 helper_write_all(STDERR_FILENO, reason, strlen(reason));
 helper_write_all(STDERR_FILENO, "\n", 1);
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
 * @argv: the command and its arguments; @orig: the signal mask to restore.
 *
 * Its own process group, no input (the editor's channel is not the command's
 * stdin), the default signals; then exec.  Does not return.
 */
static void helper_run_command(char **argv, const sigset_t *orig)
{
 int nul;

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
 execv(argv[0], argv);
 helper_say_no_run(argv[0], errno);
 _exit(WPE_CONTAIN_HELPER_EXEC_FAILED);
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
  kill(-pgid, SIGKILL);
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

/**
 * helper_wait - Wait for the command, passing the editor's orders on.
 * @command: its process; @orig: the signal mask outside the wait.
 * Return: its wait status.
 */
static int helper_wait(pid_t command, const sigset_t *orig)
{
 struct pollfd pfd;
 int status = 0, open_channel = 1;

 for (;;) {
  helper_child_ended = 0;
  if (helper_reap(command, &status))
   return status;
  pfd.fd = open_channel ? WPE_CONTAIN_CHANNEL_FD : -1;
  pfd.events = POLLIN;
  pfd.revents = 0;
  if (ppoll(&pfd, 1, NULL, orig) > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)))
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
 * helper_read_profile - Read the restrictions that precede the "--".
 * @argc, @argv: the command line; @lock: receives the profile; @first:
 * receives the index of the command's first word.
 * Return: 0, or -1 for a word that is no option or a missing command.
 */
static int helper_read_profile(int argc, char **argv, WpeLockProfile *lock, int *first)
{
 int i = 2;

 memset(lock, 0, sizeof *lock);
 while (i < argc && strcmp(argv[i], WPE_CONTAIN_HELPER_SEP) != 0)
  if (wpe_lock_option(lock, argv, argc, &i) <= 0)
   return -1;
 if (i + 1 >= argc)
  return -1;
 *first = i + 1;
 return 0;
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
 helper_write_all(STDERR_FILENO, HELPER_NOT_HELD, strlen(HELPER_NOT_HELD));
 helper_write_all(STDERR_FILENO, missing, strlen(missing));
 helper_write_all(STDERR_FILENO, HELPER_NOT_HELD_END, strlen(HELPER_NOT_HELD_END));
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
  helper_write_all(STDERR_FILENO, HELPER_NO_LOCK, strlen(HELPER_NO_LOCK));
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
 * already said on stderr, which the model reads as the tool's result.
 */
static int helper_give_up(unsigned missing)
{
 int status = WPE_CONTAIN_REFUSED_FLAG | (int)(missing & WPE_CONTAIN_REFUSED_HOLDS_MASK);

 helper_write_all(WPE_CONTAIN_CHANNEL_FD, (const char *)&status, sizeof status);
 return WPE_CONTAIN_HELPER_LOCK_FAILED;
}

/**
 * helper_end_everything - End every process of this helper's domain but itself.
 *
 * Only for the step without namespaces, and only once the signal scope was
 * measured: the signal reaches the command's own processes (and nothing the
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

int main(int argc, char **argv)
{
 struct sigaction sa;
 sigset_t block, orig;
 WpeLockProfile lock;
 WpeLockResult held;
 pid_t command;
 int status, first = 0, end_all;

 if (argc >= 2 && strcmp(argv[1], WPE_LOCK_OPT_PROBE) == 0)
  return helper_probe(argc, argv);
 if (argc < 4 || strcmp(argv[1], WPE_CONTAIN_HELPER_STAGE2) != 0 ||
     helper_read_profile(argc, argv, &lock, &first) != 0) {
  helper_write_all(STDERR_FILENO, HELPER_USAGE, strlen(HELPER_USAGE));
  return 2;
 }
 /* The command runs as the same user: it must not be able to read this
    process's memory or attach to it (the channel to the editor and the
    group's end are its own). */
 wpe_platform_not_dumpable();
 if (helper_restrict(&lock, &held) != 0)
  return helper_give_up(held.missing);
 end_all = lock.step == WPE_STEP_NOBWRAP && (held.held & WPE_HOLD_SIGNAL) && (held.held & WPE_HOLD_LIFETIME);
 signal(SIGPIPE, SIG_IGN);   /* an editor that is gone must not end the report half-written */
 memset(&sa, 0, sizeof sa);
 sa.sa_handler = helper_on_child;
 sigemptyset(&sa.sa_mask);
 sigaction(SIGCHLD, &sa, NULL);
 sigemptyset(&block);
 sigaddset(&block, SIGCHLD);
 sigprocmask(SIG_BLOCK, &block, &orig);
 wpe_lock_profile_free(&lock);
 command = fork();
 if (command < 0) {
  helper_say_no_run(argv[first], errno);
  return WPE_CONTAIN_HELPER_EXEC_FAILED;
 }
 if (command == 0)
  helper_run_command(argv + first, &orig);
 setpgid(command, command);   /* both sides: the group exists before any order */
 status = helper_wait(command, &orig);
 if (end_all)
  helper_end_everything();
 helper_write_all(WPE_CONTAIN_CHANNEL_FD, (const char *)&status, sizeof status);
 return helper_exit_code(status);
}
