/* we_child.c -- the editor's children: started, watched and ended in one place.
 *
 * See we_child.h.  The SIGCHLD handler (WpeSignalChild, we_unix.c) reaps
 * every child with waitpid(-1, WNOHANG) and hands each one to
 * wpe_child_note_ended: a watched child's wait status goes to its own slot
 * and wakes the fd loop through a pipe.  Every child the editor starts is
 * watched from before its fork, so no status is ever kept anywhere else.
 * The loop then calls each ended child's owner back, between the user's
 * keys.
 *
 * pid, ended and status of a slot are written by the handler or with
 * SIGCHLD held; the rest only from the main loop.  The handler does this
 * work only on the editor's own thread (a library thread hands the signal
 * over), so it interrupts the very thread that reads these fields: the reads
 * see its stores in program order, on any CPU, with no fence.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#define WPE_PLATFORM_WANTS_OPENPTY   /* openpty: the header differs per system */
#include "we_platform.h"

#include "we_child.h"
#include "we_childsig.h"
#include "we_contain_proto.h"
#include "we_path.h"
#include "we_procid.h"
#include "we_read.h"
#include "we_shown.h"
#include "we_startplan.h"
#include "we_fmt.h"
#include "we_utf8.h"
#include "we_fdloop.h"
#include "we_seen.h"
#include "we_testseam.h"

extern char **environ;           /* a contained child's environment replaces it */

#define WPE_CHILD_EXEC_FAILED 1          /* a command that could not run */
#define WPE_CHILD_SAID_FAILED 127        /* one that said why, as a shell's */
#define WPE_CHILD_SAID_NOT_RUN 126       /* a program found that cannot be run */
#define WPE_CHILD_TTY_PATH_SIZE   WPE_PATH_SIZE  /* a terminal's path */
/* The first half of every sentence a child says about itself: what could not
   be done.  The reason follows, then a line end; the parent prepares the
   heads (WpeChildSaid) and the child only copies them. */
#define WPE_CHILD_TTY_FAILED_PRE   "cannot give "
#define WPE_CHILD_TTY_FAILED_POST  " a terminal: "
#define WPE_CHILD_TTY_FAILED_TEXT \
 WPE_CHILD_TTY_FAILED_PRE "%s" WPE_CHILD_TTY_FAILED_POST "%s"
#define WPE_CHILD_TTY_WITHOUT_PRE  ""
#define WPE_CHILD_TTY_WITHOUT_POST " runs without a controlling terminal: "
#define WPE_CHILD_DIR_FAILED_PRE   "cannot enter "
#define WPE_CHILD_DIR_FAILED_POST  ": "
#define WPE_CHILD_RUN_FAILED_PRE   WPE_CONTAIN_SAY_NO_RUN
#define WPE_CHILD_RUN_FAILED_POST  WPE_CONTAIN_SAY_NO_RUN_END
#define WPE_CHILD_CHANNEL_WORDS    4   /* the most words the helper writes: STARTED and the end, or one */
#define WPE_CHILD_STATUS_WORD_MASK 0xffff   /* a wait status has 16 bits: a word with another bit set is no status */
#define WPE_CHILD_SAID_END         "\r\n"
#define WPE_CHILD_REASON_FALLBACK  "error "   /* an errno with no prepared text */
#define WPE_CHILD_LINE_MAX    128        /* a line for the status row */
#define WPE_CHILD_NOT_STARTED_FMT "%s not started: too many programs running"
#define WPE_CHILD_DID_NOT_END_FMT "%s did not end"
#define WPE_CHILD_UNNAMED         "a program"   /* a spec that named nothing */
#define WPE_CHILD_PIPE_RD 0
#define WPE_CHILD_PIPE_WR 1
/* The child's own descriptor 0, set up between fork and exec; the editor's
   keyboard is never read here. */
#define WPE_CHILD_FD_IN   0

typedef struct {
 volatile sig_atomic_t pid;      /* the child, or 0 while the slot is free */
 volatile sig_atomic_t ended;    /* the handler reaped it */
 volatile sig_atomic_t status;   /* its wait status, once ended */
 volatile sig_atomic_t group;    /* it leads a group the handlers may end */
 WpeChild *child;                /* the child of wpe_child_start, or the owner's
                                    own record of one let go of */
 WpeChildEndedFn child_ended;
 void *child_data;
 const char *what;
 int report_rd;                  /* the editor's end of the child's report pipe
                                    (main loop only), or WPE_CHILD_NO_FD:
                                    read once, when its end is delivered, and
                                    closed with the slot */
 int report_norun;               /* spec->outcome_from_report */
} WpeChildSlot;

static WpeChildSlot wpe_child_table[WPE_CHILD_MAX];

/* The rest of a group: what outlives its leader.
 *
 * Every process group the owner starts has a record from its fork until the
 * owner has looked and found nothing of it left.  The leader's slot is freed
 * when the leader is reaped, but a member of its group may run on (a command
 * the shell put in the background, a compiler the build started): the slot is
 * the leader's, the record is the group's.  A record leaves the table in one
 * function, wpe_child_rest_close, called from the look that found the group
 * empty or from the eviction that says so; nothing else forgets a group.
 * A group's number is signalled as a group only while an open record holds
 * it, and the system does not give a number out again while a group of that
 * number has members, so the number cannot name another group meanwhile.
 *
 * States.  The start's policy (who chose the program) decides what the
 * leader's end leaves: the user's program (USERS) leaves its leftover to the
 * user, an assistant command (WITH_EDITOR) keeps its background job until
 * the editor ends, a helper of the editor (WITH_LEADER) leaves nothing, and
 * what others share (SHARED) is never signalled.  An asked end ends the
 * whole group whatever the policy.
 *
 *   from     event                        to       signal sent     said
 *   LED      leader ended, group empty    closed   -                -
 *   LED      leader ended, no end asked   LEFT     -                USERS, WITH_EDITOR
 *   LED      the same, WITH_LEADER        ENDING   polite, to -id   "ended"
 *   LED      leader ended mid-ladder      ENDING   -                -
 *   LED      leader ended after SIGKILL   KILLED   -                -
 *   LED      leader given up on           KILLED   -                "did not end" (the slot's)
 *   LED,LEFT an end asked (rest_end)      ENDING   polite, to -id   -
 *   ENDING   grace over, group has some   KILLED   SIGKILL, to -id  -
 *   ENDING   a second end asked          KILLED   SIGKILL, to -id  -
 *   ENDING   look finds the group empty   closed   -                -
 *   KILLED   kill grace over, empty       closed   -                -
 *   KILLED   kill grace over, some left   KILLED   -                - (no more timer)
 *   KILLED   an end asked                 KILLED   -                -
 *   LEFT     the editor's end asks         ENDING   polite, to -id   - (WITH_EDITOR, WITH_LEADER)
 *   any      the editor's end             -        SIGKILL, to -id  - (USERS only while not LEFT;
 *                                                                    never SHARED)
 *   LEFT     table full, oldest           evicted  -                "no longer followed"
 *
 * A record is written by the main loop only; the handlers that end the editor
 * read it.  So every field a handler reads is a sig_atomic_t, the id is
 * written last when a record is opened and cleared first when it is closed,
 * and a handler never signals anything by a number it cannot check: a
 * record's id is a group number the system keeps while the group has members.
 */
#define WPE_CHILD_REST_MAX      (2 * WPE_CHILD_MAX)   /* open records: twice the slots */
#define WPE_CHILD_WHAT_MAX      48                    /* a start's name, kept past its spec */
#define WPE_CHILD_REST_NO_DUE   0                     /* due_ms: no step is waiting */

/* A record's kind. */
#define WPE_CHILD_REST_GROUP    1   /* a group the owner started: signalled as -id */
#define WPE_CHILD_REST_NAMED    2   /* a process a child named: signalled as id, alone */

/* Where a record is in its life. */
#define WPE_CHILD_REST_LED      1   /* the leader runs */
#define WPE_CHILD_REST_LEFT     2   /* the leader is gone, something remains, no end asked */
#define WPE_CHILD_REST_ENDING   3   /* the polite signal is out: the grace runs */
#define WPE_CHILD_REST_KILLED   4   /* SIGKILL is out: the kill grace runs */

/* What left a command's group for one of its own.
 *
 * A command whose reach is TREE, started where no namespace ends everything
 * with it, is started with a word of its own in its environment.  A program
 * that runs outside the group and was started with that word is that
 * command's, whoever its parent is by now.  It is held (pidfd) before the word
 * is read again, and every signal goes through what holds it, so no other
 * program can get one.  Once the group is empty and only such programs run
 * (group_gone), the group's number is never signalled again.
 */
#define WPE_CHILD_TAG_NAME      WPE_KEEP_WORD_NAME
#define WPE_CHILD_TAG_MAX       80    /* the name, the editor's number and start, a count */
#define WPE_CHILD_OUT_MAX       16    /* held at once; the rest are found again when a signal goes out */
#define WPE_CHILD_OUT_SEEN      1024  /* what one walk may name */
#define WPE_CHILD_OUT_ROUNDS    4     /* walks one SIGKILL may take */

typedef struct {
 WpeProcidMark mark;
 volatile sig_atomic_t held;         /* what holds it, or WPE_PROCID_ANOTHER for a free place */
} WpeChildOut;

typedef struct {
 volatile sig_atomic_t id;           /* the group (or named process), 0 while free:
                                        the handlers match on it alone */
 volatile sig_atomic_t kind;         /* WPE_CHILD_REST_GROUP or _NAMED */
 volatile sig_atomic_t policy;       /* WPE_CHILD_REST_* */
 volatile sig_atomic_t state;        /* WPE_CHILD_REST_LED .. _KILLED */
 volatile sig_atomic_t leader_gone;  /* the leader's slot has been closed */
 volatile sig_atomic_t kept;         /* the start was to have a keeper in its group (xwpe-keep.c) */
 volatile sig_atomic_t keep_fd;      /* the editor's end of the keeper's socket; no descriptor when it was
                                        lost or never made.  Read only when @kept */
 long keep_pid;                      /* the keeper's number, 0 until it was read: never signalled, only
                                        left out of a look at the group */
 int own_note;                       /* @kept only: the file its keeper speaks in while no run is open, or no descriptor */
 WpeProcidMark mark;                 /* NAMED only: which process the number meant when it was heard */
 volatile sig_atomic_t held;         /* NAMED only: what holds that process (wpe_procid_hold_marked) */
 char tag[WPE_CHILD_TAG_MAX];        /* the word the command was started with, "" for none */
 WpeChildOut out[WPE_CHILD_OUT_MAX]; /* what carries it outside the group */
 volatile sig_atomic_t group_gone;   /* the group has emptied: its number is nobody's here */
 int renumbered;                     /* a later child has that number: this record is not found by it */
 long due_ms;                   /* the next step or look, or WPE_CHILD_REST_NO_DUE */
 long kill_ms;                       /* while the record is ending: when its grace is over */
 long serial;                        /* the order records were opened in */
 long runs;                          /* the member that ran at the last look, 0 for none */
 char what[WPE_CHILD_WHAT_MAX];      /* the start's name, for the trace and the status row */
} WpeChildRest;

static WpeChildRest wpe_child_rests[WPE_CHILD_REST_MAX];
static long wpe_child_rest_serial;

/* Children whose owner has gone (a language server's session, freed when the
   user switched files): the owner keeps them here while their end runs, so
   the slot's pointer never outlives what it points to.  A record is free
   while its pid is 0. */
static WpeChild wpe_child_detached[WPE_CHILD_MAX];

/* Children whose slot was let go before they were reaped: one given up on
   (stuck in the kernel past the kill grace) and one killed with no record to
   follow it.  They are still this process's children, and the reaper that
   takes only the owner's own children (a program with no editor around it)
   would otherwise never reap them: the zombie would hold its group, and so a
   record of the table, until the program ends.  A pid is kept here until a
   reaper takes it, so it never names another process.  0 while free. */
static volatile sig_atomic_t wpe_child_unreaped[WPE_CHILD_MAX];

/* The self-pipe: the handler writes one byte when a watched child ends; the
   fd loop watches the read end while any slot is taken. */
#define WPE_CHILD_WAKE_DRAIN 64
static int wpe_child_wake_rd = WPE_CHILD_NO_FD;
static int wpe_child_wake_wr = WPE_CHILD_NO_FD;

static void (*wpe_child_say_hook)(const char *line);

/**
 * wpe_child_say_set - Where the owner's lines go (the status row).
 * @say: the editor's status line, or NULL (the C tests).
 */
void wpe_child_say_set(void (*say)(const char *line))
{
 wpe_child_say_hook = say;
}

static void (*wpe_child_say_over_hook)(const char *line);

/**
 * wpe_child_say_over_set - Who takes back a line that is no longer true.
 * @over: given the line as it was said, or NULL (the C tests).
 *
 * Only a wait's own line is taken back, when the wait ends; the owner's other
 * lines tell what happened and stay until the user's next key.
 */
void wpe_child_say_over_set(void (*over)(const char *line))
{
 wpe_child_say_over_hook = over;
}

static void (*wpe_child_trace_hook)(const char *line);

/* The trace line of a user start that came from no start plan. */
#define WPE_CHILD_UNPLANNED_FMT "child unplanned %s"

/* The trace line of an assistant start that was not contained as it asked. */
#define WPE_CHILD_UNCONTAINED_FMT "child uncontained %s"

/**
 * wpe_child_trace_set - Where the owner's trace lines go.
 * @trace: the editor's trace, or NULL (the C tests).
 *
 * Lets a test see which starts do not come from a start plan yet, while
 * the sites are converted one pass at a time.
 */
void wpe_child_trace_set(void (*trace)(const char *line))
{
 wpe_child_trace_hook = trace;
}

/**
 * wpe_child_trace_note - Trace one line of the containment owner through the child owner's trace.
 * @line: the line.
 *
 * Lets a test and a trace file see the life of a private room next to the life of the start it
 * belongs to, with no second trace of its own.  Nothing happens when no trace is set.
 */
void wpe_child_trace_note(const char *line)
{
 if (wpe_child_trace_hook)
  wpe_child_trace_hook(line);
}

/**
 * wpe_child_say_note - Say one line of the containment owner where the child owner speaks.
 * @line: the line.
 *
 * What the user gets: a private copy that could not be removed is on the status row the moment
 * it is known, not at the next command.  Nothing happens when nothing is set (the C tests).
 */
void wpe_child_say_note(const char *line)
{
 if (wpe_child_say_hook)
  wpe_child_say_hook(line);
}

/* The trace line of a signal of the end ladder, with its instant on the
   editor's clock (the one the loop's timers and the other traces read). */
#define WPE_CHILD_END_SIGNAL_FMT "child end signal %s at_ms=%ld id=%d"

/**
 * wpe_child_trace_end_signal - Trace the instant a signal of the end ladder goes.
 * @sig: the signal; @id: the child's process number or the group's.
 *
 * Lets a test or a reader of the trace judge the grace between SIGTERM and
 * SIGKILL on the editor's own clock, not on the clock of whoever watches.
 * Nothing happens when no trace is set.
 */
static void wpe_child_trace_end_signal(int sig, int id)
{
 char line[WPE_CHILD_LINE_MAX];
 const char *name = "signal";

 if (!wpe_child_trace_hook)
  return;
 if (sig == SIGKILL)
  name = "kill";
 else if (sig == SIGTERM)
  name = "term";
 (void)WPE_FMT_SHOWN(line, WPE_CHILD_END_SIGNAL_FMT, name, (long)wpe_clock_ms(), id);
 wpe_child_trace_hook(line);
}

/**
 * wpe_child_named - What a child is called in a sentence: its own name, or
 * "a program" for a start that named nothing.
 */
static const char *wpe_child_named(const char *what)
{
 return(what ? what : WPE_CHILD_UNNAMED);
}

/**
 * wpe_child_trace_start_line - Trace a refused or doubtful start, naming it.
 * @fmt: the line's format; the arguments are what it names (the child
 * through wpe_child_named).  A line longer than the trace's room ends in
 * "...".
 */
static void wpe_child_trace_start_line(const char *fmt, ...) WPE_FMT_PRINTF(1, 2);
static void wpe_child_trace_start_line(const char *fmt, ...)
{
 char line[WPE_CHILD_LINE_MAX];
 va_list ap;

 if (!wpe_child_trace_hook)
  return;
 va_start(ap, fmt);
 (void)wpe_fmt_vshown(line, sizeof line, fmt, ap);
 va_end(ap);
 wpe_child_trace_hook(line);
}

/**
 * wpe_child_uncontained - Is this assistant start one the editor must refuse,
 * because nothing says how the child is held, or the profile that holds it
 * cannot give what the user asked for?
 * @spec: the start, @spec->origin the assistant.
 *
 * Every command the assistant runs names its containment profile
 * (we_contain.c).  A start that names none would be a program that runs with
 * the editor's whole environment and no limit, so it is refused whatever the
 * build; a profile that refuses by itself (Strict, when this system cannot
 * hold the file system and the network) says its own sentence on the status
 * row.  Both are traced ("child uncontained <what>").
 * Return: 1 when it must be refused.
 */
static int wpe_child_uncontained(const WpeChildSpec *spec)
{
 const char *text = NULL;

 if (!spec->contain)
  text = WPE_CHILD_REFUSE_UNCONTAINED_TEXT;
 else if (spec->contain->refusal)
  text = spec->contain->refusal;
 if (!text)
  return(0);
 wpe_child_trace_start_line(WPE_CHILD_UNCONTAINED_FMT, wpe_child_named(spec->what));
 if (wpe_child_say_hook)
  wpe_child_say_hook(text);
 return(1);
}

/**
 * wpe_child_unplanned - Is this a start the editor must refuse?  The one
 * judge of who may start a program.
 * @spec: the start.
 *
 * Every program the editor starts for the user comes from a start plan
 * (we_startplan.c), which shows and asks about what a folder decided; a
 * start without one would be a program whose command line nobody judged,
 * so it is refused, said on the status row and traced.  Every program the
 * assistant starts (@origin) must instead name how it is contained, which
 * wpe_child_uncontained judges.  The owner's own unit test, which exercises
 * the mechanics with hand-built user specs, is compiled with
 * WPE_CHILD_MECHANICS_TEST and is the only build in which such a start
 * runs; an assistant start with no profile is refused in it too.
 * Return: 1 when it must be refused.
 */
static int wpe_child_unplanned(const WpeChildSpec *spec)
{
 if (spec->origin == WPE_CHILD_ORIGIN_AI)
  return(wpe_child_uncontained(spec));
 if (spec->plan)
  return(0);
 wpe_child_trace_start_line(WPE_CHILD_UNPLANNED_FMT, wpe_child_named(spec->what));
#ifdef WPE_CHILD_MECHANICS_TEST
 return(0);
#else
 if (wpe_child_say_hook)
  wpe_child_say_hook(WPE_CHILD_REFUSE_UNPLANNED_TEXT);
 return(1);
#endif
}

/**
 * wpe_child_say - Tell the user something about a child, naming it.
 * @fmt: a format with one %s for what the child is; then that, through
 * wpe_child_named.  A sentence longer than the status row's room ends in
 * "...".
 */
static void wpe_child_say(const char *fmt, ...) WPE_FMT_PRINTF(1, 2);
static void wpe_child_say(const char *fmt, ...)
{
 char line[WPE_CHILD_LINE_MAX];
 va_list ap;

 if (!wpe_child_say_hook)
  return;
 va_start(ap, fmt);
 (void)wpe_fmt_vshown(line, sizeof line, fmt, ap);
 va_end(ap);
 wpe_child_say_hook(line);
}

/**
 * wpe_child_say_reason - Tell the user why a child could not be started,
 * naming it.
 * @what: what the child is; @err: the errno of the refusal.
 *
 * The sentence is WPE_CHILD_TTY_FAILED_TEXT, with a literal format so the
 * compiler reads its arguments.  errno is @err when it returns: the
 * editor's hook draws, and the caller hands the refusal's errno on to its
 * own caller.
 */
static void wpe_child_say_reason(const char *what, int err)
{
 char line[WPE_CHILD_LINE_MAX];

 if (wpe_child_say_hook)
 {
  (void)WPE_FMT_SHOWN(line, WPE_CHILD_TTY_FAILED_TEXT, wpe_child_named(what), strerror(err));
  wpe_child_say_hook(line);
 }
 errno = err;
}

/**
 * wpe_child_fd_private - Make a descriptor of the editor's non-blocking and
 * closed on exec.
 * @fd: the descriptor.
 *
 * No program the editor starts inherits it, and no read of it ever blocks
 * the editor.
 * Return: 0, or -1 when fcntl refused.
 */
int wpe_child_fd_private(int fd)
{
 int fl = fcntl(fd, F_GETFL, 0);

 if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0)
  return(-1);
 if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)
  return(-1);
 return(0);
}

/* ---- the channel to the helper of a sandboxed child ------------------------ */

/**
 * wpe_child_channel_open - Make the socket pair a supervised child talks over.
 * @spec: the child; @sv: receives the editor's end [0] and the child's [1],
 * or WPE_CHILD_NO_FD twice when the child is not supervised.
 *
 * A command held in namespaces has a helper as the first process of its
 * sandbox (we_contain_proto.h); this is the line to it.  The editor's end is
 * non-blocking and closed on exec; the child's end is made the helper's
 * standard input after the fork.
 * Return: 0, or -1 when the pair could not be made.
 */
static int wpe_child_channel_open(const WpeChildSpec *spec, int sv[2])
{
 sv[0] = sv[1] = WPE_CHILD_NO_FD;
 if (!spec->contain || !spec->contain->supervised)
  return(0);
 if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0)
 {
  sv[0] = sv[1] = WPE_CHILD_NO_FD;
  return(-1);
 }
 if (wpe_child_fd_private(sv[0]) < 0)
 {
  close(sv[0]);
  close(sv[1]);
  sv[0] = sv[1] = WPE_CHILD_NO_FD;
  return(-1);
 }
 return(0);
}

/** wpe_child_channel_close - Close both ends of an unused channel. */
static void wpe_child_channel_close(int sv[2])
{
 if (sv[0] != WPE_CHILD_NO_FD)
  close(sv[0]);
 if (sv[1] != WPE_CHILD_NO_FD)
  close(sv[1]);
 sv[0] = sv[1] = WPE_CHILD_NO_FD;
}

/**
 * wpe_child_places_keep - Keep a copy of the places the plan pinned, so the end can name the one the helper found replaced.
 * @c: the child just started under a helper; @contain: the plan's child record, or NULL.
 *
 * The plan is freed when the start returns, long before the end, so the child holds the texts itself
 * until its end is reported.  Out of memory keeps nothing: the end then names no folder.
 */
static void wpe_child_places_keep(WpeChild *c, const WpeChildContain *contain)
{
 size_t i, total = 0;
 char *at;

 if (!contain || !contain->places || contain->places_n == 0)
  return;
 for (i = 0; i < contain->places_n; i++)
  total += strlen(contain->places[i]) + 1;
 c->places = malloc(total);
 if (!c->places)
  return;
 at = c->places;
 for (i = 0; i < contain->places_n; i++)
 {
  size_t len = strlen(contain->places[i]) + 1;

  memcpy(at, contain->places[i], len);
  at += len;
 }
 c->places_n = contain->places_n;
}

/** wpe_child_places_drop - Let go of the copy of the plan's places (and say none is kept). */
static void wpe_child_places_drop(WpeChild *c)
{
 free(c->places);
 c->places = NULL;
 c->places_n = 0;
}

/**
 * wpe_child_place_keep - Keep the text of one place the start failed on in c->changed_place.
 * @c: the child; @entry: the place's text of the plan's list ("DEV:INO:PATH"), or NULL.
 *
 * The copy of the plan's places is let go as soon as the end is read, so the text of the place a start
 * failed on is kept in the child's own field, which the report of the end still reads.  Nothing is
 * written for a place that does not fit; the sentence then names no folder.
 */
void wpe_child_place_keep(WpeChild *c, const char *entry)
{
 size_t len = entry ? strlen(entry) : 0;

 c->changed_place[0] = '\0';
 if (!entry || len >= sizeof c->changed_place)
  return;
 memcpy(c->changed_place, entry, len + 1);
}

/**
 * wpe_child_place_take - Copy the text of place number @n into c->changed_place.
 * @c: the child whose helper reported a replaced place; @n: its number in the plan's list.
 * Nothing is written when the child kept no such place.
 */
static void wpe_child_place_take(WpeChild *c, int n)
{
 const char *at = c->places;
 size_t i;

 if (!at || n < 0 || (size_t)n >= c->places_n) {
  wpe_child_place_keep(c, NULL);
  return;
 }
 for (i = 0; i < (size_t)n; i++)
  at += strlen(at) + 1;
 wpe_child_place_keep(c, at);
}

/**
 * wpe_child_channel_release - The child is over: let go of the editor's end
 * of its channel.
 * @c: the child.
 *
 * The helper, if it still lives, sees the end of the channel and ends the
 * command's group, so a command the editor gave up on does not outlive it.
 */
static void wpe_child_hold_forget(WpeChild *c);
static void wpe_child_hold_abort(WpeChild *c);
static int wpe_child_hold_deaf(void);

static void wpe_child_channel_release(WpeChild *c)
{
 wpe_child_hold_forget(c);
 wpe_child_places_drop(c);
 if (c->ctl_fd == WPE_CHILD_NO_FD)
  return;
 close(c->ctl_fd);
 c->ctl_fd = WPE_CHILD_NO_FD;
}

static WpeChildRefusedFn wpe_child_refused_fn;

/** wpe_child_refused_set - See we_child.h. */
void wpe_child_refused_set(WpeChildRefusedFn fn)
{
 wpe_child_refused_fn = fn;
}

static WpeChildUnstartedFn wpe_child_unstarted_fn;

/** wpe_child_unstarted_set - See we_child.h. */
void wpe_child_unstarted_set(WpeChildUnstartedFn fn)
{
 wpe_child_unstarted_fn = fn;
}

/**
 * wpe_child_channel_refused - The helper would not hold the command.
 * @c: the child; @raw: the word the helper wrote; @status: receives exit 126.
 *
 * A refusal is a value no wait status can be (we_contain_proto.h): the helper
 * did not run the command.  It is shown as exit 126, the way a shell says a
 * command could not be run, and the owner of the containment is told which
 * holds were missing, so what it learned about this system is asked again.
 * A command that merely exits 126 is a command: it never reaches this branch.
 */
static void wpe_child_channel_refused(WpeChild *c, int raw, int *status)
{
 c->outcome = WPE_CHILD_OUTCOME_REFUSED;
 c->outcome_arg = raw & WPE_CONTAIN_REFUSED_HOLDS_MASK;
 *status = WPE_CONTAIN_HELPER_LOCK_FAILED << WPE_CHILD_STATUS_SHIFT;
 if (wpe_child_refused_fn)
  wpe_child_refused_fn((unsigned)c->outcome_arg);
}

/**
 * wpe_child_channel_norun - The helper could not execute the program.
 * @c: the child; @raw: the word (NORUN and the errno); @status: receives
 * exit 127, as a shell says a command that cannot be found.
 */
static void wpe_child_channel_norun(WpeChild *c, int raw, int *status)
{
 c->outcome = WPE_CHILD_OUTCOME_NORUN;
 c->outcome_arg = raw & WPE_CONTAIN_NORUN_ERRNO_MASK;
 *status = WPE_CONTAIN_HELPER_EXEC_FAILED << WPE_CHILD_STATUS_SHIFT;
}

/**
 * wpe_child_channel_changed - The helper found a place of the sandbox replaced and ran nothing.
 * @c: the child; @raw: the word (CHANGED and the number of the place); @status: receives exit 126.
 *
 * Not a refusal: a replaced folder says nothing about what this system can hold, so the owner of the
 * containment is not told to forget what it learned.  The place is named from the child's own copy
 * of the plan's list before that copy is let go.
 */
static void wpe_child_channel_changed(WpeChild *c, int raw, int *status)
{
 c->outcome = WPE_CHILD_OUTCOME_CHANGED;
 c->outcome_arg = raw & WPE_CONTAIN_CHANGED_MASK;
 wpe_child_place_take(c, c->outcome_arg);
 *status = WPE_CONTAIN_HELPER_LOCK_FAILED << WPE_CHILD_STATUS_SHIFT;
}

/**
 * wpe_child_channel_words - Keep what the helper wrote, as a typed outcome.
 * @c: the child, whose channel was just read; @words, @count: the words, in
 * the order the helper wrote them; @by_editor: the editor ended the child
 * (a deadline, Esc): a channel with nothing on it then is the editor's doing.
 * @status: replaced by the command's own wait status when there is one.
 *
 * What the user gets: a command that was never run is told as that, in the
 * editor's own sentence, and one that did run is never taken for one.  A wait
 * status with no STARTED before it is still a command that ran; a STARTED with
 * no status is a command whose end the helper could not report.  No word at
 * all means a wrapper (the network's, the namespaces') failed before the
 * helper ran, so the wrapper's status stands.
 */
static void wpe_child_channel_words(WpeChild *c, const int *words, int count,
                                    int by_editor, int *status)
{
 int i, started = 0, ended = 0;

 for (i = 0; i < count; i++)
 {
  if (words[i] & WPE_CONTAIN_REFUSED_FLAG)
   wpe_child_channel_refused(c, words[i], status);
  else if (words[i] & WPE_CONTAIN_NORUN_FLAG)
   wpe_child_channel_norun(c, words[i], status);
  else if (words[i] & WPE_CONTAIN_CHANGED_FLAG)
   wpe_child_channel_changed(c, words[i], status);
  else if (words[i] & WPE_CONTAIN_STARTED_FLAG)
   started = 1;
  else if (c->outcome == WPE_CHILD_OUTCOME_NONE && (words[i] & ~WPE_CHILD_STATUS_WORD_MASK) == 0)
  {
   *status = words[i];
   ended = 1;
  }
 }
 if (c->outcome != WPE_CHILD_OUTCOME_NONE)
  return;
 if (ended)
  c->outcome = WPE_CHILD_OUTCOME_RAN;
 else if (by_editor)
  c->outcome = WPE_CHILD_OUTCOME_ENDED;
 else if (started)
  c->outcome = WPE_CHILD_OUTCOME_LOST;
 else
  c->outcome = WPE_CHILD_OUTCOME_UNSTARTED;
}

/**
 * wpe_child_unstarted_places - A start no helper spoke for: let the owner of the containment look at
 * the plan's places once more, before they are let go.
 * @c: the child.
 *
 * What the user gets: a wrapper that ends before the helper runs says nothing of why, and one reason
 * is a folder replaced after the plan, which the wrapper would not bind at all.  The owner of the
 * containment names that folder then, in the child's own field, exactly as the helper names one it
 * found replaced (wpe_child_place_take).
 */
static void wpe_child_unstarted_places(WpeChild *c)
{
 if (c->outcome != WPE_CHILD_OUTCOME_UNSTARTED || !wpe_child_unstarted_fn)
  return;
 wpe_child_unstarted_fn(c);
}

/**
 * wpe_child_look_at_places_of_failed_end - A child with no channel ended badly: look at the plan's places once more.
 * @c: the child; @status: its wait status.
 *
 * What the user gets: a hosted engine keeps its own standard input, so no helper channel tells the editor
 * that a folder was replaced while the sandbox was built; the engine just ends with a failed status
 * (the first process refused, or bubblewrap would not bind a link).  The owner of the containment looks at
 * the places then and the folder is named in the child's own field (changed_place), so whoever knows the
 * engine never spoke can say which folder was replaced.  A child that ended well is never looked at.
 */
static void wpe_child_look_at_places_of_failed_end(WpeChild *c, int status)
{
 if (status == 0 || !c->places || !wpe_child_unstarted_fn)
  return;
 wpe_child_unstarted_fn(c);
}

/**
 * wpe_child_channel_status - Take the exact wait status the helper wrote.
 * @c: a child whose end was just reported; @status: replaced when the helper
 * wrote one; @by_editor: the editor ended the child.
 *
 * The wrapper's own status says "exit 139" for a command that died of a
 * segmentation fault; the helper saw the real wait status and says "killed by
 * signal 11".  The helper is gone, so the read answers at once.  Nothing is
 * replaced when the helper wrote nothing (it never ran: the wrapper failed
 * first), so the wrapper's status stands.  The words also become the child's
 * typed outcome (c->outcome).
 */
static void wpe_child_channel_status(WpeChild *c, int *status, int by_editor)
{
 int words[WPE_CHILD_CHANNEL_WORDS + sizeof c->held / sizeof c->held[0]];
 ssize_t n;
 int have;

 wpe_child_hold_forget(c);           /* the loop no longer reads the channel: this read is the end's */
 if (c->ctl_fd == WPE_CHILD_NO_FD)
 {
  wpe_child_look_at_places_of_failed_end(c, *status);
  wpe_child_places_drop(c);          /* no helper wrote words: the copy of the plan's places is not read, so let it go here */
  return;
 }
 memcpy(words, c->held, (size_t)c->held_n * sizeof words[0]);   /* what a held start already read comes first */
 have = c->held_n;
 c->held_n = 0;
 do
  n = read(c->ctl_fd, words + have, WPE_CHILD_CHANNEL_WORDS * sizeof words[0]);
 while (n < 0 && errno == EINTR);
 if (n > 0)
  have += (int)(n / (ssize_t)sizeof words[0]);
 wpe_child_channel_words(c, words, have,
                         (by_editor || c->killed_by_end) && c->unstarted_note != WPE_CHILD_NOTE_HOLD_BOUND, status);   /* the bound ended it: nothing the user did */
 wpe_child_unstarted_places(c);
 wpe_child_channel_release(c);
}

/* How long a held start waits for its helper to be ready.  The helper is the sandbox's first process:
   a start that has not got there by now is not going to, and is ended rather than left held. */
#define WPE_CHILD_HOLD_WAIT_MS 20000
#define WPE_CHILD_GATE_READ     16     /* what one read of the test's gate takes */
#define WPE_CHILD_GATE_WORD_MAX 64    /* the longest word a test's gate names */
#define WPE_CHILD_HOLD_NOTE "child start held: the editor goes on until the helper is ready"

/**
 * wpe_child_hold_order - Say GO or ABORT to a helper that is waiting for the editor's order.
 * @c: the child; @order: WPE_CONTAIN_ORDER_*.
 */
static void wpe_child_hold_order(WpeChild *c, unsigned char order)
{
 ssize_t n;

 do
  n = write(c->ctl_fd, &order, 1);
 while (n < 0 && errno == EINTR);
}

/** wpe_child_hold_gate_close - Let go of a test's gate: off the loop, both ends closed. */
static void wpe_child_hold_gate_close(WpeChild *c)
{
 wpe_fd_del(c->hold_gate_fd);
 close(c->hold_gate_fd);
 if (c->hold_gate_keeper >= 0)
  close(c->hold_gate_keeper);
 c->hold_gate_keeper = -1;
 c->hold_gate_on = 0;
}

/**
 * wpe_child_hold_unwatch - Take a held start's channel and deadline off the loop.
 * @c: the child.
 */
static void wpe_child_hold_unwatch(WpeChild *c)
{
 if (c->hold_gate_on)
  wpe_child_hold_gate_close(c);
 if (c->hold_timer != WPE_TIMER_NONE)
 {
  wpe_timer_del(c->hold_timer);
  c->hold_timer = WPE_TIMER_NONE;
 }
 if (c->hold_watched)
 {
  wpe_fd_del(c->ctl_fd);
  c->hold_watched = 0;
 }
}

/**
 * wpe_child_hold_look - Ask the owner of the containment, once, whether the held start may go.
 * @c: the child; @place: receives the text of the folder whose way changed.
 * Return: 1 for go, 0 to end the start (also when nobody holds a handle any more).
 *
 * The owner lets go of its watch inside the call, so it is made exactly once whatever ends the wait.
 */
static int wpe_child_hold_look(WpeChild *c, char *place, size_t n)
{
 void *handle = c->hold_handle;
 int go;

 c->hold_handle = NULL;
 if (!c->hold || !handle)
  return(0);
 if (place)
  place[0] = '\0';
 go = c->hold(handle, place, n);
 c->hold = NULL;
 return(go);
}

/**
 * wpe_child_hold_decide - The wait is over: let the command go, or end the start.
 * @c: the child; @ready: the helper said READY (it can be told), else it ended or ran out of time.
 *
 * What the user gets: an overlay's lower folder, which nothing inside the sandbox can identify, is
 * checked at the last moment there is: the helper has written READY, so every mount is made, and the
 * owner of the containment looks at its watch of the way to the folder.  GO lets the command start.
 * ABORT ends it: the helper ends, nothing is run, and the start reports the folder as one that was
 * replaced.  A start whose helper never got ready is ended through the ladder, so no process stays.
 */
static void wpe_child_hold_decide(WpeChild *c, int ready)
{
 char place[WPE_CHILD_PLACE_SIZE];
 int go;

 wpe_child_hold_unwatch(c);
 place[0] = '\0';
 go = wpe_child_hold_look(c, ready ? place : NULL, ready ? sizeof place : 0);   /* past the bound there is no verdict to ask for */
 if (c->ctl_fd == WPE_CHILD_NO_FD)
  return;
 if (ready && go)
 {
  wpe_child_hold_order(c, WPE_CONTAIN_ORDER_GO);
  return;
 }
 wpe_child_hold_order(c, WPE_CONTAIN_ORDER_ABORT);
 wpe_child_place_keep(c, place[0] ? place : NULL);
 if (!ready)
  c->unstarted_note = WPE_CHILD_NOTE_HOLD_BOUND;       /* the bound is the reason, whatever the look said */
 else if (!place[0])
  c->unstarted_note = WPE_CHILD_NOTE_HOLD_LOST;        /* no folder is named: the events or the hold were lost */
 if (!ready)
  wpe_child_end(c, WPE_CHILD_NO_SIGNAL);
}

/**
 * wpe_child_hold_abort - The editor ends a child whose start is still held: tell its helper to stop.
 * @c: the child.
 *
 * What the user gets: Esc, Ctrl-C and the editor's own end reach a held start at once; the helper
 * ends without running anything and the owner of the containment lets go of its watch.
 */
static void wpe_child_hold_abort(WpeChild *c)
{
 if (!c->hold_handle)
  return;
 wpe_child_hold_unwatch(c);
 (void)wpe_child_hold_look(c, NULL, 0);
 if (c->ctl_fd != WPE_CHILD_NO_FD)
  wpe_child_hold_order(c, WPE_CONTAIN_ORDER_ABORT);
}

/**
 * wpe_child_hold_forget - A held start that is over, or given up: let go of the hold.
 * @c: the child.
 *
 * The loop no longer watches the channel, and the owner of the containment lets go of its watch.
 */
static void wpe_child_hold_forget(WpeChild *c)
{
 wpe_child_hold_unwatch(c);
 if (c->hold_handle)
  (void)wpe_child_hold_look(c, NULL, 0);
}

/**
 * wpe_child_hold_on_fd - The loop says the held start's channel can be read.
 * @fd: the channel; @data: the child.
 *
 * READY decides the start at once.  Every other word is kept for the end's report, and the end of the
 * channel (the helper is gone) lets go of the hold with its words kept: the end is told as always.
 */
static void wpe_child_hold_on_fd(int fd, void *data)
{
 WpeChild *c = data;
 int words[WPE_CHILD_CHANNEL_WORDS], i;
 ssize_t n;

 (void)fd;
 do
  n = read(c->ctl_fd, words, sizeof words);
 while (n < 0 && errno == EINTR);
 if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
  return;
 if (n <= 0)
 {
  wpe_child_hold_forget(c);
  return;
 }
 for (i = 0; i < (int)(n / (ssize_t)sizeof words[0]); i++)
 {
  if (words[i] == WPE_CONTAIN_READY_FLAG)
  {
   if (c->hold_gate_on && wpe_child_hold_deaf())
    continue;                        /* the test's gated start never hears READY */
   if (c->hold_gate_on)
    c->hold_ready = 1;               /* the test's gate decides when */
   else
    wpe_child_hold_decide(c, 1);
   return;
  }
  if (c->held_n < (int)(sizeof c->held / sizeof c->held[0]))
   c->held[c->held_n++] = words[i];
 }
}

/** wpe_child_hold_deaf - The test seam that has the gated start never hear READY (so only its bound ends it). */
static int wpe_child_hold_deaf(void)
{
 return wpe_test_hold_seam(WPE_TEST_HOLD_DEAF) != NULL;
}

/**
 * wpe_child_hold_bound_ms - How long a held start waits for its helper, in all.
 *
 * One bound for the whole hold, started when the hold is, whatever the helper writes meanwhile.
 */
static long wpe_child_hold_bound_ms(const WpeChild *c)
{
 const char *text = c->hold_gate_on ? wpe_test_hold_seam(WPE_TEST_HOLD_BOUND_MS) : NULL;
 char *end = NULL;
 long ms = text ? strtol(text, &end, 10) : 0;

 if (!text || !end || *end || ms <= 0)
  return WPE_CHILD_HOLD_WAIT_MS;
 return ms;
}

/**
 * wpe_child_hold_on_gate - A test wrote to its gate: the helper's READY may now decide the start.
 * @fd: the gate; @data: the child.
 */
static void wpe_child_hold_on_gate(int fd, void *data)
{
 WpeChild *c = data;
 char bytes[WPE_CHILD_GATE_READ];
 ssize_t n;

 do
  n = read(fd, bytes, sizeof bytes);
 while (n < 0 && errno == EINTR);
 if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
  return;
 wpe_child_hold_gate_close(c);
 if (c->hold_ready)
  wpe_child_hold_decide(c, 1);
}

/**
 * wpe_child_hold_gate - Put a test's gate in front of the decision, when the test seam names a fifo.
 * @c: the child, held.
 */
static void wpe_child_hold_gate(WpeChild *c, char *const *argv)
{
 static WpeSeenIdent gate_ident;
 const char *seam = wpe_test_hold_seam(WPE_TEST_HOLD_GATE);
 const char *path = seam ? strchr(seam, ':') : NULL;
 char word[WPE_CHILD_GATE_WORD_MAX];
 WpeSeen seen;
 WpeSeenIdent ident;
 size_t word_len, i;
 int fd, keeper, named = 0;

 c->hold_ready = 0;
 if (!path || !argv || (size_t)(path - seam) >= sizeof word)
  return;
 word_len = (size_t)(path - seam);
 memcpy(word, seam, word_len);
 word[word_len] = '\0';
 path++;
 for (i = 0; argv[i]; i++)
  if (strstr(argv[i], word))
   named = 1;
 if (!named)
  return;
 fd = wpe_test_hold_open(path, &keeper);
 if (fd < 0)
  return;
 (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
 if (keeper >= 0)
  (void)fcntl(keeper, F_SETFD, FD_CLOEXEC);
 wpe_seen_look_fd(fd, &seen);
 wpe_seen_ident_of_seen(&seen, &ident);
 if (wpe_seen_kind(&seen) != S_IFIFO || wpe_seen_ident_same(&gate_ident, &ident))
 {                                     /* a gate holds one start: the first one with the word that finds the fifo */
  close(fd);
  if (keeper >= 0)
   close(keeper);
  return;
 }
 gate_ident = ident;
 if (wpe_fd_add(fd, POLLIN, wpe_child_hold_on_gate, c) < 0)
 {
  close(fd);
  if (keeper >= 0)
   close(keeper);
  return;
 }
 c->hold_gate_fd = fd;
 c->hold_gate_keeper = keeper;
 c->hold_gate_on = 1;
 wpe_child_trace_note("child hold gate shut: a test decides when the start goes");
}

/** wpe_child_hold_on_timer - The helper did not get ready in time: end the start. */
static void wpe_child_hold_on_timer(void *data)
{
 WpeChild *c = data;

 c->hold_timer = WPE_TIMER_NONE;      /* a one-shot timer is gone once it fired */
 wpe_child_hold_decide(c, 0);
}

/**
 * wpe_child_hold - Hold a start: the editor goes on, and the loop decides it when the helper is ready.
 * @c: the child, just started; @k: what the plan carries.
 *
 * The start returns at once.  The channel is on the loop with a deadline; the child's output, its
 * signals, its end ladder and its end work as for any child, so Esc and the editor's own end reach a
 * held one.  A loop with no room for the channel ends the start rather than leave it held for ever.
 */
static void wpe_child_hold(WpeChild *c, const WpeChildContain *k)
{
 void **slot = k->hold_ud;

 if (!k->hold || !slot || !*slot || c->ctl_fd == WPE_CHILD_NO_FD)
  return;
 wpe_child_trace_note(WPE_CHILD_HOLD_NOTE);
 c->hold = k->hold;
 c->hold_handle = *slot;
 *slot = NULL;                         /* the child owns the hold now: the plan may be let go */
 c->hold_timer = WPE_TIMER_NONE;
 if (wpe_fd_add(c->ctl_fd, POLLIN, wpe_child_hold_on_fd, c) < 0)
 {
  wpe_child_hold_decide(c, 0);
  return;
 }
 c->hold_watched = 1;
 wpe_child_hold_gate(c, k->argv);
 if (c->hold_gate_on && !wpe_child_hold_deaf())
  return;                             /* a test holds this start for as long as it likes: no deadline */
 c->hold_timer = wpe_timer_add(wpe_child_hold_bound_ms(c), 0, wpe_child_hold_on_timer, c);
 if (c->hold_timer <= WPE_TIMER_NONE)
 {
  c->hold_timer = WPE_TIMER_NONE;
  wpe_child_hold_decide(c, 0);
 }
}

/* ---- the helper stream: the sandbox's own words ----------------------------- */

#define WPE_CHILD_HELPER_STREAM_MAX   4096   /* the first bytes kept; the rest only counted */
#define WPE_CHILD_HELPER_STREAM_STEP  4096   /* what one read takes */
#define WPE_CHILD_HELPER_STREAM_LIMIT (1024 * 1024)   /* the most read at the end, so it always ends */
#define WPE_CHILD_HELPER_LINE_MAX     200    /* a line of the stream, cut to this in the trace */
#define WPE_CHILD_HELPER_LINE_TAIL    80     /* of those, the last bytes of a long line, where the reason is */
#define WPE_CHILD_HELPER_SAID         "contain helper said: "
#define WPE_CHILD_HELPER_DROPPED      "contain helper words dropped="
#define WPE_CHILD_HELPER_CONTROL_MAX  0x1f   /* the bytes up to this one, and DEL, are not shown */
#define WPE_CHILD_HELPER_DEL          0x7f
#define WPE_CHILD_HELPER_REPLACEMENT  '?'

/**
 * wpe_child_helper_stream_take - Read what the sandbox's programs wrote.
 * @fd: the editor's end of the helper stream, non-blocking; @buf, @max:
 * receive the first bytes; @dropped: receives how many more there were.
 * Return: how many bytes @buf holds.
 *
 * What is there when the child has ended, and no more: a program that still
 * holds the stream open makes the read answer "nothing yet", never wait.  The
 * bound keeps the editor's memory and time the same for a sandbox program that
 * writes without end.
 */
static size_t wpe_child_helper_stream_take(int fd, char *buf, size_t max, size_t *dropped)
{
 char step[WPE_CHILD_HELPER_STREAM_STEP];
 size_t kept = 0, seen = 0, room;
 ssize_t n;

 *dropped = 0;
 while (seen < WPE_CHILD_HELPER_STREAM_LIMIT)
 {
  n = read(fd, step, sizeof step);
  if (n < 0 && errno == EINTR)
   continue;
  if (n <= 0)
   break;
  seen += (size_t)n;
  room = max - kept;
  if ((size_t)n > room)
  {
   memcpy(buf + kept, step, room);
   kept += room;
   *dropped += (size_t)n - room;
  }
  else
  {
   memcpy(buf + kept, step, (size_t)n);
   kept += (size_t)n;
  }
 }
 return(kept);
}

/**
 * wpe_child_helper_line_cut - Shorten a long line to WPE_CHILD_HELPER_LINE_MAX bytes, keeping its end.
 * @cut: receives exactly WPE_CHILD_HELPER_LINE_MAX bytes; @text, @len: the line, longer than that.
 *
 * What the user gets: a long message of the sandbox keeps its start and its
 * last words (the reason, the errno), joined by "...", so the trace says why.
 */
static void wpe_child_helper_line_cut(char *cut, const char *text, size_t len)
{
 size_t gap = sizeof WPE_FMT_CUT_MARK - 1;
 size_t tail = WPE_CHILD_HELPER_LINE_TAIL;
 size_t head = WPE_CHILD_HELPER_LINE_MAX - gap - tail;

 memcpy(cut, text, head);
 memcpy(cut + head, WPE_FMT_CUT_MARK, gap);
 memcpy(cut + head + gap, text + len - tail, tail);
}

/**
 * wpe_child_helper_stream_line - Put one line of the helper stream in the trace.
 * @text, @len: the line, without its newline.
 *
 * Cut to a fixed length, control bytes shown as "?", so a sandbox program
 * cannot make a line of the trace of its own.  An empty line says nothing.
 */
void wpe_child_helper_stream_line(const char *text, size_t len)
{
 char line[sizeof WPE_CHILD_HELPER_SAID + WPE_CHILD_HELPER_LINE_MAX];
 char cut[WPE_CHILD_HELPER_LINE_MAX];
 size_t head = sizeof WPE_CHILD_HELPER_SAID - 1, i;
 unsigned char byte;

 if (len == 0)
  return;
 if (len > WPE_CHILD_HELPER_LINE_MAX)
 {
  wpe_child_helper_line_cut(cut, text, len);
  text = cut;
  len = WPE_CHILD_HELPER_LINE_MAX;
 }
 memcpy(line, WPE_CHILD_HELPER_SAID, head);
 for (i = 0; i < len; i++)
 {
  byte = (unsigned char)text[i];
  line[head + i] = (byte <= WPE_CHILD_HELPER_CONTROL_MAX || byte == WPE_CHILD_HELPER_DEL)
                   ? WPE_CHILD_HELPER_REPLACEMENT : (char)byte;
 }
 line[head + len] = '\0';
 wpe_child_trace_note(line);
}

/** wpe_child_sandbox_words - The sandbox's words @text into the trace, one line per line. */
static void wpe_child_sandbox_words(const char *text, size_t len)
{
 size_t start = 0, i;

 for (i = 0; i < len; i++)
  if (text[i] == '\n')
  {
   wpe_child_helper_stream_line(text + start, i - start);
   start = i + 1;
  }
 wpe_child_helper_stream_line(text + start, len - start);
}

ssize_t wpe_child_command_errors(WpeChild *c, char *buf, size_t max)
{
 const char *mark;
 size_t before, after;
 ssize_t n;

 if (c->command_errors_fd == WPE_CHILD_NO_FD)
 {
  errno = EBADF;
  return(-1);
 }
 do
  n = read(c->command_errors_fd, buf, max);
 while (n < 0 && errno == EINTR);
 if (n <= 0 || !c->errors_mark_due)
  return(n);
 mark = memchr(buf, WPE_CONTAIN_ERRORS_MARK, (size_t)n);
 before = mark ? (size_t)(mark - buf) : (size_t)n;
 wpe_child_sandbox_words(buf, before);
 c->errors_mark_due = !mark;
 after = mark ? (size_t)n - before - 1 : 0;
 if (after == 0)
 {
  errno = EAGAIN;
  return(-1);
 }
 memmove(buf, mark + 1, after);
 return((ssize_t)after);
}

/**
 * wpe_child_helper_stream_trace - Send the sandbox's own words to the trace.
 * @c: a child whose end was reported; its err_fd is the helper stream.
 *
 * What the user gets: a network wrapper that complains, or a helper that says
 * why a start failed, is in the trace for whoever looks, one line per line
 * ("contain helper said: ..."), and never in what the command printed.  At
 * most WPE_CHILD_HELPER_STREAM_MAX bytes are kept; a count of the rest follows
 * ("contain helper words dropped=N").  The stream is closed afterwards.
 */
static void wpe_child_helper_stream_trace(WpeChild *c)
{
 char buf[WPE_CHILD_HELPER_STREAM_MAX];
 char note[sizeof WPE_CHILD_HELPER_DROPPED + 24];
 size_t kept, dropped;

 if (!c->helper_stream || c->err_fd == WPE_CHILD_NO_FD)
  return;
 kept = wpe_child_helper_stream_take(c->err_fd, buf, sizeof buf, &dropped);
 wpe_child_sandbox_words(buf, kept);
 if (dropped > 0)
 {
  WPE_FMT_SHOWN(note, "%s%lu", WPE_CHILD_HELPER_DROPPED, (unsigned long)dropped);
  wpe_child_trace_note(note);
 }
}

/**
 * wpe_child_helper_stream_close - Let go of the helper stream.
 * @c: the child, ended, given up on or released.
 */
static void wpe_child_helper_stream_close(WpeChild *c)
{
 if (!c->helper_stream)
  return;
 if (c->err_fd != WPE_CHILD_NO_FD)
  close(c->err_fd);
 c->err_fd = WPE_CHILD_NO_FD;
 c->helper_stream = 0;
}

/**
 * wpe_child_channel_signal - Ask a supervised child's helper to send @sig to
 * the command's group.
 * @c: the child; @sig: the signal, SIGKILL excepted (it goes to the wrapper's
 * group, which ends the whole sandbox).
 * Return: 1 when the byte was written, 0 when the child has no channel.
 */
static int wpe_child_channel_signal(WpeChild *c, int sig)
{
 unsigned char byte = (unsigned char)sig;
 ssize_t n;

 if (c->ctl_fd == WPE_CHILD_NO_FD || sig == SIGKILL || sig <= 0)
  return(0);
 do
  n = write(c->ctl_fd, &byte, 1);
 while (n < 0 && errno == EINTR);
 return(1);
}

/**
 * wpe_child_sigchld_install - Take SIGCHLD with @handler, which reaps.
 * @handler: the signal handler.
 *
 * The flags are the point: SA_RESTART, so a read the editor makes on a pipe
 * or a file is not cut short by a child's end where the system would
 * otherwise fail it with EINTR (every system, for a read that waits), and
 * SA_NOCLDSTOP, so only an end is reported.  The handler only reaps and
 * writes the wake pipe; poll() is never restarted, on any system, and the
 * wake pipe tells it.
 * Return: 0, or -1 when the system refused.
 */
int wpe_child_sigchld_install(void (*handler)(int))
{
 struct sigaction act;

 memset(&act, 0, sizeof act);
 act.sa_handler = handler;
 sigemptyset(&act.sa_mask);
 act.sa_flags = SA_NOCLDSTOP | SA_RESTART;
 return(sigaction(SIGCHLD, &act, NULL));
}

/**
 * WpeChildWakeOpen - Make the pipe that wakes the editor when a watched
 * child ends.
 *
 * Called once at start-up, before the SIGCHLD handler is installed.  When
 * no pipe can be made, every watch is refused and its callers do without,
 * so the editor still starts.
 */
void WpeChildWakeOpen(void)
{
 int fds[2];

 if (wpe_child_wake_rd != WPE_CHILD_NO_FD || pipe(fds) < 0)
  return;
 if (wpe_child_fd_private(fds[0]) < 0 || wpe_child_fd_private(fds[1]) < 0)
 {
  close(fds[0]);
  close(fds[1]);
  return;
 }
 wpe_child_wake_rd = fds[0];
 wpe_child_wake_wr = fds[1];
}

/**
 * wpe_child_wake - In the handler: wake the fd loop, a watched child ended.
 *
 * One write() to a non-blocking pipe; when it fails the pipe is full, so a
 * wake-up is waiting in it already.
 */
static void wpe_child_wake(void)
{
 static const char wake = 1;

 if (wpe_child_wake_wr == WPE_CHILD_NO_FD)
  return;
 if (write(wpe_child_wake_wr, &wake, 1) < 0)
  return;
}

/**
 * wpe_child_watch_note - In the handler: keep a watched child's status.
 * @pid: a child just reaped; @status: its wait status.
 * Return: 1 when @pid was watched.
 */
static int wpe_child_watch_note(pid_t pid, int status)
{
 int i;

 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  if (wpe_child_table[i].pid != pid || wpe_child_table[i].ended)
   continue;
  wpe_child_table[i].status = status;
  wpe_child_table[i].ended = 1;
  wpe_child_wake();
  return(1);
 }
 return(0);
}

/**
 * wpe_child_unreaped_keep - Keep reaping a child whose slot is let go before
 * it was reaped.
 * @pid: the child.  SIGCHLD held.
 *
 * What the user gets: a program the editor gave up on, or killed with nothing
 * left to follow it, does not stay a zombie once it ends, holding its group
 * open so that the editor counts it as still running and refuses a start
 * with "too many programs running".  With every entry taken (as many children
 * stuck in the kernel as there are slots) it is not kept; a reaper that takes
 * every child (the editor's) still reaps it.
 */
static void wpe_child_unreaped_keep(pid_t pid)
{
 int i;

 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  if (wpe_child_unreaped[i] == 0)
  {
   wpe_child_unreaped[i] = pid;
   return;
  }
 }
}

/** wpe_child_unreaped_holds - Is @pid a child let go of that this process still has to reap? */
static int wpe_child_unreaped_holds(pid_t pid)
{
 int i;

 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  if (wpe_child_unreaped[i] == pid)
   return(1);
 }
 return(0);
}

/**
 * wpe_child_unreaped_forget - A child let go of has been reaped: nothing
 * waits for its number any more.
 * @pid: a child just reaped, by any reaper.
 *
 * Async-signal-safe.  Done by every reaper, so a number a reaper has taken is
 * never waited for again, whatever process has it next.
 */
static void wpe_child_unreaped_forget(pid_t pid)
{
 int i;

 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  if (wpe_child_unreaped[i] == pid)
   wpe_child_unreaped[i] = 0;
 }
}

/**
 * wpe_child_unreaped_reap - Reap the children let go of that have ended.
 *
 * For the reaper that takes only the owner's own children: these are the
 * owner's too, though no slot follows them.  Async-signal-safe.
 */
static void wpe_child_unreaped_reap(void)
{
 int i, status;

 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  pid_t pid = wpe_child_unreaped[i];

  if (pid <= 0)
   continue;
  if (waitpid(pid, &status, WNOHANG) == pid)
   wpe_child_unreaped[i] = 0;
 }
}

/**
 * wpe_child_note_ended - The SIGCHLD handler reaped @pid.
 * @pid: the child; @status: its wait status.
 *
 * Async-signal-safe: stores into sig_atomic_t fields and one write().  A
 * process nobody watches (none the editor starts) needs nothing kept.
 */
void wpe_child_note_ended(pid_t pid, int status)
{
 wpe_child_unreaped_forget(pid);
 wpe_child_watch_note(pid, status);
}

/**
 * wpe_child_reap_now - Reap every child that has ended and note each one.
 *
 * The body of the editor's SIGCHLD handler (WpeSignalChild): waitpid with
 * WNOHANG until nothing more has ended, each status handed to
 * wpe_child_note_ended, so a watched child's owner is called back from the
 * loop and a child nobody watches is simply not left a zombie.
 * Async-signal-safe; errno is kept for the code the signal interrupted.
 */
void wpe_child_reap_now(void)
{
 int status, saved_errno = errno;
 pid_t pid;

 while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
  wpe_child_note_ended(pid, status);
 errno = saved_errno;
}

/**
 * wpe_child_reap_owned - Reap only the children the owner follows.
 *
 * A program with no editor around it (a sync layer, a C test) also forks
 * processes it waits for itself, and a reaper that took every status would
 * leave that wait with ECHILD.  This one asks for each followed child by
 * its number, and for each child let go of before it was reaped, so nothing
 * else is touched.  Async-signal-safe.
 */
static void wpe_child_reap_owned(void)
{
 int i, status;

 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  pid_t pid = wpe_child_table[i].pid;

  if (pid <= 0 || wpe_child_table[i].ended)
   continue;
  if (waitpid(pid, &status, WNOHANG) == pid)
   wpe_child_note_ended(pid, status);
 }
 wpe_child_unreaped_reap();
}

/**
 * wpe_child_on_sigchld - SIGCHLD for a program that runs the loop without
 * the editor: reap the followed children and wake the loop.
 * @sig: SIGCHLD.
 */
static void wpe_child_on_sigchld(int sig)
{
 int saved_errno = errno;

 (void)sig;
 wpe_child_reap_owned();
 errno = saved_errno;
}

/**
 * wpe_child_reap_install - Make the death of a followed child end a wait on
 * the loop, in a program that has no editor around it.
 *
 * What a sync layer or a C test calls before it starts a child: the wake
 * pipe is made and SIGCHLD is taken with the owner's reaper, so a child's end
 * reaches wpe_fd_wait_for at once, also when a grandchild still holds the
 * child's pipes open, instead of at the wait's deadline.  Calling it again
 * changes nothing, and a SIGCHLD handler somebody else installed (the
 * editor's) is left alone.  A followed child that has already ended is
 * reaped and reported by the time it returns.
 * Return: 0, or -1 when the system refused.
 */
int wpe_child_reap_install(void)
{
 struct sigaction old;

 WpeChildWakeOpen();
 if (sigaction(SIGCHLD, NULL, &old) != 0)
  return(-1);
 /* Any handler that is not the default or ignore is somebody else's (or
    ours from an earlier call), a three-argument one included. */
 if ((old.sa_flags & SA_SIGINFO) ||
     (old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN))
  return(0);
 if (wpe_child_sigchld_install(wpe_child_on_sigchld) != 0)
  return(-1);
 /* A child that ended before the handler was there left no signal behind. */
 wpe_child_reap_owned();
 return(0);
}

/**
 * wpe_child_rest_ended_with_editor - Does the editor's own end reach what a
 * record holds?
 * @policy, @state: the record's.
 *
 * What the user's program left behind (LEFT) is the user's, and what others
 * share is never touched; a group still led, or whose end was asked, goes
 * with the editor, so no build or program the editor started is left running
 * by it.  Async-signal-safe: pure.
 * Return: 1 when the handler ends the record's group.
 */
static int wpe_child_rest_ended_with_editor(int policy, int state)
{
 if (policy == WPE_CHILD_REST_WITH_LEADER || policy == WPE_CHILD_REST_WITH_EDITOR)
  return(1);
 if (policy == WPE_CHILD_REST_USERS)
  return(state != WPE_CHILD_REST_LEFT);
 return(0);
}

/* ---- the record of a group that has a keeper ------------------------------ */

/* What a keeper asked whether anybody is left answered. */
#define WPE_CHILD_KEEPER_MEMBERS 1     /* "members" */
#define WPE_CHILD_KEEPER_ALONE   2     /* "nobody but me"; it ends, unless it has the command's word */
#define WPE_CHILD_KEEPER_SILENT  0     /* nothing in time: a stopped one */
#define WPE_CHILD_KEEPER_GONE    (-1)  /* its end is closed: alone and ended, or killed */
#define WPE_CHILD_KEEPER_HEARD   16    /* what one read of its socket takes */
#define WPE_CHILD_KEEPER_EMPTIED (-2)  /* in keep_fd: it said it was alone */
#define WPE_CHILD_KEEPER_ANSWER_MS 50  /* what one read of its socket waits */

static WpeChildSlot *wpe_child_find(int pid);

/**
 * wpe_child_leader_is_ours -Is the leader of group @id still this process's
 * child, not reaped?  Only then is its number certainly the group's.
 *
 * Async-signal-safe.
 */
static int wpe_child_leader_is_ours(int id)
{
 const WpeChildSlot *w = wpe_child_find(id);

 return((w && !w->ended) || wpe_child_unreaped_holds((pid_t)id));
}

/* A call on the keeper's socket that never waits.  AIX has no per-call flag
   for that (no MSG_DONTWAIT): the socket is set not to wait for the call. */
#ifdef MSG_DONTWAIT
#define WPE_CHILD_DONTWAIT MSG_DONTWAIT
static int wpe_child_nowait(int fd) { (void)fd; return(0); }
static void wpe_child_nowait_over(int fd, int was) { (void)fd; (void)was; }
#else
#define WPE_CHILD_DONTWAIT 0
/** wpe_child_nowait - Set @fd not to wait; return the flags it had. */
static int wpe_child_nowait(int fd)
{
 int was = fcntl(fd, F_GETFL);

 if (was >= 0)
  (void)fcntl(fd, F_SETFL, was | O_NONBLOCK);
 return(was);
}

/** wpe_child_nowait_over - Give @fd back the flags @was it had. */
static void wpe_child_nowait_over(int fd, int was)
{
 int err = errno;

 if (was >= 0)
  (void)fcntl(fd, F_SETFL, was);
 errno = err;
}
#endif

/** wpe_child_send_now - Send one byte on @fd without waiting. */
static ssize_t wpe_child_send_now(int fd, const unsigned char *order)
{
 int was = wpe_child_nowait(fd);
 ssize_t n = send(fd, order, 1, MSG_NOSIGNAL | WPE_CHILD_DONTWAIT);

 wpe_child_nowait_over(fd, was);
 return(n);
}

/** wpe_child_sendmsg_now - sendmsg() on @fd without waiting. */
static ssize_t wpe_child_sendmsg_now(int fd, const struct msghdr *m)
{
 int was = wpe_child_nowait(fd);
 ssize_t n = sendmsg(fd, m, MSG_NOSIGNAL | WPE_CHILD_DONTWAIT);

 wpe_child_nowait_over(fd, was);
 return(n);
}

/** wpe_child_recv_now - recv() on @fd without waiting. */
static ssize_t wpe_child_recv_now(int fd, void *into, size_t len)
{
 int was = wpe_child_nowait(fd);
 ssize_t n = recv(fd, into, len, WPE_CHILD_DONTWAIT);

 wpe_child_nowait_over(fd, was);
 return(n);
}

/**
 * wpe_child_keeper_tell - Send one byte to the record's keeper: a signal for
 * the group, a question, or that the group is let go.  Never waits.
 * Async-signal-safe.
 *
 * A keeper stopped together with its group does nothing: for an order or a
 * let go it is told to go on, so that an editor that ends in order reaches a
 * job that was stopped.  Its socket took the byte, so it lives and the number
 * is still its own.  A question only looks, and wakes nobody; nor does the
 * file taken back.
 * Return: 1 when it was sent, 0 when the record has no keeper to tell.
 */
static int wpe_child_keeper_tell(const WpeChildRest *r, int byte)
{
 const unsigned char order = (unsigned char)byte;
 const int fd = r->keep_fd;

 if (!r->kept || fd < 0)
  return(0);
 if (wpe_child_send_now(fd, &order) != 1)
  return(0);
 if (byte != WPE_KEEP_ASK && byte != WPE_KEEP_NOTE && r->keep_pid > 0)
  kill((pid_t)r->keep_pid, SIGCONT);
 return(1);
}

static int wpe_child_note_fd = WPE_CHILD_NO_FD;    /* the file the keepers say the editor's end in */

/**
 * wpe_child_keeper_note - Hand the record's keeper the file it says the
 * editor's end in: that of the open run, else the one of its own command.
 * With neither open take the last one from it.  One that
 * cannot be given it says nothing, which the next start takes for a doubt.
 */
static void wpe_child_keeper_note(const WpeChildRest *r)
{
 const int own = wpe_child_note_fd < 0 && r->own_note >= 0;
 const int fd = own ? r->own_note : wpe_child_note_fd;
 unsigned char order = own ? WPE_KEEP_NOTE_OWN : WPE_KEEP_NOTE;
 union {
  struct cmsghdr align;
  char bytes[CMSG_SPACE(sizeof(int))];
 } control;
 struct iovec from;
 struct msghdr m;
 struct cmsghdr *c;

 if (!r->kept || r->keep_fd < 0)
  return;
 if (fd < 0)
 {
  (void)wpe_child_keeper_tell(r, order);
  return;
 }
 memset(&m, 0, sizeof m);
 memset(&control, 0, sizeof control);
 from.iov_base = &order;
 from.iov_len = 1;
 m.msg_iov = &from;
 m.msg_iovlen = 1;
 m.msg_control = control.bytes;
 m.msg_controllen = sizeof control.bytes;
 c = CMSG_FIRSTHDR(&m);
 c->cmsg_level = SOL_SOCKET;
 c->cmsg_type = SCM_RIGHTS;
 c->cmsg_len = CMSG_LEN(sizeof(int));
 memcpy(CMSG_DATA(c), &fd, sizeof fd);
 if (wpe_child_sendmsg_now(r->keep_fd, &m) != 1)
  wpe_child_trace_note("child keeper: it could not be given its file");
}

/** wpe_child_keepers_note - See we_child.h. */
void wpe_child_keepers_note(int fd)
{
 sigset_t saved;
 int i;

 if (fd < 0 && wpe_child_note_fd < 0)
  return;
 WpeChildSignalBlock(&saved);
 if (wpe_child_note_fd >= 0)
  close(wpe_child_note_fd);
 wpe_child_note_fd = fd;
 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
  if (wpe_child_rests[i].id)
   wpe_child_keeper_note(&wpe_child_rests[i]);
 WpeChildSignalRestore(&saved);
}

static WpeChildRest *wpe_child_rest_find(int id);

/** wpe_child_keeper_own_note - See we_child.h. */
void wpe_child_keeper_own_note(int id, int fd)
{
 WpeChildRest *r;
 sigset_t saved;

 WpeChildSignalBlock(&saved);
 r = wpe_child_rest_find(id);
 if (r && r->kept && r->own_note < 0)
 {
  r->own_note = fd;
  wpe_child_keeper_note(r);
 }
 else if (fd >= 0)
  close(fd);
 WpeChildSignalRestore(&saved);
}

/** wpe_child_keeper_own_drop - Close the file of the record's own command. */
static void wpe_child_keeper_own_drop(WpeChildRest *r)
{
 if (r->kept && r->own_note >= 0)
  close(r->own_note);
 r->own_note = WPE_CHILD_NO_FD;
}

/**
 * wpe_child_keeper_drop - Let the record's keeper go and close its socket.
 *
 * The let go is always said first: an end that closes without it means that
 * the editor is gone, and the keeper would end the group.
 */
static void wpe_child_keeper_drop(WpeChildRest *r)
{
 const int fd = r->keep_fd;

 if (!r->kept || fd < 0)
  return;
 (void)wpe_child_keeper_tell(r, WPE_KEEP_LET_GO);
 r->keep_fd = WPE_CHILD_NO_FD;
 close(fd);
}

static long wpe_child_now_ms(void);

/**
 * wpe_child_keeper_read - One read from the record's keeper, which waits the
 * socket's own time limit at most (WPE_CHILD_KEEPER_ANSWER_MS).  Signals that
 * keep interrupting it do not start that time again.
 * Return: WPE_CHILD_KEEPER_MEMBERS when something was read, _SILENT when
 * nothing came in time, _GONE when the keeper's end is closed.
 */
static int wpe_child_keeper_read(const WpeChildRest *r, void *into, size_t len)
{
 const long until = wpe_child_now_ms() + WPE_CHILD_KEEPER_ANSWER_MS;
 ssize_t n;

 do
  n = recv(r->keep_fd, into, len, MSG_WAITALL);
 while (n < 0 && errno == EINTR && wpe_child_now_ms() < until);
 if (n == (ssize_t)len)
  return(WPE_CHILD_KEEPER_MEMBERS);
 if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
  return(WPE_CHILD_KEEPER_SILENT);
 return(WPE_CHILD_KEEPER_GONE);
}

/**
 * wpe_child_keeper_ask - Ask the record's keeper whether anybody else is in
 * the group.  A stopped group never holds the editor: every read is bounded.
 *
 * The keeper writes its number first, and only then answers; the number only
 * leaves the keeper out of a look at the group.
 * @r: a record with a keeper.
 * Return: WPE_CHILD_KEEPER_MEMBERS, _ALONE, _SILENT or _GONE.
 */
static int wpe_child_keeper_ask(WpeChildRest *r)
{
 char heard[WPE_CHILD_KEEPER_HEARD];
 pid_t pid = 0;
 char answer;
 int said;

 if (r->keep_pid == 0)
 {
  said = wpe_child_keeper_read(r, &pid, sizeof pid);
  if (said != WPE_CHILD_KEEPER_MEMBERS)
   return(said);
  r->keep_pid = (long)pid;
 }
 while (wpe_child_recv_now(r->keep_fd, heard, sizeof heard) > 0)
  ;                                     /* an answer that came too late */
 if (!wpe_child_keeper_tell(r, WPE_KEEP_ASK))
  return(WPE_CHILD_KEEPER_GONE);
 said = wpe_child_keeper_read(r, &answer, sizeof answer);
 if (said == WPE_CHILD_KEEPER_MEMBERS && answer == WPE_KEEP_ALONE)
  return(WPE_CHILD_KEEPER_ALONE);
 return(said);
}

/**
 * wpe_child_keeper_lost - Has a group whose leader is gone lost the keeper it
 * was to have?  Then nothing may be signalled to it, and it is not followed.
 *
 * Not one that the editor has sent SIGKILL: its keeper went with the rest.
 */
static int wpe_child_keeper_lost(const WpeChildRest *r)
{
 return(r->kept &&r->keep_fd == WPE_CHILD_NO_FD && r->leader_gone &&
        r->state != WPE_CHILD_REST_KILLED);
}

/**
 * wpe_child_rest_number_reused - Has the system given the number of a group to
 * another program?
 * @r: an open record.
 *
 * While a group has members the system gives its number to no process.  So once
 * the leader has gone and been reaped, a process that holds that number as its
 * own is not the group's: the group has emptied, and what holds the number now
 * may be a program of the user's.  Such a record is not the editor's any more:
 * it is closed and nothing is signalled to it.  Not seen here: the new holder
 * has ended too and left members of its own.  Async-signal-safe.
 * Return: 1 when the number is a living process's.
 */
static int wpe_child_rest_number_reused(const WpeChildRest *r)
{
 if (r->kind != WPE_CHILD_REST_GROUP || !r->leader_gone || r->id <= 0)
  return(0);
 if (wpe_child_unreaped_holds((pid_t)r->id))
  return(0);
 return(kill((pid_t)r->id, 0) == 0);   /* another user's program cannot be hurt by us: that record stays */
}

/**
 * wpe_child_rest_kill_at_end - SIGKILL to what one record holds, when the
 * editor's end reaches it.
 * @r: a record, free or open.
 *
 * Async-signal-safe: reads sig_atomic_t fields once and makes plain system
 * calls only.  A named process is signalled alone, and only through what holds
 * it: its number cannot be looked up here, so without that nothing is sent.  A
 * group is signalled as a group, and one whose leader has been reaped through
 * its keeper.  The id is read
 * before anything else and a free record has none, so a record the main loop
 * is closing is either whole or skipped.
 */
static void wpe_child_rest_kill_at_end(const WpeChildRest *r)
{
 int id = r->id;
 int kind = r->kind;

 if (id <= 0)
  return;
 if (kind == WPE_CHILD_REST_NAMED)
 {
  (void)wpe_procid_signal_held(r->held, SIGKILL);
  return;
 }
 if (!wpe_child_rest_ended_with_editor(r->policy, r->state))
  return;
 for (int i = 0; i < WPE_CHILD_OUT_MAX; i++)   /* what was found before: no walk here */
  (void)wpe_procid_signal_held(r->out[i].held, SIGKILL);
 if (r->group_gone)
  return;
 if (wpe_child_leader_is_ours(id) || (!r->kept && !wpe_child_rest_number_reused(r)))
  kill(-id, SIGKILL);
 else
  (void)wpe_child_keeper_tell(r, SIGKILL);
}

static void wpe_child_kill_all_once(void);

/**
 * wpe_child_end_from_handler - End every child the editor follows, at once.
 *
 * Called by a crash or end signal's handler, and by the editor's own end
 * once the children that can say goodbye have had their time: SIGKILL to
 * each one still running, and to the group it leads, so no build, debugger,
 * server or program the editor started is left behind it.  A child whose
 * signals reach it alone (the build server's launcher) keeps its group.
 * Then each open record of a group whose leader is gone, or whose end was
 * asked: what a user's program left running (LEFT) stays.
 * Async-signal-safe: reads sig_atomic_t fields and makes plain system calls.
 */
void wpe_child_end_from_handler(void)
{
 int tries;

 wpe_child_kill_all_once();
 for (tries = 1; tries < WPE_PLATFORM_KILL_TRIES; tries++)   /* all together, so the end waits once */
 {
  wpe_procid_exec_pause();
  wpe_child_kill_all_once();
 }
}

/** wpe_child_kill_all_once - One SIGKILL to all that wpe_child_end_from_handler ends. */
static void wpe_child_kill_all_once(void)
{
 int i;

 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
  wpe_child_rest_kill_at_end(&wpe_child_rests[i]);
 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  if (wpe_child_table[i].pid <= 0 || wpe_child_table[i].ended)
   continue;
  if (wpe_child_table[i].group)
   kill(-wpe_child_table[i].pid, SIGKILL);
  kill(wpe_child_table[i].pid, SIGKILL);
 }
}

/**
 * WpeChildSignalBlock - Hold SIGCHLD back until WpeChildSignalRestore.
 * @saved: receives the mask to restore.
 *
 * Wrapped around a fork and the watch of its child, so the child cannot be
 * reaped before it is watched: an end that comes first waits in the kernel
 * and reaches the child's slot when the mask is restored.  The mask is the
 * calling thread's, and the system gives the signal to any thread that does
 * not hold it: every other thread of the editor (the egress proxy's
 * resolver) is started holding every signal, so the signal waits for
 * WpeChildSignalRestore.
 */
void WpeChildSignalBlock(sigset_t *saved)
{
 sigset_t chld;

 sigemptyset(&chld);
 sigaddset(&chld, SIGCHLD);
 pthread_sigmask(SIG_BLOCK, &chld, saved);
}

/**
 * WpeChildSignalRestore - Let SIGCHLD through again.
 * @saved: what WpeChildSignalBlock kept.
 */
void WpeChildSignalRestore(const sigset_t *saved)
{
 pthread_sigmask(SIG_SETMASK, saved, NULL);
}

/** wpe_child_find - The slot of @pid, or NULL. */
static WpeChildSlot *wpe_child_find(int pid)
{
 int i;

 if (pid <= 0)
  return(NULL);
 for (i = 0; i < WPE_CHILD_MAX; i++)
  if (wpe_child_table[i].pid == pid)
   return(&wpe_child_table[i]);
 return(NULL);
}

/** wpe_child_free_slot - A slot no child uses, or NULL. */
static WpeChildSlot *wpe_child_free_slot(void)
{
 int i;

 for (i = 0; i < WPE_CHILD_MAX; i++)
  if (!wpe_child_table[i].pid)
   return(&wpe_child_table[i]);
 return(NULL);
}

/** wpe_child_any - Does any slot still follow a child? */
static int wpe_child_any(void)
{
 int i;

 for (i = 0; i < WPE_CHILD_MAX; i++)
  if (wpe_child_table[i].pid)
   return(1);
 return(0);
}

/**
 * wpe_child_slot_report_close - Close the report pipe a slot in use holds.
 * @w: a slot that is someone's (never one that was never taken: its field
 * is still zero, a valid descriptor number).
 */
static void wpe_child_slot_report_close(WpeChildSlot *w)
{
 if (w->report_rd != WPE_CHILD_NO_FD)
  close(w->report_rd);
 w->report_rd = WPE_CHILD_NO_FD;
}

/**
 * wpe_child_slot_free - Empty a slot.  pid goes last: the handler matches
 * on it alone, so a slot is either someone's with its fields set, or free.
 */
static void wpe_child_slot_free(WpeChildSlot *w)
{
 w->child = NULL;
 w->child_ended = NULL;
 w->child_data = NULL;
 w->what = NULL;
 w->group = 0;
 wpe_child_slot_report_close(w);
 w->pid = 0;
}

/**
 * wpe_child_wake_off_when_idle - Take the wake pipe off the loop once no
 * child is watched, so an idle editor sleeps until a key.  SIGCHLD held.
 */
static void wpe_child_wake_off_when_idle(void)
{
 if (!wpe_child_any())
  wpe_fd_del(wpe_child_wake_rd);
}

/** wpe_child_wake_drain - Empty the wake pipe: one pass serves every end. */
static void wpe_child_wake_drain(void)
{
 char buf[WPE_CHILD_WAKE_DRAIN];

 while (read(wpe_child_wake_rd, buf, sizeof buf) > 0)
  ;
}

/* The ladder's one timer, for every child being ended and every group whose
   leader went first: set for the earliest step due, so any number of ends
   at once take one entry of the loop's timer table. */
static int wpe_child_ladder_timer = WPE_TIMER_NONE;

static void wpe_child_ladder_rearm(void);

/**
 * wpe_child_stop_ladder - A child that has gone, or is forgotten, needs no
 * further step of its end.
 * @c: the child.
 */
static void wpe_child_stop_ladder(WpeChild *c)
{
 c->end_stage = WPE_CHILD_END_NONE;
 wpe_child_ladder_rearm();
}

/** wpe_child_now_ms - The monotonic clock, in milliseconds. */
static long wpe_child_now_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return((long)ts.tv_sec * WPE_TIMER_MS_PER_S + ts.tv_nsec / WPE_TIMER_NS_PER_MS);
}

/**
 * wpe_child_rest_policy_name - A policy as one word of the trace.
 * @policy: WPE_CHILD_REST_*.
 */
static const char *wpe_child_rest_policy_name(int policy)
{
 switch (policy)
 {
 case WPE_CHILD_REST_WITH_LEADER: return("with-leader");
 case WPE_CHILD_REST_WITH_EDITOR: return("with-editor");
 case WPE_CHILD_REST_USERS:       return("users");
 case WPE_CHILD_REST_SHARED:      return("shared");
 default:                         return("unset");
 }
}

#define WPE_CHILD_REST_TRACE_FMT "child rest %s id=%d %s -> %s"

/**
 * wpe_child_rest_trace - Trace one decision about a record, for a test or a
 * user who asks what became of a program's leftovers.
 * @r: the record; @decision: closed, ending, killed, kept, evicted or
 * dropped.
 */
static void wpe_child_rest_trace(const WpeChildRest *r, const char *decision)
{
 char line[WPE_CHILD_LINE_MAX];

 if (!wpe_child_trace_hook)
  return;
 (void)WPE_FMT_SHOWN(line, WPE_CHILD_REST_TRACE_FMT, r->what, (int)r->id,
                     wpe_child_rest_policy_name(r->policy), decision);
 wpe_child_trace_hook(line);
}

/**
 * wpe_child_number_gone - Does the system know no process or group by this number?
 * @target: a process number, or a group's number negated.
 *
 * The one look at a number that sends nothing (the null signal): a record's
 * group, a process a journal names and a session's members all ask here.  A
 * process of another user, for which permission is missing, still counts as
 * there.
 * Return: 1 when the system knows no such process, 0 when any is there.
 */
static int wpe_child_number_gone(int target)
{
 if (kill(target, 0) == 0)
  return(0);
 return(errno == ESRCH);
}

/**
 * wpe_child_process_exists - Is there a process with this number at all?
 * @pid: a process number read from a record, not one this editor started.
 *
 * What the user gets: a record left by an editor that ended without its end
 * is told from one whose editor still runs, without a signal being sent (the
 * null signal sends nothing).  A process of another user still exists, so
 * only "no such process" answers no.  A number that no process can have
 * answers no.
 * Return: 1 when it exists, 0 when it does not.
 */
int wpe_child_process_exists(long long pid)
{
 if (pid <= 0 || pid > 0x7fffffffLL)
  return(0);
 return(!wpe_child_number_gone((int)pid));
}

/**
 * wpe_child_group_has_members - Is anyone left in the group @pgid who still runs?
 * @runs: the note of the member that ran at the last look (0 for none), kept
 * with the group's record so that a look at a group in use stays cheap.
 *
 * Its leader is reaped, so only members can answer; the null signal sends
 * nothing.  It also reaches a member that has ended and that nobody waited
 * for, and where the first process waits for nobody (a container started
 * without an init) such a member stays for good: it is dead, and the owner of
 * process identity is asked whether anything else is there.  A leader this
 * process has still to reap is not one of those: it counts until it is reaped.
 */
static int wpe_child_group_has_members(int pgid, WpeChildRest *r, long *runs)
{
 const int asks_keeper = r && r->kept && r->keep_fd >= 0;
 int said;

 /* A keeper is asked even about a group that is gone: what left it may run. */
 if (!asks_keeper && wpe_child_number_gone(-pgid))
  return(0);
 if (wpe_child_unreaped_holds(pgid))
  return(1);
 if (asks_keeper)
 {
  said = wpe_child_keeper_ask(r);
  /* Only the keeper can say nobody is left: the group does not show what took
     one of its own.  Its members, or its silence, keep the record. */
  if (said != WPE_CHILD_KEEPER_ALONE && said != WPE_CHILD_KEEPER_GONE)
   return(1);
  /* It stays for what left the group, which the caller looks for next, and is
     let go with the record: a killed editor ends a kept job too. */
  if (said == WPE_CHILD_KEEPER_ALONE && r->tag[0])
   return(0);
  wpe_child_keeper_drop(r);
  if (said == WPE_CHILD_KEEPER_ALONE)
   r->keep_fd = WPE_CHILD_KEEPER_EMPTIED;
 }
 /* It ended for want of anybody: nothing was lost, and there is no more. */
 if (r && r->kept && r->keep_fd == WPE_CHILD_KEEPER_EMPTIED)
  return(0);
 if (asks_keeper && wpe_child_number_gone(-pgid))
  return(0);
 return(!wpe_procid_group_ended(pgid, runs, r ? r->keep_pid : 0));
}

static WpeChildRest *wpe_child_rest_find(int id);

/**
 * wpe_child_group_gone - Is nothing left of the session or group @pgid that still runs?
 * @pgid: the process ID of a child started here that led its group.
 *
 * What the sandbox's watch asks to know that every process a command started
 * is gone before it looks at what the command left: it asks the owner, which
 * reaps first, so a leader that has just exited is not counted as still there.
 * Return: 1 when nobody is left, 0 while any member is.
 */
int wpe_child_group_gone(int pgid)
{
 WpeChildRest *r;
 long none = 0;
 int i;

 wpe_child_reap_now();
 /* A leader that is still running is a member, even in the moments after the
    fork before it has made its own session: the null signal finds no group
    then, and answering "gone" would end a command's lease before it began. */
 for (i = 0; i < WPE_CHILD_MAX; i++)
  if (wpe_child_table[i].pid == pgid && !wpe_child_table[i].ended)
   return(0);
 r = wpe_child_rest_find(pgid);
 return(!wpe_child_group_has_members(pgid, r, r ? &r->runs : &none));
}

/**
 * wpe_child_report_owed - Does the owner still have to report this child's end to this caller?
 * @pid: the child's process id; @ended: the callback it was started with; @data: that callback's data.
 * Return: 1 while the child's slot is open for that caller (running, or reaped and not yet reported),
 * 0 once the report was made, or when the caller took the end itself, or when the child was let go.
 *
 * What the user gets: a caller that looks at a finished command on its own account (the sandbox's
 * watch) leaves the record alone while the owner's report is still on its way to it, so the report
 * never reaches a record that was freed in between.
 */
int wpe_child_report_owed(int pid, WpeChildEndedFn ended, void *data)
{
 WpeChildSlot *w = wpe_child_find(pid);

 return(w && w->child_ended == ended && w->child_data == data);
}

/**
 * wpe_child_rest_find - The open record of group @id, or NULL.
 * @id: a group's number; a process a child named has records of its own and
 * is never found by this.  A group that has emptied, its record open for what
 * left it, is found until a later child has the number.
 */
static WpeChildRest *wpe_child_rest_find(int id)
{
 int i;

 if (id <= 0)
  return(NULL);
 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
  if (wpe_child_rests[i].id == id && wpe_child_rests[i].kind == WPE_CHILD_REST_GROUP &&
      !wpe_child_rests[i].renumbered)
   return(&wpe_child_rests[i]);
 return(NULL);
}

/** wpe_child_rest_free_record - A record nobody holds, or NULL. */
static WpeChildRest *wpe_child_rest_free_record(void)
{
 int i;

 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
  if (!wpe_child_rests[i].id)
   return(&wpe_child_rests[i]);
 return(NULL);
}

/** wpe_child_rest_out_drop - Let go of the program held at place @i. */
static void wpe_child_rest_out_drop(WpeChildRest *r, int i)
{
 int held = r->out[i].held;

 r->out[i].held = WPE_PROCID_ANOTHER;
 if (held >= 0)
  close(held);
}

/**
 * wpe_child_rest_out_runs - Does one of the programs held outside the group
 * still run?  Those that have ended are let go of, so their places are free.
 * @r: an open record.
 */
static int wpe_child_rest_out_runs(WpeChildRest *r)
{
 int i, runs = 0;

 for (i = 0; i < WPE_CHILD_OUT_MAX; i++)
 {
  if (r->out[i].held < 0)
   continue;
  if (wpe_procid_marked_runs(&r->out[i].mark))
   runs = 1;
  else
   wpe_child_rest_out_drop(r, i);
 }
 return(runs);
}

/** wpe_child_signal_out - Send @sig to the program @pid through what holds it. */
static void wpe_child_signal_out(int held, long pid, int sig)
{
 if (wpe_procid_signal_held(held, sig) == 0)
  wpe_child_trace_end_signal(sig, (int)pid);
}

/**
 * wpe_child_rest_out_place - Where a program found outside the group is held.
 * @r: an open record; @pid: the program; @at: receives a free place, or -1
 * when every one is taken.
 * Return: 1 when the program is held already.
 */
static int wpe_child_rest_out_place(const WpeChildRest *r, long pid, int *at)
{
 int i;

 *at = -1;
 for (i = 0; i < WPE_CHILD_OUT_MAX; i++)
 {
  if (r->out[i].held >= 0 && r->out[i].mark.pid == pid)
   return(1);
  if (r->out[i].held < 0 && *at < 0)
   *at = i;
 }
 return(0);
}

/**
 * wpe_child_rest_hold_out - Hold one program found outside the group, if it
 * still carries the word once it is held.  One found after SIGKILL went out
 * gets it at once.
 * @r: an open record with a word; @pid: what the walk named; @sig: the signal
 * that goes out now, or WPE_CHILD_NO_SIGNAL.
 *
 * With every place taken the program is held for the one signal and let go
 * of, so a command that started more programs than there are places is still
 * asked, and ended, whole.
 * Return: 1 when it is a program not held before.
 */
static int wpe_child_rest_hold_out(WpeChildRest *r, long pid, int sig)
{
 WpeProcidMark mark;
 int at, held;

 if (wpe_child_rest_out_place(r, pid, &at))
  return(0);
 held = wpe_procid_hold_tagged(pid, r->tag, &mark);
 if (held < 0)
  return(0);
 if (r->state == WPE_CHILD_REST_KILLED)
  wpe_child_signal_out(held, pid, SIGKILL);
 else if (at < 0 && sig != WPE_CHILD_NO_SIGNAL)
  wpe_child_signal_out(held, pid, sig);
 if (at < 0)
 {
  close(held);
  return(1);
 }
 r->out[at].mark = mark;
 r->out[at].held = held;
 wpe_child_rest_trace(r, "found outside its group");
 return(1);
}

/**
 * wpe_child_rest_gather - Find what the command of @r has running outside its
 * group, so that its end reaches that too.
 * @r: an open record; one without a word costs nothing.
 * @sig: the signal the caller sends to what is held next, which a program
 * there is no place for gets here; WPE_CHILD_NO_SIGNAL for a look.
 * Return: how many programs were not held before.
 */
static int wpe_child_rest_gather(WpeChildRest *r, int sig)
{
 long pids[WPE_CHILD_OUT_SEEN];
 int i, n, found = 0;

 if (!r->tag[0])
  return(0);
 (void)wpe_child_rest_out_runs(r);
 n = wpe_procid_tagged(r->tag, r->group_gone ? 0L : (long)r->id, pids, WPE_CHILD_OUT_SEEN);
 for (i = 0; i < n; i++)
  found += wpe_child_rest_hold_out(r, pids[i], sig);
 return(found);
}

/** wpe_child_rest_signal_out - Send @sig to what is held outside the group. */
static void wpe_child_rest_signal_out(const WpeChildRest *r, int sig)
{
 int i;

 for (i = 0; i < WPE_CHILD_OUT_MAX; i++)
  if (r->out[i].held >= 0)
   wpe_child_signal_out(r->out[i].held, r->out[i].mark.pid, sig);
}

/**
 * wpe_child_rest_kill_out - SIGKILL to everything of the command outside its
 * group, however many there are.
 * @r: an open record, whose group has had its SIGKILL.
 *
 * Looks again after each SIGKILL, for what a program started just before it
 * died, until a look finds nothing new.  Bounded: a program that starts new
 * ones faster than they are found does not hold the editor.
 */
static void wpe_child_rest_kill_out(WpeChildRest *r)
{
 int round, found;

 for (round = 0; round < WPE_CHILD_OUT_ROUNDS; round++)
 {
  found = wpe_child_rest_gather(r, SIGKILL);
  wpe_child_rest_signal_out(r, SIGKILL);
  if (!found)
   return;
 }
}

/** wpe_child_rest_group_empty - Is nothing of the group, or named process, left? */
static int wpe_child_rest_group_empty(WpeChildRest *r)
{
 int id = (int)r->id;

 if (wpe_child_rest_number_reused(r))
  return(1);
 if (r->kind == WPE_CHILD_REST_GROUP)
  return(!wpe_child_group_has_members(id, r, &r->runs));
 return(wpe_child_number_gone(id) || !wpe_procid_marked_there(&r->mark, r->held));
}

/**
 * wpe_child_rest_empty - Is nothing of the record's group (or named process)
 * left?
 * @r: an open record.
 *
 * The group's leader may be reaped already, so only members answer; the null
 * signal sends nothing.  A process that cannot be signalled for want of
 * permission still counts as there.
 * A record that holds no number (a closed one) holds nothing, and is never
 * asked about as the editor's own group (kill(0)).
 * Return: 1 when the system knows no such process, or knows of the group only
 * members that have ended.
 */
static int wpe_child_rest_empty(WpeChildRest *r)
{
 if (r->id <= 0)
  return(1);
 if (!r->group_gone && !wpe_child_rest_group_empty(r))
  return(0);
 if (!r->tag[0])
  return(1);
 r->group_gone = 1;
 if (wpe_child_rest_out_runs(r))     /* a kept job costs no walk at each look */
  return(0);
 (void)wpe_child_rest_gather(r, WPE_CHILD_NO_SIGNAL);
 return(!wpe_child_rest_out_runs(r));
}

/**
 * wpe_child_rest_signal_named - Send @sig to the process a NAMED record
 * marked, and never to another that has its number by now.
 * @r: an open record of a named process.
 * @sig: the signal.
 */
static void wpe_child_rest_signal_named(const WpeChildRest *r, int sig)
{
 if (wpe_procid_signal_marked(&r->mark, r->held, sig) == 0)
  wpe_child_trace_end_signal(sig, (int)r->id);
 else
  wpe_child_rest_trace(r, "not signalled");
}

/**
 * wpe_child_rest_signal - Send @sig to what the record holds: its group, or
 * the one process a child named.
 * @r: an open record.
 *
 * A record that holds no number is never signalled: a closed one would
 * otherwise name the editor's own group.
 *
 * A group with a keeper is signalled by its number only while the leader is
 * still this process's child; SIGCHLD is held over the question and the call.
 * After that the keeper sends it from inside, and with no keeper nothing is
 * sent: the number may be a program's of the user by then.  A group that has
 * emptied is not signalled at all.
 */
static void wpe_child_rest_signal_group(const WpeChildRest *r, int sig)
{
 int target = (int)r->id;
 sigset_t saved;
 int by_number;

 WpeChildSignalBlock(&saved);
 if (r->kept)
  by_number = wpe_child_leader_is_ours(target);
 else
  by_number = !wpe_child_rest_number_reused(r);
 if (by_number)
 {
  wpe_child_trace_end_signal(sig, target);
  (void)wpe_procid_kill(-target, sig);
 }
 else if (wpe_child_keeper_tell(r, sig))
  wpe_child_trace_end_signal(sig, target);
 else if (r->kept)
  wpe_child_rest_trace(r, "not signalled");
 WpeChildSignalRestore(&saved);
}

/**
 * wpe_child_rest_signal - Send @sig to what the record holds: its group and
 * what left it, or the one process a child named.
 * @r: an open record.
 *
 * SIGKILL goes to the group first, so that nobody of it is left to start
 * another program behind the look.
 */
static void wpe_child_rest_signal(WpeChildRest *r, int sig)
{
 if ((int)r->id <= 0)
  return;
 if (r->kind == WPE_CHILD_REST_NAMED)
 {
  wpe_child_rest_signal_named(r, sig);
  return;
 }
 if (sig != SIGKILL)
  (void)wpe_child_rest_gather(r, sig);
 if (!r->group_gone)
  wpe_child_rest_signal_group(r, sig);
 if (sig == SIGKILL)
  wpe_child_rest_kill_out(r);
 else
  wpe_child_rest_signal_out(r, sig);
}

/**
 * wpe_child_rest_close - The one way a record leaves the table.
 * @r: an open record, whose group has been looked at and found empty, or
 * that is evicted, or a named process that was given up on.
 *
 * The id goes first: a handler that reads it meanwhile finds a free record
 * and skips it, never a half-cleared one.
 */
static void wpe_child_rest_close(WpeChildRest *r)
{
 r->id = 0;
 if (r->kind == WPE_CHILD_REST_NAMED && r->held >= 0)
  close(r->held);
 r->held = WPE_PROCID_UNPINNED;
 for (int i = 0; i < WPE_CHILD_OUT_MAX; i++)
  wpe_child_rest_out_drop(r, i);
 r->tag[0] = '\0';
 r->group_gone = 0;
 r->renumbered = 0;
 wpe_child_keeper_drop(r);
 wpe_child_keeper_own_drop(r);
 r->kept = 0;
 r->keep_fd = WPE_CHILD_NO_FD;
 r->keep_pid = 0;
 r->kind = 0;
 r->policy = WPE_CHILD_REST_UNSET;
 r->state = 0;
 r->leader_gone = 0;
 r->due_ms = WPE_CHILD_REST_NO_DUE;
 r->kill_ms = 0;
 r->serial = 0;
 r->runs = 0;
 r->what[0] = '\0';
}

/**
 * wpe_child_rest_look_one - Look at one record: has everything of it gone?
 * @r: an open record.
 *
 * A group with nobody left, or a named process that is gone, closes its
 * record, so the table holds only what may still run.  A named process still
 * there when its kill grace is over is given up on: its number may be
 * another process's soon, and nothing is ever sent to it after that.
 * Return: 1 when the record is closed.
 */
static int wpe_child_rest_look_one(WpeChildRest *r)
{
 if (wpe_child_rest_empty(r))
 {
  wpe_child_rest_trace(r, "closed");
  wpe_child_rest_close(r);
  return(1);
 }
 if (wpe_child_keeper_lost(r))
 {
  wpe_child_rest_trace(r, "not kept");
  wpe_child_rest_close(r);
  return(1);
 }
 if (r->kind == WPE_CHILD_REST_NAMED && r->state == WPE_CHILD_REST_KILLED
     && r->due_ms <= wpe_child_now_ms())
 {
  wpe_child_rest_trace(r, "dropped");
  wpe_child_rest_close(r);
  return(1);
 }
 return(0);
}

/**
 * wpe_child_rest_look_all - Look at every record whose leader is gone, so
 * the table never keeps a group that has emptied.
 *
 * Done before each start and whenever a client asks how many ends are still
 * running.
 */
static void wpe_child_rest_look_all(void)
{
 int i;

 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
 {
  if (wpe_child_rests[i].id > 0 && wpe_child_rests[i].leader_gone)
   wpe_child_rest_look_one(&wpe_child_rests[i]);
 }
}

/**
 * wpe_child_rest_evictable - May the record be dropped to make room?
 * @r: a record.
 *
 * Only what a user's program left running, with no end asked: the owner
 * stops following it, and says so.  A record whose end is being asked, a
 * named process, and one whose policy ends it are never dropped.
 */
static int wpe_child_rest_evictable(const WpeChildRest *r)
{
 if (r->id <= 0 || r->kind != WPE_CHILD_REST_GROUP || r->state != WPE_CHILD_REST_LEFT)
  return(0);
 return(r->policy == WPE_CHILD_REST_USERS || r->policy == WPE_CHILD_REST_SHARED);
}

/** wpe_child_rest_oldest_evictable - The record to drop first, or NULL. */
static WpeChildRest *wpe_child_rest_oldest_evictable(void)
{
 WpeChildRest *oldest = NULL;
 int i;

 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
 {
  if (!wpe_child_rest_evictable(&wpe_child_rests[i]))
   continue;
  if (!oldest || wpe_child_rests[i].serial < oldest->serial)
   oldest = &wpe_child_rests[i];
 }
 return(oldest);
}

#define WPE_CHILD_REST_EVICTED_FMT "%s: no longer followed (programs of it may still run)"

/**
 * wpe_child_rest_evict_record - Stop following one record's group without
 * having found it empty.
 * @r: an open record.
 *
 * One of the two ways a record leaves the table (the other is the look that
 * finds nothing left); traced, so a test or a user can tell it from a close.
 */
static void wpe_child_rest_evict_record(WpeChildRest *r)
{
 wpe_child_rest_trace(r, "evicted");
 wpe_child_rest_close(r);
}

/**
 * wpe_child_rest_evict - Stop following the oldest group a user's program
 * left running, to make room for a start.
 *
 * The user reads on the status row that what the program left is no longer
 * followed, so a program that is still there later is not a surprise.
 * Return: 1 when a record was dropped, 0 when none may be.
 */
static int wpe_child_rest_evict(void)
{
 WpeChildRest *r = wpe_child_rest_oldest_evictable();
 char what[WPE_CHILD_WHAT_MAX];

 if (!r)
  return(0);
 (void)WPE_FMT_SHOWN(what, "%s", r->what);
 wpe_child_rest_evict_record(r);
 wpe_child_say(WPE_CHILD_REST_EVICTED_FMT, wpe_child_named(what));
 return(1);
}

/**
 * wpe_child_rest_room - Is there a record for one more group?  Looks at what
 * is there first, and drops the oldest leftover of a user's program if the
 * table is full.
 * Return: 1 when a start that leads a group may go on.
 */
static int wpe_child_rest_room(void)
{
 wpe_child_rest_look_all();
 if (wpe_child_rest_free_record())
  return(1);
 return(wpe_child_rest_evict());
}

/**
 * wpe_child_rest_fill - Make a free record whole, then give it its id.
 * @r: a free record; @id, @kind, @policy: as the record's fields; @what: the
 * start's name.
 *
 * The id is written last, so a handler never sees a record that is not whole.
 */
static void wpe_child_rest_fill(WpeChildRest *r, int id, int kind, int policy,
                                const char *what)
{
 (void)WPE_FMT_SHOWN(r->what, "%s", wpe_child_named(what));
 r->kind = kind;
 r->policy = policy;
 r->state = WPE_CHILD_REST_LED;
 r->leader_gone = 0;
 r->kept = 0;
 r->keep_fd = WPE_CHILD_NO_FD;
 r->keep_pid = 0;
 r->own_note = WPE_CHILD_NO_FD;
 r->due_ms = WPE_CHILD_REST_NO_DUE;
 r->kill_ms = 0;
 r->serial = ++wpe_child_rest_serial;
 r->runs = 0;
 r->tag[0] = '\0';
 r->group_gone = 0;
 r->renumbered = 0;
 for (int i = 0; i < WPE_CHILD_OUT_MAX; i++)
  r->out[i].held = WPE_PROCID_ANOTHER;
 r->id = id;
}

/**
 * wpe_child_rest_renumber - A child just started has the number @id: a record
 * that is still open for what an older command left outside its group keeps
 * that, and is not found by the number again.
 * @id: the new child's number.
 *
 * Without it the end of the new child would be taken for the older command's
 * leader going, and would end the job the user was told is kept.
 */
static void wpe_child_rest_renumber(int id)
{
 WpeChildRest *r = wpe_child_rest_find(id);

 if (!r || !r->tag[0])
  return;
 r->group_gone = 1;             /* a group with members keeps its number from being given out */
 r->renumbered = 1;
 (void)wpe_child_rest_look_one(r);
}

/**
 * wpe_child_rest_open - Open the record of a group the owner has just
 * started.  SIGCHLD held.
 * @id: the leader's number; @policy: WPE_CHILD_REST_*; @what: the start's
 * name.
 *
 * A record still open under the same number (its group has emptied
 * and the number was given out again) is looked at first and, if something
 * of it really is left, dropped, so one number never has two records.
 * Return: the record, or NULL when none is free (wpe_child_rest_room says it
 * beforehand).
 */
static WpeChildRest *wpe_child_rest_open(int id, int policy, const char *what)
{
 WpeChildRest *r = wpe_child_rest_find(id);

 if (r && !wpe_child_rest_look_one(r))
  wpe_child_rest_evict_record(r);
 r = wpe_child_rest_free_record();
 if (!r)
  return(NULL);
 wpe_child_rest_fill(r, id, WPE_CHILD_REST_GROUP, policy, what);
 return(r);
}

/**
 * wpe_child_rest_open_named - Open the record of a process a child named.
 * @mark: the process; @held: what holds it, the record's to close from here
 * on; @what: the child that named it.
 *
 * Its end is followed on the same ladder as a group's, but it is signalled
 * alone, and it is ended with the editor like anything whose end was asked.
 * Return: the record, or NULL when none is free.
 */
static WpeChildRest *wpe_child_rest_open_named(const WpeProcidMark *mark, int held,
                                               const char *what)
{
 WpeChildRest *r = wpe_child_rest_free_record();

 if (!r)
  return(NULL);
 r->mark = *mark;
 r->held = held;                  /* before the id: the handlers read it once they see the record */
 wpe_child_rest_fill(r, (int)mark->pid, WPE_CHILD_REST_NAMED, WPE_CHILD_REST_WITH_LEADER, what);
 return(r);
}

/**
 * wpe_child_rest_look_again - Set when an ending record is next looked at:
 * shortly, and no later than the end of its grace.
 * @r: a record whose grace runs.
 */
static void wpe_child_rest_look_again(WpeChildRest *r)
{
 r->due_ms = wpe_child_now_ms() + WPE_CHILD_REST_POLL_MS;
 if (r->due_ms > r->kill_ms)
  r->due_ms = r->kill_ms;
}

/**
 * wpe_child_rest_note_ask - A polite signal is out: the grace runs.
 * @r: an open record.
 * @kill_ms: when the grace is over.
 */
static void wpe_child_rest_note_ask(WpeChildRest *r, long kill_ms)
{
 r->state = WPE_CHILD_REST_ENDING;
 r->kill_ms = kill_ms;
 wpe_child_rest_look_again(r);
 wpe_child_rest_trace(r, "ending");
}

/**
 * wpe_child_kill_left_out - Does the test leave this SIGKILL of the end ladder out?
 * Return: 1 for the first SIGKILL after the test armed the fault child-no-kill, then 0 for every later one.
 *
 * A row that needs a command to stay alive after the editor ended it (so the workspace stays taken) arms the
 * fault; the ladder's timers run as if the signal had gone.  Nothing happens without the variable.
 */
static int wpe_child_kill_left_out(void)
{
 static int used;

 if (used || wpe_test_fault_count(WPE_TEST_FAULT_CHILD_NO_KILL) == 0)
  return(0);
 used = 1;
 return(1);
}

/**
 * wpe_child_rest_note_kill - SIGKILL is out (or the leader's ladder was past
 * it): the kill grace runs.
 * @r: an open record.
 * @due_ms: when the kill grace is over.
 */
static void wpe_child_rest_note_kill(WpeChildRest *r, long due_ms)
{
 r->state = WPE_CHILD_REST_KILLED;
 r->due_ms = due_ms;
 wpe_child_rest_trace(r, "killed");
}

/**
 * wpe_child_rest_kill_now - SIGKILL to what the record holds, and the kill
 * grace begins.
 * @r: an open record.
 */
static void wpe_child_rest_kill_now(WpeChildRest *r)
{
 if (!wpe_child_kill_left_out())
  wpe_child_rest_signal(r, SIGKILL);
 wpe_child_rest_note_kill(r, wpe_child_now_ms() + WPE_CHILD_END_KILL_MS);
}

/**
 * wpe_child_rest_step - Take the step of a record whose time has come.
 * @r: an open record whose leader is gone (or a named process).
 *
 * Nothing tells the editor that a process it did not start, or the last member
 * of a group whose leader went first, has ended.  So while the grace runs the
 * record is looked at every WPE_CHILD_REST_POLL_MS, and the editor's own end goes
 * the moment nothing is left.  When the grace is over, what ignored the polite
 * signal gets SIGKILL.  When the kill grace is over, a record with nobody left
 * is closed; a group that still has someone is kept, with no timer, until the
 * editor's own end.
 */
static void wpe_child_rest_step(WpeChildRest *r)
{
 if (wpe_child_rest_look_one(r))
  return;
 if (r->state == WPE_CHILD_REST_ENDING)
 {
  if (wpe_child_now_ms() >= r->kill_ms)
   wpe_child_rest_kill_now(r);
  else
   wpe_child_rest_look_again(r);
  return;
 }
 if (r->kind == WPE_CHILD_REST_NAMED)
  return;
 wpe_child_rest_trace(r, "kept");
 r->due_ms = WPE_CHILD_REST_NO_DUE;
}

/**
 * wpe_child_rest_hurry - There is no timer to wait with: every grace the
 * record still waits out is over.
 * @r: a record with a step waiting; @now: the time.
 */
static void wpe_child_rest_hurry(WpeChildRest *r, long now)
{
 r->kill_ms = now;
 r->due_ms = now;
}

/**
 * wpe_child_rest_timed - Does the record have a step waiting on the owner's
 * timer?
 * @r: a record.
 *
 * Not while its leader runs: the leader's own ladder is the timer then.
 */
static int wpe_child_rest_timed(const WpeChildRest *r)
{
 if (r->id <= 0 || r->due_ms == WPE_CHILD_REST_NO_DUE)
  return(0);
 return(r->kind == WPE_CHILD_REST_NAMED || r->leader_gone);
}

/**
 * wpe_child_rest_is_ending - Is the record's polite step out, with its
 * SIGKILL still to come?
 * @r: a record.
 *
 * What the editor's own end waits for, within its bound: not a group that is
 * only left (the user's), and not one whose SIGKILL is already out.
 */
static int wpe_child_rest_is_ending(const WpeChildRest *r)
{
 if (r->id <= 0 || r->state != WPE_CHILD_REST_ENDING)
  return(0);
 return(r->kind == WPE_CHILD_REST_NAMED || r->leader_gone);
}

#define WPE_CHILD_REST_TOLD_USERS_FMT   "%s left programs running; they are yours to end"
#define WPE_CHILD_REST_TOLD_EDITOR_FMT  "%s left programs running; they end with the editor"
#define WPE_CHILD_REST_TOLD_LEADER_FMT  "%s left programs running: ended"

/**
 * wpe_child_rest_tell - Say once, on the status row, that a start's leader
 * went and something of its group still runs.
 * @r: an open record whose leader has just gone, its group not empty.
 *
 * The user reads what became of the leftover and whose it is: a program of
 * their own that left something is theirs to end, an assistant command's
 * background job lives until the editor ends, and what a helper of the
 * editor left is ended.  What others share (the build server) is the
 * documented keeper and says nothing.  Said at the leader's end only, so
 * once per record.
 */
static void wpe_child_rest_tell(const WpeChildRest *r)
{
 char what[WPE_CHILD_WHAT_MAX];

 (void)WPE_FMT_SHOWN(what, "%s", r->what);
 if (r->policy == WPE_CHILD_REST_USERS)
  wpe_child_say(WPE_CHILD_REST_TOLD_USERS_FMT, wpe_child_named(what));
 else if (r->policy == WPE_CHILD_REST_WITH_EDITOR)
  wpe_child_say(WPE_CHILD_REST_TOLD_EDITOR_FMT, wpe_child_named(what));
 else if (r->policy == WPE_CHILD_REST_WITH_LEADER)
  wpe_child_say(WPE_CHILD_REST_TOLD_LEADER_FMT, wpe_child_named(what));
}

/**
 * wpe_child_rest_end_with_leader - A start whose leftover must not outlive
 * its leader: the polite signal goes to the rest of its group now, and
 * SIGKILL follows on the owner's timer.
 * @r: an open record whose leader has just gone, its group not empty.
 *
 * What a helper of the editor started in the background (a manual page's
 * pager, a probe's child) is never left running after the answer it was
 * started for.
 */
static void wpe_child_rest_end_with_leader(WpeChildRest *r)
{
 wpe_child_rest_signal(r, SIGTERM);
 wpe_child_rest_note_ask(r, wpe_child_now_ms() + WPE_CHILD_END_GRACE_MS);
}

/**
 * wpe_child_rest_settle_unasked - What a leader that ended by itself leaves
 * its record as, by the start's policy.
 * @r: an open record whose leader has just gone, its group not empty, no end
 * asked.
 *
 * With the leader: ended now.  The user's program, an assistant command and
 * what others share: kept (LEFT), so the editor's end, or an asked end, is
 * what ends it, as the policy says.
 */
static void wpe_child_rest_settle_unasked(WpeChildRest *r)
{
 wpe_child_rest_tell(r);
 if (r->policy == WPE_CHILD_REST_WITH_LEADER)
 {
  wpe_child_rest_end_with_leader(r);
  return;
 }
 r->state = WPE_CHILD_REST_LEFT;
 wpe_child_rest_trace(r, "kept");
}

/**
 * wpe_child_rest_settle - What the leader's end leaves its record as.
 * @r: an open record whose leader has just gone and whose group has
 * something left.
 * @stage: the leader's WPE_CHILD_END_* when its slot was closed; @due_ms:
 * when that step was due.
 *
 * A leader that ended while its ladder waited out the grace: the members
 * that ignored the polite signal are ended at the grace, as when the leader
 * itself had ignored it, so the output the compiler holds open is released
 * and the build ends.  An end already asked of the record goes on with its
 * own time.  A leader that ended by itself leaves its group as its policy
 * says.
 */
static void wpe_child_rest_settle(WpeChildRest *r, int stage, long due_ms)
{
 if (r->state == WPE_CHILD_REST_ENDING || r->state == WPE_CHILD_REST_KILLED)
  return;
 if (stage == WPE_CHILD_END_POLITE)
  wpe_child_rest_note_ask(r, due_ms);
 else if (stage == WPE_CHILD_END_KILL)
  wpe_child_rest_note_kill(r, due_ms);
 else if (stage == WPE_CHILD_END_GIVEN_UP)
  wpe_child_rest_note_kill(r, wpe_child_now_ms());
 else
  wpe_child_rest_settle_unasked(r);
}

/**
 * wpe_child_rest_leader_gone - The leader of a group has gone: decide what
 * becomes of what it left.
 * @r: the group's record; @stage: the leader's ladder step when its slot was
 * closed; @due_ms: when that step was due.
 *
 * The one place a leader's end reaches its record, however the end came (the
 * loop's report, a synchronous take, a ladder that gave up).  Nothing left:
 * the record closes.  A grace already over: the rest of the group is killed
 * now.  Else the record waits out the step and the timer takes it from there.
 */
static void wpe_child_rest_leader_gone(WpeChildRest *r, int stage, long due_ms)
{
 r->leader_gone = 1;
 if (wpe_child_rest_look_one(r))
  return;
 if (!r->group_gone)              /* the look made the walk for an empty group */
  (void)wpe_child_rest_gather(r, WPE_CHILD_NO_SIGNAL);
 wpe_child_rest_settle(r, stage, due_ms);
 if (r->state == WPE_CHILD_REST_KILLED)
  wpe_child_rest_kill_out(r);
 if (r->state == WPE_CHILD_REST_ENDING && r->kill_ms <= wpe_child_now_ms())
  wpe_child_rest_kill_now(r);
 wpe_child_ladder_rearm();
}

/**
 * wpe_child_slot_close - The one way a child's slot stops being its leader's.
 * @w: a slot someone holds; @stage, @due_ms: the leader's ladder step and
 * when it was due (WPE_CHILD_END_NONE and 0 when no end was asked).
 *
 * Reported, given up on or let go: the slot is freed, and the group it led
 * keeps its record, which decides what becomes of the members.  A child that
 * leads no group has no record.  A child not reaped yet (given up on, or
 * killed with nothing to follow it) is still reaped when it ends.  SIGCHLD
 * held.
 */
static void wpe_child_slot_close(WpeChildSlot *w, int stage, long due_ms)
{
 WpeChildRest *r = wpe_child_rest_find(w->pid);

 if (!w->ended)
  wpe_child_unreaped_keep(w->pid);
 wpe_child_slot_free(w);
 if (r)
  wpe_child_rest_leader_gone(r, stage, due_ms);
}

/* ---- what a child says about a failed start ------------------------------ */

/* Where a start stopped, as the child tells the editor: one record of two
   integers on the report pipe, written by the child before it ends or goes on
   without what failed.  A start that reached the exec leaves no record: the
   exec closes the pipe, and the editor reads the end of file as "it ran". */
#define WPE_CHILD_STAGE_EDITOR_GONE 1   /* die_with_editor: the editor was gone */
#define WPE_CHILD_STAGE_TTY_OPEN    2   /* the terminal named by path would not open */
#define WPE_CHILD_STAGE_TTY_REFUSED 3   /* the terminal was not given: not run */
#define WPE_CHILD_STAGE_TTY_WITHOUT 4   /* the same, and the child goes on without */
#define WPE_CHILD_STAGE_OUT_FILE    5   /* the file for its output would not open */
#define WPE_CHILD_STAGE_DIR         6   /* its working folder could not be entered */
#define WPE_CHILD_STAGE_EXEC        7   /* nothing ran: the exec failed */
#define WPE_CHILD_STAGE_LIMITS      8   /* the limits of a contained child could not be set: not run */
#define WPE_CHILD_REPORT_FMT "child report %s %s %d"
#define WPE_CHILD_RAN_FMT    "child ran %s"

typedef struct {
 int stage;                      /* WPE_CHILD_STAGE_* */
 int err;                        /* errno at that step */
} WpeChildReport;

/** wpe_child_stage_name - A stage as one word of the trace. */
static const char *wpe_child_stage_name(int stage)
{
 static const char *const names[] = { "none", "editor-gone", "tty-open", "tty",
                                      "tty-without", "out-file", "dir", "exec",
                                      "limits" };

 if (stage < 0 || stage >= (int)(sizeof names / sizeof names[0]))
  return("unknown");
 return(names[stage]);
}

/**
 * wpe_child_report_trace - Trace one thing a child reported, for a test or a
 * user who asks why a program never started.
 * @what: the child; @r: its record, or NULL for "it ran".
 */
static void wpe_child_report_trace(const char *what, const WpeChildReport *r)
{
 char line[WPE_CHILD_LINE_MAX];

 if (!wpe_child_trace_hook)
  return;
 if (r)
  snprintf(line, sizeof line, WPE_CHILD_REPORT_FMT, what,
           wpe_child_stage_name(r->stage), r->err);
 else
  snprintf(line, sizeof line, WPE_CHILD_RAN_FMT, what);
 wpe_child_trace_hook(line);
}

/**
 * wpe_child_report_serve - Read what the ended child of @w told the editor
 * about its start, and trace it.
 * @w: a slot whose child the handler reaped.
 *
 * The child is dead, so its end of the pipe is closed and a non-blocking
 * read answers at once: each record, then the end of file.  Nothing waits
 * and nothing is registered on the loop.  A record is a stage and an errno:
 * the sentence the user reads is the child's own, written where the program's
 * output goes.  An end of file with no record that stopped the child is "it
 * ran".  A read that finds the pipe empty but open (a stray copy of the write
 * end) reports nothing.
 */
static void wpe_child_report_serve(const WpeChildSlot *w)
{
 const char *what = w->what ? w->what : WPE_CHILD_UNNAMED;
 WpeChildReport rec;
 int stopped = 0;
 ssize_t n;

 if (w->report_rd == WPE_CHILD_NO_FD)
  return;
 for (;;)
 {
  n = read(w->report_rd, &rec, sizeof rec);
  if (n < 0 && errno == EINTR)
   continue;
  if (n != (ssize_t)sizeof rec)
   break;
  wpe_child_report_trace(what, &rec);
  if (rec.stage != WPE_CHILD_STAGE_TTY_WITHOUT)
   stopped = 1;
  if (w->report_norun && w->child && w->child->ctl_fd == WPE_CHILD_NO_FD &&
      rec.stage == WPE_CHILD_STAGE_EXEC)
  {
   w->child->outcome = WPE_CHILD_OUTCOME_NORUN;
   w->child->outcome_arg = rec.err;
  }
 }
 if (n == 0 && !stopped)
  wpe_child_report_trace(what, NULL);
}

/**
 * wpe_child_deliver - Call back the owner of an ended child.
 * @w: a slot whose child the handler reaped.
 *
 * The slot is freed before the callback runs, so the callback may start
 * another child, or open a dialog whose own loop polls again, and find the
 * table consistent.  What the child reported about its start is read first,
 * while the slot still holds the pipe.
 */
static void wpe_child_deliver(WpeChildSlot *w)
{
 WpeChild *c = w->child;
 WpeChildEndedFn ended = w->child_ended;
 void *child_data = w->child_data;
 int status = w->status;
 int stage = c ? c->end_stage : WPE_CHILD_END_NONE;
 long due_ms = c ? c->end_due_ms : 0;

 wpe_child_report_serve(w);
 wpe_child_slot_close(w, stage, due_ms);
 if (c)
 {
  wpe_child_channel_status(c, &status, stage != WPE_CHILD_END_NONE);
  wpe_child_helper_stream_trace(c);
  wpe_child_helper_stream_close(c);
  wpe_child_stop_ladder(c);
  c->pid = 0;
  if (ended)
   ended(c, status, WPE_CHILD_ENDED, child_data);
 }
}

/**
 * wpe_child_on_wake - The fd loop's callback for the wake pipe.
 *
 * Runs between the user's keys: each watched child that ended is reported
 * to its owner, which can then tell the user how the program ended.
 * The pipe is emptied first and each slot is freed before its report, so
 * a report that waits on the loop for another child's end (Run after its
 * build, a box the user answers) gets that end: the loop watches the pipe
 * again meanwhile, and a second pass over the table finds it consistent.
 */
static void wpe_child_on_wake(int fd, void *data)
{
 sigset_t saved;
 int i;

 (void)data;
 wpe_child_wake_drain();
 wpe_fd_release(fd);
 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  if (!wpe_child_table[i].pid || !wpe_child_table[i].ended)
   continue;
  wpe_child_deliver(&wpe_child_table[i]);
 }
 WpeChildSignalBlock(&saved);
 wpe_child_wake_off_when_idle();
 WpeChildSignalRestore(&saved);
}

#ifdef WPE_CHILD_MECHANICS_TEST
/* Called with the pid of a started child while it has no slot yet: a C test
   holds the start there until the child has ended, which is otherwise met by
   chance only. */
void (*wpe_child_forked_for_test)(pid_t pid);
#endif

/**
 * wpe_child_slot_take - Give a free slot to the child @pid.  SIGCHLD held
 * since its fork.
 * Return: the slot, or NULL when the table is full or the loop cannot watch
 * the wake pipe.
 */
static WpeChildSlot *wpe_child_slot_take(int pid)
{
 WpeChildSlot *w;
 int reused;                       /* a number given out again before its report */

#ifdef WPE_CHILD_MECHANICS_TEST
 if (wpe_child_forked_for_test)
  wpe_child_forked_for_test(pid);
#endif
 w = wpe_child_find(pid);
 reused = (w != NULL);
 if (!w)
  w = wpe_child_free_slot();
 if (!w || wpe_child_wake_rd == WPE_CHILD_NO_FD)
  return(NULL);
 if (wpe_fd_add(wpe_child_wake_rd, POLLIN, wpe_child_on_wake, NULL) != 0)
  return(NULL);
 if (reused)
  wpe_child_slot_report_close(w);
 w->pid = pid;            /* taken from here on: a start made while this one is made takes another slot */
 w->ended = 0;
 w->status = 0;
 w->group = 0;
 w->child = NULL;
 w->child_ended = NULL;
 w->child_data = NULL;
 w->what = NULL;
 w->report_rd = WPE_CHILD_NO_FD;
 w->report_norun = 0;
 return(w);
}

/**
 * WpeChildEnded - Has the child @pid ended, and how?  Never waits.
 * @pid: a child of the editor; @status: receives its wait status, or NULL when only the end matters.
 *
 * A watched child is answered from its slot, and its callback still comes.
 * Nothing is asked of the system: the SIGCHLD handler is the one reaper.
 * Return: WPE_CHILD_RUNS, WPE_CHILD_ENDED with *status set, or
 * WPE_CHILD_ENDED_UNKNOWN when @pid is followed no more.
 */
int WpeChildEnded(int pid, int *status)
{
 WpeChildSlot *w = wpe_child_find(pid);

 if (!w)
  return(WPE_CHILD_ENDED_UNKNOWN);
 if (!w->ended)
  return(WPE_CHILD_RUNS);
 if (status)
  *status = w->status;
 return(WPE_CHILD_ENDED);
}

/* ---- starting a child ---------------------------------------------------- */

/** wpe_child_pipes_close - Close every end of a set of pipes still open. */
static void wpe_child_pipes_close(int (*p)[2], int n)
{
 int i, j;

 for (i = 0; i < n; i++)
  for (j = 0; j < 2; j++)
   if (p[i][j] >= 0)
   {
    close(p[i][j]);
    p[i][j] = WPE_CHILD_NO_FD;
   }
}

#define WPE_CHILD_P_IN  0
#define WPE_CHILD_P_OUT 1
#define WPE_CHILD_P_ERR 2
#define WPE_CHILD_P_N   3

/**
 * wpe_child_spec_parts_stderr - Is the child's standard error the sandbox's own
 * stream, read apart from the command's output?
 * @spec: the child.
 *
 * What the user gets: a command held in a sandbox puts programs before it (the
 * network wrapper, the namespaces, the helper); what they write must never be
 * taken for what the command wrote.  The command's own standard error is made
 * by the last stage of the sandbox (we_contain_proto.h), so the spec's
 * stderr_to_stdout and stderr_to_null say what it becomes, not what the
 * child's descriptor 2 is.
 */
static int wpe_child_spec_parts_stderr(const WpeChildSpec *spec)
{
 return(spec->contain && spec->contain->words_apart);
}

/** wpe_child_spec_wants_err_pipe - Does stderr get a pipe of its own? */
static int wpe_child_spec_wants_err_pipe(const WpeChildSpec *spec)
{
 if (wpe_child_spec_parts_stderr(spec) || spec->command_stderr_pipe)
  return(1);
 return(!spec->stderr_to_stdout && !spec->stderr_to_null &&
        !spec->stderr_inherit);
}

/* The two ends of a child's pty, WPE_CHILD_NO_FD where it has none, and the
   slave's path. */
typedef struct {
 int master;                     /* the editor's: what the program writes */
 int slave;                      /* WPE_CHILD_IO_PTY: the parent's copy of the
                                    program's end, a carrier of the name, closed
                                    in the parent after the fork.  Never set for
                                    a tty_fd: that descriptor is the caller's */
 char slave_name[WPE_CHILD_TTY_PATH_SIZE];  /* what the child opens, as a
                                    session leader; empty when unknown */
 int led;                        /* in the child: a process of the editor's leads
                                    the session and has taken the terminal */
} WpeChildPty;

/**
 * wpe_child_io_has_side_pty - Does the child get a pty beside its own
 * input and output, for a program it starts and names it to?
 */
static int wpe_child_io_has_side_pty(WpeChildIo io)
{
 return(io == WPE_CHILD_IO_PIPES_AND_PTY || io == WPE_CHILD_IO_INHERIT_AND_PTY);
}

/** wpe_child_io_has_pipes - Does the child talk to the editor on pipes? */
static int wpe_child_io_has_pipes(WpeChildIo io)
{
 return(io == WPE_CHILD_IO_PIPES || io == WPE_CHILD_IO_PIPES_AND_PTY);
}

/** wpe_child_pty_close - Close what is still open of a pty. */
static void wpe_child_pty_close(WpeChildPty *t)
{
 if (t->master != WPE_CHILD_NO_FD)
  close(t->master);
 if (t->slave != WPE_CHILD_NO_FD)
  close(t->slave);
 t->master = t->slave = WPE_CHILD_NO_FD;
}

/**
 * wpe_child_tty_name_is - Does the path @name lead to the terminal open on
 * @fd?  Device, inode and device number all agree: a name from another
 * instance of the terminal filesystem (a mount namespace's) can repeat the
 * number of a terminal that is not this one, and opening it would give a
 * session leader that other terminal.  The answer is read without opening
 * the name.
 */
static int wpe_child_tty_name_is(const char *name, int fd)
{
 struct stat by_name, by_fd;

 if (name[0] == '\0')
  return(0);
 if (stat(name, &by_name) != 0 || fstat(fd, &by_fd) != 0)
  return(0);
 return(by_name.st_dev == by_fd.st_dev && by_name.st_ino == by_fd.st_ino &&
        by_name.st_rdev == by_fd.st_rdev);
}

#ifndef HAVE_OPENPTY
/**
 * openpty - Both ends of a new pseudo terminal and the slave's name, from
 * POSIX's calls, for a system that has no openpty (AIX).
 * @master, @slave: receive the ends; @name: receives the slave's path, of at
 * most WPE_CHILD_TTY_PATH_SIZE bytes; @termp, @winp: not used.
 * Return: 0, or -1 with errno.
 */
static int openpty(int *master, int *slave, char *name,
                   const struct termios *termp, const struct winsize *winp)
{
 const char *path = NULL;
 size_t len;
 int m, s = -1, err;

 (void)termp;
 (void)winp;
 if ((m = posix_openpt(O_RDWR | O_NOCTTY)) < 0)
  return(-1);
 if (grantpt(m) == 0 && unlockpt(m) == 0 && (path = ptsname(m)) != NULL)
  s = open(path, O_RDWR | O_NOCTTY);
 if (s < 0 || (len = strlen(path)) >= WPE_CHILD_TTY_PATH_SIZE)
 {
  err = s < 0 ? errno : ENAMETOOLONG;
  if (s >= 0)
   close(s);
  close(m);
  errno = err;
  return(-1);
 }
 memcpy(name, path, len + 1);
 *master = m;
 *slave = s;
 return(0);
}
#endif

/**
 * wpe_child_openpty - openpty, or its refusal when a test asked for one.
 * Return: what openpty returns; -1 with errno ENOENT for the test's refusal.
 *
 * Asked in the parent only, never between fork and exec.  The seam lets a
 * test show what the user sees when the system has no terminal to give a
 * program (the output still reaches Messages and the exit code is still
 * reported), on every system and without replacing a library function.  It
 * refuses the first N calls, so a test also sees that the next start works.
 */
static int wpe_child_openpty(int *master, int *slave, char *path)
{
 static int refused;

 if (refused < wpe_test_fault_count(WPE_TEST_FAULT_OPENPTY))
 {
  refused++;
  errno = ENOENT;
  return(-1);
 }
 return(openpty(master, slave, path, NULL, NULL));
}

/**
 * wpe_child_pty_pair - The one openpty of the tree: both ends and the
 * slave's name.
 * @master, @slave: receive the ends; @name, @n: receive the slave's path,
 * proved to lead to the slave: openpty's name, else ttyname_r's (a mount
 * namespace's instance of the terminal filesystem can make openpty's name
 * lead to another terminal).  Empty when neither is proved.
 * @unproved: when not NULL and nothing is proved, receives openpty's own
 * name (empty when it gave none), for a caller that lets the child prove it.
 * Return: 0, or -1 with both ends WPE_CHILD_NO_FD and an empty name.
 */
static int wpe_child_pty_pair(int *master, int *slave, char *name, size_t n,
                              char *unproved, size_t unproved_n)
{
 char path[WPE_CHILD_TTY_PATH_SIZE];
 char by_fd[WPE_CHILD_TTY_PATH_SIZE];

 path[0] = '\0';
 name[0] = '\0';
 if (unproved)
  unproved[0] = '\0';
 *master = *slave = WPE_CHILD_NO_FD;
 if (wpe_child_openpty(master, slave, path) != 0)
 {
  *master = *slave = WPE_CHILD_NO_FD;
  return(-1);
 }
 if (wpe_child_tty_name_is(path, *slave))
  snprintf(name, n, "%s", path);
 else if (ttyname_r(*slave, by_fd, sizeof by_fd) == 0 &&
          wpe_child_tty_name_is(by_fd, *slave))
  snprintf(name, n, "%s", by_fd);
 else if (unproved)
  snprintf(unproved, unproved_n, "%s", path);
 return(0);
}

/**
 * wpe_child_spec_wants_tty - Is this child to have a controlling terminal?
 * IO_PTY, or IO_TTY_PATH with a tty_fd (tty_path alone is the editor's own
 * terminal, written and read, never taken).
 */
static int wpe_child_spec_wants_tty(const WpeChildSpec *spec)
{
 if (spec->io == WPE_CHILD_IO_PTY)
  return(1);
 return(spec->io == WPE_CHILD_IO_TTY_PATH && spec->tty_fd != WPE_CHILD_NO_FD);
}

/**
 * wpe_child_tty_refused - A child that is to have a terminal and cannot: the
 * reason is kept in errno for wpe_child_tty_start_refused, which says it on
 * the status row once SIGCHLD is given back.
 * @err: why.
 * Return: -1, errno @err.
 */
static int wpe_child_tty_refused(int err)
{
 errno = err;
 return(-1);
}

/**
 * wpe_child_pty_raw - Make the editor's end of a pty raw: the terminal then
 * does no output processing, so what the program prints reaches the editor
 * as it wrote it, with no carriage return added to each line end.
 */
static void wpe_child_pty_raw(int master)
{
 struct termios tio;

 if (tcgetattr(master, &tio) == 0)
 {
  cfmakeraw(&tio);
  tcsetattr(master, TCSANOW, &tio);
 }
}

/**
 * wpe_child_tty_prepare_pty - In the parent: the pty of an IO_PTY child,
 * with the slave's name kept for the child to open.  The name is proved when
 * it can be; one that cannot be proved here is still handed over, since the
 * child proves it by stat before it opens it and takes the carrier when it
 * fails.  Refused (ENODEV) only when the system gave no name at all.
 * Return: 0, or -1 with nothing open, said on the status row.
 */
static int wpe_child_tty_prepare_pty(const WpeChildSpec *spec, WpeChildPty *t)
{
 char unproved[WPE_CHILD_TTY_PATH_SIZE];

 if (wpe_child_pty_pair(&t->master, &t->slave, t->slave_name,
                        sizeof t->slave_name, unproved, sizeof unproved) != 0)
  return(wpe_child_tty_refused(errno));
 if (t->slave_name[0] == '\0' && unproved[0] == '\0')
 {
  wpe_child_pty_close(t);
  return(wpe_child_tty_refused(ENODEV));
 }
 if (t->slave_name[0] == '\0')   /* the child proves it before it opens it */
  snprintf(t->slave_name, sizeof t->slave_name, "%s", unproved);
 if (spec->pty_raw)
  wpe_child_pty_raw(t->master);
 return(0);
}

/**
 * wpe_child_tty_prepare_fd - In the parent: the terminal a caller handed
 * over in tty_fd.  Its name is read for the child to open; a name that
 * cannot be read (another instance of the terminal filesystem) leaves the
 * name empty and the child takes the descriptor itself.  The descriptor
 * stays the caller's: t->slave is not set.
 * Return: 0, or -1 for a descriptor that is closed (EBADF) or no terminal
 * (ENOTTY), said on the status row.
 */
static int wpe_child_tty_prepare_fd(const WpeChildSpec *spec, WpeChildPty *t)
{
 if (fcntl(spec->tty_fd, F_GETFD) < 0)
  return(wpe_child_tty_refused(EBADF));
 if (!isatty(spec->tty_fd))
  return(wpe_child_tty_refused(ENOTTY));
 if (ttyname_r(spec->tty_fd, t->slave_name, sizeof t->slave_name) != 0)
  t->slave_name[0] = '\0';
 return(0);
}

/**
 * wpe_child_tty_prepare - In the parent, before the fork: everything the
 * terminal step needs, or a refusal the status row explains.
 * @spec: the child; @t: receives the pty, nothing open when none is wanted.
 *
 * A child that is to have a terminal but not a session of its own cannot
 * take it (EINVAL).  An IO_PTY child gets a pty with its slave's name kept
 * (pty_raw as ever); a tty_fd child, its descriptor's name.  Said once, as
 * "cannot give <what> a terminal: <reason>", before any process exists.
 * Return: 0, or -1 with nothing open and errno set.
 */
static int wpe_child_tty_prepare(const WpeChildSpec *spec, WpeChildPty *t)
{
 t->master = t->slave = WPE_CHILD_NO_FD;
 t->slave_name[0] = '\0';
 t->led = 0;
 if (!wpe_child_spec_wants_tty(spec))
  return(0);
 if (spec->group != WPE_CHILD_OWN_SESSION)
  return(wpe_child_tty_refused(EINVAL));
 if (spec->io == WPE_CHILD_IO_PTY)
  return(wpe_child_tty_prepare_pty(spec, t));
 return(wpe_child_tty_prepare_fd(spec, t));
}

/**
 * wpe_child_pty_make - A pty for a program a child of the editor will start
 * (a line debugger's program), or that the editor starts later itself (jdb's).
 * @master: receives the editor's end, non-blocking; @slave: the program's
 * side; @name, @n: receives the slave's name, which the debugger is told.
 *
 * Both ends are closed on exec, so no other child the editor starts holds
 * the program's terminal by mistake: the child that is to have the slave
 * gets it through its spec (side_pty_slave, or tty_fd), and the program's
 * end then shows on the master as a hangup.
 * Return: 0, or -1 with both set to WPE_CHILD_NO_FD.
 */
int wpe_child_pty_make(int *master, int *slave, char *name, size_t n)
{
 if (wpe_child_pty_pair(master, slave, name, n, NULL, 0) != 0)
  return(-1);
 wpe_child_fd_private(*master);
 fcntl(*slave, F_SETFD, FD_CLOEXEC);
 return(0);
}

/**
 * wpe_child_pipes_open - The pipes the spec asks for.
 * @spec: the child; @p: receives them, -1 where none is wanted.
 *
 * A child on a pty or a terminal has it for 0, 1 and 2, and no pipe; the
 * graphical editors' debugger script keeps the editor's own.
 * Return: 0, or -1 (and nothing open) when a pipe could not be made.
 */
static int wpe_child_pipes_open(const WpeChildSpec *spec, int (*p)[2])
{
 int i;

 for (i = 0; i < WPE_CHILD_P_N; i++)
  p[i][0] = p[i][1] = WPE_CHILD_NO_FD;
 if (!wpe_child_io_has_pipes(spec->io))
  return(0);
 if (!spec->stdout_to_null && !spec->stdout_path &&
     pipe(p[WPE_CHILD_P_OUT]) < 0)
  return(-1);
 if (!spec->stdin_null && pipe(p[WPE_CHILD_P_IN]) < 0)
 {
  wpe_child_pipes_close(p, WPE_CHILD_P_N);
  return(-1);
 }
 if (wpe_child_spec_wants_err_pipe(spec) && pipe(p[WPE_CHILD_P_ERR]) < 0)
 {
  wpe_child_pipes_close(p, WPE_CHILD_P_N);
  return(-1);
 }
 return(0);
}

/* ---- the bytes the parent prepares, the child only carries ---------------- */

/* Between fork and exec the editor's child may call only what takes no lock
   and allocates nothing: the graphical editor runs a library thread (Pango's
   font loader), and a lock that thread holds at the fork stays held in the
   child, for a thread that does not exist there.  So the child formats
   nothing and looks nothing up.  Every sentence it says and every line it
   writes is made here, in the parent, before the fork; the child copies the
   bytes and writes them once. */
#define WPE_CHILD_HEAD_SIZE      (WPE_PATH_SIZE + 128) /* a head: a whole path
                                                         and the longest fixed text */
#define WPE_CHILD_REASON_SIZE    96      /* a reason: strerror's text, cut to fit */
#define WPE_CHILD_DIGITS_MAX     12      /* the digits of an int */
#define WPE_CHILD_SENTENCE_MAX \
 (WPE_CHILD_HEAD_SIZE + WPE_CHILD_REASON_SIZE + sizeof(WPE_CHILD_SAID_END))

/* The errnos a child's sentence names with the system's own words; any other
   reads "error <number>". */
static const int wpe_child_said_errnos[] = {
 EPERM, ENOENT, ENOTDIR, EACCES, ENOEXEC, E2BIG, ENOMEM, ETXTBSY, ELOOP,
 ENAMETOOLONG, EIO, ENOTTY, ENXIO, EBADF, EINVAL, EISDIR
};
#define WPE_CHILD_REASONS ((int)(sizeof wpe_child_said_errnos / sizeof wpe_child_said_errnos[0]))

typedef struct {
 size_t len;
 char text[WPE_CHILD_HEAD_SIZE];
} WpeChildHead;

typedef struct {
 int err;
 size_t len;
 char text[WPE_CHILD_REASON_SIZE];
} WpeChildReason;

/* How much of a script is read to find its interpreter's name. */
#define WPE_CHILD_SHEBANG_MAX 256

/**
 * wpe_child_bad_interpreter - Is @prog a script whose interpreter is not there?
 * @prog: a path; @interp, @n: receive the interpreter's path.
 *
 * exec reports ENOENT both for a program that is missing and for a script
 * whose "#!" line names a program that is missing; only the second has a file
 * to look at.  A shell tells them apart (bash: "bad interpreter", 126).
 * Return: 1 when @prog starts with "#!" and the interpreter named is absent.
 */
int wpe_child_bad_interpreter(const char *prog, char *interp, size_t n)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT("program", WPE_CHILD_SHEBANG_MAX);
 WpeReadOutcome outcome;
 char *head;
 size_t got = 0, from = 2, to = 0;

 if (!prog || !strchr(prog, '/') || n < 2)
  return(0);
 /* The look is the files owner's: a regular file only, opened without
    waiting, so a fifo or a device of that name never blocks the editor. */
 head = wpe_read_text(prog, &ask, &got, &outcome);
 if (!head)
  return(0);
 if (got < 3 || head[0] != '#' || head[1] != '!')
 {
  free(head);
  return(0);
 }
 while (from < got && (head[from] == ' ' || head[from] == '\t'))
  from++;
 while (from < got && head[from] != ' ' && head[from] != '\t' && head[from] != '\n' &&
        to < n - 1)
  interp[to++] = head[from++];
 interp[to] = '\0';
 free(head);
 return(to > 0 && access(interp, F_OK) != 0);
}

/**
 * wpe_child_exec_code - The exit of a child whose program could not be
 * started, as a shell tells it: 127 for a program that is not there (no file,
 * or a folder in its path that is none), 126 for one that is there and cannot
 * be run (not executable, a bad format, ...).
 * @err: the errno of the failed exec.
 *
 * The user sees the number where a command's exit is shown (the sandbox's
 * command line, the assistant's run_command result), so a program with the
 * wrong permissions is not told as one that is missing.
 */
static int wpe_child_exec_code(int err)
{
 if (err == ENOENT || err == ENOTDIR)
  return(WPE_CHILD_SAID_FAILED);
 return(WPE_CHILD_SAID_NOT_RUN);
}

/**
 * wpe_child_exec_exit - The exit of a start that could not exec @prog, the
 * one rule for the child that has no sandbox and the face that has one.
 * @prog: the program; @err: the errno of the failed exec.
 * Return: 126 for a script whose interpreter is missing, else as
 * wpe_child_exec_code.
 */
int wpe_child_exec_exit(const char *prog, int err)
{
 char interp[WPE_PATH_SIZE];

 if (err == ENOENT && wpe_child_bad_interpreter(prog, interp, sizeof interp))
  return(WPE_CHILD_SAID_NOT_RUN);
 return(wpe_child_exec_code(err));
}

/* Everything a child can say about itself, in the words the user reads: the
   four heads and the reason of each errno above. */
typedef struct {
 WpeChildHead dir;               /* "cannot enter <folder>: " */
 WpeChildHead run;               /* "cannot run <program>: " */
 WpeChildHead tty_failed;        /* "cannot give <what> a terminal: " */
 WpeChildHead tty_without;       /* "<what> runs without a controlling terminal: " */
 WpeChildHead bad_run;           /* "cannot run <program>: bad interpreter <path>: " */
 int has_bad_run;                /* the program is a script whose interpreter is absent */
 WpeChildReason reason[WPE_CHILD_REASONS];
} WpeChildSaid;

/* What the child is handed, made before the fork and freed in the parent right
   after it: the child has its own copy of it. */
typedef struct {
 char *echo;                     /* the command line and "\n", or NULL */
 size_t echo_len;
 char *failed;                   /* "<exec_failed> <command line>\n", or NULL */
 size_t failed_len;
 char **candidates;              /* NULL-ended: "<entry>/<name>" for each PATH entry
                                    that can name a file, in order, for a bare
                                    program name; NULL for any other start */
 WpeChildSaid *said;             /* NULL for a child that says nothing */
 int fail_code;                  /* the exit of a command that cannot run */
 int report_wr;                  /* the child's end of the report pipe */
 char tag[WPE_CHILD_TAG_MAX];    /* the word that names what this command starts, or "" */
 char **envp;                    /* the environment with that word first, or NULL */
} WpeChildWords;

/**
 * wpe_child_line_make - In the parent: the command line as the user reads it,
 * after @prefix when there is one: each word and a space, then a line end.
 * @prefix: what comes first, or NULL or empty; @argv: the words;
 * @len: receives the byte count.
 * Return: the bytes (malloc'd, not a string), or NULL when out of memory.
 */
static char *wpe_child_line_make(const char *prefix, char *const *argv,
                                 size_t *len)
{
 size_t n = 1, plen = 0, wlen;
 char *line, *at;
 int i;

 if (prefix && prefix[0])
  plen = strlen(prefix);
 if (plen)
  n += plen + 1;
 for (i = 0; argv[i]; i++)
  n += strlen(argv[i]) + 1;
 line = malloc(n);
 if (!line)
  return(NULL);
 at = line;
 if (plen)
 {
  memcpy(at, prefix, plen);
  at += plen;
  *at++ = ' ';
 }
 for (i = 0; argv[i]; i++)
 {
  wlen = strlen(argv[i]);
  memcpy(at, argv[i], wlen);
  at += wlen;
  *at++ = ' ';
 }
 *at++ = '\n';
 *len = (size_t)(at - line);
 return(line);
}

/**
 * wpe_child_head_make - In the parent: one head of a sentence, the fixed
 * words around the subject.
 * @h: receives it; @pre, @post: the fixed text before and after the subject
 * (@post ends in ": ", where the reason follows); @subject: what it is about,
 * or NULL for "a program".
 *
 * A subject too long for the head is cut, never the fixed text: the reader
 * always sees where the reason begins.  The subject is cut at a character,
 * never inside one.
 */
static void wpe_child_head_make(WpeChildHead *h, const char *pre,
                                const char *post, const char *subject)
{
 size_t pre_len = strlen(pre), post_len = strlen(post), room, n;
 char shown[sizeof h->text];

 if (!subject)
  subject = WPE_CHILD_UNNAMED;
 (void)wpe_shown_copy(shown, sizeof shown, subject);   /* somebody else's name: no control byte */
 subject = shown;
 room = sizeof h->text - 1 - pre_len - post_len;
 n = strlen(subject);
 if (n > room)
  n = e_utf8_cluster_floor((const unsigned char *)subject, (int)n, (int)room);
 memcpy(h->text, pre, pre_len);
 memcpy(h->text + pre_len, subject, n);
 memcpy(h->text + pre_len + n, post, post_len);
 h->len = pre_len + n + post_len;
}

/** wpe_child_reason_make - In the parent: the system's words for @err. */
static void wpe_child_reason_make(WpeChildReason *r, int err)
{
 (void)WPE_FMT_SHOWN(r->text, "%s", strerror(err));
 r->err = err;
 r->len = strlen(r->text);
}

/* The longest interpreter path a sentence names. */
#define WPE_CHILD_INTERP_SHOWN 60

/**
 * wpe_child_bad_run_make - In the parent: the sentence for a script whose
 * interpreter is missing, when @prog is one, as bash says it.
 * @s: the sentences; @prog: the program.
 */
static void wpe_child_bad_run_make(WpeChildSaid *s, const char *prog)
{
 char interp[WPE_PATH_SIZE], safe[WPE_PATH_SIZE], post[WPE_CHILD_INTERP_SHOWN + 32];

 s->has_bad_run = wpe_child_bad_interpreter(prog, interp, sizeof interp);
 if (!s->has_bad_run)
  return;
 (void)wpe_shown_copy(safe, sizeof safe, interp);   /* the script's first line: not ours */
 (void)WPE_FMT_SHOWN(post, ": bad interpreter %.*s: ", WPE_CHILD_INTERP_SHOWN, safe);
 wpe_child_head_make(&s->bad_run, WPE_CHILD_RUN_FAILED_PRE, post, prog);
}

/**
 * wpe_child_said_make - In the parent: the sentences a child may say, for a
 * program that is to have a terminal or whose failures are named to the user
 * (a debugger's Java VM, the Run menu's program).
 * @spec: the child.
 * Return: the table (malloc'd), or NULL when out of memory.
 */
static WpeChildSaid *wpe_child_said_make(const WpeChildSpec *spec)
{
 WpeChildSaid *s = malloc(sizeof *s);
 const char *folder = spec->said_cwd ? spec->said_cwd : spec->cwd;
 int i;

 if (!s)
  return(NULL);
 wpe_child_head_make(&s->dir, WPE_CHILD_DIR_FAILED_PRE,
                     WPE_CHILD_DIR_FAILED_POST, folder ? folder : "");
 wpe_child_head_make(&s->run, WPE_CHILD_RUN_FAILED_PRE,
                     WPE_CHILD_RUN_FAILED_POST, spec->argv[0]);
 wpe_child_head_make(&s->tty_failed, WPE_CHILD_TTY_FAILED_PRE,
                     WPE_CHILD_TTY_FAILED_POST, spec->what);
 wpe_child_head_make(&s->tty_without, WPE_CHILD_TTY_WITHOUT_PRE,
                     WPE_CHILD_TTY_WITHOUT_POST, spec->what);
 wpe_child_bad_run_make(s, spec->argv[0]);
 for (i = 0; i < WPE_CHILD_REASONS; i++)
  wpe_child_reason_make(&s->reason[i], wpe_child_said_errnos[i]);
 return(s);
}

/**
 * wpe_child_candidates_free - In the parent: let go of the list of paths a
 * bare program name may be.
 * @list: the NULL-ended list, or NULL.
 */
static void wpe_child_candidates_free(char **list)
{
 size_t i;

 if (!list)
  return;
 for (i = 0; list[i]; i++)
  free(list[i]);
 free(list);
}

/**
 * wpe_child_words_free - In the parent: let go of what the child was handed.
 * @w: the words, empty afterwards.
 */
static void wpe_child_words_free(WpeChildWords *w)
{
 free(w->echo);
 free(w->failed);
 free(w->said);
 free(w->envp);                  /* the list only: its words are the tag and the plan's */
 w->envp = NULL;
 wpe_child_candidates_free(w->candidates);
 w->echo = w->failed = NULL;
 w->said = NULL;
 w->candidates = NULL;
}

/**
 * wpe_child_candidate_make - In the parent: "<entry>/<name>" for one PATH
 * entry ("./<name>" for an empty one).
 * @entry/@len: the entry, not terminated; @name: the program.
 * Return: the malloc'd path, or NULL when the entry is too long to join with
 * the name (@skipped set to 1) or out of memory (@skipped 0).
 */
static char *wpe_child_candidate_make(const char *entry, size_t len, const char *name,
                                      int *skipped)
{
 char joined[WPE_PATH_SIZE], dir[WPE_PATH_SIZE];

 *skipped = 1;
 if (len >= sizeof dir)
  return(NULL);
 memcpy(dir, entry, len);
 dir[len] = '\0';
 if (wpe_path_join(joined, sizeof joined, len ? dir : ".", name))
  return(NULL);
 *skipped = 0;
 return(strdup(joined));
}

/**
 * wpe_child_candidates_make - In the parent: the paths the exec's own search
 * would try for a bare program name, in order.
 * @path: the PATH; @name: the program; @out: receives the NULL-ended list.
 * Return: 0, or -1 with errno ENOMEM and nothing held.
 */
static int wpe_child_candidates_make(const char *path, const char *name, char ***out)
{
 size_t room = 2, n = 0, len;
 const char *entry, *end;
 char **list, *one;
 int skipped;

 for (entry = path; *entry; entry++)
  if (*entry == ':')
   room++;
 list = calloc(room, sizeof *list);
 if (!list)
  return(-1);
 for (entry = path; ; entry = end + 1)
 {
  end = strchr(entry, ':');
  len = end ? (size_t)(end - entry) : strlen(entry);
  one = wpe_child_candidate_make(entry, len, name, &skipped);
  if (!one && !skipped)
  {
   wpe_child_candidates_free(list);
   errno = ENOMEM;
   return(-1);
  }
  if (one)
   list[n++] = one;
  if (!end)
   break;
 }
 if (n == 0)
 {
  wpe_child_candidates_free(list);        /* no entry can hold it: the exec says so */
  list = NULL;
 }
 *out = list;
 return(0);
}

/**
 * wpe_child_program_find - In the parent, before the fork: list the paths a
 * bare program name may be.
 * @spec: the child; @w: receives the list in @w->candidates.
 *
 * What the user gets: a program started by name runs even when PATH holds an
 * entry the system cannot hold (the exec's own search gives up at the first
 * such entry); that entry is left out here.  Nothing is looked at: the child
 * tries each path in turn, as the exec's search does, so a folder or a file
 * that cannot run, and a relative entry, behave as they always did.  A name
 * with a folder in it, a contained start (which resolves its own) and a start
 * with no PATH are left as they are.
 * Return: 0, or -1 with errno ENOMEM.
 */
static int wpe_child_program_find(const WpeChildSpec *spec, WpeChildWords *w)
{
 const char *path = getenv("PATH");

 w->candidates = NULL;
 if (spec->contain || !spec->argv || !spec->argv[0] || !spec->argv[0][0])
  return(0);
 if (strchr(spec->argv[0], '/') || !path)
  return(0);
 return(wpe_child_candidates_make(path, spec->argv[0], &w->candidates));
}

/**
 * wpe_child_spec_says - Does the child say anything about itself?  A terminal
 * it may be refused, a folder or program it may not reach and a spec that
 * names its failures (say_failed): the sentences are prepared for those only.
 */
static int wpe_child_spec_says(const WpeChildSpec *spec)
{
 return(wpe_child_spec_wants_tty(spec) || spec->say_failed);
}

static int wpe_child_spec_leads_group(const WpeChildSpec *spec);

/**
 * wpe_child_tag_make - In the parent, before the fork: give a command whose
 * end is to reach everything it starts a word of its own, first in a copy of
 * the environment it gets.  An older word of the kind is left out.
 * @spec: the child; @w: receives the word and the list.
 *
 * Only where no namespace ends everything with the command, and where a
 * program's environment can be read.  With no start of this editor known there
 * is no word that is surely this command's, so there is none.
 * Return: 0, or -1 when out of memory.
 */
static int wpe_child_tag_make(const WpeChildSpec *spec, WpeChildWords *w)
{
 static unsigned long serial;
 const WpeChildContain *k = spec->contain;
 size_t i, n = 0, at = 1;

 if (!k || !k->envp || k->own_pids || spec->reach != WPE_CHILD_REACH_TREE ||
     !wpe_child_spec_leads_group(spec))
  return(0);
 if (wpe_procid_own_word(w->tag, sizeof w->tag, WPE_CHILD_TAG_NAME, ++serial) != 0)
  return(0);
 while (k->envp[n])
  n++;
 w->envp = malloc((n + 2) * sizeof *w->envp);
 if (!w->envp)
  return(-1);
 w->envp[0] = w->tag;
 for (i = 0; i < n; i++)
  if (strncmp(k->envp[i], WPE_CHILD_TAG_NAME, strlen(WPE_CHILD_TAG_NAME)) != 0)
   w->envp[at++] = k->envp[i];
 w->envp[at] = NULL;
 return(0);
}

/**
 * wpe_child_words_make - In the parent, before the fork: the command line the
 * build shows first, the line of a command that cannot run, and the sentences.
 * @spec: the child; @w: receives them.
 * Return: 0, or -1 (ENOMEM, nothing held) when out of memory.
 */
static int wpe_child_words_make(const WpeChildSpec *spec, WpeChildWords *w)
{
 memset(w, 0, sizeof *w);
 w->report_wr = WPE_CHILD_NO_FD;
 w->fail_code = spec->say_failed ? WPE_CHILD_SAID_FAILED : WPE_CHILD_EXEC_FAILED;
 if (spec->echo_argv)
  w->echo = wpe_child_line_make("", spec->argv, &w->echo_len);
 if (spec->exec_failed)
  w->failed = wpe_child_line_make(spec->exec_failed, spec->argv, &w->failed_len);
 if (wpe_child_spec_says(spec))
  w->said = wpe_child_said_make(spec);
 if (wpe_child_program_find(spec, w) < 0 || wpe_child_tag_make(spec, w) < 0)
 {
  wpe_child_words_free(w);
  errno = ENOMEM;
  return(-1);
 }
 if ((spec->echo_argv && !w->echo) || (spec->exec_failed && !w->failed) ||
     (wpe_child_spec_says(spec) && !w->said))
 {
  wpe_child_words_free(w);
  errno = ENOMEM;
  return(-1);
 }
 return(0);
}

/**
 * wpe_child_write_all - In the child: write @len bytes to @fd, resuming after
 * a signal and a partial write, and giving up on anything else (a full
 * non-blocking pipe, a closed stream): what cannot be said is not waited for.
 */
static void wpe_child_write_all(int fd, const char *buf, size_t len)
{
 ssize_t n;

 while (len > 0)
 {
  n = write(fd, buf, len);
  if (n < 0 && errno == EINTR)
   continue;
  if (n <= 0)
   return;
  buf += n;
  len -= (size_t)n;
 }
}

/**
 * wpe_child_digits - In the child: the decimal digits of @value, by stores.
 * @out: room for WPE_CHILD_DIGITS_MAX bytes; no terminator.
 * Return: how many.
 */
static size_t wpe_child_digits(int value, char *out)
{
 char rev[WPE_CHILD_DIGITS_MAX];
 unsigned int v = value < 0 ? 0u : (unsigned int)value;
 size_t n = 0, i;

 do
 {
  rev[n++] = (char)('0' + v % 10u);
  v /= 10u;
 } while (v);
 for (i = 0; i < n; i++)
  out[i] = rev[n - 1 - i];
 return(n);
}

/**
 * wpe_child_reason_copy - In the child: the words for @err, from the table
 * the parent prepared, or "error <number>" for any other errno.
 * @out: room for WPE_CHILD_REASON_SIZE bytes.
 * Return: how many bytes.
 */
static size_t wpe_child_reason_copy(char *out, const WpeChildSaid *s, int err)
{
 size_t n = sizeof(WPE_CHILD_REASON_FALLBACK) - 1;
 int i;

 for (i = 0; i < WPE_CHILD_REASONS; i++)
 {
  if (s->reason[i].err != err)
   continue;
  memcpy(out, s->reason[i].text, s->reason[i].len);
  return(s->reason[i].len);
 }
 memcpy(out, WPE_CHILD_REASON_FALLBACK, n);
 return(n + wpe_child_digits(err, out + n));
}

/**
 * wpe_child_utter - In the child: say what could not be done, and why, on
 * its fd 2, where the user reads the program's own output (Messages, for a
 * debugger's program).  One write of bytes the parent prepared.
 * @w: the words; @head: the sentence's head; @err: why.
 */
static void wpe_child_utter(const WpeChildWords *w, const WpeChildHead *head,
                            int err)
{
 char buf[WPE_CHILD_SENTENCE_MAX];
 size_t n;

 if (!w->said || !head)
  return;
 n = head->len;
 memcpy(buf, head->text, n);
 n += wpe_child_reason_copy(buf + n, w->said, err);
 memcpy(buf + n, WPE_CHILD_SAID_END, sizeof(WPE_CHILD_SAID_END) - 1);
 n += sizeof(WPE_CHILD_SAID_END) - 1;
 wpe_child_write_all(STDERR_FILENO, buf, n);
}

/**
 * wpe_child_report_send - In the child: tell the editor where the start
 * stopped and why, as one record on the report pipe.
 * @w: the words (the pipe's end); @stage: WPE_CHILD_STAGE_*; @err: errno.
 *
 * Nothing waits: a record is two integers, far below the pipe's capacity,
 * and the editor reads it only when the child has ended.  The editor may
 * have let go of its end already (the child was forgotten, so its read end
 * was closed with nobody else holding it): the write then fails with EPIPE,
 * which only means nobody listens, so SIGPIPE is ignored around this one
 * write: the child must not die of it before it has said why it cannot run.
 * The one place a record is written.
 */
static void wpe_child_report_send(const WpeChildWords *w, int stage, int err)
{
 WpeChildReport rec;
 struct sigaction ignore, before;

 rec.stage = stage;
 rec.err = err;
 if (w->report_wr == WPE_CHILD_NO_FD)
  return;
 ignore.sa_handler = SIG_IGN;
 sigemptyset(&ignore.sa_mask);
 ignore.sa_flags = 0;
 sigaction(SIGPIPE, &ignore, &before);
 if (write(w->report_wr, &rec, sizeof rec) < 0)
 {
  /* nobody listens: nothing more to do */
 }
 sigaction(SIGPIPE, &before, NULL);
}

/**
 * wpe_child_stop - In the child: a step failed, with nothing to say about
 * it.  The editor is told, and the child ends as a command that cannot run.
 * @w: the words; @stage: WPE_CHILD_STAGE_*.
 */
static WPE_CHILD_NORETURN void wpe_child_stop(const WpeChildWords *w, int stage)
{
 wpe_child_report_send(w, stage, errno);
 _exit(WPE_CHILD_EXEC_FAILED);
}

/**
 * wpe_child_stop_saying - In the child: a step failed.  The editor is told;
 * a spec that names its failures (say_failed) has the sentence written where
 * the user reads the program's output and ends as a shell ends a command it
 * cannot run (@said_code), any other spec ends silently (1).
 * @spec: the child; @w: the words; @stage: WPE_CHILD_STAGE_*; @head: the
 * sentence's head; @said_code: the exit of a spec that says why.
 */
static WPE_CHILD_NORETURN void wpe_child_stop_saying(const WpeChildSpec *spec,
                                                     const WpeChildWords *w,
                                                     int stage,
                                                     const WpeChildHead *head,
                                                     int said_code)
{
 int err = errno;

 wpe_child_report_send(w, stage, err);
 if (!spec->say_failed)
  _exit(WPE_CHILD_EXEC_FAILED);
 wpe_child_utter(w, head, err);
 _exit(said_code);
}


/** wpe_child_dup_null - In the child: /dev/null on @fd, opened @flags; 0, or
 * -1 when @fd does not have it. */
static int wpe_child_dup_null(int fd, int flags)
{
 int nul = open("/dev/null", flags);
 int put;

 if (nul < 0)
  return -1;
 put = dup2(nul, fd);
 if (nul > STDERR_FILENO)
  close(nul);
 return put < 0 ? -1 : 0;
}

/** The mode of a file a child writes its output into: the user's alone. */
#define WPE_CHILD_OUT_FILE_MODE 0600

/**
 * wpe_child_stdout_to_file - In the child: @path, created or emptied, on
 * stdout.
 *
 * A file the child cannot open ends it as a program that cannot run, so
 * the editor never reads an empty result as a good one.
 */
static void wpe_child_stdout_to_file(const char *path, const WpeChildWords *w)
{
 int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, WPE_CHILD_OUT_FILE_MODE);

 if (fd < 0)
  wpe_child_stop(w, WPE_CHILD_STAGE_OUT_FILE);
 dup2(fd, STDOUT_FILENO);
 if (fd > STDERR_FILENO)
  close(fd);
}

/**
 * wpe_child_io_pipes - In the child: the pipes on 0, 1 and 2 as @spec says.
 * @spec: the child; @p: the pipes; @w: the words.
 */
static void wpe_child_io_pipes(const WpeChildSpec *spec, int (*p)[2],
                               const WpeChildWords *w)
{
 if (spec->stdin_null)
  wpe_child_dup_null(WPE_CHILD_FD_IN, O_RDONLY);
 else
  dup2(p[WPE_CHILD_P_IN][WPE_CHILD_PIPE_RD], WPE_CHILD_FD_IN);
 if (spec->stdout_to_null)
  wpe_child_dup_null(STDOUT_FILENO, O_WRONLY);
 else if (spec->stdout_path)
  wpe_child_stdout_to_file(spec->stdout_path, w);
 else
  dup2(p[WPE_CHILD_P_OUT][WPE_CHILD_PIPE_WR], STDOUT_FILENO);
 if (wpe_child_spec_parts_stderr(spec))
  dup2(p[WPE_CHILD_P_ERR][WPE_CHILD_PIPE_WR], STDERR_FILENO);
 else if (spec->stderr_to_stdout)
  dup2(STDOUT_FILENO, STDERR_FILENO);
 else if (spec->stderr_to_null)
  wpe_child_dup_null(STDERR_FILENO, O_WRONLY);
 else if (!spec->stderr_inherit)
  dup2(p[WPE_CHILD_P_ERR][WPE_CHILD_PIPE_WR], STDERR_FILENO);
 if (spec->stderr_nonblocking || wpe_child_spec_parts_stderr(spec))
  fcntl(STDERR_FILENO, F_SETFL,
        fcntl(STDERR_FILENO, F_GETFL, 0) | O_NONBLOCK);
}

/**
 * wpe_child_tty_refuse - In the child: a terminal the system would not give
 * it, said on fd 2 (the terminal by then), where the user reads it in
 * Messages.  The child ends as a command that cannot run (127), unless the
 * spec asks for it to run without (tty_or_without): then it returns.
 * @spec: the child; @w: the words; @err: why.
 *
 * Always said, whatever say_failed: nothing else of the editor reads this
 * terminal, and a program that silently has none is the worse failure.  The
 * editor is told too, which stage it was.
 */
static void wpe_child_tty_refuse(const WpeChildSpec *spec,
                                 const WpeChildWords *w, int err)
{
 if (spec->tty_or_without)
 {
  wpe_child_report_send(w, WPE_CHILD_STAGE_TTY_WITHOUT, err);
  if (w->said)
   wpe_child_utter(w, &w->said->tty_without, err);
  return;
 }
 wpe_child_report_send(w, WPE_CHILD_STAGE_TTY_REFUSED, err);
 if (w->said)
  wpe_child_utter(w, &w->said->tty_failed, err);
 _exit(WPE_CHILD_SAID_FAILED);
}

/**
 * wpe_child_tty_carrier - In the child: the descriptor the terminal can be
 * had from without its name: the pair's slave, or the caller's tty_fd.
 */
static int wpe_child_tty_carrier(const WpeChildSpec *spec, const WpeChildPty *t)
{
 if (spec->io == WPE_CHILD_IO_PTY)
  return(t->slave);
 return(spec->tty_fd);
}

/**
 * wpe_child_tty_open_named - In the child, a session leader by now: open
 * the terminal by its name, so that the system that gives a leader its
 * terminal on an open does.
 * @slave_name: the path; @carrier: the descriptor the parent made it with.
 * Return: the descriptor, or -1 when the name is unknown, names another
 * terminal than the carrier (a mount namespace's) or cannot be opened.
 * The name is proved by stat BEFORE the open, since the open itself gives a
 * leader the terminal it names: a wrong one cannot be given back.
 */
static int wpe_child_tty_open_named(const char *slave_name, int carrier)
{
 if (!wpe_child_tty_name_is(slave_name, carrier))
  return(-1);
 return(open(slave_name, O_RDWR));   /* no O_NOCTTY, as login does */
}

/**
 * wpe_child_tty_take - In the child, a session leader by now: the terminal
 * named in @t becomes its controlling terminal and its 0, 1 and 2.
 * @spec: the child; @t: the pty (the name; the slave of an IO_PTY child);
 * @w: the words.
 *
 * The OpenSSH order with the dup2 before the ioctl, so that a refusal is
 * said on the terminal: the name is opened (System V, Linux and Darwin give
 * a leader its terminal on this open; the BSDs only by the ioctl below),
 * the carrier is used when the name cannot be, TIOCSCTTY is issued (a
 * confirmation where the open already acquired), and tcgetpgrp proves the
 * terminal is the child's own.  The child that cannot is refused
 * (wpe_child_tty_refuse).
 */
static void wpe_child_tty_take(const WpeChildSpec *spec, WpeChildPty *t,
                               const WpeChildWords *w)
{
 int carrier = wpe_child_tty_carrier(spec, t);
 int fd = wpe_child_tty_open_named(t->slave_name, carrier);

 if (fd < 0)
  fd = carrier;
 dup2(fd, WPE_CHILD_FD_IN);
 dup2(fd, STDOUT_FILENO);
 dup2(fd, STDERR_FILENO);
 if (fd > STDERR_FILENO)
  close(fd);
 if (carrier != fd && carrier > STDERR_FILENO)
  close(carrier);
 t->slave = WPE_CHILD_NO_FD;
#ifdef TIOCSCTTY               /* AIX has none: the open above gave it */
 if (!t->led && ioctl(WPE_CHILD_FD_IN, TIOCSCTTY, 0) != 0)
  wpe_child_tty_refuse(spec, w, errno);
 else
#endif
 if (tcgetpgrp(WPE_CHILD_FD_IN) != getpgrp())
  wpe_child_tty_refuse(spec, w, ENOTTY);
}

/**
 * wpe_child_io_tty_path - In the child: the terminal the spec names by its
 * path (the editor's own) on 0, 1 and 2, only written and read, never taken
 * as the controlling one.
 * @spec: the child; @w: the words.
 */
static void wpe_child_io_tty_path(const WpeChildSpec *spec,
                                  const WpeChildWords *w)
{
 int fd;

 fd = open(spec->tty_path, O_RDWR | O_NOCTTY);
 if (fd < 0)
 {
  /* Said on the editor's own fd 2, where the child still is: no dup2 has run. */
  wpe_child_stop_saying(spec, w, WPE_CHILD_STAGE_TTY_OPEN,
                        w->said ? &w->said->tty_failed : NULL,
                        WPE_CHILD_SAID_FAILED);
 }
 dup2(fd, WPE_CHILD_FD_IN);
 dup2(fd, STDOUT_FILENO);
 dup2(fd, STDERR_FILENO);
 if (fd > STDERR_FILENO)
  close(fd);
}

/**
 * wpe_child_side_pty - In the child: keep the program's side of the pty
 * beside its pipes open across exec, for the program it starts and names
 * it to.  The master is never the child's: it is closed on exec.
 * @spec: the child.
 */
static void wpe_child_side_pty(const WpeChildSpec *spec)
{
 if (spec->side_pty_slave != WPE_CHILD_NO_FD)
  fcntl(spec->side_pty_slave, F_SETFD, 0);
}

/**
 * wpe_child_io - In the child: 0, 1 and 2 as the spec says.
 * @spec: the child; @p: the pipes; @t: the pty; @w: the words.
 */
static void wpe_child_io(const WpeChildSpec *spec, int (*p)[2], WpeChildPty *t,
                         const WpeChildWords *w)
{
 if (wpe_child_spec_wants_tty(spec))
 {
  if (t->master != WPE_CHILD_NO_FD)
   close(t->master);   /* never the child's */
  wpe_child_tty_take(spec, t, w);
 }
 else if (spec->io == WPE_CHILD_IO_TTY_PATH)
  wpe_child_io_tty_path(spec, w);
 else if (wpe_child_io_has_side_pty(spec->io))
  wpe_child_side_pty(spec);
 if (wpe_child_io_has_pipes(spec->io))
  wpe_child_io_pipes(spec, p, w);
 wpe_child_pipes_close(p, WPE_CHILD_P_N);
}

/**
 * wpe_child_take_group - In the child: the group or session the spec asks
 * for.  One in the editor's group keeps the editor's terminal, so a script
 * that asks the user something there can still read the answer.
 */
static void wpe_child_take_group(const WpeChildSpec *spec)
{
 if (spec->group == WPE_CHILD_OWN_GROUP)
  setpgid(0, 0);
 else if (spec->group == WPE_CHILD_OWN_SESSION)
  wpe_child_apart_from_terminal();
}

/**
 * wpe_child_take_led_group - In a child whose terminal another process leads
 * (wpe_child_fork_led): a group of its own, in the terminal's foreground.
 *
 * It leads its group as it would lead a session, so Ctrl-C reaches it and
 * what it starts, and a setsid of its own is refused as it always was.
 */
static void wpe_child_take_led_group(void)
{
 setpgid(0, 0);
 signal(SIGTTOU, SIG_IGN);       /* it is still in the background here */
 tcsetpgrp(WPE_CHILD_FD_IN, getpgrp());
 signal(SIGTTOU, SIG_DFL);
}

/* The descriptors a child may keep above 0, 1 and 2, and the numbers its
   close step must reach.  What the editor's own libraries, or whatever
   started the editor (a desktop launcher, a CI runner, a shell with a
   coprocess), left open is none of a program's business: a socket that
   reached the Run program kept a connection alive after the editor had
   closed it.  The graphical build runs a library thread (Pango's font
   loader), so between fork and exec only calls that are safe in a child of
   a threaded process are made by the step below: close, close_range,
   closefrom, clock_gettime and plain stores.  Everything it needs to look
   up (the limit, the kept numbers) is read in the parent, before the fork.
   The owner's own report pipe is kept too: the child's end of it, closed by
   the exec itself (close-on-exec), so it is never the program's. */
#define WPE_CHILD_KEEP_MAX     2      /* kept descriptors: the side pty a spec
                                         can name, and the owner's report
                                         pipe.  Grows with the spec, never
                                         for a caller's convenience */
#define WPE_CHILD_FD_FIRST     3      /* the first descriptor above 0, 1, 2 */
#define WPE_CHILD_FD_TO_END    (-1)   /* wpe_child_close_span: all above @lo */
#define WPE_CHILD_FD_CEILING   65536  /* the loop's bound when the hard limit
                                         is larger, infinite or unknown: 18 ms
                                         of closes at 0.27 us each */

/* The table holds the side pty and the report pipe: a build with room for
   fewer is refused here, not at run time between fork and exec. */
typedef char wpe_child_keep_holds_both[(WPE_CHILD_KEEP_MAX >= 2) ? 1 : -1];

typedef struct {
 int fd[WPE_CHILD_KEEP_MAX];  /* ascending, every one above 2 */
 int n;
 int ceiling;                 /* the highest number a close loop must reach,
                                 read in the parent */
} WpeChildKeep;

#ifdef WPE_CHILD_CLOSE_LOOP_ONLY
/* The loop build of the owner's test points this at memory it shares with
   the child: the microseconds the close step took, so a run on another
   system (Darwin has neither call) measures what the loop costs there. */
long *wpe_child_close_timing;

/** wpe_child_close_now_us - A monotonic clock in microseconds, for the loop
 * build's timing of the close step. */
static long wpe_child_close_now_us(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_MONOTONIC, &ts);
 return((long)ts.tv_sec * 1000000L + ts.tv_nsec / 1000L);
}
#endif

/**
 * wpe_child_fd_ceiling - In the parent: the number above which the close
 * loop need not look.
 * @k: the kept descriptors, the ceiling never below the highest of them.
 *
 * The hard RLIMIT_NOFILE when it is finite (a descriptor can sit above the
 * soft limit when the limit was lowered after it was opened), else, and
 * never above, WPE_CHILD_FD_CEILING.  Never the soft limit and never
 * sysconf(_SC_OPEN_MAX), which report the soft limit: where the loop runs
 * (macOS, whose hard limit is unlimited) a leaked descriptor above a lowered
 * soft limit would be left open.
 * Return: the highest descriptor number the loop closes.
 */
static int wpe_child_fd_ceiling(const WpeChildKeep *k)
{
 struct rlimit rl;
 int ceiling = WPE_CHILD_FD_CEILING;
 int i;

 if (getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_max != RLIM_INFINITY &&
     rl.rlim_max < (rlim_t)WPE_CHILD_FD_CEILING)
  ceiling = (int)rl.rlim_max;
 for (i = 0; i < k->n; i++)
  if (k->fd[i] > ceiling)
   ceiling = k->fd[i];
 return(ceiling);
}

/**
 * wpe_child_keep_list - In the parent, before the fork: the descriptors
 * above 2 this child keeps at exec, by its io kind, and how far the close
 * step must look.
 * @spec: the child; @k: receives the list.
 *
 * The one place a kept descriptor is named: the program's side of the
 * debugger's pty for _PIPES_AND_PTY and _INHERIT_AND_PTY, none for any
 * other kind, and the owner's report pipe @report_wr for every child.  A
 * debugger whose program has no such side (jdb's VM, whose side_pty_slave is
 * WPE_CHILD_NO_FD) keeps only the pipe, and a number of 2 or below is never
 * listed: the step starts at 3 (the report pipe is made above 2).  The list
 * is ascending.  A caller cannot ask for a descriptor by number; a new kind
 * that needs one adds a line here.
 */
static void wpe_child_keep_list(const WpeChildSpec *spec, int report_wr,
                                WpeChildKeep *k)
{
 int side = WPE_CHILD_NO_FD;

 k->n = 0;
 if (wpe_child_io_has_side_pty(spec->io) &&
     spec->side_pty_slave >= WPE_CHILD_FD_FIRST)
  side = spec->side_pty_slave;
 if (side != WPE_CHILD_NO_FD && side < report_wr)
  k->fd[k->n++] = side;
 k->fd[k->n++] = report_wr;
 if (side != WPE_CHILD_NO_FD && side > report_wr)
  k->fd[k->n++] = side;
 k->ceiling = wpe_child_fd_ceiling(k);
}

/**
 * wpe_child_close_span - In the child: close every descriptor from @lo to
 * @hi, or all above @lo for WPE_CHILD_FD_TO_END.
 * @lo, @hi: the span, @lo <= @hi unless @hi is WPE_CHILD_FD_TO_END;
 * @ceiling: how far the loop looks.
 *
 * close_range where the system has it, falling through on any failure (a
 * seccomp filter in a container answers EPERM, a glibc newer than its
 * kernel ENOSYS).  closefrom for an open end where the system has that and
 * no close_range, its return never read (void on some systems, int on
 * others).  A loop to @ceiling otherwise: macOS, and any system where the
 * two fail.  Never closefrom on glibc: it is not a system call there, it
 * lists /proc and aborts the process when it cannot close, which would end
 * the child in a chroot without /proc instead of running it; on glibc
 * close_range runs first.  WPE_CHILD_CLOSE_LOOP_ONLY, set by the test's
 * second build, takes the loop on any system.
 */
static void wpe_child_close_span(int lo, int hi, int ceiling)
{
 int fd, last = ceiling;

#if !defined(WPE_CHILD_CLOSE_LOOP_ONLY) && WPE_HAS_CLOSE_RANGE
 if (close_range((unsigned int)lo,
                 hi == WPE_CHILD_FD_TO_END ? ~0U : (unsigned int)hi, 0) == 0)
  return;
#endif
#if !defined(WPE_CHILD_CLOSE_LOOP_ONLY) && WPE_HAS_CLOSEFROM && !WPE_HAS_CLOSE_RANGE
 if (hi == WPE_CHILD_FD_TO_END)
 {
  closefrom(lo);
  return;
 }
#endif
 if (hi != WPE_CHILD_FD_TO_END && hi < last)
  last = hi;
 for (fd = lo; fd <= last; fd++)
  close(fd);
}

void wpe_child_close_from(int lo)
{
 wpe_child_close_span(lo, WPE_CHILD_FD_TO_END, WPE_CHILD_FD_CEILING);
}

/* ---- the keeper of the child's group (xwpe-keep.c) ------------------------- */

/* The keeper is made between the leader's fork and its exec without copying
   the editor's memory once more. */
#if WPE_PLATFORM_VFORK_DEPRECATED
# define vfork fork
#endif

#define WPE_CHILD_KEEPER_DIGITS 24    /* any group's number, and its end */

/**
 * wpe_child_keeper_exec - In the keeper to be: hold no signal and no file of
 * the command's, and become the helper.
 * @path: the helper; @argv: its command line; @sock: the keeper's end of the
 * socket; @ceiling: the highest descriptor there may be.
 *
 * Only system calls: the memory is still the leader's.  Every signal but
 * SIGKILL and SIGSTOP that may be sent to the group is ignored, which the
 * helper keeps over its exec.
 *
 * Its environment is empty.  An editor started inside a command of another
 * editor has that command's word in its own: a keeper that carried it too
 * would be killed together with this editor, and what it is kept for would run
 * on.  And what stays for hours holds no secret of the user's.
 */
static WPE_CHILD_NOINLINE WPE_CHILD_NORETURN void
wpe_child_keeper_exec(const char *path, char *const *argv, int sock,
                      int ceiling)
{
 static char *const no_environment[] = { NULL };
 static const int ignored[] = { SIGTERM, SIGHUP, SIGINT, SIGQUIT, SIGTSTP,
                                SIGTTIN, SIGTTOU, SIGPIPE, SIGUSR1, SIGUSR2,
                                SIGALRM };
 struct sigaction ignore;
 unsigned int i;

 ignore.sa_flags = 0;
 ignore.sa_handler = SIG_IGN;
 sigemptyset(&ignore.sa_mask);
 for (i = 0; i < sizeof ignored / sizeof ignored[0]; i++)
  sigaction(ignored[i], &ignore, NULL);
 if (sock == WPE_KEEP_FD)
  fcntl(sock, F_SETFD, 0);
 else if (dup2(sock, WPE_KEEP_FD) < 0)
  _exit(1);
 /* The command's output would never end with a copy of it held here. */
 if (wpe_child_dup_null(WPE_CHILD_FD_IN, O_RDONLY) != 0 ||
     wpe_child_dup_null(STDOUT_FILENO, O_WRONLY) != 0 ||
     wpe_child_dup_null(STDERR_FILENO, O_WRONLY) != 0)
  _exit(1);
 wpe_child_close_span(WPE_KEEP_FD + 1, WPE_CHILD_FD_TO_END, ceiling);
 if (chdir("/") != 0)
  _exit(1);
 execve(path, argv, no_environment);
 _exit(1);
}

/**
 * wpe_child_put_keeper - In the child: leave a keeper in the group it leads,
 * so that the group ends with the editor even when the editor is killed.
 * @path: the helper, or NULL; @sock: the keeper's end of the socket, or
 * none; @ceiling: the highest descriptor there may be; @word: the word the
 * command carries, "" for none, by which the keeper finds what left the group.
 *
 * The helper forks once more, writes the number of the keeper and ends, and
 * is waited for, so the command finds no child that it did not start and the
 * number is there before it runs.  A child that could not leave the editor's
 * group gets no keeper: what the keeper signals is the group it is in.
 */
static WPE_CHILD_NOINLINE void
wpe_child_put_keeper(const char *path, int sock, int ceiling, const char *word)
{
 char number[WPE_CHILD_KEEPER_DIGITS];
 char *at = number + sizeof number - 1;
 char *argv[5];
 long group = (long)getpgrp();
 pid_t started;

 if (path == NULL || sock == WPE_CHILD_NO_FD || group != (long)getpid())
  return;
 *at = '\0';
 do
  *--at = (char)('0' + group % 10);
 while ((group /= 10) > 0);
 argv[0] = (char *)path;
 argv[1] = (char *)WPE_CONTAIN_HELPER_KEEP;
 argv[2] = at;
 argv[3] = word[0] ? (char *)word : NULL;
 argv[4] = NULL;
 started = vfork();
 if (started == 0)
  wpe_child_keeper_exec(path, argv, sock, ceiling);
 while (started > 0 && waitpid(started, NULL, 0) < 0 && errno == EINTR)
  ;
}

/**
 * wpe_child_close_others - In the child, after 0, 1 and 2 are set and
 * before exec: every descriptor above 2 not in @k is closed, so the
 * program starts with what its spec names and nothing that whatever
 * started the editor left open.
 * @k: the kept descriptors.
 *
 * Walks the spans between the kept numbers, one wpe_child_close_span each,
 * so a kept descriptor is never touched and no flag is read after the fork.
 * A span with no member (the kept number is 3, or two are adjacent) is
 * skipped: close_range refuses it.
 */
static void wpe_child_close_others(const WpeChildKeep *k)
{
 int lo = WPE_CHILD_FD_FIRST;
 int i;
#ifdef WPE_CHILD_CLOSE_LOOP_ONLY
 const long began = wpe_child_close_now_us();
#endif

 for (i = 0; i < k->n; i++)
 {
  if (k->fd[i] > lo)
   wpe_child_close_span(lo, k->fd[i] - 1, k->ceiling);
  lo = k->fd[i] + 1;
 }
 wpe_child_close_span(lo, WPE_CHILD_FD_TO_END, k->ceiling);
#ifdef WPE_CHILD_CLOSE_LOOP_ONLY
 if (wpe_child_close_timing)
  *wpe_child_close_timing = wpe_child_close_now_us() - began;
#endif
}

/**
 * wpe_child_contain_limits - In the child: the limits an assistant child
 * runs under, set before its program starts.
 * @c: what the parent prepared (we_contain.c).
 *
 * A command the assistant runs leaves no core file, cannot write a file past
 * the size limit (a runaway `yes > f` stops at the limit instead of filling
 * the disk), and, where the system has the call, can never gain privileges
 * by running a set-user-ID program.  The limits are the hard ones, so the
 * program cannot raise them again.  Only system calls, no allocation.
 * Return: 0, or -1 with errno set by the call that failed.
 */
static int wpe_child_contain_limits(const WpeChildContain *c)
{
 struct rlimit lim;

 if (c->core_zero)
 {
  lim.rlim_cur = 0;
  lim.rlim_max = 0;
  if (setrlimit(RLIMIT_CORE, &lim) != 0)
   return(-1);
 }
 if (c->fsize_limit)
 {
  lim.rlim_cur = (rlim_t)c->fsize_limit;
  lim.rlim_max = (rlim_t)c->fsize_limit;
  if (setrlimit(RLIMIT_FSIZE, &lim) != 0)
   return(-1);
 }
#if WPE_HAS_NO_NEW_PRIVS
 if (c->no_new_privs && !wpe_platform_no_new_privs())
  return(-1);
#endif
 return(0);
}

/**
 * wpe_child_program - In the child: the program to exec, and the environment
 * it gets.
 * @spec: the child.
 *
 * A contained child runs the path the parent resolved (it always holds a
 * slash, or is empty and then not found), so the exec searches nothing, and
 * gets the environment the parent built (@w's copy when the command has a word
 * of its own): it replaces the child's own copy of the editor's.  Any other child runs its program as written, searched along
 * the PATH it inherited (a bare name the parent listed is tried path by path
 * instead, in wpe_child_exec).  No allocation, one variable set.
 * Return: what execvp is given.
 */
static const char *wpe_child_program(const WpeChildSpec *spec, const WpeChildWords *w)
{
 if (!spec->contain)
  return(spec->argv[0]);
 environ = w->envp ? w->envp : (char **)spec->contain->envp;
 return(spec->contain->prog);
}

/**
 * wpe_child_words - In the child: the argument vector the exec is given.
 * @spec: the child.
 *
 * The spec's own, or, for a command held in namespaces, the wrapper's vector
 * that ends with the command (we_contain.c made it before the fork).
 * Return: the vector.
 */
static char *const *wpe_child_words(const WpeChildSpec *spec)
{
 if (spec->contain && spec->contain->argv)
  return(spec->contain->argv);
 return(spec->argv);
}

/**
 * wpe_child_take_channel - In the child: the helper's end of the channel
 * becomes its standard input.
 * @channel: the child's end of the socket pair, or WPE_CHILD_NO_FD.
 *
 * The command itself is given /dev/null by the helper; this one descriptor is
 * what the helper reads its orders from (we_contain_proto.h).
 */
static void wpe_child_take_channel(int channel)
{
 if (channel == WPE_CHILD_NO_FD)
  return;
 dup2(channel, WPE_CHILD_FD_IN);
}

/**
 * wpe_child_goes_on - In the child: may the search go on after a failed exec
 * with @err?
 *
 * The errors the exec's own search goes on after (the path is not there, is
 * not a folder, is not reachable, is not allowed), and the name a PATH entry
 * is too long to make: that entry cannot hold the program, so the next one is
 * tried.  Any other error is the program's own and ends the search.
 */
static int wpe_child_goes_on(int err)
{
 return(err == EACCES || err == ENOENT || err == ESTALE || err == ENOTDIR ||
        err == ENODEV || err == ETIMEDOUT || err == ENAMETOOLONG);
}

/**
 * wpe_child_target - In the child: what the @i-th exec is given.
 * @w: the words; @i: 0 for the first try.
 * Return: the @i-th path the parent listed, or the program as written.
 */
static const char *wpe_child_target(const WpeChildSpec *spec, const WpeChildWords *w, int i)
{
 if (w->candidates)
  return(w->candidates[i]);
 return(wpe_child_program(spec, w));
}

/**
 * wpe_child_search_left - In the child: the error a search that tried every
 * listed path leaves, as the exec's own search leaves it.
 * @denied: 1 when one path was refused (EACCES).
 * Return: EACCES when one was refused, else ENOENT.
 */
static int wpe_child_search_left(int denied)
{
 return(denied ? EACCES : ENOENT);
}

/**
 * wpe_child_exec - In the child: set it up as @spec says and run it.
 * @spec: the child; @p: the pipes; @t: the pty; @k: the descriptors it
 * keeps; @w: the bytes the parent prepared; @editor: the editor's process
 * ID, read before the fork; @channel: the child's end of the socket pair
 * to the sandbox's helper, or WPE_CHILD_NO_FD.
 *
 * Does not return.  The program gets the signal state a shell would give
 * it (none of the editor's handlers), its own group or session, and only
 * the descriptors 0, 1 and 2 and those its spec names (the program's side
 * of a debugger's pty).  It never holds the master of its own pty: the
 * hangup that ends it when the editor dies comes only once every master is
 * closed.  The directory is entered once 0, 1 and 2 are set, so a directory
 * that is gone is named where the program's output goes.
 *
 * Between the fork and the exec this calls only what takes no lock and
 * allocates nothing (system calls, the signal calls, memcpy, and execvp,
 * which only reads the environment and builds its paths on the stack, and
 * searches nothing for a contained child, whose path is resolved, nor for a
 * bare name the parent listed: that is tried path by path, each with a
 * slash), reads
 * only @w and descriptors, and formats nothing: the command line and every
 * sentence are bytes the parent made.  A failure is also told to the editor
 * on the report pipe, as a stage and an errno.
 */
static WPE_CHILD_NOINLINE WPE_CHILD_NORETURN void
wpe_child_exec(const WpeChildSpec *spec, int (*p)[2], WpeChildPty *t,
               const WpeChildKeep *k, const WpeChildWords *w, pid_t editor,
               int channel, int keeper_end)
{
 int exec_err, i, denied = 0;

 wpe_child_default_signals();
 if (t->led)
  wpe_child_take_led_group();
 else
  wpe_child_take_group(spec);
 wpe_child_put_keeper(spec->keeper, keeper_end, k->ceiling, w->tag);
 if (spec->die_with_editor && wpe_child_die_with_editor(editor) != 0)
  wpe_child_stop(w, WPE_CHILD_STAGE_EDITOR_GONE);
 wpe_child_io(spec, p, t, w);
 wpe_child_take_channel(channel);
 wpe_child_close_others(k);
 if (spec->cwd && chdir(spec->cwd) != 0)
  wpe_child_stop_saying(spec, w, WPE_CHILD_STAGE_DIR,
                        w->said ? &w->said->dir : NULL,
                        WPE_CHILD_SAID_FAILED);
 if (spec->contain && wpe_child_contain_limits(spec->contain) != 0)
  wpe_child_stop(w, WPE_CHILD_STAGE_LIMITS);
 if (w->echo)
  wpe_child_write_all(STDERR_FILENO, w->echo, w->echo_len);
 if (spec->env)
  environ = (char **)spec->env;   /* the parent built it: the editor's own is untouched */
 /* A bare name the parent listed is tried path by path, as the search does. */
 for (i = 0; ; i++)
 {
  execvp(wpe_child_target(spec, w, i), wpe_child_words(spec));
  if (!w->candidates || !wpe_child_goes_on(errno))
   break;
  if (errno == EACCES)
   denied = 1;
  if (!w->candidates[i + 1])
  {
   errno = wpe_child_search_left(denied);
   break;
  }
 }
 exec_err = errno;
 if (w->failed)
  wpe_child_write_all(STDERR_FILENO, w->failed, w->failed_len);
 errno = exec_err;
 if (w->said && w->said->has_bad_run && exec_err == ENOENT)
  wpe_child_stop_saying(spec, w, WPE_CHILD_STAGE_EXEC, &w->said->bad_run,
                        WPE_CHILD_SAID_NOT_RUN);
 wpe_child_stop_saying(spec, w, WPE_CHILD_STAGE_EXEC,
                       w->said ? &w->said->run : NULL,
                       wpe_child_exec_code(exec_err));
}

/**
 * wpe_child_keep_end - In the parent: keep one end of a pipe for the
 * editor, non-blocking and closed on exec, and close the child's end.
 * @mine: the editor's end; @theirs: the child's.
 * Return: @mine, or WPE_CHILD_NO_FD when there is no such pipe.
 */
static int wpe_child_keep_end(int mine, int theirs)
{
 if (theirs >= 0)
  close(theirs);
 if (mine < 0)
  return(WPE_CHILD_NO_FD);
 wpe_child_fd_private(mine);
 return(mine);
}

/**
 * wpe_child_take_errors_end - The editor's end of the standard error pipe: the
 * command's own stream where the spec asks for it, else err_fd.
 * @c: the child; @p: the pipes; @spec: the start.
 */
static void wpe_child_take_errors_end(WpeChild *c, int (*p)[2], const WpeChildSpec *spec)
{
 int fd = wpe_child_keep_end(p[WPE_CHILD_P_ERR][WPE_CHILD_PIPE_RD],
                             p[WPE_CHILD_P_ERR][WPE_CHILD_PIPE_WR]);

 if (!spec->command_stderr_pipe)
 {
  c->err_fd = fd;
  return;
 }
 c->command_errors_fd = fd;
 c->errors_mark_due = spec->contain && spec->contain->errors_marked;
}

/**
 * wpe_child_take_ends - In the parent: the editor's ends of the pipes.
 * @c: the child; @p: the pipes, all closed or handed over afterwards.
 */
static void wpe_child_take_ends(WpeChild *c, int (*p)[2], const WpeChildSpec *spec)
{
 c->helper_stream = wpe_child_spec_parts_stderr(spec);
 c->in_fd = wpe_child_keep_end(p[WPE_CHILD_P_IN][WPE_CHILD_PIPE_WR],
                               p[WPE_CHILD_P_IN][WPE_CHILD_PIPE_RD]);
 c->out_fd = wpe_child_keep_end(p[WPE_CHILD_P_OUT][WPE_CHILD_PIPE_RD],
                                p[WPE_CHILD_P_OUT][WPE_CHILD_PIPE_WR]);
 wpe_child_take_errors_end(c, p, spec);
}

/**
 * wpe_child_take_pty - In the parent: the editor's end of the pty.
 * @c: the child; @t: the pty, its slave closed afterwards.
 */
static void wpe_child_take_pty(WpeChild *c, WpeChildPty *t)
{
 c->pty_fd = wpe_child_keep_end(t->master, t->slave);
 t->master = t->slave = WPE_CHILD_NO_FD;
}

/** wpe_child_reset - A WpeChild with no process and no descriptors. */
static void wpe_child_reset(WpeChild *c)
{
 memset(c, 0, sizeof *c);
 c->in_fd = c->out_fd = c->err_fd = c->pty_fd = WPE_CHILD_NO_FD;
 c->ctl_fd = c->command_errors_fd = WPE_CHILD_NO_FD;
 c->end_stage = WPE_CHILD_END_NONE;
}

/** wpe_child_close_fd - Close one of the editor's ends, if open. */
static void wpe_child_close_fd(int fd)
{
 if (fd != WPE_CHILD_NO_FD)
  close(fd);
}

/**
 * wpe_child_drop_ends - A start that failed after the fork: the editor's
 * ends are closed and @c holds no process, so the caller is left with
 * nothing to clean up.
 * @c: the child that was not started.
 */
static void wpe_child_drop_ends(WpeChild *c)
{
 wpe_child_close_fd(c->in_fd);
 wpe_child_close_fd(c->out_fd);
 wpe_child_close_fd(c->err_fd);
 wpe_child_close_fd(c->command_errors_fd);
 wpe_child_close_fd(c->pty_fd);
 wpe_child_close_fd(c->ctl_fd);
 wpe_child_terminal_let_go(c);
 wpe_child_places_drop(c);
 wpe_child_reset(c);
}

/**
 * wpe_child_room - Is there room to follow one more child?  SIGCHLD held.
 *
 * A free slot, and the wake pipe on the loop: both are taken before the
 * fork, so a start the editor could not follow is refused before anything
 * runs, and the user reads why.  The wake pipe is made here if start-up
 * did not make it (a protocol test that starts a server without the
 * editor around it).  A start that leads a group also needs a record for
 * the group, which is made room for here by looking at what earlier groups
 * left and, if the table is still full, dropping the oldest leftover of a
 * user's program.
 * Return: 1 when there is room.
 */
static int wpe_child_room(int leads_group)
{
 WpeChildWakeOpen();
 if (!wpe_child_free_slot() || wpe_child_wake_rd == WPE_CHILD_NO_FD)
  return(0);
 if (leads_group && !wpe_child_rest_room())
  return(0);
 return(wpe_fd_add(wpe_child_wake_rd, POLLIN, wpe_child_on_wake, NULL) == 0);
}

/**
 * wpe_child_refuse - A start that found no room: nothing runs, the status
 * row says so.  SIGCHLD held by the caller, given back here.
 * @spec: the child; @saved: the mask to restore.
 * Return: -1.
 */
static int wpe_child_refuse(const WpeChildSpec *spec, const sigset_t *saved)
{
 wpe_child_wake_off_when_idle();
 WpeChildSignalRestore(saved);
 wpe_child_say(WPE_CHILD_NOT_STARTED_FMT, wpe_child_named(spec->what));
 errno = EAGAIN;
 return(-1);
}

/**
 * wpe_child_start_failed - The pipes or the fork failed: nothing runs.
 * SIGCHLD held by the caller, given back here.
 * @saved: the mask to restore.
 * Return: -1, errno as the failed call left it.
 */
static int wpe_child_start_failed(const sigset_t *saved)
{
 int err = errno;

 wpe_child_wake_off_when_idle();
 WpeChildSignalRestore(saved);
 errno = err;
 return(-1);
}

/**
 * wpe_child_tty_start_refused - The terminal step refused (errno says why):
 * nothing runs.  SIGCHLD is given back first, then the status row says it.
 * @spec: the child; @saved: the mask to restore.
 * Return: -1, errno as the refusal left it.
 */
static int wpe_child_tty_start_refused(const WpeChildSpec *spec,
                                       const sigset_t *saved)
{
 int err = errno;

 wpe_child_start_failed(saved);
 wpe_child_say_reason(spec->what, err);
 return(-1);
}

/**
 * wpe_child_spec_leads_group - Do the child's signals go to its group?
 *
 * Not for one whose group may hold what others share (the build server's
 * launcher), and not for one left in the editor's own group, whose group
 * signal would reach the editor.
 */
static int wpe_child_spec_leads_group(const WpeChildSpec *spec)
{
 if (spec->signal_leader_only)
  return(0);
 return(spec->group != WPE_CHILD_EDITORS_GROUP);
}

/**
 * wpe_child_wants_keeper - Is this a start whose group is to have a keeper?
 *
 * A command of the assistant's in a session of its own, whose group ends with
 * it or with the editor, and a helper to run as keeper.  What the user started himself
 * is left as it is.
 */
static int wpe_child_wants_keeper(const WpeChildSpec *spec)
{
 /* A session of its own: beside the group, the keeper ends the rest of
    its session, which in another child is the editor's and the user's. */
 if (spec->origin != WPE_CHILD_ORIGIN_AI || spec->group != WPE_CHILD_OWN_SESSION)
  return(0);
 if (spec->rest != WPE_CHILD_REST_WITH_LEADER &&
     spec->rest != WPE_CHILD_REST_WITH_EDITOR)
  return(0);
 return(spec->keeper != NULL);
}

#define WPE_CHILD_NO_KEEPER_TRACE "child keeper: no socket, so this command is not ended if the editor is killed"

static int wpe_child_fd_above(int *fd);

/**
 * wpe_child_keeper_open - Make the socket a start's keeper is spoken to over.
 * @spec: the start; @sv: receives the editor's end [0] and the keeper's [1],
 * or WPE_CHILD_NO_FD twice.
 *
 * The editor's end is closed on exec, so its end of file means that the
 * editor is gone, and a read of it waits WPE_CHILD_KEEPER_ANSWER_MS at most.
 * With no socket the command runs all the same, and the trace says it.
 * Return: the keeper's end, for the child, or WPE_CHILD_NO_FD.
 */
static int wpe_child_keeper_open(const WpeChildSpec *spec, int sv[2])
{
 struct timeval wait;

 sv[0] = sv[1] = WPE_CHILD_NO_FD;
 if (!wpe_child_wants_keeper(spec))
  return(WPE_CHILD_NO_FD);
 wait.tv_sec = 0;
 wait.tv_usec = WPE_CHILD_KEEPER_ANSWER_MS * 1000L;
 if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0 &&
     wpe_child_fd_above(&sv[0]) == 0 && wpe_child_fd_above(&sv[1]) == 0 &&
     setsockopt(sv[0], SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait) == 0)
  return(sv[1]);
 wpe_child_channel_close(sv);
 wpe_child_trace_note(WPE_CHILD_NO_KEEPER_TRACE);
 return(WPE_CHILD_NO_FD);
}

/**
 * wpe_child_keeper_forked - In the editor, after the fork: the keeper's end
 * is the child's alone, so the end of file is seen when the keeper ends.
 */
static void wpe_child_keeper_forked(int sv[2])
{
 if (sv[1] == WPE_CHILD_NO_FD)
  return;
 close(sv[1]);
 sv[1] = WPE_CHILD_NO_FD;
}

/**
 * wpe_child_start_rest - Open the record of the group a start leads.
 * @spec: the start; @pid: its leader; @keeper: the editor's end of its
 * keeper's socket, taken by the record.  SIGCHLD held.
 *
 * What its group leaves running when its leader ends is decided by the
 * policy the spec names (who chose the program), and an end asked of it is
 * always carried out.  A child that leads no group has no record.
 * Return: 1 when the record is open or none is needed, 0 when none was free.
 */
static int wpe_child_start_rest(const WpeChildSpec *spec, pid_t pid,
                                int *keeper, const char *tag)
{
 WpeChildRest *r;

 wpe_child_rest_renumber((int)pid);
 if (!wpe_child_spec_leads_group(spec))
  return(1);
 r = wpe_child_rest_open((int)pid, (int)spec->rest, spec->what);
 if (r)
  (void)WPE_FMT_SHOWN(r->tag, "%s", tag);
 if (r && wpe_child_wants_keeper(spec))
 {
  r->keep_fd = *keeper;
  r->kept = 1;
  *keeper = WPE_CHILD_NO_FD;
  if (wpe_child_note_fd >= 0)
   wpe_child_keeper_note(r);
 }
 return(r != NULL);
}

#define WPE_CHILD_UNSAID_FMT "child unsaid %s"

/**
 * wpe_child_unsaid - Is this a start whose spec does not say what becomes of
 * the rest of its group, or how far its end goes?
 * @spec: the start.
 *
 * Both are said by whoever made the spec, from the table of what the start
 * is (we_startplan.c, we_contain.c, the capture's).  A start that says
 * neither would leave a group the editor would not know how to end, so it is
 * refused, traced ("child unsaid <what>") and the status row says so.
 * Return: 1 when it must be refused.
 */
static int wpe_child_unsaid(const WpeChildSpec *spec)
{
 if (spec->rest != WPE_CHILD_REST_UNSET && spec->reach != WPE_CHILD_REACH_UNSET)
  return(0);
 wpe_child_trace_start_line(WPE_CHILD_UNSAID_FMT, wpe_child_named(spec->what));
 if (wpe_child_say_hook)
  wpe_child_say_hook(WPE_CHILD_REFUSE_UNSAID_TEXT);
 return(1);
}

/**
 * wpe_child_fd_above - Put a descriptor at a number above 2, closed on exec.
 * @fd: the descriptor, changed to its new number when it was 0, 1 or 2.
 *
 * An editor started with 0, 1 or 2 closed gets those numbers back from
 * pipe(); the child's dup2 onto them would then replace the report pipe.
 * Return: 0, or -1 when the system refused (the descriptor is unchanged).
 */
static int wpe_child_fd_above(int *fd)
{
 int moved;

 if (*fd >= WPE_CHILD_FD_FIRST)
  return(fcntl(*fd, F_SETFD, FD_CLOEXEC));
 moved = fcntl(*fd, F_DUPFD_CLOEXEC, WPE_CHILD_FD_FIRST);
 if (moved < 0)
  return(-1);
 close(*fd);
 *fd = moved;
 return(0);
}

/**
 * wpe_child_report_open - In the parent, before the fork: the pipe a child
 * tells the editor where its start stopped on.
 * @rd: receives the editor's end (non-blocking, closed on exec); @wr: the
 * child's (closed on exec, so a successful exec ends it and the editor reads
 * the end of file as "it ran").  Both are above 2.
 * Return: 0, or -1 with nothing open and errno set.
 */
static int wpe_child_report_open(int *rd, int *wr)
{
 int fds[2];

 if (pipe(fds) < 0)
  return(-1);
 if (wpe_child_fd_above(&fds[WPE_CHILD_PIPE_RD]) < 0 ||
     wpe_child_fd_above(&fds[WPE_CHILD_PIPE_WR]) < 0 ||
     wpe_child_fd_private(fds[WPE_CHILD_PIPE_RD]) < 0)
 {
  int err = errno;

  close(fds[WPE_CHILD_PIPE_RD]);
  close(fds[WPE_CHILD_PIPE_WR]);
  errno = err;
  return(-1);
 }
 *rd = fds[WPE_CHILD_PIPE_RD];
 *wr = fds[WPE_CHILD_PIPE_WR];
 return(0);
}

/**
 * wpe_child_fork_gate_close - Block every signal in this thread across the
 * fork, so no handler of the editor's runs in the child before it has set
 * its signals to the program's (a handler that interrupts the copy would run
 * on memory it cannot use).
 * @held: receives the mask to give back (the caller's, SIGCHLD held).
 */
static void wpe_child_fork_gate_close(sigset_t *held)
{
 sigset_t all;

 sigfillset(&all);
 pthread_sigmask(SIG_SETMASK, &all, held);
}

/** wpe_child_fork_gate_open - Give back the mask wpe_child_fork_gate_close kept. */
static void wpe_child_fork_gate_open(const sigset_t *held)
{
 pthread_sigmask(SIG_SETMASK, held, NULL);
}

/* ---- a terminal that outlives its program ---------------------------------- */

/* When the leader of a terminal's session ends, FreeBSD throws away what
   nobody has read from the terminal yet: at once when another process still
   has it open, else after a second.  There a process of the editor's leads
   the session, and it ends only after the editor has read the terminal.  The
   program is not that process's child but the editor's: the one that forked
   it ends at once and the system gives it to the editor
   (wpe_platform_adopt_begin).  So its exit code and signals, its group, its
   setsid and a Ctrl-Z (which does nothing: its group's parent is outside the
   session) are what they are without a leader. */

/* The pipes between the four. */
#define WPE_CHILD_LED_LIFE   0      /* editor -> leader: its end is the leader's end */
#define WPE_CHILD_LED_NAMED  1      /* the forker -> leader: the program's number */
#define WPE_CHILD_LED_TOLD   2      /* leader -> editor: the same, once the forker is gone */
#define WPE_CHILD_LED_GO     3      /* leader -> program: it is the editor's child now */
#define WPE_CHILD_LED_N      4
#define WPE_CHILD_NOT_LED    (-1)

/* In the leader: the program, for its SIGHUP handler. */
static volatile sig_atomic_t wpe_child_led_program;

/**
 * wpe_child_led_read - Read one process number, over any signal.
 * Return: the number, or 0 when the other end closed without one.
 */
static pid_t wpe_child_led_read(int fd)
{
 pid_t pid = 0;
 ssize_t n;

 while ((n = read(fd, &pid, sizeof pid)) < 0 && errno == EINTR)
  ;
 return(n == (ssize_t)sizeof pid ? pid : 0);
}

/**
 * wpe_child_led_hangup - In the leader: the terminal hung up, which the
 * system tells the leader alone; the program is told, as when it led.
 * @sig: SIGHUP.
 *
 * Only a process still in the leader's own session: once the program has
 * ended its number may be another one's.
 */
static void wpe_child_led_hangup(int sig)
{
 pid_t program = (pid_t)wpe_child_led_program;

 if (program > 0 && getsid(program) == getpid())
 {
  kill(program, sig);
  kill(program, SIGCONT);
 }
}

/**
 * wpe_child_led_stay - In the leader: hold the terminal open until the editor
 * lets go of it or is gone, and end.
 * @program: the program; @life: the pipe whose closing says so; @ceiling: the
 * highest descriptor there may be.
 */
static WPE_CHILD_NORETURN void wpe_child_led_stay(pid_t program, int life, int ceiling)
{
 wpe_child_led_program = (sig_atomic_t)program;
 signal(SIGHUP, wpe_child_led_hangup);
 if (life > WPE_CHILD_FD_FIRST)
  wpe_child_close_span(WPE_CHILD_FD_FIRST, life - 1, ceiling);
 wpe_child_close_span(life + 1, WPE_CHILD_FD_TO_END, ceiling);
 (void)wpe_child_led_read(life);
 wpe_child_led_hangup(SIGHUP);
 _exit(0);
}

/**
 * wpe_child_led_take - In the leader to be: a session of its own, with the
 * program's terminal as its controlling one and on its 0, 1 and 2.
 * Return: 1, or 0 when the system refuses it.
 */
static int wpe_child_led_take(const WpeChildSpec *spec, const WpeChildPty *t)
{
 int carrier = wpe_child_tty_carrier(spec, t), fd;

 wpe_child_apart_from_terminal();
 fd = wpe_child_tty_open_named(t->slave_name, carrier);
 if (fd < 0)
  fd = carrier;
 if (dup2(fd, WPE_CHILD_FD_IN) < 0 || dup2(fd, STDOUT_FILENO) < 0 ||
     dup2(fd, STDERR_FILENO) < 0)
  return(0);
 if (fd != carrier)
  close(fd);
#ifdef TIOCSCTTY
 if (ioctl(WPE_CHILD_FD_IN, TIOCSCTTY, 0) != 0)
  return(0);
#endif
 return(tcgetpgrp(WPE_CHILD_FD_IN) == getpgrp());
}

/**
 * wpe_child_led_drop - Let go of one end of a pipe.
 * @ends: the pipe; @end: which of its two.
 */
static void wpe_child_led_drop(int *ends, int end)
{
 if (ends[end] >= 0)
  close(ends[end]);
 ends[end] = WPE_CHILD_NO_FD;
}

/** wpe_child_led_reap - Wait for the end of one of the start's processes. */
static void wpe_child_led_reap(pid_t pid)
{
 while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
  ;
}

/**
 * wpe_child_led_await - In the program to be: wait until it is the editor's
 * child.
 * @t: its terminal; @p: the pipes.
 * Return: 0, as the fork that made it.  A leader that is gone before it says
 * so ends the program unrun.
 */
static pid_t wpe_child_led_await(WpeChildPty *t, int (*p)[2])
{
 wpe_child_led_drop(p[WPE_CHILD_LED_NAMED], WPE_CHILD_PIPE_WR);
 if (wpe_child_led_read(p[WPE_CHILD_LED_GO][WPE_CHILD_PIPE_RD]) == 0)
  _exit(WPE_CHILD_EXEC_FAILED);
 wpe_child_pipes_close(p, WPE_CHILD_LED_N);
 t->led = 1;
 return(0);
}

/**
 * wpe_child_led_fork_program - In the leader's child: fork the program, tell
 * the leader its number and end, so the system gives it to the editor.
 * @t: the program's terminal; @p: the pipes.
 *
 * The program gets its group here, while its parent is in the session: what
 * makes a Ctrl-Z do nothing there is that the group has lost that parent, and
 * FreeBSD marks a group only when it loses one (15.1, measured: a group made
 * after the editor had the program was stopped, and Ctrl-C waited in it).
 * Return: 0, in the program alone.
 */
static pid_t wpe_child_led_fork_program(WpeChildPty *t, int (*p)[2])
{
 pid_t program;

 wpe_child_led_drop(p[WPE_CHILD_LED_GO], WPE_CHILD_PIPE_WR);
 program = fork();
 if (program == 0)
  return(wpe_child_led_await(t, p));
 if (program > 0)
 {
  setpgid(program, program);
  wpe_child_write_all(p[WPE_CHILD_LED_NAMED][WPE_CHILD_PIPE_WR], (const char *)&program,
                      sizeof program);
 }
 _exit(0);
}

/**
 * wpe_child_led_lead - In the editor's first fork: become the leader and have
 * the program forked.
 * @spec: the child; @t: its terminal; @p: the pipes; @k: the descriptors it
 * keeps, for the highest there may be.
 *
 * Only system calls are made here and in what it calls, as between any fork
 * and its exec (tests/check-child-exec.sh starts here for the led start).
 * Return: 0, in the program alone, once it is the editor's child; the leader
 * stays in wpe_child_led_stay.
 */
static WPE_CHILD_NOINLINE pid_t
wpe_child_led_lead(const WpeChildSpec *spec, WpeChildPty *t, int (*p)[2],
                   const WpeChildKeep *k)
{
 pid_t forker, program;

 wpe_child_default_signals();
 wpe_child_led_drop(p[WPE_CHILD_LED_LIFE], WPE_CHILD_PIPE_WR);
 if (!wpe_child_led_take(spec, t))
  _exit(0);
 forker = fork();
 if (forker == 0)
  return(wpe_child_led_fork_program(t, p));
 wpe_child_led_drop(p[WPE_CHILD_LED_NAMED], WPE_CHILD_PIPE_WR);
 program = wpe_child_led_read(p[WPE_CHILD_LED_NAMED][WPE_CHILD_PIPE_RD]);
 if (forker > 0)
  wpe_child_led_reap(forker);
 if (program == 0)
  _exit(0);
 wpe_child_write_all(p[WPE_CHILD_LED_TOLD][WPE_CHILD_PIPE_WR], (const char *)&program,
                     sizeof program);
 wpe_child_write_all(p[WPE_CHILD_LED_GO][WPE_CHILD_PIPE_WR], (const char *)&program,
                     sizeof program);
 wpe_child_led_stay(program, p[WPE_CHILD_LED_LIFE][WPE_CHILD_PIPE_RD], k->ceiling);
}

/**
 * wpe_child_led_pipes - The pipes of a led start, all above 2 and closed on
 * exec.
 * Return: 1, or 0 with nothing open.
 */
static int wpe_child_led_pipes(int (*p)[2])
{
 int i;

 for (i = 0; i < WPE_CHILD_LED_N; i++)
  p[i][WPE_CHILD_PIPE_RD] = p[i][WPE_CHILD_PIPE_WR] = WPE_CHILD_NO_FD;
 for (i = 0; i < WPE_CHILD_LED_N; i++)
  if (wpe_child_report_open(&p[i][WPE_CHILD_PIPE_RD], &p[i][WPE_CHILD_PIPE_WR]) < 0)
  {
   p[i][WPE_CHILD_PIPE_RD] = p[i][WPE_CHILD_PIPE_WR] = WPE_CHILD_NO_FD;
   wpe_child_pipes_close(p, WPE_CHILD_LED_N);
   return(0);
  }
 for (i = 0; i < WPE_CHILD_LED_N; i++)
 {
  fcntl(p[i][WPE_CHILD_PIPE_RD], F_SETFL, 0);     /* its reader waits */
  fcntl(p[i][WPE_CHILD_PIPE_WR], F_SETFD, FD_CLOEXEC);
 }
 return(1);
}

/**
 * wpe_child_led_open - Is this start to be a led one, and can it be?
 * @spec: the child; @p: receives the pipes.
 * Return: 1 with the pipes open and the editor adopting, else 0 with neither.
 */
static int wpe_child_led_open(const WpeChildSpec *spec, int (*p)[2])
{
 if (!spec->terminal_outlives || !wpe_child_spec_wants_tty(spec) ||
     !wpe_child_led_pipes(p))
  return(0);
 if (wpe_platform_adopt_begin())
  return(1);
 wpe_child_pipes_close(p, WPE_CHILD_LED_N);
 return(0);
}

/**
 * wpe_child_led_told - In the editor: wait for the program's number.
 * @p: the pipes.
 *
 * The editor lets go of every end the others write on first: one it kept
 * would hide from them that a process of the start has ended, and all would
 * wait for ever.
 * Return: the number, or 0 when the start failed.
 */
static pid_t wpe_child_led_told(int (*p)[2])
{
 int i;

 for (i = WPE_CHILD_LED_NAMED; i < WPE_CHILD_LED_N; i++)
  wpe_child_led_drop(p[i], WPE_CHILD_PIPE_WR);
 return(wpe_child_led_read(p[WPE_CHILD_LED_TOLD][WPE_CHILD_PIPE_RD]));
}

/**
 * wpe_child_fork_led - Fork the program on a terminal that a process of the
 * editor's leads.  Every signal is held.
 * @spec: the child; @c: the caller's record, which receives the editor's hold
 * on the leader; @t: its terminal; @k: the descriptors it keeps.
 *
 * The leader is reaped by the SIGCHLD handler like any child nobody follows;
 * one that failed is waited for here, so it has let go of the terminal when
 * the plain start takes it.
 * Return: as fork, or WPE_CHILD_NOT_LED when nobody need lead, or this system
 * or this moment does not allow it: the program is then forked the plain way.
 */
static pid_t wpe_child_fork_led(const WpeChildSpec *spec, WpeChild *c,
                                WpeChildPty *t, const WpeChildKeep *k)
{
 int p[WPE_CHILD_LED_N][2];
 pid_t leader, program;

 if (!wpe_child_led_open(spec, p))
  return(WPE_CHILD_NOT_LED);
 leader = fork();
 if (leader == 0)
  return(wpe_child_led_lead(spec, t, p, k));
 program = wpe_child_led_told(p);
 wpe_platform_adopt_end();
 if (program > 0)
 {
  c->terminal_hold = p[WPE_CHILD_LED_LIFE][WPE_CHILD_PIPE_WR];
  p[WPE_CHILD_LED_LIFE][WPE_CHILD_PIPE_WR] = WPE_CHILD_NO_FD;
 }
 wpe_child_pipes_close(p, WPE_CHILD_LED_N);
 if (program > 0)
  return(program);
 if (leader > 0)
  wpe_child_led_reap(leader);
 return(WPE_CHILD_NOT_LED);
}

/**
 * wpe_child_terminal_let_go - The program's terminal has been read to its
 * end: the process that led it for the editor ends.
 * @c: the child, ended or let go of; nothing when it had no such leader.
 */
void wpe_child_terminal_let_go(WpeChild *c)
{
 if (c->terminal_hold > 0)
  close(c->terminal_hold);
 c->terminal_hold = 0;
}

/**
 * wpe_child_prepare_words - In the parent, before the fork: the bytes the
 * child carries and the pipe it reports on.
 * @spec: the child; @w: receives the words, @w->report_wr the child's end of
 * the pipe; @report_rd: receives the editor's end.
 * Return: 0, or -1 with nothing held and errno set (ENOMEM, or the pipe's).
 */
static int wpe_child_prepare_words(const WpeChildSpec *spec, WpeChildWords *w,
                                   int *report_rd)
{
 if (wpe_child_words_make(spec, w) < 0)
  return(-1);
 if (wpe_child_report_open(report_rd, &w->report_wr) < 0)
 {
  int err = errno;

  wpe_child_words_free(w);
  errno = err;
  return(-1);
 }
 return(0);
}

/**
 * wpe_child_slot_fill - What the slot and the caller's record hold of a child
 * just started.  SIGCHLD held.
 * @w: its slot; @c: the caller's record; @spec: the start; @pid: the child;
 * @report_rd: the editor's end of the report pipe.
 */
static void wpe_child_slot_fill(WpeChildSlot *w, WpeChild *c,
                                const WpeChildSpec *spec, pid_t pid,
                                int report_rd)
{
 w->report_rd = report_rd;
 w->report_norun = spec->outcome_from_report;
 c->pid = pid;
 c->leads_group = wpe_child_spec_leads_group(spec);
 w->child = c;
 w->what = spec->what;
 w->group = c->leads_group;
 w->pid = pid;
}

/**
 * wpe_child_start_forked - After the fork, in the editor: what only the child
 * needs is let go of, for it has its own copy.
 * @w: the words; @kv: the pair of the group's keeper.
 */
static void wpe_child_start_forked(WpeChildWords *w, int *kv)
{
 wpe_child_words_free(w);
 close(w->report_wr);
 wpe_child_keeper_forked(kv);
}

/**
 * wpe_child_start - Start a program for the editor, its end watched.
 * @spec: what to run and how; @c: receives the process and its descriptors
 * (the caller's, valid until the end is reported); @ended: called once,
 * from the loop, when it has ended; @data: handed to @ended.
 *
 * SIGCHLD is held from before the fork until the child has its slot, so its
 * end, however soon it comes, is reported with its own status, however many
 * other children end at the same moment.  When no slot is free, or the loop
 * has no room for the wake pipe, nothing is started and the status row says
 * so.
 * Return: 0, or -1 with nothing left running.
 */
int wpe_child_start(const WpeChildSpec *spec, WpeChild *c,
                    WpeChildEndedFn ended, void *data)
{
 int p[WPE_CHILD_P_N][2];
 WpeChildPty t;
 WpeChildKeep keep;
 WpeChildWords words;
 WpeChildSlot *w;
 sigset_t saved, held;
 const pid_t editor = getpid();
 int report_rd = WPE_CHILD_NO_FD;
 int sv[2], channel;
 int kv[2], keeper_end;
 pid_t pid;

 wpe_child_reset(c);
 c->unstarted_note = spec->contain ? spec->contain->unstarted_note : WPE_CHILD_NOTE_NONE;
 if (wpe_child_unplanned(spec) || wpe_child_unsaid(spec))
 {
  errno = EPERM;
  return(-1);
 }
 WpeChildSignalBlock(&saved);
 if (!wpe_child_room(wpe_child_spec_leads_group(spec)))
  return(wpe_child_refuse(spec, &saved));
 if (wpe_child_tty_prepare(spec, &t) < 0)
  return(wpe_child_tty_start_refused(spec, &saved));
 if (wpe_child_pipes_open(spec, p) < 0)
 {
  wpe_child_pty_close(&t);
  return(wpe_child_start_failed(&saved));
 }
 if (wpe_child_channel_open(spec, sv) < 0)
 {
  wpe_child_pipes_close(p, WPE_CHILD_P_N);
  wpe_child_pty_close(&t);
  return(wpe_child_start_failed(&saved));
 }
 if (wpe_child_prepare_words(spec, &words, &report_rd) < 0)
 {
  wpe_child_channel_close(sv);
  wpe_child_pipes_close(p, WPE_CHILD_P_N);
  wpe_child_pty_close(&t);
  return(wpe_child_start_failed(&saved));
 }
 wpe_child_keep_list(spec, words.report_wr, &keep);
 channel = sv[1];
 keeper_end = wpe_child_keeper_open(spec, kv);
 wpe_child_fork_gate_close(&held);
 pid = wpe_child_fork_led(spec, c, &t, &keep);
 if (pid == WPE_CHILD_NOT_LED)
  pid = fork();
 if (pid == 0)
  wpe_child_exec(spec, p, &t, &keep, &words, editor, channel, keeper_end);
 wpe_child_fork_gate_open(&held);
 wpe_child_start_forked(&words, kv);
 if (pid < 0)
 {
  wpe_child_channel_close(kv);
  close(report_rd);
  wpe_child_channel_close(sv);
  wpe_child_pipes_close(p, WPE_CHILD_P_N);
  wpe_child_pty_close(&t);
  return(wpe_child_start_failed(&saved));
 }
 if (spec->group == WPE_CHILD_OWN_GROUP)
  setpgid(pid, pid);   /* both sides: the group exists before any signal */
 wpe_child_take_ends(c, p, spec);
 wpe_child_take_pty(c, &t);
 c->ctl_fd = sv[0];
 wpe_child_places_keep(c, spec->contain);
 if (sv[1] != WPE_CHILD_NO_FD)
  close(sv[1]);
 w = wpe_child_slot_take(pid);
 if (!w || !wpe_child_start_rest(spec, pid, &kv[0], words.tag))
 {
  /* Not reached: wpe_child_room took the slot's and the record's room
     before the fork. */
  wpe_child_channel_close(kv);
  close(report_rd);
  kill(-pid, SIGKILL);
  kill(pid, SIGKILL);
  wpe_child_drop_ends(c);
  return(wpe_child_refuse(spec, &saved));
 }
 wpe_child_slot_fill(w, c, spec, pid, report_rd);
 w->child_ended = ended;
 w->child_data = data;
 WpeChildSignalRestore(&saved);
 if (spec->contain)
  wpe_child_hold(c, spec->contain);    /* a held start goes on the loop and returns here at once */
 return(0);
}

/* ---- signalling and ending ----------------------------------------------- */

/**
 * wpe_child_running_slot - The slot of a child that has not been reaped.
 * @c: the child.  SIGCHLD held.
 * Return: the slot, or NULL once the child is gone (its number may then be
 * another process's).
 */
static WpeChildSlot *wpe_child_running_slot(const WpeChild *c)
{
 WpeChildSlot *w = wpe_child_find(c->pid);

 if (!w || w->ended || w->child != c)
  return(NULL);
 return(w);
}

/**
 * wpe_child_signal - Send @sig to the child and the group it leads.
 * @c: the child; @sig: the signal.
 *
 * Nothing is sent once it has been reaped, so a number the system gave to
 * another process is never signalled.
 * Return: 0, or -1 once it has ended.
 */
int wpe_child_signal(WpeChild *c, int sig)
{
 sigset_t saved;
 int ret = -1;

 WpeChildSignalBlock(&saved);
 if (c->pid > 0 && wpe_child_running_slot(c))
 {
  ret = 0;
  /* a supervised child's helper passes the signal to the command's group */
  if (!wpe_child_channel_signal(c, sig) &&
      (!c->leads_group || wpe_procid_kill(-c->pid, sig) < 0))
   (void)wpe_procid_kill(c->pid, sig);
 }
 WpeChildSignalRestore(&saved);
 return(ret);
}

/**
 * wpe_child_signal_pid - Send @sig to the child alone, not its group.
 * @c: the child; @sig: the signal.
 * Return: 0, or -1 once it has ended.
 */
int wpe_child_signal_pid(WpeChild *c, int sig)
{
 sigset_t saved;
 int ret = -1;

 WpeChildSignalBlock(&saved);
 if (c->pid > 0 && wpe_child_running_slot(c))
 {
  ret = 0;
  kill(c->pid, sig);
 }
 WpeChildSignalRestore(&saved);
 return(ret);
}

/**
 * wpe_child_signal_named - Send @sig to a process the child started and
 * named, while the child runs.
 * @c: the child; @pid: the process it named (the graphical editors'
 * debugger script writes down the debugger it runs); @sig: the signal.
 *
 * Pause reaches the debugger itself, not the script around it.  Nothing is
 * sent once the child has ended: the number it wrote down may be another
 * process's by then.
 * Return: 0, or -1 when the child has ended or @pid names nothing.
 */
int wpe_child_signal_named(WpeChild *c, int pid, int sig)
{
 sigset_t saved;
 int ret = -1;

 if (pid <= 0)
  return(-1);
 WpeChildSignalBlock(&saved);
 if (c->pid > 0 && wpe_child_running_slot(c))
  ret = kill(pid, sig);
 WpeChildSignalRestore(&saved);
 return(ret);
}

/**
 * wpe_child_give_up - The ladder's last step: the child did not end even
 * after SIGKILL (it is stuck in the kernel).  The user reads so, its slot is
 * let go (the handler reaps it whenever it ends), and its owner is told.
 * @c: the child.
 */
static void wpe_child_give_up(WpeChild *c)
{
 WpeChildEndedFn ended = NULL;
 void *data = NULL;
 const char *what = NULL;
 WpeChildSlot *w;
 sigset_t saved;

 WpeChildSignalBlock(&saved);
 w = wpe_child_running_slot(c);
 if (w)
 {
  ended = w->child_ended;
  data = w->child_data;
  what = w->what;
  wpe_child_slot_close(w, WPE_CHILD_END_GIVEN_UP, 0);
  wpe_child_wake_off_when_idle();
 }
 WpeChildSignalRestore(&saved);
 if (!w)
  return;
 c->end_stage = WPE_CHILD_END_GIVEN_UP;
 c->pid = 0;
 wpe_child_channel_release(c);
 wpe_child_helper_stream_close(c);
 wpe_child_say(WPE_CHILD_DID_NOT_END_FMT, wpe_child_named(what));
 if (ended)
  ended(c, 0, WPE_CHILD_ENDED_UNKNOWN, data);
}

/**
 * wpe_child_end_signal - Send a signal of the ladder, noting a SIGKILL.
 * @c: the child being ended; @sig: the signal.
 *
 * The owner of a child that ran on after its output closed learns from
 * killed_by_end that its status 137 is the editor's kill, so the user is
 * not told the program died by itself.
 */
static void wpe_child_end_signal(WpeChild *c, int sig)
{
 WpeChildRest *r = wpe_child_rest_find((int)c->pid);

 if (sig == SIGKILL)
  c->killed_by_end = 1;
 if (r && sig != SIGKILL)
  (void)wpe_child_rest_gather(r, sig);
 wpe_child_trace_end_signal(sig, (int)c->pid);
 wpe_child_signal(c, sig);
 if (r && sig == SIGKILL)
  wpe_child_rest_kill_out(r);
 else if (r)
  wpe_child_rest_signal_out(r, sig);
}

/**
 * wpe_child_end_step - The ladder's next step: SIGKILL after the grace,
 * give up after the kill grace.
 * @c: a child being ended.
 */
static void wpe_child_end_step(WpeChild *c)
{
 if (c->pid <= 0)
  return;
 if (c->end_stage == WPE_CHILD_END_KILL)
 {
  wpe_child_give_up(c);
  return;
 }
 c->end_stage = WPE_CHILD_END_KILL;
 if (!wpe_child_kill_left_out())
  wpe_child_end_signal(c, SIGKILL);
 c->end_due_ms = wpe_child_now_ms() + WPE_CHILD_END_KILL_MS;
}

/**
 * wpe_child_in_ladder - The child of slot @w, when it is being ended and
 * not reaped yet (a reaped one is reported first, which ends its ladder).
 * Return: the child, or NULL.
 */
static WpeChild *wpe_child_in_ladder(const WpeChildSlot *w)
{
 WpeChild *c = w->child;

 if (!w->pid || w->ended || !c)
  return(NULL);
 if (c->end_stage != WPE_CHILD_END_POLITE && c->end_stage != WPE_CHILD_END_KILL)
  return(NULL);
 return(c);
}

/**
 * wpe_child_ladder_due - When the earliest step of any ladder is due.
 * Return: that time on wpe_child_now_ms's clock, or 0 when none is.
 */
static long wpe_child_ladder_due(void)
{
 long due = 0;
 WpeChild *c;
 int i;

 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  c = wpe_child_in_ladder(&wpe_child_table[i]);
  if (c && (!due || c->end_due_ms < due))
   due = c->end_due_ms;
 }
 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
 {
  if (wpe_child_rest_timed(&wpe_child_rests[i]) &&
      (!due || wpe_child_rests[i].due_ms < due))
   due = wpe_child_rests[i].due_ms;
 }
 return(due);
}

/**
 * wpe_child_ladder_run - Take the steps that are due.
 * @force: take every ladder's next step now, due or not (the loop had no
 * room for the ladder's timer).
 *
 * A step's callback may start or end other children; each slot is looked at
 * again as it is reached.
 */
static void wpe_child_ladder_run(int force)
{
 long now = wpe_child_now_ms();
 WpeChild *c;
 int i;

 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  c = wpe_child_in_ladder(&wpe_child_table[i]);
  if (c && (force || c->end_due_ms <= now))
   wpe_child_end_step(c);
 }
 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
 {
  if (!wpe_child_rest_timed(&wpe_child_rests[i]))
   continue;
  if (force)
   wpe_child_rest_hurry(&wpe_child_rests[i], now);
  if (wpe_child_rests[i].due_ms <= now)
   wpe_child_rest_step(&wpe_child_rests[i]);
 }
}

/** wpe_child_ladder_tick - The ladder's timer: its steps, then the next. */
static void wpe_child_ladder_tick(void *data)
{
 (void)data;
 wpe_child_ladder_timer = WPE_TIMER_NONE;
 wpe_child_ladder_run(0);
 wpe_child_ladder_rearm();
}

/**
 * wpe_child_ladder_rearm - Set the ladder's timer for the earliest step due.
 *
 * Called whenever a ladder begins, moves or ends.  A loop with no room for
 * the timer has every ladder take its next step now, so a child is never
 * left half-ended; each call moves a ladder one step on, so this ends.
 */
static void wpe_child_ladder_rearm(void)
{
 long due = wpe_child_ladder_due(), ms;

 if (wpe_child_ladder_timer != WPE_TIMER_NONE)
  wpe_timer_del(wpe_child_ladder_timer);
 wpe_child_ladder_timer = WPE_TIMER_NONE;
 if (!due)
  return;
 ms = due - wpe_child_now_ms();
 if (ms < 0)
  ms = 0;
 wpe_child_ladder_timer = wpe_timer_add(ms, 0, wpe_child_ladder_tick, NULL);
 if (wpe_child_ladder_timer > WPE_TIMER_NONE)
  return;
 wpe_child_ladder_timer = WPE_TIMER_NONE;
 wpe_child_ladder_run(1);
 wpe_child_ladder_rearm();
}

/**
 * wpe_child_end - End a child, without waiting for it.
 * @c: the child; @polite_sig: SIGTERM (or another signal that asks it to
 * end), or WPE_CHILD_NO_SIGNAL when the caller already asked on its pipe.
 *
 * Returns at once.  The child gets WPE_CHILD_END_GRACE_MS to end, then
 * SIGKILL to its group, then WPE_CHILD_END_KILL_MS more before the owner is
 * told it did not end.  Its end is reported as usual, by the callback.  A
 * second call during the grace sends SIGKILL now; once SIGKILL is out, a
 * call changes nothing, so a key pressed again and again never gives up on a
 * child the kernel is still ending.
 */
void wpe_child_end(WpeChild *c, int polite_sig)
{
 if (c->pid <= 0)
  return;
 wpe_child_hold_abort(c);            /* a start still held is told to stop before the ladder begins */
 if (c->end_stage == WPE_CHILD_END_KILL)
  return;
 if (c->end_stage != WPE_CHILD_END_NONE)
 {
  wpe_child_end_step(c);
  wpe_child_ladder_rearm();
  return;
 }
 c->end_stage = WPE_CHILD_END_POLITE;
 if (polite_sig != WPE_CHILD_NO_SIGNAL)
  wpe_child_end_signal(c, polite_sig);
 c->end_due_ms = wpe_child_now_ms() + WPE_CHILD_END_GRACE_MS;
 wpe_child_ladder_rearm();
}

/**
 * wpe_child_detached_ended - The callback of a child whose owner has gone:
 * nobody is told, and its record is free again (its pid is 0 already).
 */
static void wpe_child_detached_ended(WpeChild *c, int status, int how,
                                     void *data)
{
 (void)c;
 (void)status;
 (void)how;
 (void)data;
}

/** wpe_child_detached_record - A free record for a child, or NULL. */
static WpeChild *wpe_child_detached_record(void)
{
 int i;

 for (i = 0; i < WPE_CHILD_MAX; i++)
  if (wpe_child_detached[i].pid <= 0)
   return(&wpe_child_detached[i]);
 return(NULL);
}

#ifdef WPE_CHILD_MECHANICS_TEST
#define WPE_CHILD_TEST_FILLER INT_MAX   /* a pid no record of a real child holds */

/**
 * wpe_child_detached_fill_for_test - Make the owner's detached records all
 * look in use, or give them back.
 * @fill: 1 to fill every free record, 0 to free the ones filled.
 *
 * The one way a C test reaches the case no record is free to follow a child
 * whose owner lets go of it, which cannot happen with live slots alone.
 */
void wpe_child_detached_fill_for_test(int fill)
{
 int i;

 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  if (fill && wpe_child_detached[i].pid <= 0)
   wpe_child_detached[i].pid = WPE_CHILD_TEST_FILLER;
  else if (!fill && wpe_child_detached[i].pid == WPE_CHILD_TEST_FILLER)
   wpe_child_detached[i].pid = 0;
 }
}

#define WPE_CHILD_TEST_REST_ID_TOP INT_MAX   /* the ids of filler records count down from here */

/**
 * wpe_child_rest_fill_for_test - Make every free record look like a group
 * whose leader runs, whose end was asked, or that was killed, or give them
 * back.
 * @fill: 1 to fill every free record, 0 to drop the ones filled.
 *
 * The one way a C test makes a full table of groups that may not be dropped
 * (live slots alone cannot make more records than slots).  Fillers hold
 * numbers no process has, and never have a leader gone, so no look closes
 * them and no timer touches them.
 */
void wpe_child_rest_fill_for_test(int fill)
{
 static const int states[] = { WPE_CHILD_REST_LED, WPE_CHILD_REST_ENDING, WPE_CHILD_REST_KILLED };
 WpeChildRest *r;
 int i, n = 0;

 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
 {
  r = &wpe_child_rests[i];
  if (fill && !r->id)
  {
   wpe_child_rest_fill(r, WPE_CHILD_TEST_REST_ID_TOP - n, WPE_CHILD_REST_GROUP,
                       WPE_CHILD_REST_USERS, "a filler");
   r->state = states[n++ % (int)(sizeof states / sizeof states[0])];
  }
  else if (!fill && r->id > WPE_CHILD_TEST_REST_ID_TOP - WPE_CHILD_REST_MAX)
   wpe_child_rest_evict_record(r);
 }
}

/**
 * wpe_child_rest_fill_left_for_test - Make every free record look like a
 * group of @policy that something was left running of, no end asked, or give
 * them back.
 * @fill: 1 to fill every free record, 0 to drop the ones filled; @policy:
 * the WpeChildRestPolicy the fillers have.
 *
 * The one way a C test makes a table full of leftovers of one policy, to see
 * which of them a start may drop to make room.  Fillers hold numbers no
 * process has and no leader gone, so no look closes them.
 */
void wpe_child_rest_fill_left_for_test(int fill, int policy)
{
 WpeChildRest *r;
 int i, n = 0;

 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
 {
  r = &wpe_child_rests[i];
  if (fill && !r->id)
  {
   wpe_child_rest_fill(r, WPE_CHILD_TEST_REST_ID_TOP - n++, WPE_CHILD_REST_GROUP,
                       policy, "a filler");
   r->state = WPE_CHILD_REST_LEFT;
  }
  else if (!fill && r->id > WPE_CHILD_TEST_REST_ID_TOP - WPE_CHILD_REST_MAX)
   wpe_child_rest_evict_record(r);
 }
}

/**
 * wpe_child_rest_open_for_test - Open a record of a group the test names, as
 * if its leader had gone, or drop it.
 * @id: a process group's number the test read from the system (never 0 or
 * below); @want: 1 to open the record, 0 to drop it.
 *
 * The one way a C test makes the owner look at a group it can see but not
 * signal (another user's): the owner's look must keep the record, since a
 * group it may not signal is not an empty one.
 */
void wpe_child_rest_open_for_test(int id, int want)
{
 WpeChildRest *r;

 if (id <= 0)
  return;
 if (!want)
 {
  r = wpe_child_rest_find(id);
  if (r)
   wpe_child_rest_evict_record(r);
  return;
 }
 r = wpe_child_rest_free_record();
 if (!r)
  return;
 wpe_child_rest_fill(r, id, WPE_CHILD_REST_GROUP, WPE_CHILD_REST_USERS, "a foreign group");
 r->leader_gone = 1;
 r->state = WPE_CHILD_REST_LEFT;
}

/**
 * wpe_child_rest_open_ending_for_test - Open a record of a group that ends
 * with the editor, whose leader has gone.
 * @id: the number the test names (never 0 or below).
 *
 * The one way a C test makes the owner hold a record whose number a living
 * program has, as when the system gave a program of the user's the number of a
 * group that had emptied: nothing may be signalled to it.
 */
void wpe_child_rest_open_ending_for_test(int id)
{
 WpeChildRest *r;

 if (id <= 0)
  return;
 r = wpe_child_rest_free_record();
 if (!r)
  return;
 wpe_child_rest_fill(r, id, WPE_CHILD_REST_GROUP, WPE_CHILD_REST_WITH_EDITOR, "a number given again");
 r->leader_gone = 1;
 r->state = WPE_CHILD_REST_LEFT;
}

/** wpe_child_rest_state_name - Where a record is in its life, as one word of the trace. */
static const char *wpe_child_rest_state_name(int state)
{
 switch (state)
 {
 case WPE_CHILD_REST_LED:    return("led");
 case WPE_CHILD_REST_LEFT:   return("left");
 case WPE_CHILD_REST_ENDING: return("ending");
 case WPE_CHILD_REST_KILLED: return("killed");
 default:                    return("unset");
 }
}

/**
 * wpe_child_rest_census_for_test - Count the open records, and trace each
 * with where it is in its life when @say.
 * @say: 1 to trace every open record, 0 to count only.
 *
 * The one way a C test that counts the owner's records knows it begins with
 * none of an earlier row's, and names the ones it finds if not.
 * Return: the number of open records.
 */
int wpe_child_rest_census_for_test(int say)
{
 int i, n = 0;

 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
 {
  if (!wpe_child_rests[i].id)
   continue;
  n++;
  if (say)
   wpe_child_rest_trace(&wpe_child_rests[i], wpe_child_rest_state_name(wpe_child_rests[i].state));
 }
 return(n);
}
#endif /* WPE_CHILD_MECHANICS_TEST */

/**
 * wpe_child_move_descriptors - The record that follows a child now owns the
 * descriptors the owner keeps for it; the original gives them up.
 * @c: the original, whose whole record was just copied.
 *
 * The helper's channel (the polite signal and the exact end) and the stream
 * of the sandbox's own words belong to the owner, not to the caller, and are
 * read and closed through the record the owner follows.  Left in @c as well,
 * the same numbers would be a second owner's: after they close, they name
 * whatever the system opens next.
 */
static void wpe_child_move_descriptors(WpeChild *c)
{
 c->ctl_fd = WPE_CHILD_NO_FD;
 if (!c->helper_stream)
  return;
 c->err_fd = WPE_CHILD_NO_FD;
 c->helper_stream = 0;
}

/**
 * wpe_child_detach - Move a child into one of the owner's own records.
 * @c: the child, its slot's.  SIGCHLD held.
 * Return: the record now followed in its place, or NULL when @c is not
 * followed (or, never in practice, no record is free).
 */
static WpeChild *wpe_child_detach(WpeChild *c)
{
 WpeChildSlot *w = wpe_child_find(c->pid);
 WpeChild *d;

 if (!w || w->child != c)
  return(NULL);
 d = wpe_child_detached_record();
 if (!d)
  return(NULL);
 *d = *c;
 d->terminal_hold = 0;      /* stays the caller's, who reads the terminal */
 wpe_child_move_descriptors(c);
 w->child = d;
 w->child_ended = wpe_child_detached_ended;
 w->child_data = NULL;
 return(d);
}

/**
 * wpe_child_kill_unfollowed - End a child at once when no record of the
 * owner's can follow it any more.
 * @c: the child, its slot's.
 *
 * Never reached while every record in use is a live slot's (a child being
 * detached holds a slot of its own, so one is always free), but a child the
 * owner could not follow must not be left running unseen: SIGKILL to it and
 * its group, its slot closed, and its group's record, which stays open until
 * a look finds the group empty, holds the kill grace.  A leader the handler
 * has reaped already receives no signal from its slot, so the group is
 * killed through its record, after the slot is closed: the record, not the
 * leader, is what reaches the members.  A child whose slot the owner no
 * longer follows as @c gets no signal at all: its number may be another
 * program's by now.  The ladder's callback is never called.
 */
static void wpe_child_kill_unfollowed(WpeChild *c)
{
 WpeChildRest *r;
 WpeChildSlot *w;
 sigset_t saved;
 int id = c->pid;

 wpe_child_signal(c, SIGKILL);
 WpeChildSignalBlock(&saved);
 w = wpe_child_find(id);
 if (w && w->child == c)
 {
  wpe_child_slot_close(w, WPE_CHILD_END_KILL, wpe_child_now_ms() + WPE_CHILD_END_KILL_MS);
  wpe_child_wake_off_when_idle();
  r = wpe_child_rest_find(id);
  if (r)
   wpe_child_rest_kill_now(r);
 }
 else
  wpe_child_trace_note("child not signalled: the editor no longer follows it, "
                       "so its number may be another program's");
 WpeChildSignalRestore(&saved);
 wpe_child_stop_ladder(c);
 wpe_child_channel_release(c);
 wpe_child_helper_stream_close(c);
 c->pid = 0;
}

/**
 * wpe_child_end_detached - End a child whose owner is going away, without
 * waiting for it.
 * @c: the child; @polite_sig: as for wpe_child_end.
 *
 * The owner frees @c at once (a language server's session when the user
 * opens another file, the build server's at the end of a Scala debug
 * session): the end goes on in a record of the owner's, on the same ladder,
 * and nobody is called back; "<what> did not end" is still said.  @c holds
 * no process afterwards.  The helper's channel and the stream of the sandbox's
 * words go with the record that follows the child (the polite signal still
 * reaches the command, and the stream is read into the trace at the end), so
 * @c holds none of them; the pipes of the child's own input and output are
 * the caller's to close.
 */
void wpe_child_end_detached(WpeChild *c, int polite_sig)
{
 WpeChild *d;
 sigset_t saved;

 if (c->pid <= 0)
  return;
 wpe_child_hold_abort(c);            /* the record is copied below: its watch must not follow the copy */
 WpeChildSignalBlock(&saved);
 d = wpe_child_detach(c);
 WpeChildSignalRestore(&saved);
 if (!d)
 {
  wpe_child_kill_unfollowed(c);
  return;
 }
 c->pid = 0;
 c->end_stage = WPE_CHILD_END_NONE;
 if (d->end_stage == WPE_CHILD_END_NONE)
  wpe_child_end(d, polite_sig);
 else
  wpe_child_ladder_rearm();
}

/**
 * wpe_child_rest_ask - Ask what a group left running to end, on the ladder.
 * @r: an open record of a group; @polite_sig: as for wpe_child_end.
 *
 * Nothing left: the record closes and nothing is signalled.  The first ask
 * sends the polite signal and starts the grace; a second during the grace
 * sends SIGKILL now; once SIGKILL is out a call changes nothing, so a key
 * pressed again and again never leaves the group half ended.
 */
static void wpe_child_rest_ask(WpeChildRest *r, int polite_sig)
{
 if (r->state == WPE_CHILD_REST_KILLED)
  return;
 if (wpe_child_rest_look_one(r))
  return;
 if (r->state == WPE_CHILD_REST_ENDING)
 {
  wpe_child_rest_kill_now(r);
  wpe_child_ladder_rearm();
  return;
 }
 if (polite_sig != WPE_CHILD_NO_SIGNAL)
  wpe_child_rest_signal(r, polite_sig);
 wpe_child_rest_note_ask(r, wpe_child_now_ms() + WPE_CHILD_END_GRACE_MS);
 wpe_child_ladder_rearm();
}

/**
 * wpe_child_rest_end - End what is left of a group the editor started, whose
 * leader has ended or runs.
 * @id: the process ID of a child started here that led its group;
 * @polite_sig: as for wpe_child_end.
 *
 * A shell the assistant ran has exited, but a command it put in the
 * background still holds the output the editor reads: at the command's
 * deadline the rest of the group gets the polite signal now and SIGKILL when
 * the grace is over, on the same ladder as any child, so the tool step ends
 * and nothing the command started is left.  A group with nobody left needs
 * nothing.  A number the editor holds no open record for is not signalled,
 * whatever group it names: only a group the editor started is its to end.
 * A leader that still runs is ended with wpe_child_end; this reaches the
 * group around it.
 */
void wpe_child_rest_end(int id, int polite_sig)
{
 WpeChildRest *r = wpe_child_rest_find(id);

 if (r)
  wpe_child_rest_ask(r, polite_sig);
}

/**
 * wpe_child_rest_ends_with_editor - Is the record one whose leftover the
 * editor's own end asks to end, on the ladder?
 * @r: a record.
 *
 * What an assistant command's background job or a helper's leftover left
 * running after its leader ended: not the user's program's leftover, and not
 * what others share.
 */
static int wpe_child_rest_ends_with_editor(const WpeChildRest *r)
{
 if (r->id <= 0 || r->kind != WPE_CHILD_REST_GROUP || r->state != WPE_CHILD_REST_LEFT)
  return(0);
 return(r->policy == WPE_CHILD_REST_WITH_LEADER || r->policy == WPE_CHILD_REST_WITH_EDITOR);
}

/**
 * wpe_child_rest_end_all - The editor's end: ask everything that must not
 * outlive the editor to end, on the ladder.
 * @polite_sig: as for wpe_child_end.
 *
 * Every group an assistant command left running gets the polite signal now
 * and SIGKILL when the grace is over, so wpe_child_ending() counts them and
 * the editor's bounded wait covers them: the user quits, and what the model
 * started in the background is gone a moment later, one that ignores the
 * polite signal included.  What the user's own programs left, and what
 * others share, is not touched.
 */
void wpe_child_rest_end_all(int polite_sig)
{
 int i;

 wpe_child_rest_look_all();
 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
 {
  if (wpe_child_rest_ends_with_editor(&wpe_child_rests[i]))
   wpe_child_rest_ask(&wpe_child_rests[i], polite_sig);
 }
}

/**
 * wpe_child_rest_of_commands - How many programs did the assistant's ended commands leave running?
 *
 * What the user gets: a command that put something in the background is over,
 * and what it left still writes in his folder until the editor ends.  Whoever
 * says that the assistant is done, or lists what it changed, asks here first.
 * Return: the number of groups that still live; what the user's own programs left is not counted.
 */
int wpe_child_rest_of_commands(void)
{
 int i, n = 0;

 wpe_child_rest_look_all();
 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
  if (wpe_child_rests[i].policy == WPE_CHILD_REST_WITH_EDITOR &&
      (wpe_child_rest_ends_with_editor(&wpe_child_rests[i]) || wpe_child_rest_is_ending(&wpe_child_rests[i])))
   n++;
 return(n);
}

/**
 * wpe_child_rest_look - Close the record of every group that has emptied.
 *
 * Done by the editor's own end before it ends what is left: a group whose
 * last member went since the last look is no longer the editor's, and its
 * number may already name another group, so nothing is signalled by it.
 */
void wpe_child_rest_look(void)
{
 wpe_child_rest_look_all();
}

/**
 * wpe_child_rest_kill_commands - The editor's end: SIGKILL to every command
 * that carries a word of its own and still runs, and to what it started.
 *
 * What the user gets: he closes the terminal while a command of the assistant
 * runs, and a program it put in a session of its own is gone with it.  The
 * kill of the handlers cannot look for such a program, so the end that runs
 * in order does it just before.  Closes the record of every group that has
 * emptied first (wpe_child_rest_look).  Not for a handler.
 */
void wpe_child_rest_kill_commands(void)
{
 int i;

 wpe_child_rest_look();
 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
 {
  WpeChildRest *r = &wpe_child_rests[i];

  if (r->id > 0 && r->tag[0] && wpe_child_rest_ended_with_editor(r->policy, r->state))
   wpe_child_rest_signal(r, SIGKILL);
 }
}

/**
 * wpe_child_rest_gone - Is nothing of the group the editor started left?
 * @id: the process ID of a child started here that led its group.
 *
 * Looks once, so a group that emptied since the last look closes its record.
 * Return: 1 when the editor holds no open record for @id any more.
 */
int wpe_child_rest_gone(int id)
{
 WpeChildRest *r = wpe_child_rest_find(id);

 if (!r)
  return(1);
 if (!r->leader_gone)
  return(0);
 return(wpe_child_rest_look_one(r));
}

#define WPE_CHILD_NAMED_OTHER_FMT "child named id=%ld -> not signalled: its number is another process's, or its start cannot be read"

/** wpe_child_named_left_alone - Trace that a named process was sent nothing: @pid, its number. */
static void wpe_child_named_left_alone(long pid)
{
 char line[WPE_CHILD_LINE_MAX];

 if (!wpe_child_trace_hook)
  return;
 (void)WPE_FMT_SHOWN(line, WPE_CHILD_NAMED_OTHER_FMT, pid);
 wpe_child_trace_hook(line);
}

/**
 * wpe_child_end_named - End a process the editor did not start but was
 * told about, without waiting for it.
 * @mark: the process a child named (a debug adapter's program, from its
 * `process` event), marked when it was named; @polite_sig: as for wpe_child_end, WPE_CHILD_NO_SIGNAL
 * when the child was already asked to end it.
 *
 * Quit of a debug session whose adapter does not end the program it was
 * told to end: the program gets the polite signal, then SIGKILL when
 * WPE_CHILD_END_GRACE_MS is over, on the same ladder as the editor's own
 * children, so it does not run on after the session (or after the editor).
 * Only that process is signalled, never its group: it may share one with a
 * server other editors use.  One that has ended needs nothing, and neither
 * init nor the editor itself is ever signalled, whatever a child says.  The
 * program is not the editor's child, so its number can be another program's
 * by now: that one is left alone (wpe_procid_hold_marked).
 */
void wpe_child_end_named(const WpeProcidMark *mark, int polite_sig)
{
 int pid = (int)mark->pid;
 WpeChildRest *r;
 long now;
 int held;

 if (pid <= WPE_CHILD_INIT_PID || pid == (int)getpid() || kill(pid, 0) != 0)
  return;
 held = wpe_procid_hold_marked(mark);
 if (held == WPE_PROCID_ANOTHER)
 {
  wpe_child_named_left_alone(mark->pid);
  return;
 }
 if (polite_sig != WPE_CHILD_NO_SIGNAL)
  (void)wpe_procid_signal_marked(mark, held, polite_sig);
 r = wpe_child_rest_open_named(mark, held, NULL);
 if (!r)
 {
  (void)wpe_procid_signal_marked(mark, held, SIGKILL);
  if (held >= 0)
   close(held);
  return;
 }
 now = wpe_child_now_ms();
 wpe_child_rest_note_ask(r, now + WPE_CHILD_END_GRACE_MS);
 wpe_child_ladder_rearm();
}

/**
 * wpe_child_wake_fd - The descriptor that turns readable when a followed
 * child has ended.
 *
 * For a caller that reads it beside the command's output, so the status still
 * comes only from the SIGCHLD handler, whose end the loop reports.
 * Return: the descriptor, or WPE_CHILD_NO_FD when none was made.
 */
int wpe_child_wake_fd(void)
{
 return(wpe_child_wake_rd);
}

/**
 * wpe_child_owes_end_to_group - Has the slot's leader been reaped, its end
 * not yet reported, with its group's end still to be carried out?
 * @w: a slot.
 *
 * The gap between the handler's reap and the loop's report: the leader is
 * gone, so no ladder of its own runs, and its group's record has not met
 * its leader's end yet, so it does not say "ending" either.  The end is
 * still owed when the group has someone left and either an end was asked of
 * the leader (the report will carry it on to the group) or the start's policy
 * ends the group with its leader.  Without this a quit in the gap would find
 * nothing ending and leave that group running.
 * Return: 1 when the editor's own end must still wait for this slot's group.
 */
static int wpe_child_owes_end_to_group(const WpeChildSlot *w)
{
 WpeChildRest *r;
 const WpeChild *c = w->child;

 if (!w->pid || !w->ended)
  return(0);
 r = wpe_child_rest_find(w->pid);
 if (!r || wpe_child_rest_empty(r))
  return(0);
 if (c && (c->end_stage == WPE_CHILD_END_POLITE || c->end_stage == WPE_CHILD_END_KILL))
  return(1);
 return(r->policy == WPE_CHILD_REST_WITH_LEADER);
}

/**
 * wpe_child_ending - How many children are being ended and not gone yet.
 *
 * The editor's own end waits, within its bound, until this is 0, so a
 * language server or a build server that ignores SIGTERM does not outlive
 * the editor.
 * Return: the number of ladders still running, groups whose rest is still
 * to be killed included, and groups of a leader reaped but not yet reported
 * whose end is owed.  A group that has emptied since is looked at first
 * and does not count, so the wait ends the moment nothing is left.  Each
 * group counts once: through its leader's slot until the report, through its
 * record after it.
 */
int wpe_child_ending(void)
{
 int i, n = 0;

 wpe_child_rest_look_all();
 for (i = 0; i < WPE_CHILD_MAX; i++)
 {
  if (wpe_child_in_ladder(&wpe_child_table[i]) ||
      wpe_child_owes_end_to_group(&wpe_child_table[i]))
   n++;
 }
 for (i = 0; i < WPE_CHILD_REST_MAX; i++)
 {
  if (wpe_child_rest_is_ending(&wpe_child_rests[i]))
   n++;
 }
 return(n);
}

/**
 * wpe_child_release - Let go of a child the caller no longer cares about:
 * its callback never comes and the caller's record may be freed at once.
 * @c: the child.
 *
 * The child stays followed in one of the owner's records: it is still reaped
 * when it ends, what its group leaves is still decided at its end, and the
 * editor's own end still reaches it, so closing a debug session or giving up
 * on a build step never leaves a program the editor has lost track of.  An
 * end already asked goes on.  Nobody reads what it reports about its start
 * any more, so the editor's end of that pipe is closed now.
 */
void wpe_child_release(WpeChild *c)
{
 WpeChild *d;
 WpeChildSlot *w;
 sigset_t saved;

 if (c->pid <= 0)
  return;
 /* The descriptors go first: the record that follows the child (a copy of
    @c) must carry none, or it would later read or close a number that by
    then belongs to someone else. */
 wpe_child_channel_release(c);
 wpe_child_helper_stream_close(c);
 WpeChildSignalBlock(&saved);
 w = wpe_child_find(c->pid);
 d = wpe_child_detach(c);
 if (d && w)
  wpe_child_slot_report_close(w);
 WpeChildSignalRestore(&saved);
 if (!d)
 {
  wpe_child_kill_unfollowed(c);
  return;
 }
 c->pid = 0;
 c->end_stage = WPE_CHILD_END_NONE;
 wpe_child_ladder_rearm();
}

/**
 * wpe_child_ended - Has the child ended?  Never waits.
 * @c: the child; @status: receives its wait status when known.
 * Return: WPE_CHILD_RUNS, WPE_CHILD_ENDED, or WPE_CHILD_ENDED_UNKNOWN once
 * its end has been reported (pid is 0).
 */
int wpe_child_ended(const WpeChild *c, int *status)
{
 if (c->pid <= 0)
  return(WPE_CHILD_ENDED_UNKNOWN);
 return(WpeChildEnded(c->pid, status));
}

/* ---- short commands, waited for on the loop ------------------------------ */

#define WPE_CAPTURE_CHUNK        4096    /* what one read takes */
#define WPE_CAPTURE_KILL_WAIT_MS (WPE_CHILD_END_KILL_MS + 500)
#define WPE_CAPTURE_WHAT         "a command"
#define WPE_CAPTURE_STATUS_LOST  (-1)    /* the end was reported without one */
/* A command still running after this long is named on the status row with
   its deadline, so the user knows what the editor waits for and how long. */
#define WPE_CAPTURE_SLOW_MS      1000L
#define WPE_CAPTURE_SLOW_FMT     "Waiting for %s (at most %ld s)"
#define WPE_CAPTURE_STOPPED_FMT  "Esc: stopped waiting for %s"
/* Whether a wait takes the user's Esc (a command the user started) or leaves
   it queued (a probe the editor made on its own). */
#define WPE_CAPTURE_ASKS_ESC     0
#define WPE_CAPTURE_IGNORES_ESC  1
#define WPE_MS_PER_S             1000L

/* The display, while a command is waited for: the descriptor the loop must
   not wake for (the console's keyboard) and what answers the window's
   repaint and resize events.  Unset until the display is open. */
static int (*wpe_capture_quiet_fd_hook)(void);
static void (*wpe_capture_serve_hook)(void);
static int (*wpe_capture_cancel_hook)(void);

/**
 * wpe_child_capture_display_set - Tell the owner how the display is served
 * while it waits for a short command.
 * @quiet_fd: the descriptor whose input stays queued for the editor (the
 * console's keyboard), or NULL; @serve: answers the window's repaint and
 * resize events, or NULL; @cancel_asked: non-zero once the user pressed the
 * key that stops the wait (Esc), or NULL when the display has none.
 *
 * Set once the display is open, so a window covered or resized while the
 * editor waits for the print command or a manual page is drawn again at
 * once, a key typed meanwhile is read by the editor afterwards, and Esc
 * ends the command instead of leaving the user to wait out its deadline.
 */
void wpe_child_capture_display_set(int (*quiet_fd)(void), void (*serve)(void),
                                   int (*cancel_asked)(void))
{
 wpe_capture_quiet_fd_hook = quiet_fd;
 wpe_capture_serve_hook = serve;
 wpe_capture_cancel_hook = cancel_asked;
}

/* The command being waited for.  Only the innermost one is asked about: a
   wait is entered and left in order. */
typedef struct {
 WpeChild child;
 int ended;                      /* the owner reported the end */
 int status;                     /* its wait status, or _STATUS_LOST */
 int eof;                        /* the output pipe was read to its end */
 int cancelled;                  /* the user stopped the wait */
 int killed;                     /* ended by the editor: only its end is waited for */
 int deaf;                       /* the user did not start it: Esc is not asked */
 char *out;                      /* where its output goes, or NULL */
 size_t max, len;
 const char *what;               /* names it on the status row */
} WpeCapture;

static WpeCapture *wpe_capture_now;

/**
 * wpe_capture_read - Take what the command has written so far.
 * @cap: the command.
 *
 * Output past the room given is read and dropped, so the command is never
 * left blocked on a full pipe.
 */
static void wpe_capture_read(WpeCapture *cap)
{
 char dropped[WPE_CAPTURE_CHUNK];
 char *dst;
 size_t room;
 ssize_t n;

 for (;;)
 {
  dst = dropped;
  room = sizeof dropped;
  if (cap->out && cap->len + 1 < cap->max)
  {
   dst = cap->out + cap->len;
   room = cap->max - 1 - cap->len;
  }
  n = read(cap->child.out_fd, dst, room);
  if (n < 0 && errno == EINTR)
   continue;
  if (n <= 0)
  {
   cap->eof = (n == 0);
   return;
  }
  if (dst != dropped)
   cap->len += (size_t)n;
 }
}

/** wpe_capture_on_readable - The loop: the command wrote, or closed its output. */
static void wpe_capture_on_readable(int fd, void *data)
{
 WpeCapture *cap = data;

 wpe_capture_read(cap);
 if (cap->eof)
  wpe_fd_del(fd);
}

/** wpe_capture_on_end - The owner: the command ended. */
static void wpe_capture_on_end(WpeChild *c, int status, int how, void *data)
{
 WpeCapture *cap = data;

 (void)c;
 if (cap->child.out_fd >= 0 && !cap->eof)
  wpe_capture_read(cap);   /* all it wrote before it ended is in the pipe */
 cap->status = (how == WPE_CHILD_ENDED) ? status : WPE_CAPTURE_STATUS_LOST;
 cap->ended = 1;
}

/** wpe_capture_has_ended - The wait's condition: the command ended, or the
 * user stopped waiting for it before the editor ended it. */
static int wpe_capture_has_ended(void)
{
 if (wpe_capture_now->ended)
  return(1);
 return(wpe_capture_now->cancelled && !wpe_capture_now->killed);
}

/**
 * wpe_capture_serve - What the wait does whenever the display has an event
 * for the editor: answer the window's repaints, then look for the key that
 * stops the wait.
 */
static void wpe_capture_serve(void)
{
 wpe_capture_serve_hook();
 if (wpe_capture_now->killed || wpe_capture_now->deaf ||
     !wpe_capture_cancel_hook)
  return;
 if (wpe_capture_cancel_hook())
  wpe_capture_now->cancelled = 1;
}

/* What wpe_fd_wait_serving calls to serve the display. */
typedef void (*WpeCaptureServe)(void);

/**
 * wpe_capture_display_server - What serves the display during the wait:
 * wpe_capture_serve, or NULL while no display is served (the console, or
 * before the window is open).
 */
static WpeCaptureServe wpe_capture_display_server(void)
{
 if (!wpe_capture_serve_hook)
  return(NULL);
 return(wpe_capture_serve);
}

/**
 * wpe_capture_spec - The spec of a short command: no input, errors with the
 * output (the version of a Java is written on its stderr), or its output
 * into a file.
 *
 * Every command made here is one the editor asked for its own use (a print
 * command, a manual page, an unpacker, a probe of a tool), and the kinds of
 * start plan that reach this function are all of that sort, so nothing of
 * it outlives the answer: what it left in its group is ended at its end.
 */
static void wpe_capture_spec(WpeChildSpec *spec, const struct WpeStartPlan *plan,
                             char *const argv[], const char *path, const char *what)
{
 memset(spec, 0, sizeof *spec);
 spec->argv = argv;
 spec->plan = plan;
 if (plan)
  spec->origin = WPE_CHILD_ORIGIN_USER;
 spec->rest = WPE_CHILD_REST_WITH_LEADER;
 spec->reach = WPE_CHILD_REACH_GROUP;
 spec->io = WPE_CHILD_IO_PIPES;
 spec->group = WPE_CHILD_OWN_SESSION;
 spec->stdin_null = 1;
 spec->stdout_path = path;
 spec->stderr_to_stdout = (path == NULL);
 spec->stderr_to_null = (path != NULL);
 spec->side_pty_slave = WPE_CHILD_NO_FD;
 spec->tty_fd = WPE_CHILD_NO_FD;
 spec->what = what ? what : WPE_CAPTURE_WHAT;
}

/**
 * wpe_capture_begin - Start the command and watch its output.
 * @cap: the command's record; @spec: what to run.
 * Return: 0, or -1 with nothing left running.
 */
static int wpe_capture_begin(WpeCapture *cap, const WpeChildSpec *spec)
{
 if (wpe_child_start(spec, &cap->child, wpe_capture_on_end, cap) < 0)
  return(-1);
 if (cap->child.out_fd < 0)
  return(0);
 if (wpe_fd_add(cap->child.out_fd, POLLIN, wpe_capture_on_readable, cap) < 0)
 {
  wpe_child_end_detached(&cap->child, SIGKILL);
  close(cap->child.out_fd);
  return(-1);
 }
 return(0);
}

/**
 * wpe_capture_serve_until - Wait on the loop, the display served, until the
 * command ends or @ms have passed.
 * @cap: the command; @ms: the longest this part of the wait takes.
 * Return: 1 when the command has ended or the user stopped the wait, else 0.
 */
static int wpe_capture_serve_until(WpeCapture *cap, long ms)
{
 int quiet_fd = -1;

 if (wpe_capture_quiet_fd_hook)
  quiet_fd = wpe_capture_quiet_fd_hook();
 wpe_fd_wait_serving(wpe_capture_has_ended, cap->what, quiet_fd,
                     wpe_capture_display_server(), ms);
 return(wpe_capture_has_ended());
}

/**
 * wpe_capture_kill - End the command now and wait, bounded, for its end to
 * be reported, so its status says how it ended.
 */
static void wpe_capture_kill(WpeCapture *cap)
{
 wpe_child_end(&cap->child, SIGKILL);
 cap->killed = 1;
 wpe_capture_serve_until(cap, WPE_CAPTURE_KILL_WAIT_MS);
}

/**
 * wpe_capture_verdict - The wait is over before the deadline: the command
 * ended by itself, or the user stopped it, and then it is ended now.
 *
 * The user who pressed Esc reads on the status row that the wait was
 * stopped, so the editor's silence afterwards is not taken for a failure
 * of the command.
 * Return: WPE_CAPTURE_ENDED or WPE_CAPTURE_CANCELLED.
 */
static int wpe_capture_verdict(WpeCapture *cap)
{
 if (cap->ended)
  return(WPE_CAPTURE_ENDED);
 wpe_capture_kill(cap);
 wpe_child_say(WPE_CAPTURE_STOPPED_FMT, wpe_child_named(cap->what));
 return(WPE_CAPTURE_CANCELLED);
}

/**
 * wpe_capture_say_slow - Name the command the editor is waiting for, and
 * the most it will wait, on the status row.
 * @cap: the command; @deadline_ms: its deadline; @say: the hook the line goes
 * to: the one that says it, or the one that takes it back when the wait ends.
 */
static void wpe_capture_say_slow(const WpeCapture *cap, long deadline_ms, void (*say)(const char *line))
{
 char line[WPE_CHILD_LINE_MAX];

 if (!say)
  return;
 snprintf(line, sizeof line, WPE_CAPTURE_SLOW_FMT, cap->what,
          (deadline_ms + WPE_MS_PER_S - 1) / WPE_MS_PER_S);
 say(line);
}

/**
 * wpe_capture_wait - Wait on the loop until the command ends or the deadline
 * comes; at the deadline, end it.
 * @cap: the command; @deadline_ms: as wpe_child_capture.
 *
 * A command that answers at once is waited for without a word; one that
 * takes longer is named on the status row with its deadline, so the user
 * reads why the editor does not take keys yet and for how long at most; the
 * line is taken back when the wait is over, however it ended.
 * Esc, on a display that has it, ends the command at once.
 * Return: WPE_CAPTURE_ENDED, WPE_CAPTURE_CANCELLED or WPE_CAPTURE_TIMED_OUT.
 */
static int wpe_capture_wait(WpeCapture *cap, long deadline_ms)
{
 long first = deadline_ms;
 int in_time;

 wpe_capture_now = cap;
 if (first > WPE_CAPTURE_SLOW_MS)
  first = WPE_CAPTURE_SLOW_MS;
 if (wpe_capture_serve_until(cap, first))
  return(wpe_capture_verdict(cap));
 if (deadline_ms > first)
 {
  wpe_capture_say_slow(cap, deadline_ms, wpe_child_say_hook);
  in_time = wpe_capture_serve_until(cap, deadline_ms - first);
  wpe_capture_say_slow(cap, deadline_ms, wpe_child_say_over_hook);
  if (in_time)
   return(wpe_capture_verdict(cap));
 }
 wpe_capture_kill(cap);
 return(WPE_CAPTURE_TIMED_OUT);
}

/**
 * wpe_capture_finish - Release the command's descriptors and record.
 * @cap: the command, ended or given up on.
 *
 * One given up on is released, so the owner never calls back into a record
 * that is gone and still follows the command until it ends.  Its output is
 * unwatched even when it was read to its end: the report of the command's end
 * reads it too, and the loop would call back into the record that is gone.
 */
static void wpe_capture_finish(WpeCapture *cap)
{
 if (!cap->ended)
  wpe_child_release(&cap->child);
 if (cap->child.out_fd >= 0)
 {
  wpe_fd_del(cap->child.out_fd);
  close(cap->child.out_fd);
 }
 if (cap->out && cap->max)
  cap->out[cap->len] = '\0';
}

/**
 * wpe_capture_run_as - Run one short command and wait for it on the loop.
 * @plan: the start plan of a command the user started, or NULL;
 * @contain: how an assistant's command is held (we_contain.c), or NULL: only
 * one of the two is set;
 * @cwd: the folder it runs in, or NULL for the editor's;
 * @path: where its output goes as a file, or NULL to read it into @out.
 * Return: WPE_CAPTURE_*; the rest as wpe_child_capture.
 */
static int wpe_capture_run_as(const struct WpeStartPlan *plan, const WpeChildContain *contain,
                              const char *cwd,
                              char *const argv[], const char *path, char *out, size_t max,
                              long deadline_ms, int *status, const char *what, int deaf)
{
 WpeCapture cap, *outer = wpe_capture_now;
 WpeChildSpec spec;
 int result;

 memset(&cap, 0, sizeof cap);
 cap.out = out;
 cap.max = max;
 cap.deaf = deaf;
 cap.status = WPE_CAPTURE_STATUS_LOST;
 if (out && max)
  out[0] = '\0';
 wpe_capture_spec(&spec, plan, argv, path, what);
 spec.cwd = cwd;
 if (contain)
 {
  spec.origin = WPE_CHILD_ORIGIN_AI;
  spec.contain = contain;
 }
 cap.what = spec.what;
 if (wpe_capture_begin(&cap, &spec) < 0)
  return(WPE_CAPTURE_NOT_STARTED);
 result = wpe_capture_wait(&cap, deadline_ms);
 wpe_capture_finish(&cap);
 wpe_capture_now = outer;
 if (status)
  *status = cap.status;
 return(result);
}

/** wpe_capture_run - wpe_capture_run_as for a command the user started, or a plain one. */
static int wpe_capture_run(const struct WpeStartPlan *plan, char *const argv[],
                           const char *path, char *out, size_t max, long deadline_ms,
                           int *status, const char *what, int deaf)
{
 return(wpe_capture_run_as(plan, NULL, NULL, argv, path, out, max, deadline_ms, status, what,
                           deaf));
}

/* ---- a short command of the editor's own that nobody waits for ----------------
   The sandbox's probe is a program of its own (the editor started in its probe
   mode) that starts a dozen others one after the other.  A screen that must not
   wait for it starts it here and goes on: the loop takes its output as it comes
   and tells the caller when it ended.  The program is the owner's child like any
   other: the system ends it with the editor where it can, the owner's ladder
   ends it when the editor ends. */

typedef struct {
 WpeCapture cap;                 /* the command; cap.out is the answer's buffer, owned here */
 WpeChildAsyncFn done;           /* told once when it ended */
 void *data;
 int limit_timer;                /* ends it when its time is over, or WPE_ASYNC_NO_TIMER */
} WpeAsyncCapture;

#define WPE_ASYNC_NO_TIMER (-1)

/**
 * wpe_async_on_limit - The command's time is over: end it.  Its end is reported
 * to wpe_async_on_end like any other, with the status of a killed program.
 */
static void wpe_async_on_limit(void *data)
{
 WpeAsyncCapture *a = data;

 a->limit_timer = WPE_ASYNC_NO_TIMER;
 wpe_child_end(&a->cap.child, SIGKILL);
}

/**
 * wpe_async_on_end - The owner: the command ended.  Release it, then tell the caller.
 */
static void wpe_async_on_end(WpeChild *c, int status, int how, void *data)
{
 WpeAsyncCapture *a = data;
 WpeChildAsyncFn done = a->done;
 void *done_data = a->data;
 char *out = a->cap.out;
 size_t len;
 int final;

 if (a->limit_timer != WPE_ASYNC_NO_TIMER)
  wpe_timer_del(a->limit_timer);
 wpe_capture_on_end(c, status, how, &a->cap);
 final = a->cap.status;
 wpe_capture_finish(&a->cap);
 len = a->cap.len;
 free(a);
 if (done)
  done(done_data, final, out, len);
 free(out);
}

/**
 * wpe_child_capture_async - Start a short command of the editor's own and go on.
 * @plan: the start plan of the command, which the caller keeps until @done is called;
 * @cwd: the folder it runs in, or NULL for the editor's; @limit_ms: the most time it
 * gets before it is ended, or WPE_CAPTURE_NO_LIMIT;
 * @argv: the command; @max: the most of its output kept (one byte more is the end mark);
 * @what: names it on the status row; @done: called once, from the loop, with the
 * command's wait status (WPE_CAPTURE_STATUS_LOST when it did not end by itself) and its
 * output, which is the caller's only until @done returns; @data: its argument.
 * Return: 0 started, -1 when nothing could be started (nothing left running).
 */
int wpe_child_capture_async(const struct WpeStartPlan *plan, const char *cwd, long limit_ms,
                            char *const argv[], size_t max,
                            const char *what, WpeChildAsyncFn done, void *data)
{
 WpeAsyncCapture *a = calloc(1, sizeof *a);
 WpeChildSpec spec;

 if (!a)
  return(-1);
 a->cap.out = calloc(1, max + 1);
 a->cap.max = max + 1;
 a->cap.status = WPE_CAPTURE_STATUS_LOST;
 a->cap.deaf = 1;
 a->done = done;
 a->data = data;
 a->limit_timer = WPE_ASYNC_NO_TIMER;
 if (!a->cap.out)
 {
  free(a);
  return(-1);
 }
 wpe_capture_spec(&spec, plan, argv, NULL, what);
 spec.die_with_editor = 1;
 spec.cwd = cwd;
 a->cap.what = spec.what;
 if (wpe_child_start(&spec, &a->cap.child, wpe_async_on_end, a) < 0)
 {
  free(a->cap.out);
  free(a);
  return(-1);
 }
 if (limit_ms > WPE_CAPTURE_NO_LIMIT)
  a->limit_timer = wpe_timer_add(limit_ms, 0, wpe_async_on_limit, a);
 if (a->cap.child.out_fd >= 0 &&
     wpe_fd_add(a->cap.child.out_fd, POLLIN, wpe_capture_on_readable, &a->cap) < 0)
 {
  wpe_child_end_detached(&a->cap.child, SIGKILL);   /* the owner reports its end to wpe_async_on_end, which frees */
  return(0);
 }
 return(0);
}

/**
 * wpe_child_probe_contained - Run a short command of the editor's own that
 * asks the system what it can hold (can it make a namespace?), and read
 * what it prints, without taking Esc.
 * @contain: how the probe is held: the assistant's start gate judges it like
 * any other assistant child; @argv, @out, @max, @deadline_ms, @status, @what:
 * as wpe_child_probe.
 *
 * Only we_contain.c asks the system this way.
 * Return: as wpe_child_probe.
 */
int wpe_child_probe_contained(const WpeChildContain *contain, char *const argv[],
                              char *out, size_t max, long deadline_ms, int *status,
                              const char *what)
{
 return(wpe_capture_run_as(NULL, contain, NULL, argv, NULL, out, max, deadline_ms, status, what,
                           WPE_CAPTURE_IGNORES_ESC));
}

/**
 * wpe_child_capture - Run a short command and read what it prints.
 * @argv: the program and its arguments, NULL-ended; no shell is involved;
 * @out: receives its output (errors too), always ended with a NUL;
 * @max: its size; @deadline_ms: the longest the command may take;
 * @status: receives its wait status (WPE_CAPTURE_STATUS_LOST when none);
 * @what: names the command on the status row ("the print command"), or NULL.
 *
 * For what the editor must know before it goes on (the version of the user's
 * Java, the system's font): a program that hangs costs the user the
 * deadline, never the editor.  The editor answers its other work and the
 * window's repaints while it waits, says what it waits for once the command
 * takes longer than a moment, and kills a command still running at the
 * deadline.  There is always a deadline: the keys typed meanwhile wait for
 * the command, so a command without one could hold the editor for ever.  On
 * X11 and Wayland, Esc ends it sooner and the status row says the wait was
 * stopped; the caller then shows no error, for the user chose it.
 * Return: WPE_CAPTURE_ENDED, WPE_CAPTURE_TIMED_OUT, WPE_CAPTURE_CANCELLED or
 * WPE_CAPTURE_NOT_STARTED.
 */
int wpe_child_capture(char *const argv[], char *out, size_t max,
                      long deadline_ms, int *status, const char *what)
{
 return(wpe_capture_run(NULL, argv, NULL, out, max, deadline_ms, status, what,
                        WPE_CAPTURE_ASKS_ESC));
}

/**
 * wpe_child_capture_plan - wpe_child_capture for a command a start plan
 * describes.
 * @plan: the plan, which the child's spec carries; the rest as there.
 * Return: as wpe_child_capture.
 */
int wpe_child_capture_plan(const struct WpeStartPlan *plan, char *const argv[], char *out,
                           size_t max, long deadline_ms, int *status, const char *what)
{
 return(wpe_capture_run(plan, argv, NULL, out, max, deadline_ms, status, what,
                        WPE_CAPTURE_ASKS_ESC));
}

/**
 * wpe_child_probe - Run a short command the user did not start and read
 * what it prints, without taking Esc.
 * @argv, @out, @max, @deadline_ms, @status, @what: as wpe_child_capture.
 *
 * For what the editor asks while it does something else the user did start
 * (the version of a Java before a Scala session, the desktop's font before
 * the window opens): an Esc typed then is meant for that work, so it stays
 * queued and the probe ends at its answer or its deadline only.
 * Return: WPE_CAPTURE_ENDED, WPE_CAPTURE_TIMED_OUT or WPE_CAPTURE_NOT_STARTED.
 */
int wpe_child_probe(char *const argv[], char *out, size_t max,
                    long deadline_ms, int *status, const char *what)
{
 return(wpe_capture_run(NULL, argv, NULL, out, max, deadline_ms, status, what,
                        WPE_CAPTURE_IGNORES_ESC));
}

/**
 * wpe_child_probe_plan - wpe_child_probe for a command a start plan describes.
 * @plan: the plan, which the child's spec carries; the rest as there.
 * Return: as wpe_child_probe.
 */
int wpe_child_probe_plan(const struct WpeStartPlan *plan, char *const argv[], char *out,
                         size_t max, long deadline_ms, int *status, const char *what)
{
 return(wpe_capture_run(plan, argv, NULL, out, max, deadline_ms, status, what,
                        WPE_CAPTURE_IGNORES_ESC));
}

/**
 * wpe_child_probe_plan_in - wpe_child_probe_plan for a command that runs in a folder of its own.
 * @cwd: the folder, or NULL for the editor's; the rest as there.
 *
 * A question to the user's debugger is asked away from their project, so
 * nothing the project holds is read to answer it.
 * Return: as wpe_child_probe.
 */
int wpe_child_probe_plan_in(const struct WpeStartPlan *plan, const char *cwd,
                            char *const argv[], char *out, size_t max, long deadline_ms,
                            int *status, const char *what)
{
 return(wpe_capture_run_as(plan, NULL, cwd, argv, NULL, out, max, deadline_ms, status, what,
                           WPE_CAPTURE_IGNORES_ESC));
}

/**
 * wpe_child_run_to_file - Run a command that writes its output into a file,
 * and wait for it on the loop.
 * @argv: as wpe_child_capture; @path: the file, created or emptied;
 * @deadline_ms, @status, @what: as there.
 *
 * Opening a compressed file or reading a manual page: the editor shows the
 * file or page when the command is done, and the user sees a failure
 * rather than a half-written file taken for the whole.
 * Return: WPE_CAPTURE_*.
 */
int wpe_child_run_to_file(char *const argv[], const char *path,
                          long deadline_ms, int *status, const char *what)
{
 return(wpe_capture_run(NULL, argv, path, NULL, 0, deadline_ms, status, what,
                        WPE_CAPTURE_ASKS_ESC));
}

/**
 * wpe_child_run_to_file_plan - wpe_child_run_to_file for a command a start
 * plan describes.
 * @plan: the plan, which the child's spec carries; the rest as there.
 * Return: as wpe_child_run_to_file.
 */
int wpe_child_run_to_file_plan(const struct WpeStartPlan *plan, char *const argv[],
                               const char *path, long deadline_ms, int *status,
                               const char *what)
{
 return(wpe_capture_run(plan, argv, path, NULL, 0, deadline_ms, status, what,
                        WPE_CAPTURE_ASKS_ESC));
}

/* ---- what a terminal keeps of a program that has ended ----------------- */

#define WPE_LAST_WORDS            "last-words"
#define WPE_LAST_WORDS_ROUNDS     5       /* one loss is the proof */
#define WPE_LAST_WORDS_LIMIT_MS   2000    /* a shell that says one word */
#define WPE_LAST_WORDS_GOT_MAX    64

char *const wpe_child_last_words_argv[] =
 { WPE_STARTPLAN_SHELL, WPE_STARTPLAN_SHELL_OPT, "echo " WPE_LAST_WORDS, NULL };

/**
 * wpe_capture_on_terminal - Run @argv as the leader of the session of the
 * terminal @slave, as @plan describes it, and wait until it has ended.
 * Return: 1 when it ran and ended, 0 when it could not be run or did not end.
 */
static int wpe_capture_on_terminal(const struct WpeStartPlan *plan, int slave,
                                   char *const argv[])
{
 WpeCapture cap, *outer = wpe_capture_now;
 WpeChildSpec spec;
 int result;

 memset(&cap, 0, sizeof cap);
 cap.deaf = WPE_CAPTURE_IGNORES_ESC;
 cap.status = WPE_CAPTURE_STATUS_LOST;
 wpe_capture_spec(&spec, plan, argv, NULL, "the terminal");
 spec.io = WPE_CHILD_IO_TTY_PATH;
 spec.tty_fd = slave;
 spec.stdin_null = 0;
 spec.stderr_to_stdout = 0;
 cap.what = spec.what;
 if (wpe_capture_begin(&cap, &spec) < 0)
  return(0);
 result = wpe_capture_wait(&cap, WPE_LAST_WORDS_LIMIT_MS);
 wpe_capture_finish(&cap);
 wpe_capture_now = outer;
 return(result == WPE_CAPTURE_ENDED);
}

/**
 * wpe_child_last_words_round - One program writes a word on a new terminal
 * and ends; the word is read after that.
 * Return: 1 when the word is there, 0 when the system threw it away, -1 when
 * the question could not be asked.
 */
static int wpe_child_last_words_round(const struct WpeStartPlan *plan)
{
 char name[WPE_CHILD_TTY_PATH_SIZE], got[WPE_LAST_WORDS_GOT_MAX];
 int master, slave, kept = -1;
 ssize_t n;

 if (wpe_child_pty_make(&master, &slave, name, sizeof name) != 0)
  return(-1);
 if (wpe_capture_on_terminal(plan, slave, wpe_child_last_words_argv) &&
     fcntl(master, F_SETFL, fcntl(master, F_GETFL, 0) | O_NONBLOCK) == 0)
 {
  n = read(master, got, sizeof got - 1);
  got[n > 0 ? n : 0] = '\0';
  kept = (strstr(got, WPE_LAST_WORDS) != NULL);
 }
 close(slave);
 close(master);
 return(kept);
}

/**
 * wpe_child_last_words_kept - Does this system keep what a program wrote last
 * on its terminal when nobody read it before the program ended?
 *
 * Linux keeps it.  FreeBSD throws it away when the program leads the
 * terminal's session, as a program under gdb does, so there the user loses
 * the last lines unless the program is held until they are read.  A system
 * that holds the program itself is not asked: the question would keep the
 * user waiting at every Run for a shell that does not end in time.
 * @plan: the plan of wpe_child_last_words_argv; NULL only in the child
 * owner's own unit test, as every other start of the editor's needs one.
 * Return: 1 kept, 0 lost, -1 when it could not be asked.
 */
int wpe_child_last_words_kept(const struct WpeStartPlan *plan)
{
 int round, kept = 1;

 if (WPE_PLATFORM_HOLDS_LAST_WORDS)
  return(1);
 for (round = 0; kept == 1 && round < WPE_LAST_WORDS_ROUNDS; round++)
  kept = wpe_child_last_words_round(plan);
 return(kept);
}

/**
 * wpe_capture_succeeded - Did the command run and exit with status 0?
 * @result: what wpe_child_capture or wpe_child_run_to_file returned;
 * @status: the status it gave.
 */
int wpe_capture_succeeded(int result, int status)
{
 return(result == WPE_CAPTURE_ENDED && status != WPE_CAPTURE_STATUS_LOST &&
        WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
