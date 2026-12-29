#ifndef WPE_DEBREQ_H
#define WPE_DEBREQ_H

/* A command to the debugger, and the answer it gives.

   The answer is one type for everyone who handles it: the request engine
   that collects it from the debugger's output, the session state
   (we_debsess.h) that reads what it means, and the editor while it still
   reads answers itself.  One shape means a reader written for the editor's
   line readers today keeps working unchanged when the answer comes from the
   engine instead.

   Plain C: no curses, no X11, no Wayland, no editor header. */

#include <limits.h>
#include <stddef.h>

#include "we_path.h"   /* WPE_PATH_MAX: how long a path the editor holds may be */

/* The debugger's answer to one command.  @text holds its lines, joined,
   '\0'-terminated, or is NULL when the debugger gave nothing before its
   prompt.  An owner that grows the text sets @size to the room it has; a
   reader handed text it does not own sees @size 0 and never grows or frees
   it.  @error is set when an error record or a line of the debugger's error
   stream was part of the answer.  @err holds the bytes of the answer that
   came on the error stream (also kept in @text, so every reader of @text is
   unchanged), NULL when none did: a reader that must tell a refusal from a
   warning reads it.  @prompt names the other prompt the answer ended at
   when the request ended E_D_REQ_OTHER_PROMPT, else NULL.  @dropped counts
   the bytes of the debugger's lines that are not in @text, line ends and
   the prompt not counted: what an answer past E_D_REQ_ANSWER_MAX lost, what
   the error stream's own bound cut, what no memory was left for.  0 means
   @text holds everything the debugger wrote before its prompt. */
typedef struct
{
 char   *text;
 size_t  len, size;
 int     error;
 char   *err;
 size_t  err_len, err_size;
 const char *prompt;
 size_t  dropped;
} E_D_ANSWER;

/* A prompt of a debugger that is not the one it ends its answers with: the
   one it shows when it reads the lines of a block (pdb's commands, gdb's
   define), or hands its input to a nested session.  A table of them ends
   with a row whose @text is NULL. */
#define E_D_PROMPT_ENDS_WITH 0   /* the answer's text ends with @text (no line end) */
#define E_D_PROMPT_LAST_LINE 1   /* the last line, blanks before it dropped, is @text */

typedef struct
{
 const char *name;     /* as the sentence names it: "(com)" */
 const char *text;     /* the bytes */
 int shape;            /* E_D_PROMPT_* */
} E_D_OTHER_PROMPT;

/**
 * e_d_req_other_prompt_at - Which of @rows the answer ends at.
 * @ans: the answer so far; @rows: a table ended by a row with no text, or NULL;
 * @len: receives the bytes of the prompt, from the start of its line for
 * E_D_PROMPT_LAST_LINE (its blanks and line end included), so that cutting
 * them leaves the answer without it.
 * Return: the row, or NULL.
 *
 * The one matcher of "another prompt", used by the request engine and by the
 * start's banner wait, so both read the same table the same way.
 */
const E_D_OTHER_PROMPT *e_d_req_other_prompt_at(const E_D_ANSWER *ans,
                                                const E_D_OTHER_PROMPT *rows,
                                                size_t *len);

/* ---- the request engine ----
   One command is in flight at a time; the ones typed meanwhile wait behind
   it.  The engine owns no descriptor, no clock and no screen: everything it
   needs from the world comes through E_D_REQ_IO, so tests/test_debreq.c
   drives it with a fake clock and a transcript. */

/* How long a command to a debugger may be.

   No debugger the editor writes paths to caps its input line below the
   system's path limit.  Measured over a pipe, as the editor drives them
   (gdb 18.1, Python 3.14, jdb 25, lldb 21): gdb's console took a line of
   300000 bytes, pdb, jdb and lldb 70000, and each took a path of 3928 bytes
   in one command.  So the only limit is the longest path the editor can hand
   a debugger, written in the longest form any command writes it.

   The invariant behind the number: a command carries ONE path (an escaped
   name or a program), never two.  gdb's break carries a file name, not a
   path.  A command with two paths at the worst escape would not fit; the
   first one added makes this number two paths wide.

   A debugger nobody measured (sdb, xdb, dbx, a68g) keeps the 255 bytes it
   was always given, and so does an engine that is not a debugger's (the
   build server, the language server): see e_d_req_cmd_fits. */
#define E_D_REQ_PATH_MAX        WPE_PATH_MAX  /* the longest path the editor holds (we_path.h) */
#define E_D_REQ_PATH_ESCAPE_MAX 4     /* one byte of a path as the widest command writes it: pdb's \xNN */
#define E_D_REQ_CMD_HEAD_MAX    256   /* the words around the path: the longest is
                                         -interpreter-exec console "set history filename ..." */
#define E_D_REQ_CMD_MAX \
  (E_D_REQ_PATH_MAX * E_D_REQ_PATH_ESCAPE_MAX + E_D_REQ_CMD_HEAD_MAX)

/* we_path.h refuses to compile when the system's path length is longer than WPE_PATH_MAX, so
   a command always holds a path of this system. */

/* The longest command, in bytes with its terminator, to a debugger nobody
   has measured. */
#define E_D_REQ_CMD_UNMEASURED_MAX 256

/* Sizes and times. */
#define E_D_REQ_QUEUE_MAX    8        /* in flight plus waiting; more is refused */
#define E_D_REQ_TIMEOUT_S    30       /* seconds before a silent debugger is given up on */
#define E_D_REQ_TIMEOUT_MAX_S 86400   /* the override is cut here */
#define E_D_REQ_QUIET_MS     1000     /* silence before the waiting line is shown */
#define E_D_REQ_PROMPT_MS    250      /* silence after what looks like another prompt
                                         before it is one: a debugger writes a prompt
                                         in one write and then reads */
#define E_D_REQ_SECOND_MS    1000     /* the waiting line counts seconds */
#define E_D_REQ_LINE_MAX     65536    /* a line is judged and moved to the answer in pieces of this */
#define E_D_REQ_RECORD_ROOM  1048576  /* the longest record the editor reads whole */
#define E_D_REQ_ANSWER_MAX   (E_D_REQ_RECORD_ROOM + E_D_REQ_LINE_MAX) /* an answer keeps no
                                         more than this: a record of the room above, its
                                         line end and the prompt after it always fit */
#define E_D_REQ_CUT_HEAD     128      /* once an answer is full, a line keeps this many first bytes */
#define E_D_REQ_CUT_LAST     128      /* and this many last bytes, and its line end */
#define E_D_REQ_MSG_MAX      512      /* a notice for the status row */
#define E_D_REQ_NAME_MAX     32       /* a debugger's name in a notice */
#define E_D_REQ_MARKER_MAX   64       /* a settle marker with its number */
#define E_D_REQ_TIMEOUT_ENV  "XWPE_DEBUG_ANSWER_TIMEOUT"

/* What the status row says when an answer is given up on: the debugger,
   the command and, at the deadline, how long it was waited for.  Every
   engine that asks a debugger says it in these words. */
#define E_D_REQ_CANCEL_FMT   "%s did not answer `%s`: Debug > Quit ends the session"
#define E_D_REQ_TIMEOUT_FMT  "%s did not answer `%s` within %d s: Debug > Quit ends the session"
#define E_D_REQ_SHORT_FMT    "%s did not answer `%s`: Debug > Quit ends it"  /* for a long command */
/* A debug adapter that was asked to run the program and has said nothing of it
   since.  Nothing is given up: a program that only starts late goes on. */
#define E_D_LAUNCH_SILENT_FMT "%s has said nothing of your program in %d s: Debug > Quit ends it"

/* What the status row says when a command could not be given to the debugger
   at all, and how every such sentence ends.  The sentence of a request's end
   is written by e_d_req_end_words and by nobody else: an owner of a step
   uses the @reason of the record for a mark and the @words for a row. */
#define E_D_REQ_QUIT_TAIL          ": Debug > Quit ends the session"
#define E_D_REQ_NOT_SENT_FMT       "%s was not given %s: %s"     /* debugger, `cmd`, reason */
#define E_D_REQ_OTHER_PROMPT_FMT   "%s answered %s with its %s prompt, not its own"
#define E_D_REQ_REFUSED_FMT        "%s refused %s: %s"
#define E_D_REQ_BUSY_FMT           "%s is still answering `%s`"  /* + E_D_REQ_QUIT_TAIL */
#define E_D_REQ_AT_PROMPT_FMT      "%s is at its %s prompt after `%s`"   /* + E_D_REQ_QUIT_TAIL */
#define E_D_REQ_START_PROMPT_FMT   "%s answered its start with its %s prompt, not its own"
#define E_D_REQ_START_PROMPT_WHY   "A start-up file it reads itself left it there"   /* a second row of Messages */
#define E_D_REQ_NOT_STARTED_FMT   "%s could not run its commands: %s"  /* debugger, reason */
/* The reasons of E_D_SEND_*. */
#define E_D_REQ_TOO_LONG_REASON    "the command is longer than %s takes"
#define E_D_REQ_FULL_REASON        "eight commands are already waiting"
#define E_D_REQ_RESYNC_REASON      "%s still owes an old answer"
#define E_D_REQ_GONE_REASON        "the session is over"
#define E_D_REQ_FAILED_REASON      "%s does not take input"
#define E_D_REQ_STRANDED_REASON    "%s is at a prompt of its own that the editor cannot answer"
#define E_D_REQ_UNKNOWN_REASON     "the command was not taken"
#define E_D_REQ_REASON_MAX         160    /* the reason alone, for a mark */
#define E_D_REQ_CMD_SHOWN          64     /* bytes of a command a sentence shows before "..." */

/* How a request ended.  The engine sets the first five; E_D_REQ_OTHER_PROMPT
   and E_D_REQ_REFUSED are set by the step that read a DONE answer and found
   the debugger at another prompt, or its refusal in it, so that one function
   writes the words of every end. */
typedef enum
{
 E_D_REQ_DONE,          /* the debugger answered, with its own prompt */
 E_D_REQ_TIMED_OUT,     /* it did not, within the deadline */
 E_D_REQ_CANCELLED,     /* the user cancelled */
 E_D_REQ_GONE,          /* the debugger or the session is gone */
 E_D_REQ_NOT_SENT,      /* refused before it went out: .code says why */
 E_D_REQ_OTHER_PROMPT,  /* answered by a prompt that is not the debugger's own */
 E_D_REQ_REFUSED        /* answered, and the answer is a refusal (a step's verdict) */
} E_D_REQ_END;

/* What e_d_req_send says, and what each refusal means for whoever sends
   again: E_D_SEND_TOO_LONG is final for that command (the same command is
   refused the same way for ever); E_D_SEND_FULL and E_D_SEND_RESYNC are
   transient (the queue drains, the resync ends); E_D_SEND_GONE and
   E_D_SEND_STRANDED end the session (nothing is taken until Debug > Quit). */
#define E_D_SEND_OK       0
#define E_D_SEND_FULL    (-1)   /* E_D_REQ_QUEUE_MAX requests are waiting */
#define E_D_SEND_RESYNC  (-2)   /* the debugger still owes an old answer */
#define E_D_SEND_GONE    (-3)   /* the session is over */
#define E_D_SEND_FAILED  (-4)   /* the transport would not take the command */
#define E_D_SEND_TOO_LONG (-5)  /* the command does not fit E_D_REQ_CMD_MAX */
#define E_D_SEND_STRANDED (-6)  /* the debugger is at another prompt and nobody speaks it */

/* The timers an engine asks the loop for. */
#define E_D_TIMER_QUIET     0   /* shows the waiting line */
#define E_D_TIMER_DEADLINE  1   /* gives the request up */
#define E_D_TIMER_SECOND    2   /* counts the waiting line's seconds */
#define E_D_TIMER_LAUNCH    3   /* a debug adapter owes the program's start */
#define E_D_TIMERS          4
#define E_D_TIMER_OFF       (-1)

/* What a chain's step says after an answer. */
#define E_D_STEP_NEXT   0   /* go on to the next step of the chain */
#define E_D_STEP_AGAIN  1   /* run this step once more (the next watch) */
#define E_D_STEP_STOP   2   /* the chain ends here */
#define E_D_STEP_STOP_SAID 3 /* the chain ends here and the step's owner says why
                                itself (a box): neither the chain nor the engine
                                adds a sentence on the status row */

typedef int (*e_d_answered_fn)(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx);

/* Error-stream lines that come after their request ended. */
typedef void (*e_d_late_error_fn)(const E_D_ANSWER *err, void *ctx);

/* What the engine needs from the world.  @send writes a command and its
   line end (0 when it went out); @answer_ended says whether the text so far
   is the whole answer (the prompt is last) and, when it is, sets
   @prompt_len to the bytes of that prompt at the end of the text, which the
   answer does not keep.  It is asked at every line end and at the end of
   every read, so a prompt with no line end is seen when it is the last
   thing read; a debugger that writes more after its prompt in the same
   read (an event behind jdb's prompt) leaves that prompt inside the answer,
   which ends at the next prompt instead.  @line_is_async claims a line that
   is not part of any answer (a stop, a breakpoint record, under MI a result
   whose token is not the one in flight) and @deliver_async takes it;
   @now_ms reads the clock; @arm_timer asks the loop to call e_d_req_timer
   for @which in @ms ms, replacing any earlier timer of that @which,
   E_D_TIMER_OFF in @ms asking for no call; @waiting shows the waiting line;
   @notice shows a sentence on the status row; @notice_over, optional, takes
   that sentence back when it is no longer true.  @errors_waiting copies into
   @buf up to @n bytes the debugger has already written on its error stream,
   without waiting, and returns how many (0 when none): the engine asks it
   when a prompt ends an answer, since a debugger that refuses on its error
   stream writes the refusal before that prompt (NULL for a debugger whose
   refusals are on its output).  @settle_cmd (no line end)
   and @settle_marker are the command that makes the debugger echo
   @settle_marker after every answer it owes (NULL for a debugger that
   matches by token).  @resync_settle, for a debugger whose settle commands
   carry numbered markers (pdb), writes the settle command a resync sends
   into @cmd (room @cmd_n) and the marker that command makes the debugger
   echo into @marker (room @marker_n), numbered past every settle command
   still owed, so the resync ends at its own echo and not inside an owed
   one that holds the same words; NULL: the resync sends @settle_cmd and
   waits for @settle_marker.  @other_prompt, optional, says which of the
   debugger's other prompts (a block it reads lines for) the answer so far
   ends at, and sets @len to its bytes: asked only after @answer_ended said
   the answer is not whole, it makes a candidate, never a verdict; the verdict
   is taken when the debugger stays silent for E_D_REQ_PROMPT_MS after it.
   @deliver_overlong, optional, takes a line @line_is_async claimed that is
   longer than E_D_REQ_LINE_MAX: its first E_D_REQ_LINE_MAX bytes in @head
   (@kept of them, '\0'-terminated) and the number of bytes after them in
   @dropped.  Such a line is judged once, by those first bytes, and never
   joins the answer; without the hook it is dropped.
   Only @send, @answer_ended and @now_ms are required. */
typedef struct
{
 int  (*send)(const char *cmd, void *io);
 int  (*answer_ended)(const E_D_ANSWER *ans, size_t *prompt_len, void *io);
 int  (*line_is_async)(const char *line, void *io);
 void (*deliver_async)(const char *line, void *io);
 void (*deliver_overlong)(const char *head, size_t kept, size_t dropped,
                          void *io);
 long (*now_ms)(void *io);
 void (*arm_timer)(int which, long ms, void *io);
 void (*waiting)(const char *cmd, long secs, void *io);
 void (*notice)(const char *msg, void *io);
 void (*notice_over)(const char *msg, void *io);
 void (*message)(const char *msg, void *io);   /* a line for Messages */
 void (*waiting_busy)(const char *cmd, long secs, void *io);  /* waiting, and
                                    why the answer may be slow */
 size_t (*errors_waiting)(char *buf, size_t n, void *io);
 const char *name;           /* "gdb", for the notices */
 const char *settle_cmd;
 const char *settle_marker;
 void (*resync_settle)(char *cmd, size_t cmd_n, char *marker,
                       size_t marker_n, void *io);
 const E_D_OTHER_PROMPT *(*other_prompt)(const E_D_ANSWER *ans, size_t *len,
                                         void *io);
 void *io;
} E_D_REQ_IO;

typedef struct
{
 char cmd[E_D_REQ_CMD_MAX];
 e_d_answered_fn answered;
 void *ctx;
 e_d_late_error_fn late_fn;      /* set by e_d_req_set_late_error */
 void *late_ctx;
} E_D_REQ;

typedef struct
{
 E_D_REQ q[E_D_REQ_QUEUE_MAX];   /* q[head] is the one in flight */
 int head, n;
 int inflight;                   /* q[head] has been sent */
 int resync;                     /* an old answer is still being dropped */
 int resync_numbered;            /* the resync waits for resync_marker */
 char resync_marker[E_D_REQ_MARKER_MAX];   /* its own numbered echo */
 int closing;                    /* the queue is being ended */
 int gone;                       /* the session is over */
 int stranded;                   /* the debugger is at a prompt nobody speaks:
                                    every sender is refused (E_D_SEND_STRANDED) */
 const E_D_OTHER_PROMPT *at_prompt;     /* the other prompt the debugger stands at
                                           (taken by a step, or stranded), or NULL */
 const E_D_OTHER_PROMPT *prompt_seen;   /* what looks like another prompt, until
                                           the debugger stays silent after it */
 size_t prompt_seen_at;                 /* the bytes of the answer when it was seen */
 int waiting_shown;
 E_D_ANSWER ans;                 /* what has come for the one in flight */
 char *tail;                     /* the line that has no end yet */
 size_t tail_len, tail_size;
 int tail_fate;                  /* what became of the line's first E_D_REQ_LINE_MAX
                                    bytes: not decided, joined the answer, or claimed
                                    by the world as an over-long line */
 size_t tail_over;               /* bytes of a claimed line after its head, not kept */
 /* Once the answer's text is full, the lines that still come are not kept:
    each is cut to its first and last bytes and its line end (@cut_head,
    @cut_last), and the newest of the cut lines are held in @win, so the
    end test sees the result record's start and the prompt.  @win is never
    part of the text a step reads. */
 char cut_head[E_D_REQ_CUT_HEAD];
 size_t cut_head_len;
 char cut_last[E_D_REQ_CUT_LAST];
 size_t cut_last_len;
 char *win;
 size_t win_len, win_size;
 /* The first cut line, when it goes on from a line the text holds the start
    of, is kept here and not in @win: the window only ever shows its newest
    lines, and a line whose end is dropped from the view reads as joined to
    a later one. */
 char seam[E_D_REQ_CUT_HEAD + E_D_REQ_CUT_LAST + 1];
 size_t seam_len;
 int seam_done;                  /* the first cut line was placed */
 size_t bytes_seen;              /* bytes fed for this request, for "nothing came since" */
 long sent_ms;
 int deadline_s;
 char owed_cmd[E_D_REQ_CMD_MAX]; /* the command whose answer is still owed */
 e_d_late_error_fn late_fn;      /* for the last request that ended */
 void *late_ctx;
} E_D_REQ_QUEUE;

/**
 * e_d_req_timeout_from_text - The seconds a debugger may stay silent.
 * @text: the value of E_D_REQ_TIMEOUT_ENV, or NULL.
 *
 * A user whose program computes for minutes before the debugger answers can
 * raise the wait; a value that is not a positive number leaves the default.
 * Return: seconds, E_D_REQ_TIMEOUT_S when @text is not usable.
 */
int e_d_req_timeout_from_text(const char *text);

/**
 * e_d_req_init - Start an engine with nothing in flight.
 * @rq: the engine; @timeout_text: the environment's value or NULL.
 */
void e_d_req_init(E_D_REQ_QUEUE *rq, const char *timeout_text);

/**
 * e_d_req_free - Release what the engine holds.  Requests still queued are
 * dropped without being called: end them first with e_d_req_cancel.
 */
void e_d_req_free(E_D_REQ_QUEUE *rq);

/**
 * e_d_req_cmd_fits - Can this command be sent to this debugger?
 * @debugger: its name as the engine's world gives it ("gdb"), or NULL;
 * @cmd: the command, no line end.
 *
 * The one place that compares a command's length with a number.  A path at
 * the system's limit, in its longest written form, always fits the
 * debuggers that were measured (gdb, pdb, jdb, lldb), so a user whose
 * program lies in a very deep folder, or in one named outside ASCII, can
 * debug it.  sdb, xdb, dbx and a68g, and any engine that is not one of
 * those, keep the 255 bytes they always had until a measurement lifts them.
 * Return: 1 when it fits with its terminator.
 */
int e_d_req_cmd_fits(const char *debugger, const char *cmd);

/**
 * e_d_req_send - Ask the debugger @cmd, to be told of the answer.
 * @rq, @io: the engine and its world; @cmd: the command, no line end;
 * @answered, @ctx: called when the request ends, however it ends.
 *
 * Commands typed while the debugger is answering go out one by one, in
 * order, so the user never sees one answer taken for another's.
 * Return: E_D_SEND_OK, or why it was refused (then @answered is not called).
 */
int e_d_req_send(E_D_REQ_QUEUE *rq, const E_D_REQ_IO *io, const char *cmd,
                 e_d_answered_fn answered, void *ctx);

/**
 * e_d_req_set_late_error - Name who hears of error lines that come after
 * the request just sent has ended.
 * @rq: the engine; @fn, @ctx: the hook (NULL for none).
 *
 * A breakpoint the debugger refused in a line of its error stream, written
 * just after its prompt, turns hollow with the debugger's words instead of
 * staying solid.  Heard until the next request goes out, so @ctx must live
 * that long; then the engine forgets it.
 */
void e_d_req_set_late_error(E_D_REQ_QUEUE *rq, e_d_late_error_fn fn,
                            void *ctx);

/**
 * e_d_req_feed - Take bytes the debugger wrote on its output.
 * @rq, @io: the engine and its world; @bytes, @n: what was read.
 *
 * Lines the editor claims as its own (a stop) go to it, the rest build the
 * answer; when the answer is whole the request is called and the next one
 * goes out.  With nothing in flight the bytes are left alone.
 * Return: how many bytes the engine took; fewer than @n means nothing was
 * in flight for the rest, which the caller handles as unsolicited.
 */
size_t e_d_req_feed(E_D_REQ_QUEUE *rq, const E_D_REQ_IO *io, const char *bytes,
                    size_t n);

/**
 * e_d_req_feed_errors - Take bytes the debugger wrote on its error stream.
 * @rq, @io: the engine and its world; @bytes, @n: what was read.
 *
 * The user is told why the debugger refused, in the answer it belongs to,
 * even when the words arrive after the prompt.  Words written before the
 * prompt that the editor had not read yet when it read the prompt are taken
 * with the answer through @io's errors_waiting, so they never reach here
 * for the next request.
 */
void e_d_req_feed_errors(E_D_REQ_QUEUE *rq, const E_D_REQ_IO *io,
                         const char *bytes, size_t n);

/**
 * e_d_req_timer - A timer the engine armed has gone off.
 * @rq, @io: the engine and its world; @which: E_D_TIMER_*.
 *
 * After a quiet second the user sees what the editor waits for; past the
 * deadline the request is given up with a sentence saying how to leave.
 */
void e_d_req_timer(E_D_REQ_QUEUE *rq, const E_D_REQ_IO *io, int which);

/**
 * e_d_req_cancel - End the request in flight and every one waiting.
 * @rq, @io: the engine and its world; @why: E_D_REQ_CANCELLED, _TIMED_OUT
 * or _GONE.
 *
 * Esc gives the user back the editor at once.  Every request is called with
 * @why, so none leaks.  A debugger that still owes an answer is made to
 * settle before the next command; E_D_REQ_GONE ends the session for good.
 */
void e_d_req_cancel(E_D_REQ_QUEUE *rq, const E_D_REQ_IO *io, E_D_REQ_END why);

/**
 * e_d_req_pending - Does the engine own the debugger's output?
 * Return: 1 while a request is in flight, waiting, or an old answer is
 * being dropped; else 0.
 */
int e_d_req_pending(const E_D_REQ_QUEUE *rq);

/**
 * e_d_req_stranded - Is the debugger at a prompt that nobody speaks?
 * Return: 1 when every sender is refused until the session ends, or while a
 * step of a chain is speaking the lines of a block the debugger reads (a
 * prompt it took), else 0.
 *
 * The one query every writer to the debugger's input asks, so a resume does
 * not vanish into a block the debugger is reading as text.
 */
int e_d_req_stranded(const E_D_REQ_QUEUE *rq);

/**
 * e_d_req_marker_in - Where a numbered settle marker stands in an answer.
 * @text: the answer, or NULL; @marker: the marker with its number.
 *
 * A marker is not taken for one whose number only starts with its own
 * ("-1" inside "-12"), so the echo of an earlier settle command never ends
 * a later one's answer and the user's next command reads its own answer.
 * Return: the first place it stands, or NULL (also for an empty @marker).
 */
const char *e_d_req_marker_in(const char *text, const char *marker);

/**
 * e_d_req_busy_message - What the user is told when a command is refused.
 * @rq, @io: the engine and its world; @out, @n: the sentence.
 */
void e_d_req_busy_message(const E_D_REQ_QUEUE *rq, const E_D_REQ_IO *io,
                          char *out, size_t n);

/* ---- chains of steps ---- */

/* How one step ended, for the step's owner and for the chain's. */
typedef struct
{
 E_D_REQ_END how;
 int code;                        /* E_D_SEND_* when how is E_D_REQ_NOT_SENT */
 const char *cmd;                 /* the step's command, as built ("" for none) */
 const char *where;               /* the file the command is a line of, or NULL */
 const char *prompt;              /* the other prompt's name, or "" */
 const E_D_ANSWER *ans;           /* what came, or NULL */
 char reason[E_D_REQ_REASON_MAX]; /* the reason alone: "the command is longer than dbx takes" */
 char words[E_D_REQ_MSG_MAX];     /* the sentence: debugger, command, reason; no leave advice */
} E_D_STEP_END;

/* What a step's owner says when its request did not end E_D_REQ_DONE.
   E_D_STEP_NEXT or E_D_STEP_AGAIN: the step took the outcome (a breakpoint
   marked refused with @end->reason) and the chain goes on; E_D_STEP_STOP: the
   chain ends with ok 0 and this record as its last, and says it once through
   the requester's @notice; E_D_STEP_STOP_SAID: the same, and the owner says
   it (a box), so the chain and the engine stay silent.  For a request that
   ended E_D_REQ_OTHER_PROMPT, NEXT or AGAIN means the step takes the prompt
   (it speaks the lines of the block next); STOP or STOP_SAID leaves the
   debugger stranded there.  A NULL @failed in the
   table is E_D_STEP_STOP.  A request that was given up on (E_D_REQ_TIMED_OUT,
   E_D_REQ_CANCELLED, E_D_REQ_GONE) ends the chain whatever @failed says: a
   cancel is the user's, and nothing goes on behind it. */
typedef int (*e_d_step_failed_fn)(const E_D_STEP_END *end, void *ctx);

/* What a step's command builder says. */
#define E_D_STEP_CMD_NONE  0     /* nothing to send: the step is skipped */
#define E_D_STEP_CMD_SEND  1     /* @cmd holds the command */
#define E_D_STEP_CMD_STOP (-1)   /* the step cannot go on: the chain ends with
                                    ok 0, @failed told E_D_REQ_OTHER_PROMPT and
                                    the chain's last command */

/* One step: @command builds what to send (E_D_STEP_CMD_*); @answered reads
   the answer and says E_D_STEP_*: E_D_STEP_STOP from here ends the chain
   well (ok 1: the step read its answer and chose to stop); @failed hears of
   every other end of the step's request.  A table of steps ends with a step
   whose members are all NULL; a table row may leave @failed out. */
typedef struct
{
 int (*command)(char *cmd, size_t n, void *ctx);
 int (*answered)(E_D_REQ_END how, E_D_ANSWER *ans, void *ctx);
 e_d_step_failed_fn failed;
} E_D_STEP;

/* How a chain ended.  @ok is 1 when the chain ran to its table's end or a
   step's @answered said E_D_STEP_STOP; @ok is 0 when a step's @failed said
   E_D_STEP_STOP, a step had no @failed and did not end E_D_REQ_DONE, a
   command builder said E_D_STEP_CMD_STOP, or the chain could not start.
   @last is the record of the step that ended it when !ok (its .how is
   E_D_REQ_DONE when ok).  @said is 1 when the engine has said, or says
   before control returns to the loop, or the chain said through the
   requester's @notice, a sentence for @last. */
typedef struct
{
 int ok;
 E_D_STEP_END last;
 int said;
} E_D_CHAIN_END;

/* Called once when the chain ends, with the record of how it ended. */
typedef void (*e_d_chain_done_fn)(const E_D_CHAIN_END *end, void *ctx);

/**
 * e_d_chain_end_unstarted - The record for a chain that could not run at all
 * (no debugger of the engine's, no adapter): not sent, E_D_SEND_GONE, said 0.
 * @end: receives it.
 *
 * What a chain starter hands @finished instead of building a record of its
 * own, so no one but the engine decides what an end looks like.
 */
void e_d_chain_end_unstarted(E_D_CHAIN_END *end);

/* What a chain sends its commands through.  @request queues @cmd on
   @engine and returns 0 (E_D_SEND_OK) when it did, after which @answered
   is called exactly once; any other value means it was refused and
   @answered is never called.  The line engine below is one such engine; a
   debugger that frames its answers itself (a DAP adapter, matching answers
   by seq) gives its own, so every backend runs the same tables of steps.
   @notice says a sentence on the status row for @engine's debugger (NULL:
   none) and @name is the debugger's, for the sentences (NULL: "the
   debugger").  A requester built on the stack is zeroed before its members
   are set, so a NULL @notice is the only "none". */
typedef int (*e_d_request_fn)(void *engine, const char *cmd,
                              e_d_answered_fn answered, void *ctx);

typedef struct
{
 e_d_request_fn request;
 void (*notice)(const char *msg, void *engine);
 const char *name;
 void *engine;              /* must outlive every chain run through it */
 const E_D_STEP *first;     /* a table every chain runs before its own (what
                               the debugger still owes is taken back there,
                               so no table can forget it), or NULL */
} E_D_REQUESTER;

/**
 * e_d_req_end_words - Write the reason and the sentence of how a step ended.
 * @end: the record: .how, .code, .cmd, .where and .prompt are read, .reason
 * and .words written; @name: the debugger's name, or NULL.
 *
 * The one function that writes the words of a request's end, so the status
 * row, a stop box and a breakpoint's mark say the same thing in the same
 * way.  The command is shown to its first E_D_REQ_CMD_SHOWN bytes and
 * "...", so the reason is there however long the command is.  The words
 * carry no advice on how to leave: whoever says them on the status row of a
 * live session appends E_D_REQ_QUIT_TAIL.
 */
void e_d_req_end_words(E_D_STEP_END *end, const char *name);

/**
 * e_d_req_set_reason - Keep a debugger's own words as the reason of a refusal.
 * @end: the record whose .reason is written; @words: what the debugger said.
 *
 * A debugger names the cause at the end of its words ("<path>: No such file
 * or directory."), and a long path in front of it must not push the cause
 * out: words longer than the reason holds keep their start and their end,
 * joined by "...", cut where a character ends.
 */
void e_d_req_set_reason(E_D_STEP_END *end, const char *words);

/**
 * e_d_req_notice - The requester's @notice for the line engine.
 * @msg: the sentence; @engine: an E_D_REQ_LINK.
 */
void e_d_req_notice(const char *msg, void *engine);

/* The line engine as a requester: an engine and its world, together. */
typedef struct
{
 E_D_REQ_QUEUE *rq;
 const E_D_REQ_IO *io;
} E_D_REQ_LINK;

/**
 * e_d_req_request - e_d_req_send for a chain: @engine is an E_D_REQ_LINK.
 * Return: what e_d_req_send returns.
 */
int e_d_req_request(void *engine, const char *cmd, e_d_answered_fn answered,
                    void *ctx);

/**
 * e_d_chain_run - Run a table of steps, one request at a time.
 * @via: the engine the commands go through (copied; its @engine must
 * outlive the chain); @steps: the table; @ctx: handed to every step;
 * @finished: told exactly once, with the record of how the chain ended, also
 * when the chain cannot start.
 *
 * The user sees the stop's watches and stack arrive one after the other
 * while keys still reach the editor; a cancel ends the chain quietly.  A
 * command the engine refuses ends its step as E_D_REQ_NOT_SENT: the step's
 * @failed may take it (a breakpoint turns hollow with the reason and the
 * chain goes on), and when it does not, the chain says it once through the
 * requester's @notice.
 * Return: 1 while the chain runs or when it ended well at once, 0 when it
 * failed (@finished has then already been told).
 */
int e_d_chain_run(const E_D_REQUESTER *via, const E_D_STEP *steps, void *ctx,
                  e_d_chain_done_fn finished);

#endif /* WPE_DEBREQ_H */
