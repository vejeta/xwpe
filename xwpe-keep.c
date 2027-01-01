/* xwpe-keep.c -- the small process that stays beside an assistant's command:
 * `xwpe-contain --keep <group> [<word>]`.
 *
 * A command the assistant starts leads a process group of its own.  The
 * keeper is a member of that group from before the command runs, so the
 * group's number stays the group's while the keeper lives, and the keeper
 * signals the group from inside it, with kill(0): no number that the system
 * could have given to a program of the user's meanwhile.
 *
 * It talks to the editor over one socket (WPE_KEEP_FD) and does what the
 * bytes say (we_contain_proto.h).  When the editor's end closes, the editor
 * is gone, however it went: the group is asked to end and, after
 * WPE_KEEP_GRACE_MS, killed.  A keeper that is alone in its group ends, or is
 * let go by the editor, so none stays behind a command that is over.
 *
 * Some programs of a command take a group of their own (`timeout`, a shell
 * with job control).  They are still in the command's session, and when the
 * editor is gone they end too, where the system can signal a process without
 * the risk of reaching another one that was given its number (Linux).
 *
 * A program that makes a session of its own is known by the <word> the command
 * carries in its environment: one of the user's own programs that has it was
 * started by the command.  Those end with the editor too, also when the
 * command itself has ended and only such a job was kept: the keeper stays for
 * it.  A program that emptied its environment is not reached.  A command with
 * no word (its sandbox ends everything, or the system shows no program's
 * environment) is kept by its group and session alone.
 *
 * Its starter has made it deaf to the signals a group is sent, has given it
 * /dev/null as its input and output and has closed every other descriptor
 * (we_child.c).  It was started by exec and has one thread, so after its fork
 * it may call anything: it is no copy of the editor.
 */
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include "we_ai_gone.h"
#include "we_contain_proto.h"
#define WPE_PLATFORM_WANTS_PINNED_SIGNAL
#include "we_platform.h"
#include "we_procid.h"

#define KEEP_ORDERS_AT_ONCE 16     /* the most orders one read takes */
#define KEEP_OUT_MAX        256    /* programs outside held at once; more are asked and not held */
#define KEEP_OUT_SEEN       1024   /* what one walk may name */
#define KEEP_OUT_ROUNDS     20     /* walks the last SIGKILL may take: nobody waits for the keeper */
#define KEEP_LOOK_MS        200    /* how often the keeper notes that the editor is there */
#define KEEP_LATE_MS        300    /* a last look older than this: the keeper came late to the editor's end */

/* What carries the command's word outside its session, held since it was asked to end. */
typedef struct {
 WpeProcidMark mark;
 int held;
} KeepOut;

static KeepOut keep_out[KEEP_OUT_MAX];
static int keep_out_n;

/**
 * keep_alone - Is the keeper the only member of its group?
 *
 * It steps out into a group of its own, asks whether anybody is left, and
 * steps in again.  A group can be joined only inside one's own session, so the
 * step in never lands in a group of the user's; when it is refused, the group
 * has emptied meanwhile.
 * Return: 1 when nobody else is there, 0 when somebody is or it cannot be told.
 */
static int keep_alone(pid_t group)
{
 if (setpgid(0, 0) != 0)
  return 0;
 if (kill(-group, 0) != 0 && errno == ESRCH)
  return 1;
 return setpgid(0, group) != 0;
}

/**
 * keep_signal - Send @sig to every member of the keeper's group, itself
 * included, and to nobody else: only while the keeper is in that group.
 *
 * Where a SIGKILL has to be sent more than once the keeper steps out first, or
 * the first one would end it and leave a member that lost it running.
 */
static void keep_signal(pid_t group, int sig)
{
 if (getpgrp() != group)
  return;
 if (WPE_PLATFORM_KILL_TRIES > 1 && sig == SIGKILL && setpgid(0, 0) == 0)
  (void)wpe_procid_kill(-group, sig);
 kill(0, sig);
}

#if WPE_PLATFORM_PINNED_SIGNAL
/**
 * keep_stray - Signal @pid with @sig when it is a program of the keeper's
 * session that is not in @group.  The process is held before it is asked
 * about, so the one signalled is the one that was found in the session.
 * One whose group has wholly ended and was never waited for is none: below a
 * first process that waits for nobody it stays in the table for good.
 * Return: 1 when there is such a program.
 */
static int keep_stray(pid_t group, pid_t pid, int sig)
{
 int found = 0;
 int held;
 pid_t theirs;
 long runs = 0;

 if (pid <= 1 || pid == getpid() || getsid(pid) != group)
  return 0;
 held = wpe_platform_pin(pid);
 if (held < 0)
  return 0;
 theirs = getpgid(pid);
 if (getsid(pid) == group && theirs != group && !wpe_procid_group_ended(theirs, &runs, 0))
  found = wpe_platform_pin_signal(held, sig) == 0;
 close(held);
 return found;
}
#endif

/**
 * keep_strays - Signal every program of the command's session that has a
 * group of its own; @sig 0 only asks.  Never in a session the command does
 * not lead, which would be the user's.
 * Return: how many there are, 0 also where they cannot be told.
 */
static int keep_strays(pid_t group, int sig)
{
 int n = 0;
#if WPE_PLATFORM_PINNED_SIGNAL
 DIR *table = getsid(0) == group ? opendir("/proc") : NULL;
 struct dirent *row;

 if (!table)
  return 0;
 while ((row = readdir(table)) != NULL)
  n += keep_stray(group, (pid_t)strtol(row->d_name, NULL, 10), sig);
 closedir(table);
#else
 (void)group;
 (void)sig;
#endif
 return n;
}

/**
 * keep_done - Is nothing of the command left beside the keeper?  Members that
 * have ended and that nobody waits for are nothing.
 */
static int keep_done(pid_t group)
{
 static long runs;            /* the member found running at the last look */

 return (keep_alone(group) || wpe_procid_group_ended(group, &runs, getpid()))
        && !keep_strays(group, 0);
}

/** keep_nap - One step of the time a command has to end after its editor has gone. */
static void keep_nap(void)
{
 struct timespec step = { 0, WPE_KEEP_GRACE_STEP_MS * 1000000L };

 while (nanosleep(&step, &step) != 0 && errno == EINTR)
  ;
}

/**
 * keep_out_running - How many of the held programs still run?  Those that have
 * ended are let go of.
 */
static int keep_out_running(void)
{
 int i, n = 0;

 for (i = 0; i < keep_out_n; i++)
 {
  if (wpe_procid_marked_runs(&keep_out[i].mark))
   keep_out[n++] = keep_out[i];
  else
   close(keep_out[i].held);
 }
 keep_out_n = n;
 return n;
}

/**
 * keep_out_ask - Ask one program that carries the word to end, and hold it so
 * that it is asked once.  One of the command's session is keep_strays' to ask.
 * Return: 1 when it was the command's and was asked.
 */
static int keep_out_ask(pid_t group, const char *word, long pid)
{
 WpeProcidMark mark;
 int held;

 if (getsid((pid_t)pid) == group)
  return 0;
 held = wpe_procid_hold_tagged(pid, word, &mark);
 if (held < 0)
  return 0;
 wpe_procid_signal_held(held, SIGTERM);
 if (keep_out_n < KEEP_OUT_MAX)
 {
  keep_out[keep_out_n].mark = mark;
  keep_out[keep_out_n++].held = held;
 }
 else
  close(held);
 return 1;
}

/**
 * keep_out_left - Does anything the command put in another session still run?
 * What is found is asked to end.  The table is walked only when nothing held
 * runs, so the wait of the grace costs no walk at each step.
 * @word: the command's, or NULL.
 */
static int keep_out_left(pid_t group, const char *word)
{
 long pids[KEEP_OUT_SEEN];
 int i, n, left = 0;

 if (!word)
  return 0;
 if (keep_out_running())
  return 1;
 n = wpe_procid_tagged(word, (long)group, pids, KEEP_OUT_SEEN);
 for (i = 0; i < n; i++)
  left += keep_out_ask(group, word, pids[i]);
 return left > 0;
}

/**
 * keep_out_kill - SIGKILL to everything that carries the word, wherever it is.
 * @word: the command's, or NULL.
 *
 * The command's own group is not left out: a member that still runs could
 * start another program behind the look.  Looks again after each, for what
 * one of them started before it died, until a look finds nothing; bounded, for
 * a program that starts others faster.
 */
static void keep_out_kill(const char *word)
{
 long pids[KEEP_OUT_SEEN];
 WpeProcidMark mark;
 int round, i, n, held;

 if (!word)
  return;
 for (round = 0; round < KEEP_OUT_ROUNDS; round++)
 {
  n = wpe_procid_tagged(word, 0L, pids, KEEP_OUT_SEEN);
  if (n == 0)
   return;
  for (i = 0; i < n; i++)
  {
   held = wpe_procid_hold_tagged(pids[i], word, &mark);
   if (held < 0)
    continue;
   wpe_procid_signal_held(held, SIGKILL);
   close(held);
  }
 }
}

/**
 * keep_ended - Is nothing of the command left, in its session or outside?
 * What is found outside has been asked to end.
 */
static int keep_ended(pid_t group, const char *word)
{
 const int outside = keep_out_left(group, word);

 return keep_done(group) && !outside;
}

static int keep_note = -1;         /* the open file for the keeper's words, or none */
static int keep_note_is_own;       /* that file is its command's own one: no run is open */
static WpeGoneMoment keep_alive;   /* the last moment the editor was seen to be there, while a run is open */
static int keep_saw_alive;

/**
 * keep_wait - While a run is open: wait for the editor's next order or its
 * end, and note again and again that the editor is there.
 *
 * A keeper that got no processor, or was stopped, sees the end of the editor
 * late, and what the user changed meanwhile would be dated as the command's.
 * The last look before that shows how late it is.  With no run open nothing
 * is dated by the editor's end, and the keeper of an engine at rest sleeps,
 * so a chat left open for hours costs the user's battery nothing.
 */
static void keep_wait(void)
{
 struct pollfd editor = { WPE_KEEP_FD, POLLIN, 0 };
 WpeGoneMoment now;
 int got, known;

 while (keep_note >= 0 && !keep_note_is_own)
 {
  known = wpe_gone_now(&now) == 0;      /* before the look: the editor was there at this moment */
  got = poll(&editor, 1, 0);
  if (got > 0)
   return;
  if (got == 0 && known)
  {
   keep_alive = now;
   keep_saw_alive = 1;
  }
  if (poll(&editor, 1, KEEP_LOOK_MS) > 0)
   return;
 }
}

/**
 * keep_note_take - What came with orders: the file of the run open now, or the
 * command's own, in the place of the one before, or with a WPE_KEEP_NOTE alone
 * none.  The file ends what one read gives, so an order that came without one
 * is the older and the last byte says which file it is.
 */
static void keep_note_take(struct msghdr *m, const unsigned char *orders, size_t n)
{
 const struct cmsghdr *c = CMSG_FIRSTHDR(m);
 const int comes = c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS && c->cmsg_len >= CMSG_LEN(sizeof(int));

 if (!comes && !memchr(orders, WPE_KEEP_NOTE, n) && !memchr(orders, WPE_KEEP_NOTE_OWN, n))
  return;
 if (keep_note >= 0)
  close(keep_note);
 keep_note = -1;
 keep_note_is_own = orders[n - 1] == WPE_KEEP_NOTE_OWN;
 if (comes)
  memcpy(&keep_note, CMSG_DATA(c), sizeof keep_note);
}

/**
 * keep_read - Wait for orders from the editor and read them, with the file
 * that comes with WPE_KEEP_NOTE.
 * Return: as read(2).
 */
static ssize_t keep_read(unsigned char *orders, size_t room)
{
 union {
  struct cmsghdr align;
  char bytes[CMSG_SPACE(sizeof(int))];
 } control;
 struct iovec into;
 struct msghdr m;
 ssize_t n;

 keep_wait();
 memset(&m, 0, sizeof m);
 into.iov_base = orders;
 into.iov_len = room;
 m.msg_iov = &into;
 m.msg_iovlen = 1;
 m.msg_control = control.bytes;
 m.msg_controllen = sizeof control.bytes;
 n = recvmsg(WPE_KEEP_FD, &m, 0);
 if (n > 0)
  keep_note_take(&m, orders, (size_t)n);
 return n;
}

/**
 * keep_say - Add the line that says @says of the moment @m to the file the
 * editor sent.  In one piece, for other keepers add to the same file; one that
 * cannot be written is a doubt for the next start.
 */
static void keep_say(WpeGoneSays says, const WpeGoneMoment *m)
{
 char line[WPE_GONE_LINE_MAX];
 const size_t len = wpe_gone_line(line, says, m);
 ssize_t put;

 if (keep_note < 0 || len == 0)
  return;
 do
  put = write(keep_note, line, len);
 while (put < 0 && errno == EINTR);
}

/**
 * keep_say_gone - Say when the editor went: now, or, when the keeper may have
 * come late, the last moment the editor was seen.  What the command wrote
 * between the two is a doubt then, and nothing the user changed after the end
 * is dated before it.  In the command's own file the line only says that the
 * editor went, and the one about the command's end is what dates.
 * Return: 1 when a moment is known.
 */
static int keep_say_gone(void)
{
 WpeGoneMoment now;
 long long since;

 if (wpe_gone_now(&now) != 0)
  return 0;
 if (keep_note_is_own)
 {
  keep_say(WPE_GONE_EDITOR, &now);
  return 1;
 }
 if (!keep_saw_alive)
  return 0;
 since = wpe_gone_between_ms(&keep_alive, &now);
 keep_say(WPE_GONE_EDITOR, since < 0 || since > KEEP_LATE_MS ? &keep_alive : &now);
 return 1;
}

/** keep_say_over - Say that nothing of the command is left now. */
static void keep_say_over(void)
{
 WpeGoneMoment now;

 if (wpe_gone_now(&now) == 0)
  keep_say(WPE_GONE_COMMAND, &now);
}

/**
 * keep_editor_gone - The editor has gone and the command has not: ask it to
 * end, give it the grace, then kill it.  Returns as soon as nothing of the
 * command is left beside the keeper; the kill of the group ends the keeper,
 * which then says no moment for the command's end.
 * @word: what the command carries in its environment, or NULL.
 */
static void keep_editor_gone(pid_t group, const char *word)
{
 int i;

 if (keep_ended(group, word))
  return;
 keep_strays(group, SIGTERM);
 keep_signal(group, SIGTERM);
 for (i = 0; i < WPE_KEEP_GRACE_MS / WPE_KEEP_GRACE_STEP_MS; i++)
 {
  keep_nap();
  if (keep_ended(group, word))
   return;
 }
 keep_strays(group, SIGKILL);
 keep_out_kill(word);
 keep_signal(group, SIGKILL);   /* last: it ends the keeper */
}

/**
 * keep_answer - Answer the editor's question: see we_contain_proto.h.  A
 * write that fails means the editor's end is closed, which the next read
 * says.
 */
static void keep_answer(char answer)
{
 if (write(WPE_KEEP_FD, &answer, 1) != 1)
  return;
}

/**
 * keep_ask - Say whether anything of the command is left.  What took a group
 * of its own counts, and is looked for after the keeper has seen whether its
 * group is empty, so a job that leaves the group meanwhile is not missed.
 * Return: 0 when nothing is left there.
 */
static int keep_ask(pid_t group)
{
 const int left = !keep_done(group);

 keep_answer(left ? WPE_KEEP_MEMBERS : WPE_KEEP_ALONE);
 return left;
}

/**
 * keep_order - Do what one byte of the editor's says.
 * @word: what the command carries, or NULL; with one an empty group does not
 * end the keeper, for a job of the command's may run outside it.
 * Return: 0 when the keeper is to end: the group was let go, or is empty.
 */
static int keep_order(pid_t group, const char *word, unsigned char byte)
{
 if (byte == WPE_KEEP_LET_GO)
  return 0;
 if (byte == WPE_KEEP_ASK)
  return keep_ask(group) || word;
 if (byte < NSIG)
 {
  keep_strays(group, byte);        /* first: a KILL of the group ends the keeper */
  keep_signal(group, byte);
 }
 return 1;
}

/**
 * keep_serve - Do what the editor's bytes say until the group is let go, is
 * empty, or the editor is gone.
 *
 * A closed end is told by the end of file, or, when the editor closed it with
 * an answer still unread, by a reset.
 */
static void keep_serve(pid_t group, const char *word)
{
 unsigned char orders[KEEP_ORDERS_AT_ONCE];
 ssize_t n, i;
 int said;

 for (;;)
 {
  n = keep_read(orders, sizeof orders);
  if (n < 0 && errno == EINTR)
   continue;
  if (n == 0 || (n < 0 && errno == ECONNRESET))
   break;
  if (n < 0)
   return;
  for (i = 0; i < n; i++)
   if (!keep_order(group, word, orders[i]))
    return;
 }
 said = keep_say_gone();         /* first: every step after it takes time */
 keep_editor_gone(group, word);
 if (said)
  keep_say_over();
}

/** keep_is_word - Is @text a command's word, with a value of its own? */
static int keep_is_word(const char *text)
{
 const size_t name = strlen(WPE_KEEP_WORD_NAME);

 return strncmp(text, WPE_KEEP_WORD_NAME, name) == 0 && text[name] != '\0';
}

/** wpe_keep_main - See we_contain_proto.h. */
int wpe_keep_main(int argc, char **argv)
{
 long group;
 char *end = NULL;
 const char *word = argc == 4 ? argv[3] : NULL;
 pid_t keeper;

 if ((argc != 3 && argc != 4) || (word && !keep_is_word(word)))
  return 2;
 group = strtol(argv[2], &end, 10);
 if (group <= 1 || !end || *end || getpgrp() != (pid_t)group)
  return 2;
 /* The keeper is a child of the process that was started, which ends at
    once: its starter waits for it and so is left with no child.  Its number
    is written before that end, so it is there before the starter goes on. */
 keeper = fork();
 if (keeper < 0)
  return 2;
 if (keeper > 0)
  return write(WPE_KEEP_FD, &keeper, sizeof keeper) == (ssize_t)sizeof keeper ? 0 : 2;
 keep_serve((pid_t)group, word);
 return 0;
}
