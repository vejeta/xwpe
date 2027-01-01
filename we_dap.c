/* we_dap.c -- DAP debug session engine.  See we_dap.h. */

#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

#include "we_child.h"
#include "we_startplan.h"
#include "we_dap.h"
#include "we_dap_proto.h"
#include "we_fdloop.h"
#include "we_sessend.h"    /* how the adapter's session ends, and what its end tells */

#define DAP_GROW_FIRST 8        /* entries a grown list starts with         */
#define DAP_READ_CHUNK 4096
#define DAP_DRAIN_READS 64         /* the most chunks the end of a session reads for its last answers */
#define DAP_NO_REASON_WORDS "the debugger gave no reason"
#define DAP_NO_FD    (-1)
#define DAP_NO_SEQ   (-1)
#define DAP_REASON_MAX   32
#define DAP_STOP_WORDS_MAX 256   /* the words of a stop kept for the host */
#define DAP_PENDING_MAX  64     /* requests whose answer has an owner      */
#define DAP_NO_ID        (-1)
#define DAP_LLDB_SETTING_MAX (WPE_PATH_SIZE + 64)   /* "settings set target.output-path NAME" */
/* The reason a stop is reported with when the adapter refused to resume:
   the program is where it was, and the host marks it there again. */
#define DAP_REASON_REFUSED "refused"
#define DAP_REASON_PAUSE   "pause"
#define DAP_REASON_BREAKPOINT "breakpoint"
/* The reason a stop at the entry function's breakpoint is reported with,
   whatever the adapter calls it: dlv and lldb-dap say it, gdb says
   "breakpoint" and names the breakpoint in hitBreakpointIds. */
#define DAP_REASON_FUNCTION "function breakpoint"
/* What an adapter calls a stop at a breakpoint set on an address; the only
   one the editor sets is a way out's (e_dap_run_out_to), whose stop is told
   as the end of a step. */
#define DAP_REASON_ADDRESS "instruction breakpoint"
#define DAP_REASON_STEP    "step"
#define DAP_PAUSE_HIS      1    /* the user's: the next stop is the pause     */
#define DAP_PAUSE_AGAIN    2    /* e_dap_pause_again's: unless the adapter
                                   gives the stop another cause              */
#define DAP_NO_BP_ID        0
#define DAP_FIRST_REALTIME_SIGNAL 32
#define DAP_VERB_CONTINUE  "continue"
#define DAP_PANIC_IDS_MAX   4   /* names the panic entry goes by (see e_dap_set_panic_function) */

/* Who owns the answer to a request: the dispatcher hands each response to
   the owner its seq was registered with.  A response whose seq has no
   owner (gdb's late launch answer, a resume's plain success, a request
   given up on) is dropped. */
#define DAP_REQ_FREE        0   /* table slot unused                       */
#define DAP_REQ_BREAKPOINTS 2   /* setBreakpoints: told to on_breakpoints  */
#define DAP_REQ_LOCATE      3   /* stackTrace after a stop: on_stopped     */
#define DAP_REQ_RESUME      4   /* continue/next/...: a refusal is a stop  */
#define DAP_REQ_PAUSE       5   /* pause: a refusal forgets the pause      */
#define DAP_REQ_DISCONNECT  6   /* disconnect: the adapter is going        */
#define DAP_REQ_CALL        7   /* e_dap_request: its callback is told     */
#define DAP_REQ_EXITQUERY   8   /* evaluate after a code 0: died of a signal? */
#define DAP_REQ_OUT_SET     9   /* the way out's breakpoint: then it runs     */
#define DAP_REQ_OUT_STACK   10  /* before it: the caller's stack pointer      */
#define DAP_REQ_OUT_PLACE   11  /* then: where the caller goes on             */
#define DAP_REQ_OUT_SHARED  12  /* then: does the program stand there already? */
#define DAP_REQ_TAIL        13  /* evaluate: end the program's unfinished line */

/* gdb's adapter reads a program without a terminal from a pipe of its own, a
   line at a time, and keeps a text with no line end to itself: a prompt while
   the program is stopped, and at the end for good, as the pipe never closes
   while gdb lives.  At each stop and at the end gdb is asked to write this
   mark and a line end into that pipe (it is gdb's file 1): the text comes out
   with them, and all the program printed before has come when the mark does. */
#define DAP_TAIL_MARK "\x1e\x1f"
#define DAP_TAIL_ASK  "python import os; os.write(1, b'\\x1e\\x1f\\n')"

/* A DAP command name, as a request's owner keeps it for the waiting line. */
#define DAP_CMD_MAX      48

/* Where the program stands, as the run pump sees it. */
#define DAP_RUN_STARTING      0 /* the start is not done; a stop waits     */
#define DAP_RUN_STOPPED       1 /* stopped and reported to the host        */
#define DAP_RUN_GOING         2 /* resumed; waits for a stop or the end    */
#define DAP_RUN_LOCATING      3 /* stopped; its stackTrace not answered    */
#define DAP_RUN_DISCONNECTING 4 /* disconnect sent; waits for answer, exit */

/* The start of a session, one step per answer it waits for.  The order is
   the handshake's: initialize, then launch, setBreakpoints,
   setFunctionBreakpoints and configurationDone; the session is ready when
   configurationDone has been answered. */
#define DAP_STEP_ACCEPT      0   /* reverse TCP: the adapter has not dialled in */
#define DAP_STEP_INITIALIZE  1   /* initialize sent                             */
#define DAP_STEP_OPENED      2   /* initialize answered; nothing else sent yet  */
#define DAP_STEP_LAUNCH      3   /* launch sent; dlv answers once it has built  */
#define DAP_STEP_INITIALIZED 4   /* launch sent; the `initialized` event awaited */
#define DAP_STEP_BREAKPOINTS 5   /* setBreakpoints sent                         */
#define DAP_STEP_ENTRY       6   /* setFunctionBreakpoints sent                 */
#define DAP_STEP_CONFIGURED  7   /* configurationDone sent                      */
#define DAP_STEP_READY       8   /* configurationDone answered                  */

/* A request whose answer has an owner. */
typedef struct {
 int   kind;                  /* DAP_REQ_*                                   */
 int   seq;                   /* the request's seq                           */
 char *file;                /* DAP_REQ_BREAKPOINTS: the file and the lines */
 int  *lines;                 /*   asked for, to name them in the answer     */
 int   n;
 e_d_answered_fn fn;          /* DAP_REQ_CALL: told how the request ended    */
 void *ctx;
 char  cmd[DAP_CMD_MAX];      /*   its command, for the waiting line         */
 long  sent_ms;               /*   when it went out                          */
 int   quick;                 /*   a question the stop can do without: its
                                   deadline is short and a silence is an
                                   answer with no words, not a failure      */
} dap_pending;

/* The breakpoints the user set in one source file before Run. */
typedef struct {
 char *file;                  /* its absolute path                          */
 int  *lines;                 /* its breakpoint lines, grown as they come   */
 int   n;
 int   cap;                   /* lines the array holds                      */
} dap_start_file;

/* A breakpoint number an answer gave, while gdb's own word for it may still
   come on the pipe it shares with a program with no terminal. */
typedef struct {
 int   id;
 int   line;                  /* 0 when the answer named no place           */
 char *file;                  /* NULL likewise                              */
 unsigned long long addr;     /* 0 likewise                                 */
 int   mark_due;              /* "Breakpoint N ..." not read yet            */
 int   nocode_due;            /* nor a warning that the line has no code    */
} dap_gdb_word;

/* An adapter breakpoint id and the line the host asked for, so a later
   `breakpoint` event that names only the id reaches the host's line. */
typedef struct {
 int   id;
 int   line;
 char *file;
 int   marked;               /* the list last sent for the file has the line */
} dap_bp_id;

/* A thread told by lldb-dap to stand at breakpoints, and whether the user has
   been shown it.  Thread and ids together make it the same hit.  The places
   are copies, so a breakpoint taken off and set again under a new id is still
   the one it stands at. */
typedef struct {
 int        thread;
 dap_bp_id *at;              /* file NULL: none the user set */
 int        n_at;
 int        shown;
} dap_hit;

/**
 * dap_grow - Make room in a list that has no bound but memory.
 * @array: the list's pointer; @cap: the entries it holds; @need: the
 * entries wanted; @size: one entry's size.
 *
 * Doubles, so a thousand breakpoints cost a handful of reallocations.
 * Return: 1 when the list holds @need entries, 0 when memory is short (the
 * list is unchanged).
 */
static int dap_grow(void **array, int *cap, int need, size_t size)
{
 void *bigger;
 int ncap = *cap;

 if (need <= *cap)
  return 1;
 if (ncap < DAP_GROW_FIRST)
  ncap = DAP_GROW_FIRST;
 while (ncap < need)
  ncap *= 2;
 bigger = realloc(*array, (size_t)ncap * size);
 if (!bigger)
  return 0;
 *array = bigger;
 *cap = ncap;
 return 1;
}

/* Two transports.  Reverse-TCP (Delve): DAP on a socket, the debuggee's output
   on a separate pty we read.  Stdio (gdb/lldb -dap): DAP flows over the adapter's
   own stdin/stdout, so there is no pty and program output arrives as DAP "output"
   events instead. */
struct e_dap_session {
 int           sock;          /* TCP transport: connected adapter socket, else -1 */
 int           in_fd;         /* stdio transport: write to adapter stdin, else -1  */
 int           out_fd;        /* stdio transport: read from adapter stdout, else -1 */
 int           pty_master;    /* TCP only: master of the adapter's controlling pty;
                                 the debuggee's stdout/stderr arrive here.  -1 in
                                 stdio mode (output comes via DAP events). */
 int           forward_output;/* stdout/stderr "output" events are the program's
                                 own words and go to the host.  The `process`
                                 event that says the debuggee runs sets it, and
                                 for an adapter that sends none the first stop
                                 does; before it the adapter's own start-up
                                 words arrive under the same categories and
                                 stay out. */
 int           launch_mode_debug;/* launch arg "mode":"debug" (dlv builds the pkg);
                                 0 for adapters launched on a prebuilt binary (gdb). */
 int           minimal_launch; /* BSP/Bloop: launch carries no program/mode (the
                                 build server already bound the main class).      */
 int           wait_init;      /* BSP/Bloop: wait the `initialized` event after
                                 launch, before setBreakpoints (strict DAP order).*/
 int           listen_fd;     /* reverse TCP: waiting for the adapter to dial
                                 in, else -1                                    */
 char         *program_tty;   /* the terminal the program has of its own (gdb, lldb-dap), or NULL */
 const char   *adapter_id;    /* the initialize request's adapterID              */
 int           step;          /* DAP_STEP_*: what the start waits for next       */
 int           goal;          /* the step at which the start is done             */
 int           await_seq;     /* the request whose response the step waits for   */
 int           start_failed;  /* the adapter hung up, never dialled in, or
                                 refused a request                              */
 char         *start_error;   /* why the adapter refused, or NULL                */
 char         *start_words;  /* what the adapter wrote to stderr while the
                                 start was not done (dlv's compiler lines)     */
 size_t        start_words_n;/* its length                                      */
 size_t        start_words_left_out; /* the bytes dropped from its front        */
 char         *start_refusal; /* the adapter's own reason, console pointer cut  */
 int           start_is_build;/* the refusal says the build failed              */
 char         *launch_refusal;/* a launch refused after the start was done: why */
 int           spawned;       /* the adapter is this process's own child         */
 WpeChild      adapter;       /* its process, the owner's (we_child.c) to end    */
 int           adapter_end;   /* WPE_CHILD_RUNS until its end is reported        */
 int           adapter_status;/* its wait status, once reported ENDED            */
 e_dap_adapter_end_fn end_fn; /* the host's: told when the adapter ended         */
 void         *end_data;
 int           seq;           /* request sequence counter           */
 e_dap_reader  rd;            /* incoming frame reassembly          */
 e_dap_host    host;
 char         *program;
 char         *entry_func;    /* e.g. "main.main", or NULL          */
 char         *panic_func;   /* the runtime's panic entry, a stop of the program's own, or NULL */
 int           thread_id;     /* current stopped thread             */
 int           frame_id;      /* current top frame (for evaluate)   */
 int           ended;
 int           launch_told;   /* the adapter answered the launch, or named
                                 or stopped the program: it did start it  */
 int           launch_silence_said; /* the status row says it did not       */
 int           program_ended; /* `terminated` or `exited` said so    */
 int           end_pending;   /* it did; the host is told of the end when
                                 the adapter can send no more output   */
 int           exit_known;    /* the `exited` event named a code      */
 char         *exit_query;   /* gdb: what tells a signal's end from a code 0 */
 int           exit_query_sent;
 int           end_line_asked; /* gdb was asked for the line the program ended on */
 int           marks_due;     /* DAP_TAIL_MARKs asked for and not come back  */
 int           mark_given_up; /* the caller stopped reading for one          */
 int           exit_code;     /* that code                           */
 WpeProcidMark heard;         /* the `process` event's systemProcessId:
                                 the program, on this machine; number 0 when
                                 the adapter named none (Bloop's does not) */
 dap_start_file *bp_start;    /* the start's breakpoints, one list per
                                 source file, grown as they come          */
 int           bp_start_n;    /* lists in bp_start                          */
 int           bp_start_cap;  /* lists the array holds                      */
 int           bp_start_next; /* the list whose setBreakpoints is out       */
 WpeSessEnd    end;           /* how the session ended (we_sessend.c): the one
                                 owner of the first cause and of the end   */
 int           eof;           /* the transport reached its end              */
 int           input_lost;    /* a request could not be handed to the adapter:
                                 it stopped reading, or closed its input   */
 int           run;           /* DAP_RUN_*                                  */
 int           stop_pending;  /* a stop came while the start was not done   */
 int           stop_reported; /* on_stopped fired; the pump says STOPPED     */
 int           pause_pending; /* DAP_PAUSE_*: pause sent, its stop is awaited */
 int           pause_wanted;  /* DAP_PAUSE_*: he waits for it, refused or not */
 int           pauses_out;    /* pause requests the adapter has not answered */
 int           pauses_sent;   /* pause requests since the program went on   */
 int           pause_may_come;/* one of them may still interrupt the next run */
 int           pause_came;    /* ... and this stop is the first of that run */
 int           disconnect_done;/* disconnect answered, nothing left to wait */
 char          stop_reason[DAP_REASON_MAX];
 char          stop_desc[DAP_STOP_WORDS_MAX]; /* the adapter's description of the stop */
 char          stop_text[DAP_STOP_WORDS_MAX]; /* and its text */
 int           entry_bp_id;   /* the adapter's id of the entry function's breakpoint */
 int           panic_ids[DAP_PANIC_IDS_MAX]; /* its ids for the panic entry's breakpoints */
 int           n_panic_ids;
 int           stop_hit_panic; /* the last stopped event was a hit on one of them */
 int           stop_only_panic; /* and on none of the user's breakpoints */
 dap_hit      *at_brk;         /* lldb-dap: the hits told at this stop */
 int           n_at_brk;
 int           at_brk_cap;
 dap_hit      *was_at_brk;     /* and at the stop stepped from: told again, not met again */
 int           n_was_at_brk;
 int           was_at_brk_cap;
 int           brk_news;       /* the stop taken is a breakpoint met beside the focus */
 int           step_of;        /* the thread the user steps; 0 while he runs the program */
 int           stepped;        /* the adapter was asked for a step in this session */
 int           step_ended;     /* the stop taken is one the adapter calls a step's end */
 int           own_end;        /* the thread whose step or way out, his last, ended in this stop */
 int           held_for_hit;   /* his command showed a kept hit: the program has not gone on */
 char          went_on_from[DAP_STOP_WORDS_MAX]; /* the description of the stop last resumed from */
 struct json_object *program_args; /* the launch's "args", or NULL for none */
 int           lldb;          /* the adapter is lldb-dap (e_dap_set_lldb)   */
 int           locate_seq;    /* the stackTrace a stop is located by        */
 char          out_at[E_DAP_ADDRESS_MAX]; /* where a way out ends, "" for none */
 char          out_sp[E_DAP_ADDRESS_MAX]; /* and the caller's stack pointer  */
 int           out_frame;     /* the caller's frame, while it is asked      */
 int           out_here;      /* the innermost frame, in the same stack     */
 int           out_thread;    /* the thread that runs out                   */
 int           out_looks;     /* another thread met it: is ours there too?  */
 dap_pending   pending[DAP_PENDING_MAX];
 dap_bp_id    *bp_ids;       /* adapter breakpoint ids, grown as they come */
 int           bp_ids_n;
 int           bp_ids_cap;
 dap_gdb_word *words;         /* gdb's words still to come, grown likewise  */
 int           words_n;
 int           words_cap;
 int           words_asked;   /* how many there were at the last line asked */
 /* Requests whose answer goes to a callback (e_dap_request): the host's
    clock and timers, and which of them the waiting line and the deadline
    are counted for. */
 const E_D_REQ_IO *rio;       /* NULL: no waiting line and no deadline     */
 int           deadline_s;
 int           head_seq;      /* the oldest call out, or DAP_NO_SEQ        */
 int           waiting_shown; /* the waiting line names it               */
 /* The arguments a chain's step built for the request it is about to make
    (e_dap_stage_*), taken by e_dap_req_request. */
 char          staged_cmd[DAP_CMD_MAX];
 int           staged_quick;  /* the staged question has a short deadline */
 struct json_object *staged_args;
 char         *staged_file;
 int          *staged_lines;
 int           staged_n;
};

/* The fd to write requests to / read messages from, abstracting the transport. */
static int dap_wfd(e_dap_session *s) { return s->sock >= 0 ? s->sock : s->in_fd; }
static int dap_rfd(e_dap_session *s) { return s->sock >= 0 ? s->sock : s->out_fd; }

/* ---- low-level I/O ----------------------------------------------------- */

/* What the line that says the adapter stopped reading its input adds. */
#define DAP_INPUT_ENDS "Debug > Quit ends it"

/**
 * dap_input_name - The adapter as the status row names it when it stops
 * reading: its own name ("lldb-dap") once the host gave it, so the line
 * fits the row.
 */
static const char *dap_input_name(const e_dap_session *s)
{
 if (s->rio && s->rio->name && s->rio->name[0])
  return s->rio->name;
 return E_DAP_ADAPTER_WHAT;
}

/**
 * dap_socket_nonblocking - Make the adapter's socket return at once on a
 * read or a write: a request it does not take now is queued on the loop,
 * and the editor never waits inside a write to a wedged adapter.
 * @fd: the connected socket.
 */
static void dap_socket_nonblocking(int fd)
{
 int fl = fcntl(fd, F_GETFL, 0);

 if (fl >= 0)
  fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

/**
 * dap_socket_send_at_once - A request leaves when it is written, also behind
 * one the adapter has not acknowledged yet, so a key's answer never waits for
 * the peer's delayed acknowledgement.  A system that refuses keeps its way of
 * sending and the session works the same.
 * @fd: the connected TCP socket.
 */
static void dap_socket_send_at_once(int fd)
{
 int on = 1;

 (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
}

static int dap_start_fail(e_dap_session *s);
static int dap_start_status(const e_dap_session *s);

/**
 * dap_write_all - Hand one whole request (header and body) to the adapter.
 * @s: the session; @buf, @n: the framed request.
 *
 * Written now as far as the adapter reads, the rest by the loop behind any
 * request still waiting, so the editor keeps its keys while an adapter is
 * wedged, and the status row names it once it has read nothing for a
 * while.  A request it can no longer be given (its queue is full, or it
 * closed its input) loses the adapter's input for good: a start in progress
 * fails, and every later request ends at once as gone, never waiting for
 * an answer that cannot come.
 * Return: 0 when the request is on its way, -1 when the input is lost.
 */
static int dap_write_all(e_dap_session *s, const char *buf, size_t n)
{
 int r;

 if (wpe_sessend_over(&s->end))
  return -1;
 (void)wpe_sessend_watch_input(&s->end, dap_wfd(s));
 r = wpe_fd_write(dap_wfd(s), buf, n, dap_input_name(s), DAP_INPUT_ENDS);
 return wpe_sessend_wrote(&s->end, r);
}

/**
 * dap_send - Send a request; takes ownership of @args (may be NULL).
 * Return: its seq, or DAP_NO_SEQ when it could not be handed to the
 * adapter (dap_write_all).
 */
static int dap_send(e_dap_session *s, const char *command, struct json_object *args)
{
 int seq = ++s->seq;
 size_t len = 0;
 char *frame = e_dap_build_request(seq, command, args, &len);
 int r = -1;

 if (args)
  json_object_put(args);
 if (frame)
 {
  r = dap_write_all(s, frame, len);
  free(frame);
 }
 if (r != 0)
  return DAP_NO_SEQ;
 return seq;
}

/**
 * dap_output_read_once - One read of the adapter's pty, handed to the host.
 * @s: the session, its pty open.
 * Return: what read() answered, errno with it.
 */
static ssize_t dap_output_read_once(e_dap_session *s)
{
 char buf[DAP_READ_CHUNK];
 ssize_t n = read(s->pty_master, buf, sizeof(buf) - 1);

 if (n > 0)
 {
  buf[n] = '\0';
  if (s->host.on_output)
   s->host.on_output(buf, s->host.ud);
 }
 return n;
}

/* The most reads e_dap_drain_output_waiting makes in one call: far more than a
   pty holds, so only a program that goes on writing ever meets it. */
#define DAP_OUTPUT_READS_MAX 1024

/**
 * e_dap_drain_output_waiting - Read all that waits in the adapter's pty.
 * @s: the session, or NULL.
 *
 * What the user gets: the last lines his program wrote before it stopped or
 * ended.  dlv says "terminated" by its protocol while the program's text may
 * still wait in dlv's own terminal, more of it than one read takes.  The pty
 * is never closed here: whoever watches it finds it gone and lets it go.
 */
void e_dap_drain_output_waiting(e_dap_session *s)
{
 int reads;

 if (!s)
  return;
 for (reads = 0; reads < DAP_OUTPUT_READS_MAX && s->pty_master >= 0; reads++)
 {
  if (wpe_fd_readable_now(s->pty_master) != WPE_FD_READABLE)
   return;
  if (dap_output_read_once(s) <= 0)
   return;
 }
}

/**
 * e_dap_drain_output - Read what the debuggee wrote to the adapter's pty.
 * @s: the session.
 *
 * Reads once and hands the text to the host, so the program's output lands
 * in Messages and the program never stalls on a full pty.  When the pty is
 * gone (the adapter ended) it is closed and e_dap_output_fd answers -1.
 */
void e_dap_drain_output(e_dap_session *s)
{
 ssize_t n;

 if (!s || s->pty_master < 0)
  return;
 n = dap_output_read_once(s);
 if (n > 0)
  return;
 if (n < 0 && (errno == EINTR || errno == EAGAIN))
  return;
 wpe_fd_close(s->pty_master);         /* slave gone (EIO/EOF), and with it keys typed and not read */
 s->pty_master = -1;
}

/**
 * dap_read_once - Read what the adapter sent, once, into the reader.
 * @s: the session, its transport readable.
 *
 * End of file or a read error ends the session: an adapter that dies in
 * the middle of a message leaves its half message in the reader, never a
 * wait for the rest.
 * Return: 1 while the transport is open, 0 once it reached its end.
 */
static void dap_transport_ended(e_dap_session *s);

static int dap_read_once(e_dap_session *s)
{
 char buf[DAP_READ_CHUNK];
 ssize_t n;

 if (s->eof)
  return 0;
 n = read(dap_rfd(s), buf, sizeof(buf));
 if (n > 0)
 {
  e_dap_reader_push(&s->rd, buf, (size_t)n);
  return 1;
 }
 if (n < 0 && (errno == EINTR || errno == EAGAIN))
  return 1;
 dap_transport_ended(s);
 return 0;
}

static int dap_fd_readable_now(int fd);

/**
 * dap_transport_readable_now - Would a read of the transport return at once?
 * @s: the session.
 *
 * Lets the run pump be called at any time, readable or not, without ever
 * blocking the editor: it then only answers what was already read.
 */
static int dap_transport_readable_now(e_dap_session *s)
{
 if (s->eof)
  return 0;
 return dap_fd_readable_now(dap_rfd(s));
}

/**
 * dap_fd_readable_now - Would a read (or accept) of @fd return at once?
 * @fd: a descriptor, or -1.
 */
static int dap_fd_readable_now(int fd)
{
 if (fd < 0)
  return 0;
 return wpe_fd_readable_now(fd) != WPE_FD_NOT_READABLE;
}

/**
 * e_dap_discard_input - Read what the adapter sent, once, and drop it.
 * @s: the session, its answers no longer wanted (Quit waits for the
 * adapter's exit).
 *
 * Keeps an adapter that writes while it exits from blocking on a full
 * pipe, without keeping what it wrote: one that writes without end cannot
 * grow the editor's memory while Quit waits.  Reads only what is there.
 */
void e_dap_discard_input(e_dap_session *s)
{
 char buf[DAP_READ_CHUNK];
 ssize_t n;

 if (!s || !dap_transport_readable_now(s))
  return;
 n = read(dap_rfd(s), buf, sizeof(buf));
 if (n > 0 || (n < 0 && (errno == EINTR || errno == EAGAIN)))
  return;
 dap_transport_ended(s);
}

/**
 * dap_pop_message - The next complete message already read, or NULL.
 * @s: the session.
 *
 * A malformed frame is skipped (the reader drops it), so one bad frame
 * never hides the good ones behind it.
 */
static struct json_object *dap_pop_message(e_dap_session *s)
{
 for (;;)
 {
  int err = 0;
  struct json_object *m = e_dap_reader_pop(&s->rd, &err);

  if (m || !err)
   return m;
 }
}

/* ---- message helpers --------------------------------------------------- */

static const char *obj_str(struct json_object *o, const char *k)
{
 struct json_object *v = NULL;
 if (o && json_object_object_get_ex(o, k, &v))
  return json_object_get_string(v);
 return NULL;
}

static int obj_int(struct json_object *o, const char *k, int dflt)
{
 struct json_object *v = NULL;
 if (o && json_object_object_get_ex(o, k, &v))
  return json_object_get_int(v);
 return dflt;
}

static struct json_object *obj_obj(struct json_object *o, const char *k)
{
 struct json_object *v = NULL;
 if (o && json_object_object_get_ex(o, k, &v))
  return v;
 return NULL;
}

/**
 * dap_note_exit_code - Keep the exit code an `exited` event carries.
 * @s: the session; @body: the event's body.
 *
 * The user reads "Program exited with code N" at the end of an adapter
 * session as under gdb, so a failing program is told apart from one that
 * succeeded.  Only `exited` has the code; `terminated` never does.
 */
static void dap_note_exit_code(e_dap_session *s, struct json_object *body)
{
 struct json_object *v = NULL;

 if (!body || !json_object_object_get_ex(body, "exitCode", &v))
  return;
 s->exit_code = json_object_get_int(v);
 s->exit_known = 1;
}

/* The `process` event's startMethod for a program the adapter started
   itself; `attach` and `attachForSuspendedLaunch` name one it joined. */
#define DAP_START_METHOD_LAUNCH "launch"

/**
 * dap_process_was_launched - Did the adapter start the program a `process`
 * event names, rather than attach to one already running?
 * @body: the event's body.
 *
 * Quit ends only a program the session started: a process the user had
 * running and attached the debugger to goes on after the session.  An
 * event without startMethod is taken as a launch, which is all the editor
 * asks adapters for.
 * Return: 1 for a launch, 0 otherwise.
 */
static int dap_process_was_launched(struct json_object *body)
{
 struct json_object *v = NULL;
 const char *how;

 if (!json_object_object_get_ex(body, "startMethod", &v))
  return 1;
 how = json_object_get_string(v);
 return how != NULL && strcmp(how, DAP_START_METHOD_LAUNCH) == 0;
}

/**
 * dap_note_program_pid - Keep the process number a `process` event names.
 * @s: the session; @body: the event's body.
 *
 * Quit asks the adapter to end the program; one that answers and leaves it
 * running would leave the user's program behind the session, so the editor
 * keeps the number to end it itself.  A remote program (isLocalProcess
 * false), a process the adapter attached to rather than started (the
 * user's own, which must outlive the session) and a number that is not a
 * process (lldb-dap may say 0) are not kept.
 */
static void dap_note_program_pid(e_dap_session *s, struct json_object *body)
{
 struct json_object *v = NULL;
 int pid;

 if (!body || !json_object_object_get_ex(body, "systemProcessId", &v))
  return;
 pid = json_object_get_int(v);
 if (json_object_object_get_ex(body, "isLocalProcess", &v) &&
     !json_object_get_boolean(v))
  return;
 if (!dap_process_was_launched(body))
  return;
 if (pid > 0)
  wpe_procid_mark(pid, &s->heard);     /* now, while the number is surely the program's */
}

/**
 * e_dap_program_mark - The program the adapter said it runs, while it runs.
 * @s: the session.
 *
 * Return: its mark, taken at the adapter's `process` event; process number 0
 * when the adapter named none or said the program ended (the number may
 * be another process's by then).
 */
WpeProcidMark e_dap_program_mark(const e_dap_session *s)
{
 static const WpeProcidMark none;

 if (!s || s->program_ended)
  return none;
 return s->heard;
}

static int obj_bool(struct json_object *o, const char *k)
{
 struct json_object *v = NULL;
 if (o && json_object_object_get_ex(o, k, &v))
  return json_object_get_boolean(v);
 return 0;
}

/**
 * dap_response_refused - Is @m a response with "success": false?
 * @m: a message from the adapter.
 */
static int dap_response_refused(struct json_object *m)
{
 struct json_object *v = NULL;
 const char *type = obj_str(m, "type");

 if (!type || strcmp(type, "response"))
  return 0;
 if (!json_object_object_get_ex(m, "success", &v))
  return 0;
 return !json_object_get_boolean(v);
}

/**
 * dap_refusal_text - The adapter's own words for a refused request.
 * @m: the refusing response.
 *
 * dlv puts its build error in body.error.format, the others a short
 * "message"; the user reads that instead of a bare "failed".
 */
static const char *dap_refusal_text(struct json_object *m)
{
 const char *why = obj_str(obj_obj(obj_obj(m, "body"), "error"), "format");

 if (!why || !*why)
  why = obj_str(m, "message");
 if (!why || !*why)
  why = "the debug adapter refused the request";
 return why;
}

/* ---- the dispatcher: every answer reaches its owner ----------------------
 *
 * Each request whose answer matters is registered with its seq and what
 * the answer is for.  Every read hands each message to dap_dispatch: a
 * response goes to the owner of its seq, an event to dap_handle_event.  So
 * a setBreakpoints answer that comes while a stackTrace or an evaluate at
 * a stop is out reaches on_breakpoints, an event that comes then is never
 * taken for the answer, and a stop that comes before the answer to the
 * continue that caused it (dlv's pause) is the stop.
 */

/**
 * dap_pending_find - The owner of the answer to request @seq, or NULL.
 * @s: the session; @seq: a request's seq.
 */
static dap_pending *dap_pending_find(e_dap_session *s, int seq)
{
 int i;

 if (seq == DAP_NO_SEQ)
  return NULL;
 for (i = 0; i < DAP_PENDING_MAX; i++)
  if (s->pending[i].kind != DAP_REQ_FREE && s->pending[i].seq == seq)
   return &s->pending[i];
 return NULL;
}

/**
 * dap_pending_release - Forget a request: its answer came or never will.
 * @p: the table slot.
 */
static void dap_pending_release(dap_pending *p)
{
 free(p->file);
 free(p->lines);
 memset(p, 0, sizeof(*p));
}

/**
 * dap_pending_free_slot - A table slot no request owns, or NULL when every
 * one waits for an answer.
 * @s: the session.
 */
static dap_pending *dap_pending_free_slot(e_dap_session *s)
{
 int i;

 for (i = 0; i < DAP_PENDING_MAX; i++)
  if (s->pending[i].kind == DAP_REQ_FREE)
   return &s->pending[i];
 return NULL;
}

/**
 * dap_slot_fill - Register a request that went out: the one write through
 * a table slot.
 * @p: a free slot; @what: the request as the caller described it.
 *
 * A request is registered only after the adapter was handed it, so a send
 * that fails leaves the table as it was and nobody can be told twice about
 * a request that never went out.  Callers describe the request in a local
 * and call this once, after the send.
 */
static void dap_slot_fill(dap_pending *p, const dap_pending *what)
{
 *p = *what;
}

/**
 * dap_send_owned - Send a request and register who owns its answer.
 * @s: the session; @command, @args: the request (@args is taken over);
 * @kind: DAP_REQ_*, what the answer is for.
 *
 * A request is not sent when its answer could not be routed (the table is
 * full of unanswered requests, or the adapter is gone): the caller then
 * knows at once instead of waiting for an answer that would be dropped.
 * Return: the request's seq, or DAP_NO_SEQ when it was not sent.
 */
static int dap_send_owned(e_dap_session *s, const char *command,
                          struct json_object *args, int kind)
{
 dap_pending *p = dap_pending_free_slot(s);
 dap_pending what;
 int seq;

 if (!p || s->eof)
 {
  if (args)
   json_object_put(args);
  return DAP_NO_SEQ;
 }
 seq = dap_send(s, command, args);
 if (seq == DAP_NO_SEQ)
  return DAP_NO_SEQ;
 memset(&what, 0, sizeof what);
 what.kind = kind;
 what.seq = seq;
 dap_slot_fill(p, &what);
 return seq;
}

/**
 * dap_pending_free_all - Forget every unanswered request (the session ends).
 * @s: the session.
 */
static void dap_pending_free_all(e_dap_session *s)
{
 int i;

 for (i = 0; i < DAP_PENDING_MAX; i++)
  dap_pending_release(&s->pending[i]);
}

static void dap_breakpoints_answered(e_dap_session *s, const char *file,
                                     const int *lines, int n,
                                     struct json_object *m);

/* ---- breakpoint ids: the line the host asked for, by the adapter's id --- */

/**
 * dap_bp_ids_forget_file - setBreakpoints replaced one file's breakpoints:
 * forget the ids the adapter gave them before.
 * @s: the session; @file: the file's absolute path.
 */
static void dap_bp_ids_forget_file(e_dap_session *s, const char *file)
{
 int i = 0;

 while (i < s->bp_ids_n)
 {
  if (strcmp(s->bp_ids[i].file, file))
  {
   i++;
   continue;
  }
  free(s->bp_ids[i].file);
  s->bp_ids[i] = s->bp_ids[--s->bp_ids_n];
 }
}

/**
 * dap_bp_ids_find - The host's line for adapter breakpoint @id, or NULL.
 * @s: the session; @id: the id from a setBreakpoints answer.
 */
static dap_bp_id *dap_bp_ids_find(e_dap_session *s, int id)
{
 int i;

 if (id == DAP_NO_ID)
  return NULL;
 for (i = 0; i < s->bp_ids_n; i++)
  if (s->bp_ids[i].id == id)
   return &s->bp_ids[i];
 return NULL;
}

/**
 * dap_bp_ids_remember - Keep which host line the adapter's @id stands for.
 * @s: the session; @id: the adapter's id; @file, @line: the host's.
 *
 * gdb answers a breakpoint it cannot place yet as pending and later sends
 * a `breakpoint` event that names only the id; this lets that event reach
 * the line the user marked.
 */
static void dap_bp_ids_remember(e_dap_session *s, int id, const char *file,
                                int line)
{
 char *copy;

 if (id == DAP_NO_ID || dap_bp_ids_find(s, id))
  return;
 if (!dap_grow((void **)&s->bp_ids, &s->bp_ids_cap, s->bp_ids_n + 1,
               sizeof(*s->bp_ids)))
  return;
 copy = strdup(file);
 if (!copy)
  return;
 s->bp_ids[s->bp_ids_n].id = id;
 s->bp_ids[s->bp_ids_n].line = line;
 s->bp_ids[s->bp_ids_n].file = copy;
 s->bp_ids[s->bp_ids_n].marked = 1;
 s->bp_ids_n++;
}

/**
 * dap_places_marked - Note which of these places the user still has a
 * breakpoint at.
 * @at, @n_at: the places; @file, @lines, @n: the file's list as just sent.
 */
static void dap_places_marked(dap_bp_id *at, int n_at, const char *file,
                              const int *lines, int n)
{
 int i, k;

 for (i = 0; i < n_at; i++)
 {
  if (!at[i].file || strcmp(at[i].file, file))
   continue;
  at[i].marked = 0;
  for (k = 0; k < n; k++)
   if (lines[k] == at[i].line)
    at[i].marked = 1;
 }
}

/**
 * dap_marks_sent - A file's breakpoints were sent: a hit kept for the user
 * follows them at once, not when the adapter has answered.  One he took off
 * does not stop him, and one he set again does.
 * @s: the session; @file: the absolute path; @lines, @n: its whole list.
 */
static void dap_marks_sent(e_dap_session *s, const char *file,
                           const int *lines, int n)
{
 int i;

 dap_places_marked(s->bp_ids, s->bp_ids_n, file, lines, n);
 for (i = 0; i < s->n_at_brk; i++)
  dap_places_marked(s->at_brk[i].at, s->at_brk[i].n_at, file, lines, n);
}

/**
 * dap_hit_free - Give back what a hit holds.
 * @hit: the hit.
 */
static void dap_hit_free(dap_hit *hit)
{
 while (hit->n_at > 0)
  free(hit->at[--hit->n_at].file);
 free(hit->at);
 hit->at = NULL;
}

/**
 * dap_hits_drop - Forget a stop's hits.
 * @hits, @n: the list and its length, 0 afterwards.
 */
static void dap_hits_drop(dap_hit *hits, int *n)
{
 while (*n > 0)
  dap_hit_free(&hits[--*n]);
}

/**
 * dap_bp_ids_forget_id - The adapter removed breakpoint @id.
 * @s: the session; @id: its id.
 */
static void dap_bp_ids_forget_id(e_dap_session *s, int id)
{
 dap_bp_id *b = dap_bp_ids_find(s, id);

 if (!b)
  return;
 free(b->file);
 *b = s->bp_ids[--s->bp_ids_n];
}

/**
 * dap_bp_ids_free - Forget every breakpoint id (the session ends).
 * @s: the session.
 */
static void dap_bp_ids_free(e_dap_session *s)
{
 while (s->bp_ids_n > 0)
  free(s->bp_ids[--s->bp_ids_n].file);
 free(s->bp_ids);
 s->bp_ids = NULL;
 s->bp_ids_cap = 0;
 while (s->words_n > 0)
  free(s->words[--s->words_n].file);
 free(s->words);
 s->words = NULL;
 s->words_cap = 0;
}

/**
 * dap_bp_message - What the adapter said about one breakpoint.
 * @bp: the breakpoint as the adapter sent it; @verified: whether it took it.
 *
 * Its "message" when it gave one; for one it did not take, its "reason"
 * ("pending", "failed") otherwise, so the user can be told why.  An adapter
 * that answers "not verified" with neither gets DAP_NO_REASON_WORDS: the
 * user reads that the debugger gave no reason, not a hollow mark with
 * nothing said (the Scala adapter answers a comment line so).  A "pending"
 * reason is kept as it is: the adapter may verify it later with a
 * `breakpoint` event, so it is not told as a refusal.  No answer for the
 * line at all gives NULL: nothing is said and the mark stays hollow.
 * Return: the text, or NULL.
 */
static const char *dap_bp_message(struct json_object *bp, int verified)
{
 const char *msg = obj_str(bp, "message");
 const char *reason;

 if (msg && *msg)
  return msg;
 if (verified)
  return NULL;
 reason = obj_str(bp, "reason");
 if (reason && *reason)
  return reason;
 return DAP_NO_REASON_WORDS;
}

/**
 * dap_tell_breakpoints - Pass the adapter's word on breakpoints to the host.
 * @s: the session; @file, @lines, @verified, @msg, @n: see on_breakpoints.
 */
static void dap_tell_breakpoints(e_dap_session *s, const char *file,
                                 const int *lines, const int *verified,
                                 const char *const *msg, int n)
{
 if (!s->host.on_breakpoints || n <= 0)
  return;
 s->host.on_breakpoints(file, lines, verified, msg, n, s->host.ud);
}

static void dap_word_expect(e_dap_session *s, int id,
                            struct json_object *bp, const char *file,
                            int line, int verified);

/**
 * dap_bp_entry_read - Read the adapter's answer for one asked-for line.
 * @s: the session; @file, @line: the host's breakpoint; @bp: the
 * adapter's entry for it, or NULL when the answer has none;
 * @verified, @msg: receive what on_breakpoints passes on.
 */
static void dap_bp_entry_read(e_dap_session *s, const char *file, int line,
                              struct json_object *bp, int *verified,
                              const char **msg)
{
 *verified = 0;
 *msg = NULL;
 if (!bp)
  return;
 *verified = obj_bool(bp, "verified");
 *msg = dap_bp_message(bp, *verified);
 dap_bp_ids_remember(s, obj_int(bp, "id", DAP_NO_ID), file, line);
 dap_word_expect(s, obj_int(bp, "id", DAP_NO_ID), bp, file,
                 obj_int(bp, "line", line), *verified);
}

/**
 * dap_bp_list_item - Entry @i of the answer's breakpoint list, or NULL.
 * @list: body.breakpoints of a setBreakpoints answer (may be NULL); @i: it.
 */
static struct json_object *dap_bp_list_item(struct json_object *list, int i)
{
 if (!list || !json_object_is_type(list, json_type_array))
  return NULL;
 if (i >= (int)json_object_array_length(list))
  return NULL;
 return json_object_array_get_idx(list, i);
}

/**
 * dap_breakpoints_answered - setBreakpoints was answered: tell the host
 * which of the file's breakpoints the adapter took.
 * @s: the session; @file: the file's absolute path; @lines, @n: the lines
 * asked for; @m: the response.
 *
 * The answer lists the breakpoints in the order they were asked for.  A
 * refused request leaves every one of them untaken, with the adapter's
 * words as the reason.
 */
static void dap_breakpoints_answered(e_dap_session *s, const char *file,
                                     const int *lines, int n,
                                     struct json_object *m)
{
 int *verified;
 const char **msg;
 struct json_object *list = obj_obj(obj_obj(m, "body"), "breakpoints");
 int refused = dap_response_refused(m);
 int i;

 if (!file || (!lines && n > 0))
  return;
 if (n <= 0)
 {
  dap_bp_ids_forget_file(s, file);     /* the file's last breakpoint is gone */
  return;
 }
 verified = malloc(sizeof(int) * (size_t)n);
 msg = malloc(sizeof(char *) * (size_t)n);
 if (!verified || !msg)
 {
  free(verified);
  free(msg);
  return;
 }
 dap_bp_ids_forget_file(s, file);
 for (i = 0; i < n; i++)
  dap_bp_entry_read(s, file, lines[i], dap_bp_list_item(list, i),
                    &verified[i], &msg[i]);
 if (refused)
  for (i = 0; i < n; i++)
   msg[i] = dap_refusal_text(m);
 dap_tell_breakpoints(s, file, lines, verified, msg, n);
 free(verified);
 free(msg);
}

/**
 * dap_tell_one_breakpoint - A `breakpoint` event changed one breakpoint.
 * @s: the session; @file, @line: the host's breakpoint; @bp: the adapter's.
 */
static void dap_tell_one_breakpoint(e_dap_session *s, const char *file,
                                    int line, struct json_object *bp)
{
 int verified = obj_bool(bp, "verified");
 const char *msg = dap_bp_message(bp, verified);

 dap_tell_breakpoints(s, file, &line, &verified, &msg, 1);
}

/**
 * dap_breakpoint_event - The adapter changed a breakpoint on its own.
 * @s: the session; @body: the `breakpoint` event's body.
 *
 * gdb sends one when a pending breakpoint gets placed, which is when the
 * user's mark can turn from "not yet" to "set".  A breakpoint the adapter
 * did not get from us is told under the place the adapter gives it.
 */
static void dap_breakpoint_event(e_dap_session *s, struct json_object *body)
{
 struct json_object *bp = obj_obj(body, "breakpoint");
 const char *why = obj_str(body, "reason");
 const char *path = obj_str(obj_obj(bp, "source"), "path");
 int id = obj_int(bp, "id", DAP_NO_ID);
 int line = obj_int(bp, "line", 0);
 dap_bp_id *known;

 if (!bp)
  return;
 if (why && !strcmp(why, "removed"))
 {
  dap_bp_ids_forget_id(s, id);
  return;
 }
 known = dap_bp_ids_find(s, id);
 if (known)
 {
  dap_tell_one_breakpoint(s, known->file, known->line, bp);
  return;
 }
 if (!path || line <= 0)
  return;
 dap_bp_ids_remember(s, id, path, line);
 dap_tell_one_breakpoint(s, path, line, bp);
}

/* ---- the stop: located with one stackTrace, then told ------------------- */

static void dap_out_end(e_dap_session *s);

/**
 * dap_ask_line_end - Ask gdb to end the line its program left unfinished,
 * when gdb itself carries the program's output (no terminal: DAP_TAIL_ASK).
 * @s: the session; gdb is the adapter that names an exit query.
 *
 * Nobody waits for the answer here: no key is held by it, and the text comes
 * when the mark does (dap_line_end_came).
 * Return: 1 when the question went out.
 */
static int dap_ask_line_end(e_dap_session *s)
{
 struct json_object *args;

 if (!s->exit_query || s->program_tty)
  return 0;
 args = json_object_new_object();
 json_object_object_add(args, "expression", json_object_new_string(DAP_TAIL_ASK));
 json_object_object_add(args, "context", json_object_new_string("repl"));
 if (dap_send_owned(s, "evaluate", args, DAP_REQ_TAIL) == DAP_NO_SEQ)
  return 0;
 s->marks_due++;
 s->mark_given_up = 0;
 s->words_asked = s->words_n;
 return 1;
}

int e_dap_mark_awaited(const e_dap_session *s)
{
 return s && s->marks_due && !s->mark_given_up;
}

void e_dap_mark_give_up(e_dap_session *s)
{
 if (s)
  s->mark_given_up = 1;
}

/**
 * dap_line_question_open - Does gdb still owe an answer to dap_ask_line_end?
 * @s: the session.
 * Return: 1 while one is unanswered, so a gdb that answers nothing is not
 * asked at every stop.
 */
static int dap_line_question_open(const e_dap_session *s)
{
 int i;

 for (i = 0; i < DAP_PENDING_MAX; i++)
  if (s->pending[i].kind == DAP_REQ_TAIL)
   return 1;
 return 0;
}

/**
 * dap_hits_shown - The thread the user is shown has had its hit seen: Run
 * goes on from it without showing it again.
 * @s: the session, about to tell its host of a stop.
 */
static void dap_hits_shown(e_dap_session *s)
{
 int i;

 for (i = 0; i < s->n_at_brk; i++)
  if (s->at_brk[i].thread == s->thread_id)
   s->at_brk[i].shown = 1;
}

/**
 * dap_tell_stopped - The stop is located: tell the host and end the run.
 * @s: the session; @file, @line: the top frame's source (NULL, 0 when it
 * has none, e.g. Go's pre-main entry stop).
 *
 * The program's own output is forwarded from here on for an adapter that
 * never said the debuggee runs (no `process` event); one that does say it
 * started forwarding earlier, at that event.
 */
static void dap_tell_stopped(e_dap_session *s, const char *file, int line)
{
 dap_out_end(s);
 dap_hits_shown(s);
 s->run = DAP_RUN_STOPPED;
 s->stop_reported = 1;
 s->forward_output = 1;
 /* Asked before the host can resume; not again while gdb owes an answer. */
 if (!dap_line_question_open(s))
  (void)dap_ask_line_end(s);
 if (s->host.on_stopped)
  s->host.on_stopped(file, line, s->stop_reason, s->host.ud);
}

/**
 * dap_locate - Ask where the program stopped: stackTrace of the top frame.
 * @s: the session, its program just stopped.
 *
 * The answer comes through the dispatcher, so neither the pump nor the
 * editor waits for it.
 */
static void dap_locate(e_dap_session *s)
{
 struct json_object *args = json_object_new_object();

 json_object_object_add(args, "threadId", json_object_new_int(s->thread_id));
 json_object_object_add(args, "startFrame", json_object_new_int(0));
 json_object_object_add(args, "levels", json_object_new_int(1));
 s->run = DAP_RUN_LOCATING;
 s->locate_seq = dap_send_owned(s, "stackTrace", args, DAP_REQ_LOCATE);
 if (s->locate_seq == DAP_NO_SEQ)
  dap_tell_stopped(s, NULL, 0);
}

/* ---- a way out to a caller's instruction --------------------------------
 *
 * lldb (21) judges the place a step out ends at by its line, and one without
 * a line does not count as a place to stop: it steps on through it, and when
 * the call was the last thing on its line the program runs away, to the next
 * breakpoint or its end.  rustc writes such instructions behind a call whose
 * result is handed on, and a function of its library may have no lines at
 * all.  So under lldb-dap the way out is a breakpoint on the instruction the
 * caller goes on at, for one run: lldb stops there whatever the line.
 *
 * A function that calls itself has many calls that go on at that instruction,
 * and the deepest gets there first.  What tells them apart is the stack
 * pointer: the caller's own has its value, or a higher one, only when all it
 * called has returned.  So the breakpoint holds only from there on.
 *
 * A function the compiler put into its caller has no call to return from.  It
 * shares the caller's stack pointer and its place, and lldb's own step out
 * leaves it.  Both are needed to tell: a function that keeps nothing on the
 * stack has its caller's pointer on arm64, and one that calls itself may
 * stand where its caller goes on.
 *
 * The caller's frame is asked for both ($sp, $pc) before the program runs.
 * The address in lldb-dap's stackTrace is no use here: for a caller with an
 * inlined call in it, it names the start of that call. */
#define DAP_OUT_STACK        "$sp"     /* lldb's names for them on every machine */
#define DAP_OUT_PLACE        "$pc"
#define DAP_OUT_WHEN_FMT     DAP_OUT_STACK " >= %s"
#define DAP_OUT_SHARED_FMT   DAP_OUT_STACK " == %s && " DAP_OUT_PLACE " == %s"
#define DAP_OUT_GOROUTINE_FMT "runtime.curg.goid == %d" /* dlv: this goroutine alone */
#define DAP_OUT_ASK_MAX      (2 * E_DAP_ADDRESS_MAX + 32)

/**
 * dap_out_break - What sets the way out's breakpoint, or takes it off.
 * @at: the address, "" for none; @when: the condition it holds under, "" for
 * every call that gets there.
 * Return: the arguments of setInstructionBreakpoints.
 */
static struct json_object *dap_out_break(const char *at, const char *when)
{
 struct json_object *args = json_object_new_object();
 struct json_object *list = json_object_new_array();
 struct json_object *bp;

 if (at[0])
 {
  bp = json_object_new_object();
  json_object_object_add(bp, "instructionReference", json_object_new_string(at));
  if (when[0])
   json_object_object_add(bp, "condition", json_object_new_string(when));
  json_object_array_add(list, bp);
 }
 json_object_object_add(args, "breakpoints", list);
 return args;
}

static const dap_hit *dap_hit_kept(e_dap_session *s);
static int dap_hit_is_panic(const e_dap_session *s, const dap_hit *hit);

/**
 * dap_locate_hit - The stop to show is a hit of this stop not shown yet.
 * @s: the stopped session; @hit: the hit.
 */
static void dap_locate_hit(e_dap_session *s, const dap_hit *hit)
{
 s->thread_id = hit->thread;
 s->stop_hit_panic = s->stop_only_panic = dap_hit_is_panic(s, hit);
 s->step_ended = 0;
 (void)WPE_FMT_SHOWN(s->stop_reason, "%s", DAP_REASON_BREAKPOINT);
 dap_locate(s);
}

/**
 * dap_out_end - The program is stopped, there or on the way: the breakpoint
 * goes, so no later run stops at a place he did not ask for.
 * @s: the session.
 */
static void dap_out_end(e_dap_session *s)
{
 if (!s->out_at[0])
  return;
 s->out_at[0] = '\0';
 s->out_looks = 0;
 (void)dap_send(s, "setInstructionBreakpoints", dap_out_break("", ""));
}

/**
 * dap_leave_breakpoints - The program goes on: keep which threads stood at a
 * breakpoint, so lldb-dap telling them again is not taken for a new hit.
 * @s: the session; @verb: the request that resumes.
 *
 * Continue takes every thread from its place, so none is kept for it.
 */
static void dap_leave_breakpoints(e_dap_session *s, const char *verb)
{
 int steps = strcmp(verb, DAP_VERB_CONTINUE) != 0;
 dap_hit *old = s->was_at_brk;
 int old_cap = s->was_at_brk_cap;

 dap_hits_drop(s->was_at_brk, &s->n_was_at_brk);
 s->was_at_brk = s->at_brk;
 s->was_at_brk_cap = s->at_brk_cap;
 s->n_was_at_brk = s->n_at_brk;
 s->at_brk = old;
 s->at_brk_cap = old_cap;
 s->n_at_brk = 0;
 if (!steps)
  dap_hits_drop(s->was_at_brk, &s->n_was_at_brk);
 s->brk_news = 0;
 s->step_of = steps ? s->thread_id : 0;
 s->stepped |= steps;
 s->step_ended = 0;
 s->own_end = 0;
}

/**
 * dap_send_resume - Send a request that lets the stopped thread go on.
 * @s: the session; @verb: "continue", "next", "stepIn" or "stepOut".
 * Return: its seq, or DAP_NO_SEQ when it was not sent.
 */
static int dap_send_resume(e_dap_session *s, const char *verb)
{
 struct json_object *args = json_object_new_object();

 json_object_object_add(args, "threadId", json_object_new_int(s->thread_id));
 dap_leave_breakpoints(s, verb);
 return dap_send_owned(s, verb, args, DAP_REQ_RESUME);
}

/**
 * dap_pause_over - Nobody waits for the stop of a Pause any more: it came, or
 * the session ends.
 * @s: the session.
 */
static void dap_pause_over(e_dap_session *s)
{
 s->pause_pending = 0;
 s->pause_wanted = 0;
}

/**
 * dap_out_may_go_on - Is the way out still to be begun?  A Pause asked while
 * it was made ready is the stop: the program has not run yet.
 * @s: the session.
 * Return: 1 when it is, 0 when the answer just read begins nothing.
 */
static int dap_out_may_go_on(e_dap_session *s)
{
 if (s->run != DAP_RUN_GOING)
  return 0;
 if (!s->pause_pending)
  return 1;
 dap_pause_over(s);
 (void)WPE_FMT_SHOWN(s->stop_reason, "%s", DAP_REASON_PAUSE);
 dap_locate(s);
 return 0;
}

/**
 * dap_out_ask - Ask lldb for one of its registers, or about two of them, as
 * they are in a frame.
 * @s: the session; @frame: the frame's id; @what: the expression; @kind: who
 * takes the answer (DAP_REQ_OUT_*).
 * Return: 1 when sent, else 0.
 */
static int dap_out_ask(e_dap_session *s, int frame, const char *what, int kind)
{
 struct json_object *args = json_object_new_object();

 json_object_object_add(args, "expression", json_object_new_string(what));
 json_object_object_add(args, "frameId", json_object_new_int(frame));
 json_object_object_add(args, "context", json_object_new_string("watch"));
 return dap_send_owned(s, "evaluate", args, kind) != DAP_NO_SEQ;
}

/**
 * dap_out_register - Take a register's value out of its answer.
 * @m: the answer; @value: receives it.
 * Return: 1, or 0 when the answer is no address (@value is then empty).
 */
static int dap_out_register(struct json_object *m, char value[E_DAP_ADDRESS_MAX])
{
 const char *said = obj_str(obj_obj(m, "body"), "result");

 value[0] = '\0';
 if (dap_response_refused(m) || !said || strncmp(said, "0x", 2) || !said[2] ||
     said[2 + strspn(said + 2, "0123456789abcdefABCDEF")])
  return 0;
 return wpe_fmt_whole(value, E_DAP_ADDRESS_MAX, "%s", said) == WPE_FMT_OK;
}

/**
 * dap_out_by_adapter - Leave by the adapter's own step out: nothing returns
 * to the caller here, or lldb did not say where the caller stands.
 * @s: the session.
 */
static void dap_out_by_adapter(e_dap_session *s)
{
 s->out_at[0] = '\0';
 if (dap_send_resume(s, "stepOut") == DAP_NO_SEQ)
  dap_locate(s);
}

/**
 * dap_out_stack_answered - The caller's stack pointer was answered: ask for
 * the place it goes on at.
 * @s: the session; @m: the response.
 */
static void dap_out_stack_answered(e_dap_session *s, struct json_object *m)
{
 if (!dap_out_may_go_on(s))
  return;
 if (!dap_out_register(m, s->out_sp) ||
     !dap_out_ask(s, s->out_frame, DAP_OUT_PLACE, DAP_REQ_OUT_PLACE))
  dap_out_by_adapter(s);
}

/**
 * dap_out_place_answered - The place the caller goes on at was answered: ask
 * whether the program stands in a function put into that caller.
 * @s: the session; @m: the response.
 */
static void dap_out_place_answered(e_dap_session *s, struct json_object *m)
{
 char ask[DAP_OUT_ASK_MAX];

 if (!dap_out_may_go_on(s))
  return;
 if (!dap_out_register(m, s->out_at) ||
     WPE_FMT_WHOLE(ask, DAP_OUT_SHARED_FMT, s->out_sp, s->out_at) != WPE_FMT_OK ||
     !dap_out_ask(s, s->out_here, ask, DAP_REQ_OUT_SHARED))
  dap_out_by_adapter(s);
}

/**
 * dap_out_shared_answered - It is known whether a call is to return: set the
 * breakpoint where the caller goes on, for that one call.
 * @s: the session; @m: the response.
 */
static void dap_out_shared_answered(e_dap_session *s, struct json_object *m)
{
 const char *said = obj_str(obj_obj(m, "body"), "result");
 char when[DAP_OUT_ASK_MAX];

 if (!dap_out_may_go_on(s))
  return;
 if (dap_response_refused(m) || !said || strcmp(said, "false") ||
     WPE_FMT_WHOLE(when, DAP_OUT_WHEN_FMT, s->out_sp) != WPE_FMT_OK ||
     dap_send_owned(s, "setInstructionBreakpoints", dap_out_break(s->out_at, when), DAP_REQ_OUT_SET) == DAP_NO_SEQ)
  dap_out_by_adapter(s);
}

/**
 * dap_out_pause - He pauses while the program runs out: stop at the next
 * call that gets to the caller's instruction, the deeper ones too.
 * @s: the session.
 *
 * lldb looks at every such call by itself and goes on, and a pause that comes
 * between two of them is lost.  Without its condition the breakpoint stops
 * at the next one, and that stop is the Pause.  dlv loses none, and its way
 * out has no stack pointer.
 */
static void dap_out_pause(e_dap_session *s)
{
 if (s->out_at[0] && s->out_sp[0])
  (void)dap_send(s, "setInstructionBreakpoints", dap_out_break(s->out_at, ""));
}

/**
 * dap_pause_refused - The adapter does not pause: the program runs on, and a
 * way out goes to its end again.  A stop that comes now has its own reason;
 * he still waits, so e_dap_pause_lost_again may ask anew.
 * @s: the session.
 */
static void dap_pause_refused(e_dap_session *s)
{
 char when[DAP_OUT_ASK_MAX];

 s->pause_pending = 0;
 if (s->run == DAP_RUN_GOING && s->out_at[0] && s->out_sp[0] &&
     WPE_FMT_WHOLE(when, DAP_OUT_WHEN_FMT, s->out_sp) == WPE_FMT_OK)
  (void)dap_send(s, "setInstructionBreakpoints", dap_out_break(s->out_at, when));
}

/* How dlv refuses a second breakpoint at one instruction. */
#define DAP_DLV_PLACE_TAKEN "Breakpoint exists"

/**
 * dap_out_place_is_taken - Did dlv refuse the way out's breakpoint because one
 * of his stands at that instruction?
 * @s: the session; @list: the breakpoints of the answer, or NULL.
 *
 * A call that gives nothing back returns to the first instruction of the next
 * line, where a breakpoint on that line stands.
 * Return: 1 when it did.
 */
static int dap_out_place_is_taken(const e_dap_session *s, struct json_object *list)
{
 const char *why;

 if (s->out_sp[0] || !list || !json_object_is_type(list, json_type_array) ||
     json_object_array_length(list) == 0)
  return 0;
 why = obj_str(json_object_array_get_idx(list, 0), "message");
 return why && strstr(why, DAP_DLV_PLACE_TAKEN) != NULL;
}

/**
 * dap_out_answered - The way out's breakpoint was answered: run to it.
 * @s: the session; @m: the response.
 *
 * Where the adapter could not set it, its own step out is the way, but where
 * a breakpoint of his stands there already the program runs to that one.
 */
static void dap_out_answered(e_dap_session *s, struct json_object *m)
{
 struct json_object *list = obj_obj(obj_obj(m, "body"), "breakpoints");
 struct json_object *verified = NULL;
 const char *verb = "stepOut";

 if (list && json_object_is_type(list, json_type_array) &&
     json_object_array_length(list) > 0)   /* gdb says this one too */
  dap_word_expect(s, obj_int(json_object_array_get_idx(list, 0), "id",
                             DAP_NO_ID),
                  json_object_array_get_idx(list, 0), NULL, 0, 1);
 if (!dap_out_may_go_on(s))
  return;
 if (!dap_response_refused(m) && list && json_object_is_type(list, json_type_array) &&
     json_object_array_length(list) > 0 &&
     json_object_object_get_ex(json_object_array_get_idx(list, 0), "verified", &verified) &&
     json_object_get_boolean(verified))
  verb = "continue";
 else if (dap_out_place_is_taken(s, list))
  verb = "continue";
 if (dap_send_resume(s, verb) == DAP_NO_SEQ)
  dap_locate(s);
}

/**
 * dap_out_met_by_another - Did only another thread get to the end of the way
 * out?  It runs the same function; the stop is not the one he waits for.
 * @s: the session; @body: the stopped event's body.
 *
 * Threads may have stopped together, so the one that runs out is looked at
 * before the program goes on (dap_locate_answered).
 * Return: 1 when it did: the event is dealt with.
 */
static int dap_out_met_by_another(e_dap_session *s, struct json_object *body)
{
 const char *why = obj_str(body, "reason");

 if (!s->out_at[0] || s->pause_pending || !why || strcmp(why, DAP_REASON_ADDRESS) ||
     obj_int(body, "threadId", s->out_thread) == s->out_thread)
  return 0;
 if (s->run != DAP_RUN_GOING)
  return s->out_looks;
 s->out_looks = 1;
 s->thread_id = s->out_thread;
 dap_locate(s);
 return 1;
}

/* How lldb writes a function of a module: "main.dbg`main". */
#define DAP_LLDB_MODULE_MARK '`'

/**
 * dap_frame_file - The source file of a stack frame, or NULL when it has none.
 * @fr: the frame, as the adapter sent it.
 *
 * lldb-dap gives a function without source its disassembly as a source of the
 * adapter's own (sourceReference), under a made-up name beside the program:
 * "/his/folder/main.dbg`main".  There is no such file: it is not his code, no
 * window opens on it, and no box says that it cannot be found.  gdb sets a
 * sourceReference too, for a library's file that is not on this machine;
 * that name is a real one and is kept for the Stack window.
 * Return: the path, borrowed from @fr.
 */
static const char *dap_frame_file(struct json_object *fr)
{
 struct json_object *src = obj_obj(fr, "source");
 const char *path = obj_str(src, "path");

 if (path && obj_int(src, "sourceReference", 0) > 0 && strchr(path, DAP_LLDB_MODULE_MARK))
  return NULL;
 return path;
}

/**
 * dap_is_old_step - Is this stop the end of a step a breakpoint cut short,
 * and not of the one the user made last?
 * @s: the session, stopped and not told yet.
 *
 * lldb keeps such a step and ends it when the thread next runs, during a Run
 * or while another thread is stepped; gdb drops it.  Before the first step
 * there is none, whatever the adapter calls the stop at the start.
 */
static int dap_is_old_step(const e_dap_session *s)
{
 return s->lldb && s->stepped && s->step_ended && s->thread_id != s->step_of;
}

/**
 * dap_go_past_old_step - Go on from the end of an old step, so the program
 * stops only where the user asked.
 * @s: the session, its stop's events all read.
 *
 * What he did ask for and is in the same stop is shown: the end of his own
 * step or Finish, or a breakpoint hit.  A step of his goes on under `continue`: lldb still ends it.
 * Return: 1 when this stop is not to be told.
 */
static int dap_go_past_old_step(e_dap_session *s)
{
 const dap_hit *kept;
 int step_of = s->step_of;

 if (!dap_is_old_step(s))
  return 0;
 kept = dap_hit_kept(s);
 if (kept)
 {
  dap_locate_hit(s, kept);
  return 1;
 }
 if (s->own_end)
 {
  s->thread_id = s->own_end;
  s->step_ended = 0;
  dap_locate(s);
  return 1;
 }
 s->run = DAP_RUN_GOING;
 if (dap_send_resume(s, DAP_VERB_CONTINUE) == DAP_NO_SEQ)
  return 0;
 s->step_of = step_of;
 return 1;
}

/**
 * dap_locate_answered - The stop's stackTrace was answered: tell the host.
 * @s: the session; @m: the response.
 */
static void dap_locate_answered(e_dap_session *s, struct json_object *m)
{
 struct json_object *frames = obj_obj(obj_obj(m, "body"), "stackFrames");
 struct json_object *fr0;
 const char *path, *at;

 if (s->run != DAP_RUN_LOCATING || obj_int(m, "request_seq", DAP_NO_SEQ) != s->locate_seq)
  return;
 if (dap_go_past_old_step(s))
  return;
 if (!frames || !json_object_is_type(frames, json_type_array) ||
     json_object_array_length(frames) == 0)
 {
  dap_tell_stopped(s, NULL, 0);
  return;
 }
 fr0 = json_object_array_get_idx(frames, 0);
 if (s->out_looks)
 {
  s->out_looks = 0;
  at = obj_str(fr0, "instructionPointerReference");
  if (!at || strtoull(at, NULL, 0) != strtoull(s->out_at, NULL, 0))
  {
   s->run = DAP_RUN_GOING;             /* the thread that runs out is still on its way */
   if (dap_send_resume(s, "continue") != DAP_NO_SEQ)
    return;
  }
  (void)WPE_FMT_SHOWN(s->stop_reason, "%s", DAP_REASON_STEP);
 }
 s->frame_id = obj_int(fr0, "id", 0);
 path = dap_frame_file(fr0);
 dap_tell_stopped(s, path, path ? obj_int(fr0, "line", 0) : 0);
}

/**
 * dap_note_stop_reason - Keep why the program stopped, for on_stopped.
 * @s: the session; @why: the adapter's reason, or NULL.
 *
 * The stop that follows the user's pause is the pause, whatever the
 * adapter calls it: lldb-dap reports SIGSTOP as an "exception".  A pause he
 * did not ask for is not his: dlv halts the program to take a breakpoint
 * list and calls a breakpoint reached at that moment a "pause".
 */
static void dap_note_stop_reason(e_dap_session *s, const char *why)
{
 if (s->pause_pending == DAP_PAUSE_HIS)
  why = DAP_REASON_PAUSE;
 else if (!s->pause_pending && why && !strcmp(why, DAP_REASON_PAUSE))
  why = DAP_REASON_BREAKPOINT;
 else if (why && s->out_at[0] && !strcmp(why, DAP_REASON_ADDRESS))
  why = DAP_REASON_STEP;               /* the way out is at its end */
 if (!why)
  why = "stopped";
 dap_pause_over(s);
 snprintf(s->stop_reason, sizeof(s->stop_reason), "%s", why);
}

/**
 * dap_note_pause_left - Keep whether an interrupt of a Pause may be left over
 * for the next run, and whether this stop may be the one an earlier stop left.
 * @s: the session; @why: the adapter's own reason for the stop, or NULL.
 *
 * A stop the adapter itself calls a pause has used up one request.  Any other
 * stop came by its own cause while the interrupt was on its way.
 */
static void dap_note_pause_left(e_dap_session *s, const char *why)
{
 int used = why && !strcmp(why, DAP_REASON_PAUSE);

 s->pause_came = s->pause_may_come;
 s->pause_may_come = s->pauses_sent > used;
 s->pauses_sent = 0;
}

int e_dap_stop_may_be_an_old_pause(const e_dap_session *s)
{
 return s ? s->pause_came : 0;
}

/**
 * dap_note_entry_stop - A stop that names the entry function's breakpoint is
 * the program's start, in the words every adapter's start is told in.
 * @s: the session; @body: the stopped event's body; @paused: a Pause was asked
 * for before this stop.
 *
 * What the user gets: Rust under gdb stops at the start of main on Run and
 * F8 with no breakpoint, as Go does, and a Run with breakpoints further on
 * goes past it.  A breakpoint of the user's on the same line is also hit
 * there: that stop is theirs, and is not passed.  Nor is one he paused for.
 */
static void dap_note_entry_stop(e_dap_session *s, struct json_object *body, int paused)
{
 struct json_object *ids = NULL;
 int i, n;

 if (s->entry_bp_id == DAP_NO_BP_ID || paused ||
     !json_object_object_get_ex(body, "hitBreakpointIds", &ids))
  return;
 n = (int)json_object_array_length(ids);
 for (i = 0; i < n; i++)
  if (json_object_get_int(json_object_array_get_idx(ids, i)) != s->entry_bp_id)
   return;          /* a mark of the user's is on this line too: it is the stop */
 if (n > 0)
  snprintf(s->stop_reason, sizeof(s->stop_reason), "%s", DAP_REASON_FUNCTION);
}

/**
 * dap_run_after_start - The start is done: the program runs now.
 * @s: the session.
 *
 * A stop that came before the start's last answer (it can, the program
 * starts at configurationDone) is located now instead of being lost.
 */
static void dap_run_after_start(e_dap_session *s)
{
 s->run = DAP_RUN_GOING;
 if (!s->stop_pending)
  return;
 s->stop_pending = 0;
 dap_locate(s);
}

/**
 * dap_stop_is_beside_the_focus - Is this the stop of a thread the adapter
 * does not mean to be shown?
 * @s: the session; @body: the `stopped` event's body.
 *
 * lldb-dap tells every thread that has a reason to be stopped, one event each
 * in the order of its threads, and marks all but the one in focus with
 * preserveFocusHint.  After a step, a thread that a Pause stopped before
 * still has its SIGSTOP and may be told first: showing it would leave the
 * step's own line unmarked and the Stack window with the old frames.  The
 * event in focus is always among them.
 * Return: 1 when the event is to be left alone.
 */
static int dap_stop_is_beside_the_focus(const e_dap_session *s,
                                        struct json_object *body)
{
 return s->lldb && obj_bool(body, "preserveFocusHint");
}

/**
 * dap_stop_event - The adapter says the program stopped.
 * @s: the session; @body: the `stopped` event's body.
 *
 * Only a running program's stop ends the run.  At a stop, a second
 * thread's stop only moves the thread later requests name.  dlv sends a
 * pause stop with no threadId: the thread of the last stop is kept.
 */
/**
 * dap_note_stop_words - Keep the adapter's own words for the stop: its
 * description ("signal SIGABRT") and its text.
 * @s: the session; @body: the stopped event's body.
 *
 * What the user gets: a stop a signal or a panic caused says so, in the
 * words the adapter gave, from the one place that tells a stop.
 */
static void dap_note_stop_words(e_dap_session *s, struct json_object *body)
{
 const char *desc = obj_str(body, "description");
 const char *text = obj_str(body, "text");

 snprintf(s->stop_desc, sizeof s->stop_desc, "%s", desc ? desc : "");
 snprintf(s->stop_text, sizeof s->stop_text, "%s", text ? text : "");
}

const char *e_dap_stop_description(const e_dap_session *s)
{
 return s ? s->stop_desc : "";
}

const char *e_dap_stop_text(const e_dap_session *s)
{
 return s ? s->stop_text : "";
}

/**
 * dap_is_panic_id - Is breakpoint @id one the panic entry is met by?
 * @s: the session; @id: the adapter's id.
 */
static int dap_is_panic_id(const e_dap_session *s, int id)
{
 int k;

 for (k = 0; k < s->n_panic_ids; k++)
  if (id == s->panic_ids[k])
   return 1;
 return 0;
}

/**
 * dap_note_panic_hit - Did the stopped event hit one of the panic entry's
 * breakpoints?  Told by the adapter's ids, never by a function's name, so a
 * function of his that goes by the same name is no panic.
 * @s: the session; @body: the event's body.
 */
static void dap_note_panic_hit(e_dap_session *s, struct json_object *body)
{
 struct json_object *ids = NULL;
 int i, n;

 s->stop_hit_panic = 0;
 s->stop_only_panic = 0;
 if (s->n_panic_ids == 0 || !json_object_object_get_ex(body, "hitBreakpointIds", &ids))
  return;
 n = (int)json_object_array_length(ids);
 for (i = 0; i < n; i++)
 {
  if (dap_is_panic_id(s, json_object_get_int(json_object_array_get_idx(ids, i))))
   s->stop_hit_panic = 1;
  else
   return;                     /* a breakpoint of the user's was hit too: the stop is his */
 }
 s->stop_only_panic = s->stop_hit_panic;
}

int e_dap_stop_only_panic_entry(const e_dap_session *s)
{
 return s ? s->stop_only_panic : 0;
}

int e_dap_stopped_at_panic(const e_dap_session *s)
{
 return s ? s->stop_hit_panic : 0;
}

/**
 * dap_hit_read - What a `stopped` event at a breakpoint says of its thread,
 * so the same hit told again is known from a new one.
 * @s: the session; @body: the event's body; @hit: filled, not yet shown.
 */
static void dap_hit_read(e_dap_session *s, struct json_object *body, dap_hit *hit)
{
 struct json_object *ids = NULL;
 const dap_bp_id *known;
 dap_bp_id *place;
 int i, n = 0;

 memset(hit, 0, sizeof *hit);
 hit->thread = obj_int(body, "threadId", 0);
 if (json_object_object_get_ex(body, "hitBreakpointIds", &ids) &&
     json_object_is_type(ids, json_type_array))
  n = (int)json_object_array_length(ids);
 if (n > 0)
  hit->at = calloc((size_t)n, sizeof *hit->at);
 if (!hit->at)
  return;
 hit->n_at = n;
 for (i = 0; i < n; i++)
 {
  place = &hit->at[i];
  place->id = json_object_get_int(json_object_array_get_idx(ids, i));
  known = dap_bp_ids_find(s, place->id);
  if (!known)
   continue;
  place->file = strdup(known->file);
  place->line = known->line;
  place->marked = known->marked;
 }
}

/**
 * dap_hit_same_places - Do two hits name the same breakpoints?
 * @a, @b: the hits.
 */
static int dap_hit_same_places(const dap_hit *a, const dap_hit *b)
{
 int i;

 if (a->n_at != b->n_at)
  return 0;
 for (i = 0; i < a->n_at; i++)
  if (a->at[i].id != b->at[i].id)
   return 0;
 return 1;
}

/**
 * dap_hit_told_before - The hit of the stop stepped from that @hit tells
 * again: the same thread at the same breakpoints, or NULL when it is new.
 * @s: the session; @hit: the one just told.
 */
static const dap_hit *dap_hit_told_before(const e_dap_session *s, const dap_hit *hit)
{
 const dap_hit *was;
 int i;

 for (i = 0; i < s->n_was_at_brk; i++)
 {
  was = &s->was_at_brk[i];
  if (was->thread == hit->thread && dap_hit_same_places(was, hit))
   return was;
 }
 return NULL;
}

/**
 * dap_hit_still_marked - Is a breakpoint of @hit still one of the user's?
 * One he has taken off since is not worth a stop.
 * @hit: a hit of this stop.
 */
static int dap_hit_still_marked(const dap_hit *hit)
{
 int i;

 for (i = 0; i < hit->n_at; i++)
  if (hit->at[i].marked)
   return 1;
 return 0;
}

/**
 * dap_hit_is_panic - Does a thread stand where a panic begins, and at no
 * breakpoint of the user's?
 * @s: the session; @hit: a hit of this stop.
 */
static int dap_hit_is_panic(const e_dap_session *s, const dap_hit *hit)
{
 int i;

 for (i = 0; i < hit->n_at; i++)
  if (!dap_is_panic_id(s, hit->at[i].id))
   return 0;
 return hit->n_at > 0;
}

/**
 * dap_hit_kept - A thread that came to a breakpoint of the user's, or
 * panicked, at this stop and was not shown, as two threads do at once; NULL
 * when none.
 * @s: the stopped session.
 */
static const dap_hit *dap_hit_kept(e_dap_session *s)
{
 const dap_hit *hit;
 int i;

 for (i = 0; i < s->n_at_brk; i++)
 {
  hit = &s->at_brk[i];
  if (!hit->shown && (dap_hit_still_marked(hit) || dap_hit_is_panic(s, hit)))
   return hit;
 }
 return NULL;
}

/**
 * dap_met_breakpoint_beside - Did a thread beside the one in focus come to a
 * breakpoint at this stop?
 * @s: the session; @body: the `stopped` event's body.
 *
 * lldb-dap says it once: gone on from, the breakpoint is never told again, so
 * this is the stop to show, also when a step ended or a Pause stopped the
 * program at the same instant.  A hit told again after a step is the one of
 * the stop stepped from, shown then or still to be shown.
 * Return: 1 when it did.
 */
static int dap_met_breakpoint_beside(e_dap_session *s, struct json_object *body)
{
 const char *why = obj_str(body, "reason");
 const dap_hit *was;
 dap_hit hit;

 if (!s->lldb || !why || strcmp(why, DAP_REASON_BREAKPOINT))
  return 0;
 dap_hit_read(s, body, &hit);
 was = dap_hit_told_before(s, &hit);
 if (was)
  hit.shown = was->shown;
 if (dap_grow((void **)&s->at_brk, &s->at_brk_cap, s->n_at_brk + 1, sizeof *s->at_brk))
  s->at_brk[s->n_at_brk++] = hit;
 else
  dap_hit_free(&hit);
 return !was && !s->brk_news && obj_bool(body, "preserveFocusHint");
}

/**
 * dap_says_step - Does the adapter call this stop a step's end?
 * @body: the `stopped` event's body.
 */
static int dap_says_step(struct json_object *body)
{
 const char *why = obj_str(body, "reason");

 return why && !strcmp(why, DAP_REASON_STEP);
}

/**
 * dap_note_step_end - Keep whether the stop taken is a step's end, for
 * dap_go_past_old_step.
 * @s: the session, the stop's reason noted; @body: the event's body;
 * @paused: a Pause was asked for before this stop.
 *
 * A Pause that meets the end of an old step stops there: the program does not
 * run on, and the stop is told as the Pause's.
 */
static void dap_note_step_end(e_dap_session *s, struct json_object *body, int paused)
{
 s->step_ended = dap_says_step(body);
 if (!paused || !dap_is_old_step(s))
  return;
 s->step_ended = 0;
 (void)WPE_FMT_SHOWN(s->stop_reason, "%s", DAP_REASON_PAUSE);
}

/**
 * dap_ends_his_step - Does this event tell the end of the step, or of the way
 * out, the user asked for last?
 * @s: the session; @body: the `stopped` event's body.
 */
static int dap_ends_his_step(const e_dap_session *s, struct json_object *body)
{
 const char *why = obj_str(body, "reason");
 int thread = obj_int(body, "threadId", 0);

 if (s->step_of && thread == s->step_of)
  return dap_says_step(body);
 return s->out_at[0] && thread == s->out_thread && why && !strcmp(why, DAP_REASON_ADDRESS);
}

static void dap_stop_event(e_dap_session *s, struct json_object *body)
{
 int news = dap_met_breakpoint_beside(s, body);
 int paused;

 s->launch_told = 1;
 if (dap_ends_his_step(s, body))
  s->own_end = obj_int(body, "threadId", 0);
 if (!news && (s->brk_news || dap_stop_is_beside_the_focus(s, body)))
  return;                      /* the focus event after a breakpoint taken is left too */
 if (news && s->run == DAP_RUN_LOCATING)
  s->run = DAP_RUN_GOING;      /* the focus event came first: ask where this one is */
 s->brk_news = news;
 dap_note_panic_hit(s, body);
 if (dap_out_met_by_another(s, body))
  return;
 s->thread_id = obj_int(body, "threadId", s->thread_id);
 if (s->run == DAP_RUN_LOCATING && s->out_looks)
 {
  s->out_looks = 0;                    /* this one came with it, and is the stop to show */
  s->run = DAP_RUN_GOING;
 }
 if (s->run != DAP_RUN_STARTING && s->run != DAP_RUN_GOING)
  return;
 paused = s->pause_wanted;     /* also one the adapter refused: he waits for a stop */
 dap_note_pause_left(s, obj_str(body, "reason"));
 dap_note_stop_reason(s, obj_str(body, "reason"));
 dap_note_step_end(s, body, paused);
 dap_note_entry_stop(s, body, paused);
 dap_note_stop_words(s, body);
 if (s->run == DAP_RUN_STARTING)
 {
  s->stop_pending = 1;
  return;
 }
 dap_locate(s);
}

/**
 * dap_resume_refused - The adapter refused to resume: the program is still
 * where it stopped.
 * @s: the session.
 *
 * Reported as a stop at the same place, so the session goes on instead of
 * waiting for a stop that will never come.
 */
static void dap_resume_refused(e_dap_session *s)
{
 if (s->run != DAP_RUN_GOING)
  return;
 snprintf(s->stop_reason, sizeof(s->stop_reason), "%s", DAP_REASON_REFUSED);
 dap_locate(s);
}

/**
 * dap_close_write_side - Tell the adapter nothing more will be asked.
 * @s: the session.
 *
 * The reading side stays open, so the adapter's exit is seen as the end of
 * its output.  While requests still wait for the adapter to read them (the
 * `disconnect` among them) the side stays open too, so they are not cut
 * off; the session's close takes it then.
 */
static void dap_close_write_side(e_dap_session *s)
{
 if (wpe_fd_write_pending(dap_wfd(s)) > 0)
  return;
 if (s->sock >= 0)
 {
  shutdown(s->sock, SHUT_WR);
  return;
 }
 if (s->in_fd >= 0)
  wpe_fd_close(s->in_fd);
 s->in_fd = DAP_NO_FD;
}

/**
 * dap_disconnect_answered - The adapter answered Quit's `disconnect`.
 * @s: the session.
 *
 * The program is ended by then, and Quit is done as far as the adapter's
 * words go.  It is told nothing more will be asked (some adapters exit on
 * that), and e_dap_close waits for its exit before reaping it.
 */
static void dap_program_end_finish(e_dap_session *s);

/**
 * dap_adapter_stays - Does the adapter go on after it answers `disconnect`?
 * @s: the session.
 *
 * A server on a socket (dlv, the JVM's build server) stays up for the next
 * client, so its answer is the last word it sends about this program: its
 * output comes by the pty or before the answer.  A stdio adapter (gdb,
 * lldb-dap) ends after the answer, and what its other threads queued
 * before that is still written after the answer (gdb's output reader is
 * never joined and shares the write queue with the answer), so only the
 * end of its output says nothing more is coming.
 */
static int dap_adapter_stays(const e_dap_session *s)
{
 return s->sock >= 0;
}

static void dap_disconnect_answered(e_dap_session *s)
{
 dap_close_write_side(s);
 s->disconnect_done = 1;
 if (dap_adapter_stays(s))
  dap_program_end_finish(s);
}

static void dap_exit_query_answered(e_dap_session *s, struct json_object *m);
static void dap_tail_answered(e_dap_session *s, struct json_object *m);

/**
 * dap_answer_routed - Hand a response to the owner its kind names.
 * @s: the session; @kind: DAP_REQ_*; @m: the response.
 */
static void dap_answer_routed(e_dap_session *s, int kind, struct json_object *m)
{
 switch (kind)
 {
  case DAP_REQ_LOCATE:
   dap_locate_answered(s, m);
   break;
  case DAP_REQ_RESUME:
   if (dap_response_refused(m))
    dap_resume_refused(s);
   break;
  case DAP_REQ_OUT_STACK:
   dap_out_stack_answered(s, m);
   break;
  case DAP_REQ_OUT_PLACE:
   dap_out_place_answered(s, m);
   break;
  case DAP_REQ_OUT_SHARED:
   dap_out_shared_answered(s, m);
   break;
  case DAP_REQ_OUT_SET:
   dap_out_answered(s, m);
   break;
  case DAP_REQ_PAUSE:
   s->pauses_out--;
   if (dap_response_refused(m))
    dap_pause_refused(s);
   break;
  case DAP_REQ_DISCONNECT:
   dap_disconnect_answered(s);
   break;
  case DAP_REQ_EXITQUERY:
   dap_exit_query_answered(s, m);
   break;
  case DAP_REQ_TAIL:
   dap_tail_answered(s, m);
   break;
  default:
   break;
 }
}

/**
 * dap_dispatch_response - Hand a response to the owner of its seq.
 * @s: the session; @m: the response (not freed here).
 *
 * Its owner is called now and its slot freed.  A response nobody owns (a
 * request given up on) is dropped.
 */
static void dap_call_answered(e_dap_session *s, dap_pending *p,
                              struct json_object *m);

static void dap_late_launch_refusal(e_dap_session *s, struct json_object *m);

static void dap_dispatch_response(e_dap_session *s, struct json_object *m)
{
 dap_pending *p = dap_pending_find(s, obj_int(m, "request_seq", DAP_NO_SEQ));
 int kind;

 if (!p)
 {
  dap_late_launch_refusal(s, m);
  return;
 }
 kind = p->kind;
 if (kind == DAP_REQ_CALL)
 {
  dap_call_answered(s, p, m);
  return;
 }
 if (kind == DAP_REQ_BREAKPOINTS)
 {
  dap_breakpoints_answered(s, p->file, p->lines, p->n, m);
  dap_pending_release(p);
  return;
 }
 dap_pending_release(p);
 dap_answer_routed(s, kind, m);
}

static void dap_handle_event(e_dap_session *s, struct json_object *m);
static void dap_end_go_on(e_dap_session *s);
static void dap_cut_console_pointer(char *text);
static void dap_launch_settle(e_dap_session *s);

/**
 * dap_late_launch_refusal - A launch nobody waits for any more was refused:
 * the program never ran, so the session is over, with the adapter's words.
 * @s: the session; @m: a response nobody owns.
 *
 * gdb says yes to the end of the configuration and only afterwards that it
 * cannot run the program (not there, not allowed to run).  The start was
 * counted done and the editor showed Pause for a program that never ran.
 */
static void dap_late_launch_refusal(e_dap_session *s, struct json_object *m)
{
 const char *command = obj_str(m, "command");

 if (!command || strcmp(command, "launch"))
  return;
 s->launch_told = 1;
 if (!dap_response_refused(m))
  return;
 free(s->launch_refusal);
 s->launch_refusal = strdup(dap_refusal_text(m));
 dap_cut_console_pointer(s->launch_refusal);
 s->program_ended = 1;
 if (s->end_pending || s->ended)
  return;
 s->end_pending = 1;
 dap_end_go_on(s);
}

/**
 * dap_dispatch - Take one message from the adapter.
 * @s: the session; @m: the message (not freed here).
 */
static void dap_dispatch(e_dap_session *s, struct json_object *m)
{
 const char *type = obj_str(m, "type");

 if (!type)
  return;
 if (!strcmp(type, "response"))
  dap_dispatch_response(s, m);
 else if (!strcmp(type, "event"))
  dap_handle_event(s, m);
 dap_launch_settle(s);
}

/* The output categories that carry the debuggee's own words.  An adapter
   talks about itself under another one ("console": dlv's banner, lldb-dap's
   word for the program's exit). */
#define DAP_OUT_STDOUT "stdout"
#define DAP_OUT_STDERR "stderr"

/**
 * dap_output_is_programs - Does this output event carry the program's words?
 * @cat: the event's category, NULL when it named none.
 *
 * Return: 1 for the two categories a program writes to, 0 for the adapter's.
 */
static int dap_output_is_programs(const char *cat)
{
 if (!cat)
  return 0;
 return strcmp(cat, DAP_OUT_STDOUT) == 0 || strcmp(cat, DAP_OUT_STDERR) == 0;
}

/* gdb's words for a mark it was asked for, each a whole line:
   "Breakpoint N at 0x...: file F, line L.", "... (K locations)",
   "Breakpoint N (-source F -line L) pending." and, for a line with no code,
   "No compiled code for line L in file ...". */
#define DAP_MARK_WORD       "Breakpoint "
#define DAP_MARK_WORD_AT    " at 0x"
#define DAP_MARK_WORD_FILE  ": file "
#define DAP_MARK_WORD_LINE  ", line "
#define DAP_MARK_WORD_MANY  " locations)\n"
#define DAP_PENDING_WORD    " pending.\n"
#define DAP_PENDING_FILE    "(-source "
#define DAP_PENDING_LINE    " -line "
#define DAP_NO_CODE_WORD    "No compiled code for line "
#define DAP_GDB_WORD_MAX    8192  /* a path of 4096 and the words around it */

/* The signs gdb puts before a warning and an error, each with its blank. */
static const char *const dap_gdb_signs[] =
{ "\xe2\x9a\xa0\xef\xb8\x8f ", "\xe2\x9d\x8c\xef\xb8\x8f " };
#define DAP_GDB_SIGNS (sizeof dap_gdb_signs / sizeof dap_gdb_signs[0])

/**
 * dap_before_sign - Where the word at @word begins, its sign counted.
 * @txt: the line; @word: a word within it.
 * Return: the sign's first byte when one stands before @word, else @word.
 */
static const char *dap_before_sign(const char *txt, const char *word)
{
 size_t i, n;

 for (i = 0; i < DAP_GDB_SIGNS; i++)
 {
  n = strlen(dap_gdb_signs[i]);
  if ((size_t)(word - txt) >= n && !memcmp(word - n, dap_gdb_signs[i], n))
   return word - n;
 }
 return word;
}

/**
 * dap_word_of - The entry for gdb's breakpoint @id in the list of words gdb
 * may still write, or NULL.
 */
static dap_gdb_word *dap_word_of(const e_dap_session *s, int id)
{
 int i;

 for (i = 0; i < s->words_n; i++)
  if (s->words[i].id == id)
   return &s->words[i];
 return NULL;
}

/**
 * dap_word_expect - An answer gave a breakpoint a number not met before:
 * gdb writes its own word for it once.
 * @s: the session; @id: the number; @bp: the answer's entry, for the address
 * it names; @file, @line: the mark's place, NULL and 0 where it has none; @verified: 0 when gdb could not place it.
 */
static void dap_word_expect(e_dap_session *s, int id,
                            struct json_object *bp, const char *file,
                            int line, int verified)
{
 const char *at = obj_str(bp, "instructionReference");
 dap_gdb_word *grown, *w;

 if (!s->exit_query || id == DAP_NO_ID || dap_word_of(s, id))
  return;                        /* only gdb shares its pipe with a program */
 if (s->words_n == s->words_cap)
 {
  grown = realloc(s->words, sizeof *grown * (size_t)(s->words_cap * 2 + 8));
  if (!grown)
   return;                       /* its word is shown, which loses nothing */
  s->words = grown;
  s->words_cap = s->words_cap * 2 + 8;
 }
 w = &s->words[s->words_n++];
 w->id = id;
 w->line = line;
 w->file = file ? strdup(file) : NULL;
 w->addr = at ? strtoull(at, NULL, 16) : 0;
 w->mark_due = 1;
 w->nocode_due = !verified;
}

/**
 * dap_words_overdue - The line asked of gdb is back: what gdb wrote for the
 * answers had before the question has been read, or never comes.
 */
static void dap_words_overdue(e_dap_session *s)
{
 int i;

 for (i = 0; i < s->words_asked && i < s->words_n; i++)
  s->words[i].mark_due = s->words[i].nocode_due = 0;
}

/**
 * dap_same_file - Do two paths, the first @n bytes of @named, end in the
 * same name?  A NULL @file matches any.
 */
static int dap_same_file(const char *file, const char *named, size_t n)
{
 const char *base, *slash;
 size_t len;

 if (!file)
  return 1;
 slash = strrchr(file, '/');
 base = slash ? slash + 1 : file;
 len = strlen(base);
 return n >= len && !memcmp(named + n - len, base, len) &&
        (n == len || named[n - len - 1] == '/');
}

/**
 * dap_ends_with - Does @text end with @tail?
 */
static int dap_ends_with(const char *text, const char *tail)
{
 size_t n = strlen(text), m = strlen(tail);

 return n >= m && !strcmp(text + n - m, tail);
}

/**
 * dap_is_placed_at - Does "F, line L." with nothing after it but the number
 * of locations name @w's place?
 */
static int dap_is_placed_at(const dap_gdb_word *w, const char *place)
{
 const char *comma = strstr(place, DAP_MARK_WORD_LINE);
 char *end;
 long line;

 if (!comma || !dap_same_file(w->file, place, (size_t)(comma - place)))
  return 0;
 line = strtol(comma + strlen(DAP_MARK_WORD_LINE), &end, 10);
 if (w->line && line != w->line)
  return 0;
 return !strcmp(end, ".\n") ||
        (!strncmp(end, ". (", 3) && dap_ends_with(end, DAP_MARK_WORD_MANY));
}

/**
 * dap_is_pending_at - Does "(-source F -line L) pending." name @w's place,
 * as far as it names one?
 */
static int dap_is_pending_at(const dap_gdb_word *w, const char *rest)
{
 const char *file = strstr(rest, DAP_PENDING_FILE);
 const char *line = strstr(rest, DAP_PENDING_LINE);

 if (!dap_ends_with(rest, DAP_PENDING_WORD))
  return 0;
 if (file && line && line > file &&
     !dap_same_file(w->file, file + strlen(DAP_PENDING_FILE),
                    (size_t)(line - file) - strlen(DAP_PENDING_FILE)))
  return 0;
 return !line || !w->line ||
        atoi(line + strlen(DAP_PENDING_LINE)) == w->line;
}

/**
 * dap_is_set_word - Is @rest, what follows the number, the rest of gdb's
 * line for @w?
 */
static int dap_is_set_word(const dap_gdb_word *w, const char *rest)
{
 const char *p;

 if (!strncmp(rest, " (", 2))
  return dap_is_pending_at(w, rest);
 if (strncmp(rest, DAP_MARK_WORD_AT, strlen(DAP_MARK_WORD_AT)))
  return 0;
 p = rest + strlen(DAP_MARK_WORD_AT);
 if (w->addr && strtoull(p, NULL, 16) != w->addr)
  return 0;
 while (isxdigit((unsigned char)*p))
  p++;
 if (!strncmp(p, DAP_MARK_WORD_FILE, strlen(DAP_MARK_WORD_FILE)))
  return dap_is_placed_at(w, p + strlen(DAP_MARK_WORD_FILE));
 return !strncmp(p, ": ", 2) && dap_ends_with(p, DAP_MARK_WORD_MANY);
}

/**
 * dap_take_no_code - Is @p gdb's warning for a mark still waited for on a
 * line with no code?  It is waited for no longer.
 */
static int dap_take_no_code(e_dap_session *s, const char *p)
{
 int line, i;

 if (strncmp(p, DAP_NO_CODE_WORD, strlen(DAP_NO_CODE_WORD)))
  return 0;
 line = atoi(p + strlen(DAP_NO_CODE_WORD));
 for (i = 0; i < s->words_n; i++)
  if (s->words[i].nocode_due && (!s->words[i].line || s->words[i].line == line))
  {
   s->words[i].nocode_due = 0;
   return 1;
  }
 return 0;
}

/**
 * dap_take_word_at - Does a word gdb still has to write begin at @p, in a
 * line that ends where the text does?  Each is taken once.
 */
static int dap_take_word_at(e_dap_session *s, const char *p)
{
 dap_gdb_word *w;
 char *rest;
 long id;

 if (strncmp(p, DAP_MARK_WORD, strlen(DAP_MARK_WORD)))
  return dap_take_no_code(s, p);
 id = strtol(p + strlen(DAP_MARK_WORD), &rest, 10);
 w = dap_word_of(s, (int)id);
 if (!w || !w->mark_due || !dap_is_set_word(w, rest))
  return 0;
 w->mark_due = 0;
 return 1;
}

/**
 * dap_gdbs_word - gdb's word for a mark it was asked for, on a line of the
 * pipe it shares with a program with no terminal: the line's whole, or what
 * follows a text the program left unfinished.
 * @s: the session; @txt: the text of an output event.
 *
 * Only a word an answer announced is taken, so a program's own line of the
 * same shape is its own.
 * Return: where gdb's word begins, its sign counted; NULL when there is none.
 */
static const char *dap_gdbs_word(e_dap_session *s, const char *txt)
{
 size_t n = strlen(txt);
 const char *end = txt + n, *first, *p;

 if (s->program_tty || !s->words_n || !n || end[-1] != '\n')
  return NULL;
 /* The word ends the text, on its last line, and is no longer than a path
    and its few words: nothing further back is looked at. */
 first = n > DAP_GDB_WORD_MAX ? end - DAP_GDB_WORD_MAX : txt;
 for (p = end - 1; p > first && p[-1] != '\n'; p--)
  ;
 for (; *p; p++)
  if (dap_take_word_at(s, p))
   return dap_before_sign(txt, p);
 return NULL;
}

#define DAP_START_WORDS_MAX 8192  /* the most of the start's stderr that is kept */

/**
 * dap_keep_start_words - Keep what the adapter says on stderr before the
 * program runs, for the refusal that may follow.
 * @s: the session; @txt: the text of an output event.
 *
 * dlv says the compiler's lines in an output event and then refuses the
 * launch with "Check the debug console for details": the lines are all
 * the user can act on, so they are kept (up to a limit) and shown when the
 * launch is refused.
 */
static void dap_keep_start_words(e_dap_session *s, const char *txt)
{
 size_t n = strlen(txt), cut;
 char *grown, *nl;

 grown = realloc(s->start_words, s->start_words_n + n + 1);
 if (!grown)
  return;
 memcpy(grown + s->start_words_n, txt, n + 1);
 s->start_words = grown;
 s->start_words_n += n;
 if (s->start_words_n <= DAP_START_WORDS_MAX)
  return;
 /* The end of a build's output is what names the error: keep the end, from
    the start of a line, and count what was left out. */
 cut = s->start_words_n - DAP_START_WORDS_MAX;
 nl = memchr(s->start_words + cut, '\n', s->start_words_n - cut);
 if (nl && (size_t)(nl - s->start_words) + 1 < s->start_words_n)
  cut = (size_t)(nl - s->start_words) + 1;      /* else one long line: cut at the byte */
 memmove(s->start_words, s->start_words + cut, s->start_words_n - cut + 1);
 s->start_words_n -= cut;
 s->start_words_left_out += cut;
}

static void dap_end_go_on(e_dap_session *s);

/**
 * dap_mark_settled - One mark less is due: it came, or gdb refused to write
 * it.  The end that waits for its own goes on once none is due.
 * @s: the session.
 */
static void dap_mark_settled(e_dap_session *s)
{
 s->marks_due--;
 if (!s->marks_due && s->end_line_asked && s->end_pending)
  dap_end_go_on(s);
}

/**
 * dap_line_end_came - The mark gdb was asked to write is back: what stands
 * before it is a text the program left with no line end.
 * @s: the session; @txt: the output event's text, holding DAP_TAIL_MARK.
 *
 * What the user gets: a prompt at the stop, a last text above the end line.
 * The mark and the line end written with it are not shown.
 */
static void dap_line_end_came(e_dap_session *s, const char *txt)
{
 char *left = strndup(txt, (size_t)(strstr(txt, DAP_TAIL_MARK) - txt));

 if (left && *left && s->forward_output && s->host.on_output)
  s->host.on_output(left, s->host.ud);
 free(left);
 if (s->marks_due == 1)
  dap_words_overdue(s);
 dap_mark_settled(s);
}

/**
 * dap_tail_answered - gdb answered the question of an unfinished line.
 * @s: the session; @m: the answer.
 *
 * A refusal (a gdb without Python) means no mark; else it is on its way.
 */
static void dap_tail_answered(e_dap_session *s, struct json_object *m)
{
 if (s->marks_due && dap_response_refused(m))
  dap_mark_settled(s);
}

/**
 * dap_give_before - Give the host what stands before @end of @txt.
 */
static void dap_give_before(e_dap_session *s, const char *txt, const char *end)
{
 char *left = strndup(txt, (size_t)(end - txt));

 if (left && *left)
  s->host.on_output(left, s->host.ud);
 free(left);
}

/**
 * dap_output_text - An "output" event's text without its NUL bytes, which a
 * terminal does not show either and which would end the text for every
 * reader after them.
 * @body: the event's body.
 * Return: a copy the caller frees, or NULL when the event has no text.
 */
static char *dap_output_text(struct json_object *body)
{
 struct json_object *o = NULL;
 const char *raw;
 char *text;
 size_t i, n, kept = 0;

 if (!body || !json_object_object_get_ex(body, "output", &o) ||
     !json_object_is_type(o, json_type_string))
  return NULL;
 raw = json_object_get_string(o);
 n = (size_t)json_object_get_string_len(o);
 text = malloc(n + 1);
 if (!text)
  return NULL;
 for (i = 0; i < n; i++)
  if (raw[i])
   text[kept++] = raw[i];
 text[kept] = '\0';
 return text;
}

/**
 * dap_output_words - One "output" event's text: the program's words to the
 * host.
 * @s: the session; @cat: its category, NULL when it named none; @txt: it.
 *
 * A program with a terminal of its own (gdb, lldb-dap: see
 * e_dap_set_program_terminal) writes there, so what such an adapter says
 * under "stdout" is its own: the line for a breakpoint it sets again when
 * the program goes on, the child it let go.  Without a terminal (the JVM's
 * adapters, or no pty to be had) what the program prints is carried here,
 * so the user reads it in Messages whatever and whenever it printed.  Only the
 * program's own words go on: an adapter says its own under the same
 * categories while it starts (gdb's banner and its word for a mark it has
 * not placed yet, dlv's word for the build it began), and those stop at the
 * event that says the debuggee runs.  gdb also writes one line for a mark it
 * is given later ("Breakpoint 2 at 0x...: file p.rs, line 8."), stopped or
 * running: it is cut where an answer announced it, and nothing is cut that
 * no answer announced, so a line of the program's that reads the same stays.
 * An adapter with a pty for the program (dlv) sends the program's own words
 * there instead, not here.
 */
static void dap_output_words(e_dap_session *s, const char *cat,
                             const char *txt)
{
 const char *word = NULL;

 if (s->marks_due && strstr(txt, DAP_TAIL_MARK))
 {
  dap_line_end_came(s, txt);
  return;
 }
 if (!s->forward_output && cat && strcmp(cat, DAP_OUT_STDERR) == 0)
  dap_keep_start_words(s, txt);
 if (cat && strcmp(cat, DAP_OUT_STDOUT) == 0)
  word = dap_gdbs_word(s, txt);  /* taken as it comes, shown or not */
 if (!s->forward_output || !s->host.on_output)
  return;
 if (!dap_output_is_programs(cat))
  return;
 if (s->program_tty && strcmp(cat, DAP_OUT_STDOUT) == 0)
  return;     /* the program writes to its terminal: these are the adapter's words */
 if (word)
  dap_give_before(s, txt, word);
 else
  s->host.on_output(txt, s->host.ud);
}

/**
 * dap_output_event - One "output" event.
 * @s: the session; @body: the event's body.
 */
static void dap_output_event(e_dap_session *s, struct json_object *body)
{
 char *txt = dap_output_text(body);

 if (txt)
  dap_output_words(s, obj_str(body, "category"), txt);
 free(txt);
}

/**
 * dap_process_event - The adapter named the debuggee: it runs from here on.
 * @s: the session; @body: the `process` event's body.
 *
 * gdb, lldb-dap and dlv all send this after the last word of their own that
 * they tag as the program's, and the two stdio ones send it before the first
 * line the program prints, so it is where the program's output starts: what
 * a program prints on its way to its first breakpoint reaches the user
 * instead of being dropped.  The event also names the process, which Quit
 * ends when the adapter would leave it running.
 */
static void dap_process_event(e_dap_session *s, struct json_object *body)
{
 s->launch_told = 1;
 s->forward_output = 1;
 dap_note_program_pid(s, body);
}

static void dap_arm(const e_dap_session *s, int which, long ms);

/**
 * dap_program_end_finish - Nothing more can come after the program's end:
 * the session is ended and the host is told, after the last output.
 * @s: the session.
 */
static void dap_program_end_finish(e_dap_session *s)
{
 if (!s->end_pending)
  return;
 s->end_pending = 0;
 s->ended = 1;
 dap_arm(s, E_D_TIMER_DEADLINE, E_D_TIMER_OFF);
 if (s->host.on_terminated)
  s->host.on_terminated(s->host.ud);
}

/**
 * dap_end_waits_for_output - Can the adapter still send the program's
 * output after saying the program ended?
 * @s: the session.
 *
 * gdb's adapter sends `exited` and `terminated` from its own thread while
 * another thread reads the program's output, so an `output` event may come
 * after them.  What says nothing more is coming is the end of the
 * adapter's output after `disconnect` (gdb, lldb-dap), or its answer for an
 * adapter that stays (see dap_adapter_stays).  What gdb queues after it
 * writes its last line is gdb's own loss and cannot be seen from here.  Not
 * while the start is not done or when Quit has already asked.
 * Return: 1 to wait for that.
 */
static int dap_end_waits_for_output(const e_dap_session *s)
{
 if (s->eof || s->input_lost || s->run == DAP_RUN_DISCONNECTING)
  return 0;
 return s->step >= DAP_STEP_READY;
}

/**
 * dap_ask_last_line - Ask for the text the program ended on, and hold the end
 * until its mark is back or the deadline passes.
 * @s: the session, its program ended.
 * Return: 1 when the question went out.
 */
static int dap_ask_last_line(e_dap_session *s)
{
 if (s->end_line_asked || !dap_end_waits_for_output(s) || !dap_ask_line_end(s))
  return 0;
 s->end_line_asked = 1;
 dap_arm(s, E_D_TIMER_DEADLINE, E_DAP_DISCONNECT_MS);
 return 1;
}

/**
 * dap_end_go_on - The end of the program is to be told: through the
 * disconnect when the program's last words wait for it, else at once.
 * @s: the session.
 */
static void dap_end_go_on(e_dap_session *s)
{
 if (dap_ask_last_line(s))
  return;
 if (dap_end_waits_for_output(s) && e_dap_disconnect(s) == 0)
 {
  dap_arm(s, E_D_TIMER_DEADLINE, E_DAP_DISCONNECT_MS);
  return;
 }
 dap_program_end_finish(s);
}

/* gdb's answer to "p $_exitsignal": "$1 = 9", the signal that ended the
   program, or "$1 = void" when none did. */
#define DAP_EXITSIG_FMT   "$%*d = %d"
#define DAP_EXIT_BY_SIGNAL 128   /* a signal counts as 128 plus its number */

/**
 * dap_exit_query_answered - gdb said whether a signal ended the program.
 * @s: the session; @m: the answer.
 *
 * What the user gets: a program killed by SIGKILL ends with code 137, as in
 * the shell, and not with the code 0 gdb's `exited` event carries for it.
 */
static void dap_exit_query_answered(e_dap_session *s, struct json_object *m)
{
 struct json_object *body = obj_obj(m, "body");
 const char *result = obj_str(body, "result");
 int sig = 0;

 if (!dap_response_refused(m) && result &&
     sscanf(result, DAP_EXITSIG_FMT, &sig) == 1 && sig > 0)
  s->exit_code = DAP_EXIT_BY_SIGNAL + sig;
 if (s->ended)
  return;
 dap_end_go_on(s);
}

/**
 * dap_ask_exit_signal - The program exited with code 0 under an adapter that
 * cannot tell a signal's end from it: ask, and hold the end until answered.
 * @s: the session.
 * Return: 1 when the question went out.
 */
static int dap_ask_exit_signal(e_dap_session *s)
{
 struct json_object *args;

 if (!s->exit_query || s->exit_query_sent || !s->exit_known ||
     s->exit_code != 0)
  return 0;
 s->exit_query_sent = 1;
 args = json_object_new_object();
 json_object_object_add(args, "expression",
                        json_object_new_string(s->exit_query));
 json_object_object_add(args, "context", json_object_new_string("repl"));
 if (dap_send_owned(s, "evaluate", args, DAP_REQ_EXITQUERY) == DAP_NO_SEQ)
  return 0;
 dap_arm(s, E_D_TIMER_DEADLINE, E_DAP_DISCONNECT_MS);
 return 1;
}

/**
 * dap_program_end_event - The adapter said the program ended.
 * @s: the session; @ev: "exited" or "terminated"; @body: the event's body.
 *
 * The session goes on taking the adapter's messages: the end is told to the
 * host when the answer to the `disconnect` the engine sends here comes, or
 * the transport ends, so the program's last words reach the host first.
 * A code 0 from an adapter that says it for a signal's end is asked about
 * first (dap_ask_exit_signal).
 */
static void dap_program_end_event(e_dap_session *s, const char *ev,
                                  struct json_object *body)
{
 if (!strcmp(ev, "exited"))
  dap_note_exit_code(s, body);
 s->program_ended = 1;
 if (s->end_pending || s->ended)
  return;
 s->end_pending = 1;
 if (dap_ask_exit_signal(s))
  return;
 dap_end_go_on(s);
}

void e_dap_set_exit_query(e_dap_session *s, const char *expr)
{
 if (!s)
  return;
 free(s->exit_query);
 s->exit_query = expr ? strdup(expr) : NULL;
}

int e_dap_end_pending(const e_dap_session *s)
{
 return s && s->end_pending;
}

void e_dap_end_give_up(e_dap_session *s)
{
 if (s)
  dap_program_end_finish(s);
}

/* Handle an unsolicited event (output / stopped / breakpoint / terminated /
   exited). */
static void dap_handle_event(e_dap_session *s, struct json_object *m)
{
 const char *ev = obj_str(m, "event");
 struct json_object *body = obj_obj(m, "body");

 if (!ev)
  return;
 if (!strcmp(ev, "output"))
  dap_output_event(s, body);
 else if (!strcmp(ev, "stopped"))
  dap_stop_event(s, body);
 else if (!strcmp(ev, "breakpoint"))
  dap_breakpoint_event(s, body);
 else if (!strcmp(ev, "process"))
  dap_process_event(s, body);
 else if (!strcmp(ev, "terminated") || !strcmp(ev, "exited"))
  dap_program_end_event(s, ev, body);
}

/* ---- reading: one shared path for the pump and the requests ------------ */

/**
 * dap_dispatch_one - Take the next message already read, if there is one.
 * @s: the session.
 * Return: 1 when a message was taken, 0 when none was complete.
 */
static int dap_dispatch_one(e_dap_session *s)
{
 struct json_object *m = dap_pop_message(s);

 if (!m)
  return 0;
 dap_dispatch(s, m);
 json_object_put(m);
 return 1;
}

/**
 * dap_drain_queue - Take every message already read, before control goes
 * back to the host.
 * @s: the session.
 *
 * A message left in the reader would wait for the adapter to write again,
 * which at a stop may be never: a stop read together with the start's last
 * answer, or a breakpoint answer read together with an evaluate's, would
 * never reach the host.  Each engine call that returns to the host after
 * reading drains here, so the host never has to ask for what was read.
 */
static void dap_drain_queue(e_dap_session *s)
{
 while (dap_dispatch_one(s))
  ;
}

/**
 * e_dap_read_now - Read what the adapter has sent, if anything, and hand
 * every message to its owner, without taking the run's answer.
 * @s: the session.
 *
 * What the host calls when the transport is readable while the program is
 * stopped: the answers of requests sent at the stop (a watch's value, the
 * stack, a breakpoint's verdict) reach their callbacks, and a stop read
 * here is still the run pump's to answer.  It never blocks.
 * Return: 1 while the transport is open, 0 once it reached its end.
 */
int e_dap_read_now(e_dap_session *s)
{
 if (!s)
  return 0;
 if (dap_transport_readable_now(s))
  dap_read_once(s);
 dap_drain_queue(s);
 return !s->eof;
}

/* ---- requests answered by callback: e_dap_request -----------------------
 *
 * The editor asks the adapter at a stop (a watch, the stack) without
 * waiting: the request is registered with its seq and a callback, its
 * answer is handed to the callback by the dispatcher whenever it is read,
 * and events read meanwhile go where they always go.  The host's clock and
 * one-shot timers (an E_D_REQ_IO, the same world the line debuggers'
 * engine is given) count the waiting line and the deadline of the oldest
 * request out; a request given up on frees its slot, so an answer that
 * comes after it is dropped.
 */

/**
 * dap_now - The host's clock, or 0 when the host gave none.
 * @s: the session.
 */
static long dap_now(const e_dap_session *s)
{
 if (!s->rio || !s->rio->now_ms)
  return 0;
 return s->rio->now_ms(s->rio->io);
}

/**
 * dap_arm - Ask the host for timer @which in @ms, or for none.
 * @s: the session; @which: E_D_TIMER_*; @ms: the delay, or E_D_TIMER_OFF.
 */
static void dap_arm(const e_dap_session *s, int which, long ms)
{
 if (!s->rio || !s->rio->arm_timer)
  return;
 s->rio->arm_timer(which, ms, s->rio->io);
}

/**
 * dap_disarm_all - Take back every timer the requests asked for.
 * @s: the session.
 */
static void dap_disarm_all(e_dap_session *s)
{
 int which;

 for (which = 0; which < E_D_TIMERS; which++)
  dap_arm(s, which, E_D_TIMER_OFF);
}

/**
 * dap_oldest_call - The request answered by callback that went out first,
 * or NULL when none is out.
 * @s: the session.
 */
static dap_pending *dap_oldest_call(e_dap_session *s)
{
 dap_pending *oldest = NULL;
 int i;

 for (i = 0; i < DAP_PENDING_MAX; i++)
 {
  dap_pending *p = &s->pending[i];

  if (p->kind != DAP_REQ_CALL)
   continue;
  if (!oldest || p->seq < oldest->seq)
   oldest = p;
 }
 return oldest;
}

/**
 * dap_ms_after - What is left of @ms counted from @since, never below 0.
 * @s: the session; @since: a dap_now() instant; @ms: the span.
 */
static long dap_ms_after(const e_dap_session *s, long since, long ms)
{
 long left = since + ms - dap_now(s);

 if (left < 0)
  return 0;
 return left;
}

/**
 * dap_calls_time - Count the waiting line and the deadline for the oldest
 * request out, once it changed.
 * @s: the session.
 *
 * The user is told what the editor waits for after a quiet second, and the
 * request is given up at the deadline, counted from when it went out, as
 * for the line debuggers.  With no request out every timer is taken back.
 */
static void dap_calls_time(e_dap_session *s)
{
 dap_pending *p = dap_oldest_call(s);

 if (!p)
 {
  s->head_seq = DAP_NO_SEQ;
  s->waiting_shown = 0;
  dap_disarm_all(s);
  if (s->end_pending)
   dap_arm(s, E_D_TIMER_DEADLINE, E_DAP_DISCONNECT_MS);
  return;
 }
 if (p->seq == s->head_seq)
  return;
 s->head_seq = p->seq;
 s->waiting_shown = 0;
 dap_arm(s, E_D_TIMER_SECOND, E_D_TIMER_OFF);
 dap_arm(s, E_D_TIMER_QUIET, dap_ms_after(s, p->sent_ms, E_D_REQ_QUIET_MS));
 dap_arm(s, E_D_TIMER_DEADLINE,
         dap_ms_after(s, p->sent_ms,
                      p->quick ? E_DAP_QUICK_ANSWER_MS
                               : (long)s->deadline_s * E_D_REQ_SECOND_MS));
}

/**
 * dap_answer_of - The answer an owner is handed for response @m.
 * @ans: receives it; its text is the response as the adapter sent it (the
 * caller frees it), and its error flag is set for a refusal.
 */
static void dap_answer_of(E_D_ANSWER *ans, struct json_object *m)
{
 const char *text = json_object_to_json_string_ext(m, JSON_C_TO_STRING_PLAIN);

 memset(ans, 0, sizeof(*ans));
 ans->text = text ? strdup(text) : NULL;
 ans->len = ans->text ? strlen(ans->text) : 0;
 ans->error = dap_response_refused(m);
}

/**
 * dap_call_answered - A request answered by callback has its answer.
 * @s: the session; @p: its slot; @m: the response.
 *
 * A setBreakpoints made this way is told to on_breakpoints first, as every
 * breakpoint answer is.  The slot is free before the owner is called, so
 * the owner may send its next request at once.
 */
static void dap_call_answered(e_dap_session *s, dap_pending *p,
                              struct json_object *m)
{
 e_d_answered_fn fn = p->fn;
 void *ctx = p->ctx;
 E_D_ANSWER ans;

 if (p->file)
  dap_breakpoints_answered(s, p->file, p->lines, p->n, m);
 dap_answer_of(&ans, m);
 dap_pending_release(p);
 dap_calls_time(s);
 if (fn)
  fn(E_D_REQ_DONE, &ans, ctx);
 free(ans.text);
}

/**
 * dap_call_given_up - Forget a request answered by callback that will
 * never be answered to its owner.
 * @p: its slot.
 *
 * A setBreakpoints keeps its slot as an ordinary breakpoint request, so its
 * late answer still turns the user's marks solid or hollow; any other
 * answer that comes later is dropped.
 */
static void dap_call_given_up(dap_pending *p)
{
 if (p->file)
 {
  p->kind = DAP_REQ_BREAKPOINTS;
  p->fn = NULL;
  p->ctx = NULL;
  return;
 }
 dap_pending_release(p);
}

/* The owners a cancel tells, oldest first. */
typedef struct {
 int seq;
 e_d_answered_fn fn;
 void *ctx;
} dap_told;

/**
 * dap_told_sort - Order the owners a cancel tells by their requests' seq.
 * @t, @n: the owners.
 */
static void dap_told_sort(dap_told *t, int n)
{
 int i, j;

 for (i = 1; i < n; i++)
  for (j = i; j > 0 && t[j - 1].seq > t[j].seq; j--)
  {
   dap_told x = t[j];

   t[j] = t[j - 1];
   t[j - 1] = x;
  }
}

void e_dap_requests_cancel(e_dap_session *s, E_D_REQ_END why)
{
 dap_told told[DAP_PENDING_MAX];
 E_D_ANSWER empty;
 int i, n = 0;

 if (!s)
  return;
 for (i = 0; i < DAP_PENDING_MAX; i++)
 {
  dap_pending *p = &s->pending[i];

  if (p->kind != DAP_REQ_CALL)
   continue;
  told[n].seq = p->seq;
  told[n].fn = p->fn;
  told[n].ctx = p->ctx;
  n++;
  dap_call_given_up(p);
 }
 dap_calls_time(s);
 dap_told_sort(told, n);
 memset(&empty, 0, sizeof(empty));
 for (i = 0; i < n; i++)
  if (told[i].fn)
   told[i].fn(why, &empty, told[i].ctx);
}

/**
 * dap_transport_ended - The adapter's transport reached its end.
 * @s: the session.
 *
 * Nothing more will come: every request out is told the adapter is gone,
 * so no owner waits for an answer, and the session counts as ended.
 */
static void dap_transport_ended(e_dap_session *s)
{
 wpe_sessend_output_ended(&s->end);
}

/**
 * dap_end_drain - Hand over what the adapter already wrote.
 * @session: the session.
 *
 * The owner's drain, before the requests out are told the adapter is gone: an
 * answer already in the pipe reaches its owner as an answer.  Bounded, never
 * blocks, and a read that meets the end of the output tells the owner so.
 */
static void dap_end_drain(void *session)
{
 e_dap_session *s = session;
 int i;

 for (i = 0; i < DAP_DRAIN_READS && dap_transport_readable_now(s); i++)
  if (!dap_read_once(s))
   break;
 dap_drain_queue(s);
}

/**
 * dap_end_fail_all - The session ended: mark it, and end the requests out.
 * @session: the session; @why: what each request out is told.
 *
 * The one place the table is failed for an end, and the only one that marks
 * the session over: an adapter whose transport ended, whose process exited
 * or whose input was lost takes no request after this, and a start that
 * still waits for it fails.  A stop (the host's close) marks nothing.
 */
static void dap_end_fail_all(void *session, E_D_REQ_END why)
{
 e_dap_session *s = session;
 WpeSessEndCause cause = wpe_sessend_cause(&s->end);

 if (cause == WPE_SESSEND_INPUT_LOST)
  s->input_lost = 1;
 if (cause == WPE_SESSEND_OUTPUT_ENDED || cause == WPE_SESSEND_EXITED)
 {
  s->eof = 1;
  dap_program_end_finish(s);
  s->ended = 1;
  dap_launch_settle(s);
 }
 if (cause != WPE_SESSEND_STOPPED && dap_start_status(s) == E_DAP_START_WAITING)
  dap_start_fail(s);
 e_dap_requests_cancel(s, why);
}

/** dap_end_closed - The loop finishes a close that was asked inside a call. */
static void dap_end_closed(void *session);

static const WpeSessEndOps dap_end_ops = {
 "the debug adapter", E_D_REQ_GONE, dap_end_drain, dap_end_fail_all, NULL, dap_end_closed
};

void e_dap_requests_init(e_dap_session *s, const E_D_REQ_IO *io,
                         const char *timeout_text)
{
 if (!s)
  return;
 s->rio = io;
 s->deadline_s = e_d_req_timeout_from_text(timeout_text);
}

/**
 * dap_launch_is_silent - Is the program taken for a running one, though the
 * adapter has said nothing of it?
 * @s: the session.
 *
 * gdb and lldb-dap answer the launch only after the start's last answer, and
 * name the program in a `process` event; dlv answers it before.  A stop or
 * the end says as much.
 * Return: 1 when it is.
 */
static int dap_launch_is_silent(const e_dap_session *s)
{
 return s->step == DAP_STEP_READY && s->run == DAP_RUN_GOING && !s->launch_told &&
        !s->end_pending && !s->ended && !s->eof;
}

/**
 * dap_launch_watch - The start is done: count the time until the adapter says
 * something of the program.
 * @s: the session; without the host's timers (the C tests) nothing is counted.
 */
static void dap_launch_watch(e_dap_session *s)
{
 if (!s->rio || !dap_launch_is_silent(s))
  return;
 dap_arm(s, E_D_TIMER_LAUNCH, (long)s->deadline_s * E_D_REQ_SECOND_MS);
}

/**
 * dap_launch_words - The sentence about an adapter that says nothing of the
 * program, the same when it is said and when it is taken back.
 * @s: the session; @msg: receives it, room @n.
 */
static void dap_launch_words(const e_dap_session *s, char *msg, size_t n)
{
 const char *name = s->rio->name ? s->rio->name : "the debug adapter";

 (void)wpe_fmt_shown(msg, n, E_D_LAUNCH_SILENT_FMT, name, s->deadline_s);
}

/**
 * dap_launch_say_silent - Tell him that the program the row shows as running
 * may never have started, and how to leave.
 * @s: the session.
 *
 * Nothing is refused: an adapter that reads the symbols of a large program may
 * need longer, and the session goes on when it speaks (dap_launch_settle).
 */
static void dap_launch_say_silent(e_dap_session *s)
{
 char msg[E_D_REQ_MSG_MAX];

 if (!s->rio->notice || !dap_launch_is_silent(s))
  return;
 dap_launch_words(s, msg, sizeof msg);
 s->launch_silence_said = 1;
 s->rio->notice(msg, s->rio->io);
}

/**
 * dap_launch_settle - The adapter spoke, or ended: the sentence about its
 * silence leaves the status row, if it was said.
 * @s: the session; called after each message and at the transport's end.
 *
 * What the user gets: the keys of the stop, or of the program that runs, as
 * soon as a slow start is over, without pressing a key first.
 */
static void dap_launch_settle(e_dap_session *s)
{
 char msg[E_D_REQ_MSG_MAX];

 if (!s->launch_silence_said || dap_launch_is_silent(s))
  return;
 s->launch_silence_said = 0;
 if (!s->rio || !s->rio->notice_over)
  return;
 dap_launch_words(s, msg, sizeof msg);
 s->rio->notice_over(msg, s->rio->io);
}

/**
 * dap_call_say_given_up - The sentence the deadline leaves on the status
 * row: which request was not answered, within how long, and how to leave.
 * @s: the session; @p: the request.
 */
static void dap_call_say_given_up(const e_dap_session *s, const dap_pending *p)
{
 char msg[E_D_REQ_MSG_MAX];
 const char *name = s->rio->name ? s->rio->name : "the debug adapter";

 if (!s->rio->notice)
  return;
 snprintf(msg, sizeof msg, E_D_REQ_TIMEOUT_FMT, name, p->cmd, s->deadline_s);
 s->rio->notice(msg, s->rio->io);
}

/**
 * dap_call_say_waiting - Show the waiting line for the oldest request out.
 * @s: the session; @p: the request.
 */
static void dap_call_say_waiting(e_dap_session *s, const dap_pending *p)
{
 long secs = (dap_now(s) - p->sent_ms) / E_D_REQ_SECOND_MS;

 s->waiting_shown = 1;
 if (s->rio->waiting)
  s->rio->waiting(p->cmd, secs, s->rio->io);
 dap_arm(s, E_D_TIMER_SECOND, E_D_REQ_SECOND_MS);
}

/**
 * dap_call_no_answer - A question the stop can do without was not answered in
 * time: its owner is told it ended with no words, and the chain goes on.
 * @s: the session; @p: the pending request.
 *
 * What the user gets: a gdb that lists the frames and then stays silent
 * (it is busy, or it does not know the question) does not hold the stop
 * back for the long deadline and then lose it: the stop is shown, with
 * the plain words of its owner.  An answer that comes later is dropped.
 */
static void dap_call_no_answer(e_dap_session *s, dap_pending *p)
{
 e_d_answered_fn fn = p->fn;
 void *ctx = p->ctx;
 E_D_ANSWER none;

 memset(&none, 0, sizeof none);
 dap_pending_release(p);
 dap_calls_time(s);
 if (fn)
  fn(E_D_REQ_DONE, &none, ctx);
}

void e_dap_request_timer(e_dap_session *s, int which)
{
 dap_pending *p;

 if (!s || !s->rio)
  return;
 if (which == E_D_TIMER_LAUNCH)
 {
  dap_launch_say_silent(s);
  return;
 }
 if (which == E_D_TIMER_DEADLINE && s->end_pending)
 {
  dap_program_end_finish(s);    /* the adapter neither answered nor ended */
  return;
 }
 p = dap_pending_find(s, s->head_seq);
 if (!p || p->kind != DAP_REQ_CALL)
  return;                       /* a timer of a request that has ended */
 if (which == E_D_TIMER_QUIET)
  dap_call_say_waiting(s, p);
 else if (which == E_D_TIMER_SECOND && s->waiting_shown)
  dap_call_say_waiting(s, p);
 else if (which == E_D_TIMER_DEADLINE && p->quick)
  dap_call_no_answer(s, p);
 else if (which == E_D_TIMER_DEADLINE)
 {
  dap_call_say_given_up(s, p);
  e_dap_requests_cancel(s, E_D_REQ_TIMED_OUT);
 }
}

int e_dap_requests_pending(const e_dap_session *s)
{
 int i;

 if (!s)
  return 0;
 for (i = 0; i < DAP_PENDING_MAX; i++)
  if (s->pending[i].kind == DAP_REQ_CALL)
   return 1;
 return 0;
}

int e_dap_answers_owed(const e_dap_session *s)
{
 int i;

 if (!s)
  return 0;
 for (i = 0; i < DAP_PENDING_MAX; i++)
  if (s->pending[i].kind == DAP_REQ_CALL ||
      s->pending[i].kind == DAP_REQ_BREAKPOINTS)
   return 1;
 return 0;
}

const char *e_dap_request_waited(const e_dap_session *s, long *secs)
{
 dap_pending *p;

 if (!s)
  return NULL;
 p = dap_oldest_call((e_dap_session *)s);
 if (!p)
  return NULL;
 if (secs)
  *secs = (dap_now(s) - p->sent_ms) / E_D_REQ_SECOND_MS;
 return p->cmd;
}

/**
 * dap_call_send - Send a request whose answer goes to @fn, in slot @p.
 * @s: the session; @p: a free slot; @command, @args: the request (@args is
 * taken over); @file, @lines, @n: for a setBreakpoints, what it asks for
 * (taken over), else NULL, NULL, 0.
 * Return: E_D_SEND_OK, or E_D_SEND_GONE when the adapter could not be
 * given the request: the slot is never filled (it was not registered) and
 * @fn is never called, so the caller ends the request at once instead of
 * waiting for its deadline.  @file and @lines are freed here then.
 */
static int dap_call_send(e_dap_session *s, dap_pending *p, const char *command,
                         struct json_object *args, char *file, int *lines,
                         int n, int quick, e_d_answered_fn fn, void *ctx)
{
 dap_pending what;
 int seq = dap_send(s, command, args);

 if (seq == DAP_NO_SEQ)
 {
  free(file);
  free(lines);
  return E_D_SEND_GONE;
 }
 memset(&what, 0, sizeof what);
 what.kind = DAP_REQ_CALL;
 what.seq = seq;
 what.fn = fn;
 what.ctx = ctx;
 what.file = file;
 what.lines = lines;
 what.n = n;
 what.quick = quick;
 snprintf(what.cmd, sizeof what.cmd, "%s", command);
 what.sent_ms = dap_now(s);
 dap_slot_fill(p, &what);
 dap_calls_time(s);
 return E_D_SEND_OK;
}

/**
 * dap_call_refused - Why a request cannot go out now, or E_D_SEND_OK.
 * @s: the session; @command: the request.
 */
static int dap_call_refused(const e_dap_session *s, const char *command)
{
 if (!s || s->eof || s->ended || dap_wfd((e_dap_session *)s) < 0)
  return E_D_SEND_GONE;
 if (s->input_lost)
  return E_D_SEND_GONE;
 if (s->run == DAP_RUN_DISCONNECTING)
  return E_D_SEND_GONE;
 if (!command || strlen(command) >= DAP_CMD_MAX)
  return E_D_SEND_TOO_LONG;
 return E_D_SEND_OK;
}

int e_dap_request(e_dap_session *s, const char *command,
                  struct json_object *args, e_d_answered_fn fn, void *ctx)
{
 int why = dap_call_refused(s, command);
 dap_pending *p;

 if (why == E_D_SEND_OK)
 {
  p = dap_pending_free_slot(s);
  if (p)
   return dap_call_send(s, p, command, args, NULL, NULL, 0, 0, fn, ctx);
  why = E_D_SEND_FULL;
 }
 if (args)
  json_object_put(args);
 return why;
}

/* ---- the requester: chains of steps over the seq table ----------------- */

/**
 * dap_stage_clear - Forget what a step built and did not send.
 * @s: the session.
 */
static void dap_stage_clear(e_dap_session *s)
{
 if (s->staged_args)
  json_object_put(s->staged_args);
 free(s->staged_file);
 free(s->staged_lines);
 s->staged_args = NULL;
 s->staged_file = NULL;
 s->staged_lines = NULL;
 s->staged_n = 0;
 s->staged_quick = 0;
 s->staged_cmd[0] = '\0';
}

/**
 * dap_stage - Keep @args for the request named @command a step is about
 * to make, and write its name as the step's command.
 * @s: the session; @command: the DAP command; @args: its arguments (taken
 * over); @cmd, @n: the step's command buffer.
 *
 * The arguments live in the session, not in the step's buffer, so a long
 * watch expression or a file with many breakpoints goes out whole.
 * Return: 1 (the step sends), or 0 when nothing can be sent.
 */
static int dap_stage(e_dap_session *s, const char *command,
                     struct json_object *args, char *cmd, size_t n)
{
 dap_stage_clear(s);
 if (!args)
  return 0;
 snprintf(s->staged_cmd, sizeof s->staged_cmd, "%s", command);
 s->staged_args = args;
 snprintf(cmd, n, "%s", command);
 return 1;
}

int e_dap_stage_evaluate(e_dap_session *s, const char *expr, char *cmd,
                         size_t n)
{
 struct json_object *args;

 if (!s || !expr)
  return 0;
 args = json_object_new_object();
 json_object_object_add(args, "expression", json_object_new_string(expr));
 json_object_object_add(args, "frameId", json_object_new_int(s->frame_id));
 json_object_object_add(args, "context", json_object_new_string("watch"));
 return dap_stage(s, "evaluate", args, cmd, n);
}

int e_dap_stage_command(e_dap_session *s, const char *text, char *cmd,
                        size_t n)
{
 struct json_object *args;
 int ok;

 if (!s || !text)
  return 0;
 args = json_object_new_object();
 json_object_object_add(args, "expression", json_object_new_string(text));
 json_object_object_add(args, "context", json_object_new_string("repl"));
 ok =dap_stage(s, "evaluate", args, cmd, n);
 if (ok)
  s->staged_quick = 1;      /* the stop does not wait long for gdb's words */
 return ok;
}

int e_dap_stage_stack_trace_of(e_dap_session *s, int thread, int levels, char *cmd, size_t n)
{
 struct json_object *args;

 if (!s || levels <= 0)
  return 0;
 args = json_object_new_object();
 json_object_object_add(args, "threadId", json_object_new_int(thread));
 json_object_object_add(args, "startFrame", json_object_new_int(0));
 json_object_object_add(args, "levels", json_object_new_int(levels));
 return dap_stage(s, "stackTrace", args, cmd, n);
}

int e_dap_stage_stack_trace(e_dap_session *s, int levels, char *cmd, size_t n)
{
 if (!s)
  return 0;
 return e_dap_stage_stack_trace_of(s, s->thread_id, levels, cmd, n);
}

int e_dap_stage_instruction(e_dap_session *s, const char *pc, char *cmd, size_t n)
{
 struct json_object *args;
 int ok;

 if (!s || !pc || !pc[0])
  return 0;
 args = json_object_new_object();
 json_object_object_add(args, "memoryReference", json_object_new_string(pc));
 json_object_object_add(args, "instructionOffset", json_object_new_int(0));
 json_object_object_add(args, "instructionCount", json_object_new_int(1));
 ok = dap_stage(s, "disassemble", args, cmd, n);
 if (ok)
  s->staged_quick = 1;      /* the stop is shown without it as well */
 return ok;
}

int e_dap_stage_threads(e_dap_session *s, char *cmd, size_t n)
{
 if (!s)
  return 0;
 return dap_stage(s, "threads", json_object_new_object(), cmd, n);
}

static struct json_object *dap_answer_json(const E_D_ANSWER *ans);

int e_dap_answer_threads(const E_D_ANSWER *ans, int *ids, int max)
{
 struct json_object *m = dap_answer_json(ans);
 struct json_object *list = obj_obj(obj_obj(m, "body"), "threads");
 int i, n = 0;

 if (!m)
  return -1;
 if (list && json_object_is_type(list, json_type_array))
 {
  n = (int)json_object_array_length(list);
  if (n > max)
   n = max;
  for (i = 0; i < n; i++)
   ids[i] = obj_int(json_object_array_get_idx(list, i), "id", 0);
 }
 json_object_put(m);
 return n;
}

void e_dap_set_panic_function(e_dap_session *s, const char *name)
{
 if (!s || !name)
  return;
 free(s->panic_func);
 s->panic_func = strdup(name);
}

/**
 * e_dap_set_program_terminal - Name the terminal the adapter's program has.
 * @s: the session, its launch not sent yet; @tty: the terminal's name.
 *
 * What the user gets: his program asks and is answered in Messages, and
 * Messages shows none of the adapter's own lines as the program's
 * (dap_output_event).  gdb is told the name in its command line; for lldb it
 * goes as lldb's own settings in the launch's initCommands: the launch's
 * `stdio` list, meant for this, is not taken by lldb-dap 21
 * (dap_add_lldb_settings).
 */
void e_dap_set_program_terminal(e_dap_session *s, const char *tty)
{
 if (!s || !tty || !tty[0])
  return;
 free(s->program_tty);
 s->program_tty = strdup(tty);
}

void e_dap_set_arguments(e_dap_session *s, char *const words[])
{
 int i;

 if (!s)
  return;
 if (s->program_args)
  json_object_put(s->program_args);
 s->program_args = NULL;
 if (!words || !words[0])
  return;
 s->program_args = json_object_new_array();
 for (i = 0; words[i]; i++)
  json_object_array_add(s->program_args, json_object_new_string(words[i]));
}

void e_dap_set_lldb(e_dap_session *s)
{
 if (s)
  s->lldb = 1;
}

int e_dap_runs_out_to_address(const e_dap_session *s)
{
 return s ? s->lldb : 0;
}

void e_dap_select_thread(e_dap_session *s, int thread)
{
 if (s)
  s->thread_id = thread;
}

int e_dap_thread(const e_dap_session *s)
{
 return s ? s->thread_id : 0;
}

static struct json_object *dap_breakpoints_args(const char *path,
                                                const int *lines, int n);
static void dap_absolute_path(const char *file, char *out);

/**
 * dap_stage_keep_lines - Keep the file and lines of a staged setBreakpoints,
 * to name them when its answer comes.
 * @s: the session; @path, @lines, @n: what is asked for.
 * Return: 0, or -1 without memory for them.
 */
static int dap_stage_keep_lines(e_dap_session *s, const char *path,
                                const int *lines, int n)
{
 s->staged_file = strdup(path);
 s->staged_lines = malloc(sizeof(int) * (size_t)(n + 1));
 if (!s->staged_file || !s->staged_lines)
  return -1;
 if (n > 0)
  memcpy(s->staged_lines, lines, sizeof(int) * (size_t)n);
 s->staged_n = n;
 return 0;
}

int e_dap_stage_breakpoints(e_dap_session *s, const char *file,
                            const int *lines, int count, char *cmd, size_t n)
{
 char abspath[WPE_PATH_SIZE];

 if (!s || !file || count < 0)
  return 0;
 dap_absolute_path(file, abspath);
 if (!dap_stage(s, "setBreakpoints", dap_breakpoints_args(abspath, lines, count),
                cmd, n))
  return 0;
 if (dap_stage_keep_lines(s, abspath, lines, count) == 0)
 {
  dap_marks_sent(s, abspath, lines, count);
  return 1;
 }
 dap_stage_clear(s);
 return 0;
}

int e_dap_req_request(void *engine, const char *cmd, e_d_answered_fn answered,
                      void *ctx)
{
 e_dap_session *s = engine;
 struct json_object *args = NULL;
 char *file = NULL;
 int *lines = NULL, n = 0, why, quick = 0;
 dap_pending *p;

 if (!s)
  return E_D_SEND_GONE;
 if (s->staged_cmd[0] && cmd && !strcmp(s->staged_cmd, cmd))
 {
  quick = s->staged_quick;
  args = s->staged_args;
  file = s->staged_file;
  lines = s->staged_lines;
  n = s->staged_n;
  s->staged_args = NULL;
  s->staged_file = NULL;
  s->staged_lines = NULL;
 }
 dap_stage_clear(s);
 why = dap_call_refused(s, cmd);
 p = why == E_D_SEND_OK ? dap_pending_free_slot(s) : NULL;
 if (p)
  return dap_call_send(s, p, cmd, args, file, lines, n, quick, answered, ctx);
 if (why == E_D_SEND_OK)
  why = E_D_SEND_FULL;
 if (args)
  json_object_put(args);
 free(file);
 free(lines);
 return why;
}

/* ---- reading the answers ------------------------------------------------ */

/**
 * dap_answer_json - The response an answer holds, parsed, or NULL.
 * @ans: an answer handed to a callback (its text is the response).
 */
static struct json_object *dap_answer_json(const E_D_ANSWER *ans)
{
 if (!ans || !ans->text)
  return NULL;
 return json_tokener_parse(ans->text);
}

char *e_dap_answer_result(const E_D_ANSWER *ans)
{
 struct json_object *m = dap_answer_json(ans);
 const char *r = obj_str(obj_obj(m, "body"), "result");
 char *out = NULL;

 if (r)
  out = strdup(r);
 if (m)
  json_object_put(m);
 return out;
}

/**
 * dap_run_state - What the run pump has to say now, without taking it.
 * @s: the session.
 * Return: E_DAP_RUN_GOING, E_DAP_RUN_STOPPED or E_DAP_RUN_ENDED.
 */
static int dap_run_state(const e_dap_session *s)
{
 if (s->run == DAP_RUN_DISCONNECTING)
 {
  if (s->end_pending)
   return E_DAP_RUN_GOING;       /* the program's end is not told yet */
  if (s->eof || s->disconnect_done || s->ended)
   return E_DAP_RUN_ENDED;
  return E_DAP_RUN_GOING;
 }
 if (s->stop_reported)
  return E_DAP_RUN_STOPPED;
 if (s->ended)
  return E_DAP_RUN_ENDED;
 return E_DAP_RUN_GOING;
}

/**
 * dap_run_take - What the run pump answers; a stop is answered once.
 * @s: the session.
 */
static int dap_run_take(e_dap_session *s)
{
 int st = dap_run_state(s);

 if (st == E_DAP_RUN_STOPPED)
  s->stop_reported = 0;
 return st;
}

/**
 * dap_run_consume - Take every message already read, then say where the
 * run stands.
 * @s: the session.
 *
 * All of them, not only up to a stop: a message left behind would wait
 * until the adapter writes again, which at a stop may be never.
 */
static int dap_run_consume(e_dap_session *s)
{
 dap_drain_queue(s);
 return dap_run_take(s);
}

/**
 * dap_frame_from_json - Copy one stackTrace frame into @out.
 * @fr: the frame as the adapter sent it; @out: receives it.
 *
 * A frame without source (runtime code, a native function) keeps an empty
 * path and line 0, so the Stack window still names its function.
 */
static void dap_frame_from_json(struct json_object *fr, e_dap_frame *out)
{
 const char *name = obj_str(fr, "name");
 const char *path = dap_frame_file(fr);

 out->id = obj_int(fr, "id", 0);
 out->line = path ? obj_int(fr, "line", 0) : 0;
 snprintf(out->name, sizeof(out->name), "%s", name ? name : "??");
 snprintf(out->path, sizeof(out->path), "%s", path ? path : "");
 path = obj_str(fr, "instructionPointerReference");
 if (WPE_FMT_WHOLE(out->pc, "%s", path ? path : "") != WPE_FMT_OK)
  out->pc[0] = '\0';                    /* a cut address is another address */
}

int e_dap_answer_frames(const E_D_ANSWER *ans, e_dap_frame *frames, int max)
{
 struct json_object *m = dap_answer_json(ans);
 struct json_object *list = obj_obj(obj_obj(m, "body"), "stackFrames");
 int i, n = 0;

 if (!m)
  return -1;
 if (list && json_object_is_type(list, json_type_array))
 {
  n = (int)json_object_array_length(list);
  if (n > max)
   n = max;
  for (i = 0; i < n; i++)
   dap_frame_from_json(json_object_array_get_idx(list, i), &frames[i]);
 }
 json_object_put(m);
 return n;
}

int e_dap_answer_instruction_line(const E_D_ANSWER *ans, const char *file)
{
 struct json_object *m = dap_answer_json(ans);
 struct json_object *list = obj_obj(obj_obj(m, "body"), "instructions");
 struct json_object *first = NULL;
 const char *path;
 int line = 0;

 if (list && json_object_is_type(list, json_type_array) && json_object_array_length(list) > 0)
  first = json_object_array_get_idx(list, 0);
 path = obj_str(obj_obj(first, "location"), "path");
 if (path && !strcmp(path, file))
  line = obj_int(first, "line", 0);
 json_object_put(m);
 return line > 0 ? line : 0;
}

void e_dap_select_frame(e_dap_session *s, int frame_id)
{
 if (s)
  s->frame_id = frame_id;
}

int e_dap_exit_code(const e_dap_session *s, int *code)
{
 if (!s || !s->exit_known)
  return 0;
 *code = s->exit_code;
 return 1;
}

/**
 * dap_is_signal_lldb_passes_by - Is @n a signal that can end a program under
 * lldb without a stop first?
 *
 * No debugger can hold SIGKILL, and lldb does not stop at the alarm and
 * profiling timers or at the realtime signals.
 */
static int dap_is_signal_lldb_passes_by(int n)
{
#ifdef SIGRTMAX
 if (n >= DAP_FIRST_REALTIME_SIGNAL && n <= SIGRTMAX)
  return 1;
#endif
 return n == SIGKILL || n == SIGALRM || n == SIGPROF;
}

int e_dap_exit_code_may_be_signal(const e_dap_session *s)
{
 return s && s->lldb && s->exit_known &&
        dap_is_signal_lldb_passes_by(s->exit_code);
}

/* ---- adapter spawn (reverse-connect TCP) ------------------------------ */

/* Bind 127.0.0.1:0, listen, return the listen fd and chosen port. */
static int dap_listen_ephemeral(int *port)
{
 int fd = socket(AF_INET, SOCK_STREAM, 0);
 struct sockaddr_in a;
 socklen_t al = sizeof(a);
 int one = 1;

 if (fd < 0)
  return -1;
 fcntl(fd, F_SETFD, FD_CLOEXEC);  /* the adapter dials in; it never listens */
 setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
 memset(&a, 0, sizeof(a));
 a.sin_family = AF_INET;
 a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
 a.sin_port = 0;
 if (bind(fd, (struct sockaddr *)&a, sizeof(a)) < 0 ||
     listen(fd, 1) < 0 ||
     getsockname(fd, (struct sockaddr *)&a, &al) < 0)
 {
  close(fd);
  return -1;
 }
 *port = ntohs(a.sin_port);
 return fd;
}

/**
 * dap_adapter_ended - The owner reported the adapter's end, from the loop.
 * @c: the adapter; @status: its wait status; @how: WPE_CHILD_ENDED, or
 * WPE_CHILD_ENDED_UNKNOWN when it did not end even after SIGKILL;
 * @data: the session.
 *
 * Kept for the line that tells the user how it ended, then told to the
 * host, which may free the session from there.
 */
static void dap_adapter_ended(WpeChild *c, int status, int how, void *data)
{
 e_dap_session *s = data;

 e_dap_adapter_end_fn fn = s->end_fn;
 void *fn_data = s->end_data;

 (void)c;
 s->adapter_end = how;
 s->adapter_status = status;
 /* What the adapter wrote last reaches its owners first, then the requests
    out are told it is gone, though a process it left behind may hold its
    output open and no end of file will ever say so.  Told to the host last: it
    may free the session from there, and nothing of the session is read after. */
 wpe_sessend_child_ended(&s->end);
 if (fn)
  fn(s, fn_data);
}

/* Asked before an adapter process starts (e_dap_set_planner). */
static e_dap_plan_fn dap_planner;

/**
 * e_dap_set_planner - Who plans, shows and asks about an adapter's start.
 * @fn: the editor's planner, or NULL (the C tests).
 */
void e_dap_set_planner(e_dap_plan_fn fn)
{
 dap_planner = fn;
}

/**
 * dap_plan_of - The answered start plan of an adapter's command line.
 * @argv: the command; @cwd: its directory; @program: what it debugs.
 *
 * The editor's planner lists what the adapter reads from its folder and the
 * program it loads, and asks; with no planner (a C test) the test's command
 * runs as given.
 * Return: the plan (freed by the caller), or NULL when nothing may start.
 */
static WpeStartPlan *dap_plan_of(char *const argv[], const char *cwd,
                                 const char *program)
{
 WpeStartPlan *plan;

 if (dap_planner)
  return dap_planner(argv, cwd, program);
 plan = wpe_startplan_fixed(WPE_START_DEBUG_ADAPTER, argv[0], argv);
 if (plan && cwd)
  wpe_startplan_set_cwd(plan, cwd);
 return plan;
}

/**
 * dap_adapter_io - What every adapter the editor starts has in common.
 * @io: filled in.
 *
 * A session of its own, so a Ctrl-C typed in the editor never ends an
 * adapter that does not catch it, and the system ends it if the editor is
 * killed outright.
 */
static void dap_adapter_io(WpeStartIo *io)
{
 memset(io, 0, sizeof *io);
 io->group = WPE_CHILD_OWN_SESSION;
 io->die_with_editor = 1;
 io->tty_fd = WPE_CHILD_NO_FD;
 io->side_pty_slave = WPE_CHILD_NO_FD;
 io->what = E_DAP_ADAPTER_WHAT;
}

/**
 * dap_adapter_start - Start an adapter through its answered plan.
 * @s: the session; @argv, @cwd: the command and its directory; @io: how.
 * Return: 0, or -1 when nothing was started.
 */
static int dap_adapter_start(e_dap_session *s, char *const argv[], const char *cwd,
                             const WpeStartIo *io)
{
 WpeStartPlan *plan = dap_plan_of(argv, cwd, s->program);
 int rc = -1;

 if (plan && wpe_startplan_running(plan))
  rc = wpe_startplan_start_words(plan, io, &s->adapter, dap_adapter_ended, s);
 wpe_startplan_free(plan);
 return rc;
}

/**
 * dap_spawn - Start a reverse-TCP adapter (dlv) on a pty of its own, with
 * --client-addr=127.0.0.1:@port appended.
 * @s: the session; @argv, @cwd: the command and its directory; @port: the
 * port the editor listens on.
 *
 * DAP traffic flows over the socket the adapter dials, so its stdio is free
 * to be a pty, and it must be: dlv runs its program in the foreground and
 * calls tcsetpgrp() on its own stdin, which fails on a pipe.  The program
 * inherits the pty, so what it prints reaches the master the editor reads
 * (the Messages window), and what the user types there reaches it.
 * Return: 0, or -1 when it could not be started.
 */
static int dap_spawn(e_dap_session *s, char *const argv[], int port,
                     const char *cwd)
{
 WpeStartIo io;
 int argc = 0, i, rc;
 char addr[64];
 char **av;

 while (argv[argc])
  argc++;
 av = calloc(argc + 2, sizeof(char *));
 if (!av)
  return -1;
 for (i = 0; i < argc; i++)
  av[i] = argv[i];
 snprintf(addr, sizeof(addr), "--client-addr=127.0.0.1:%d", port);
 av[argc] = addr;
 av[argc + 1] = NULL;
 dap_adapter_io(&io);
 io.io = WPE_CHILD_IO_PTY;            /* as a terminal is: it echoes and ends lines, for the program */
 rc = dap_adapter_start(s, av, cwd, &io);
 free(av);
 if (rc != 0)
  return -1;
 s->pty_master = s->adapter.pty_fd;
 return 0;
}

/**
 * dap_spawn_stdio - Start a stdio adapter (gdb or lldb-dap speaking DAP):
 * DAP flows over its own stdin and stdout.
 * @s: the session; @argv, @cwd: the command and its directory.
 *
 * Its stderr is the editor's own (adapter diagnostics, rarely used).
 * Return: 0, or -1 when it could not be started.
 */
static int dap_spawn_stdio(e_dap_session *s, char *const argv[],
                           const char *cwd)
{
 WpeStartIo io;

 dap_adapter_io(&io);
 io.io = WPE_CHILD_IO_PIPES;
 io.stderr_inherit = 1;
 if (dap_adapter_start(s, argv, cwd, &io) != 0)
  return -1;
 s->in_fd = s->adapter.in_fd;
 s->out_fd = s->adapter.out_fd;
 return 0;
}

/* ---- the start: the handshake, one answer at a time ------------------- *
 *
 * Each step sends one request and waits for its answer; the answer sends the
 * next request.  The host's event loop feeds them one readable descriptor
 * at a time (e_dap_start*), so an editor never waits on an adapter that
 * does not answer; we_dap_sync.c drives the same steps with poll() for a
 * caller that has no loop (the C tests).
 */

static void dap_send_configuration(e_dap_session *s);
static void dap_launch_watch(e_dap_session *s);

/**
 * dap_send_initialize - Send the initialize request, the adapter's first.
 * @s: the session, connected.
 */
static void dap_send_initialize(e_dap_session *s)
{
 struct json_object *args = json_object_new_object();

 json_object_object_add(args, "clientID", json_object_new_string("xwpe"));
 json_object_object_add(args, "adapterID", json_object_new_string(s->adapter_id));
 json_object_object_add(args, "linesStartAt1", json_object_new_boolean(1));
 json_object_object_add(args, "columnsStartAt1", json_object_new_boolean(1));
 json_object_object_add(args, "pathFormat", json_object_new_string("path"));
 s->await_seq = dap_send(s, "initialize", args);
 s->step = DAP_STEP_INITIALIZE;
}

/**
 * dap_send_configuration_done - Tell the adapter the breakpoints are set.
 * @s: the session.
 *
 * gdb and lldb-dap start the program here.
 */
static void dap_send_configuration_done(e_dap_session *s)
{
 s->await_seq = dap_send(s, "configurationDone", NULL);
 s->step = DAP_STEP_CONFIGURED;
}

/**
 * dap_take_thread_baseline - Ask for the threads once, right after the start.
 * @s: the session.
 *
 * lldb-dap answers the first `threads` request of a session with the list it
 * had at the launch, whenever that request comes.  Taken here and left unread,
 * so that a later question (Pause looking for the thread that runs his code)
 * gets the threads there are then, and finds a thread the program has started.
 */
static void dap_take_thread_baseline(e_dap_session *s)
{
 if (s->lldb)
  (void)dap_send(s, "threads", NULL);
}

/**
 * dap_add_panic_breakpoints - Add the runtime's panic entry to the start's
 * function breakpoints, once for each name it goes by (a name list separated
 * by ";": gdb takes the qualified one, lldb the bare one, and the one the
 * adapter does not know costs nothing).
 * @s: the session; @bps: the JSON array of the request.
 */
static void dap_add_panic_breakpoints(e_dap_session *s, struct json_object *bps)
{
 char *copy = strdup(s->panic_func), *name, *save = NULL;
 struct json_object *b;

 if (!copy)
  return;
 for (name = strtok_r(copy, ";", &save); name; name = strtok_r(NULL, ";", &save))
 {
  b = json_object_new_object();
  json_object_object_add(b, "name", json_object_new_string(name));
  json_object_array_add(bps, b);
 }
 free(copy);
}

/**
 * dap_send_entry_breakpoint - Set the stop at the entry function (Go's
 * main.main, like gdb's "break main"), or go straight to configurationDone.
 * @s: the session.
 */
static void dap_send_entry_breakpoint(e_dap_session *s)
{
 struct json_object *args, *bps, *b;

 if (!s->entry_func && !s->panic_func)
 {
  dap_send_configuration_done(s);
  return;
 }
 args = json_object_new_object();
 bps = json_object_new_array();
 if (s->entry_func)                    /* first: its answer is the list's first */
 {
  b = json_object_new_object();
  json_object_object_add(b, "name", json_object_new_string(s->entry_func));
  json_object_array_add(bps, b);
 }
 if (s->panic_func)
  dap_add_panic_breakpoints(s, bps);
 json_object_object_add(args, "breakpoints", bps);
 s->await_seq = dap_send(s, "setFunctionBreakpoints", args);
 s->step = DAP_STEP_ENTRY;
}

static void dap_absolute_path(const char *file, char *out);
static void dap_start_files_free(e_dap_session *s);
/* The arguments of a setBreakpoints request (defined below). */
static struct json_object *dap_breakpoints_args(const char *path,
                                                const int *lines, int n);

/**
 * dap_send_source_breakpoints - Send the breakpoints of the next source
 * file of the start: one setBreakpoints per file, as the protocol replaces
 * a file's whole list at each request.
 * @s: the session.
 */
static void dap_send_source_breakpoints(e_dap_session *s)
{
 const dap_start_file *sf = &s->bp_start[s->bp_start_next];

 s->await_seq = dap_send(s, "setBreakpoints",
                         dap_breakpoints_args(sf->file, sf->lines, sf->n));
 s->step = DAP_STEP_BREAKPOINTS;
}

/**
 * dap_send_configuration - Configure the launched program: its breakpoints,
 * then the entry stop, then configurationDone.
 * @s: the session.
 */
static void dap_send_configuration(e_dap_session *s)
{
 s->bp_start_next = 0;
 if (s->bp_start_n > 0)
 {
  dap_send_source_breakpoints(s);
  return;
 }
 dap_send_entry_breakpoint(s);
}

/**
 * dap_start_next_file - A file's setBreakpoints was answered: send the next
 * file's, or the entry stop when every file has been sent.
 * @s: the session.
 */
static void dap_start_next_file(e_dap_session *s)
{
 s->bp_start_next++;
 if (s->bp_start_next < s->bp_start_n)
 {
  dap_send_source_breakpoints(s);
  return;
 }
 dap_send_entry_breakpoint(s);
}

/* lldb's settings for the program's three streams. */
static const char *const DAP_LLDB_STREAMS[] = { "input-path", "output-path", "error-path" };

/* Without it lldb-dap shows a frame as disassembly, and names no file of his,
   when the instruction the frame goes on at has no line of its own: a function
   of his that waits for a call would pass for one of the library's. */
#define DAP_LLDB_KEEP_SOURCE "settings set stop-disassembly-display never"

/**
 * dap_add_lldb_settings - Put lldb's own settings in lldb-dap's launch: his
 * frames keep their source, and the program gets its terminal
 * (e_dap_set_program_terminal).
 * @s: the session; @args: the launch's arguments.
 */
static void dap_add_lldb_settings(e_dap_session *s, struct json_object *args)
{
 struct json_object *cmds = json_object_new_array();
 char line[DAP_LLDB_SETTING_MAX];
 size_t i;

 json_object_array_add(cmds, json_object_new_string(DAP_LLDB_KEEP_SOURCE));
 for (i = 0; s->program_tty && i < sizeof DAP_LLDB_STREAMS / sizeof DAP_LLDB_STREAMS[0]; i++)
 {
  if (WPE_FMT_WHOLE(line, "settings set target.%s %s", DAP_LLDB_STREAMS[i], s->program_tty) == WPE_FMT_OK)
   json_object_array_add(cmds, json_object_new_string(line));
 }
 json_object_object_add(args, "initCommands", cmds);
}

/**
 * dap_send_launch - Ask the adapter to launch the program.
 * @s: the session, its initialize answered.
 *
 * Run, not stop on entry: the stop comes from the breakpoints.  dlv adds
 * "mode":"debug" so it builds the package, and answers once it has built: the
 * breakpoints wait for that answer so they bind to the fresh binary.  gdb and
 * lldb-dap follow the specification and answer the launch only after
 * configurationDone, so the configuration goes out at once and their late
 * answer is dropped.  The Scala adapter (through Bloop) refuses breakpoints
 * until it has sent the `initialized` event, which is awaited first; its
 * launch names no program, the build server already chose the main class.
 */
static void dap_send_launch(e_dap_session *s)
{
 struct json_object *args = json_object_new_object();
 int seq;

 json_object_object_add(args, "request", json_object_new_string("launch"));
 if (!s->minimal_launch)
 {
  if (s->launch_mode_debug)
   json_object_object_add(args, "mode", json_object_new_string("debug"));
  json_object_object_add(args, "program", json_object_new_string(s->program));
  json_object_object_add(args, "stopOnEntry", json_object_new_boolean(0));
  if (s->program_args)
   json_object_object_add(args, "args", json_object_get(s->program_args));
 }
 if (s->lldb)
  dap_add_lldb_settings(s, args);
 seq = dap_send(s, "launch", args);
 if (s->launch_mode_debug)
 {
  s->await_seq = seq;
  s->step = DAP_STEP_LAUNCH;
  return;
 }
 if (s->wait_init)
 {
  s->await_seq = DAP_NO_SEQ;
  s->step = DAP_STEP_INITIALIZED;
  return;
 }
 dap_send_configuration(s);
}

/**
 * dap_start_advance - The answer the current step waited for has come: send
 * the next request, or stop where the start's goal is.
 * @s: the session.
 */
static void dap_start_advance(e_dap_session *s)
{
 switch (s->step)
 {
  case DAP_STEP_INITIALIZE:
   s->step = DAP_STEP_OPENED;
   if (s->goal > DAP_STEP_OPENED)
    dap_send_launch(s);
   break;
  case DAP_STEP_LAUNCH:
   s->launch_told = 1;
   dap_send_configuration(s);
   break;
  case DAP_STEP_INITIALIZED:
   dap_send_configuration(s);
   break;
  case DAP_STEP_BREAKPOINTS:
   dap_start_next_file(s);
   break;
  case DAP_STEP_ENTRY:
   dap_send_configuration_done(s);
   break;
  case DAP_STEP_CONFIGURED:
   s->step = DAP_STEP_READY;
   dap_take_thread_baseline(s);
   dap_run_after_start(s);
   dap_launch_watch(s);
   break;
  default:
   break;
 }
}

/**
 * dap_start_is_awaited - Is @m the answer the current step waits for?
 * @s: the session; @m: a message from the adapter.
 *
 * An event that ends the program while the Scala adapter's `initialized` is
 * awaited also lets the start go on, as the configuration is then moot.
 */
static int dap_start_is_awaited(e_dap_session *s, struct json_object *m)
{
 const char *type = obj_str(m, "type");
 const char *ev;

 if (!type)
  return 0;
 if (!strcmp(type, "response"))
  return s->await_seq != DAP_NO_SEQ &&
         obj_int(m, "request_seq", DAP_NO_SEQ) == s->await_seq;
 if (strcmp(type, "event") || s->step != DAP_STEP_INITIALIZED)
  return 0;
 ev = obj_str(m, "event");
 return ev && !strcmp(ev, "initialized");
}

#define DAP_CONSOLE_POINTER " Check the debug console for details."
#define DAP_BUILD_WORD      "Build error"
#define DAP_BUILD_WORD_CAPS "Build Error"
#define DAP_LEFT_OUT_FMT    "(%zu bytes of the adapter's words left out)\n"

/**
 * dap_start_text - The words of a refused start, for Messages: what the
 * adapter wrote to stderr (the end of it, with a mark when its front was left
 * out), then its own reason, last.
 * @s: the session, its refusal set.
 * Return: a malloc'd text, or NULL.
 */
static char *dap_start_text(const e_dap_session *s)
{
 const char *reason = s->start_refusal ? s->start_refusal : "";
 const char *words = s->start_words_n ? s->start_words : "";
 const char *join = (s->start_words_n && s->start_words[s->start_words_n - 1] != '\n' && *reason)
                    ? "\n" : "";

 if (s->start_words_left_out)
  return wpe_fmt_dup(DAP_LEFT_OUT_FMT "%s%s%s", s->start_words_left_out, words, join, reason);
 return wpe_fmt_dup("%s%s%s", words, join, reason);
}

/**
 * dap_cut_console_pointer - Take an adapter's pointer to its debug console
 * out of a reason, and any line break the words end with.
 * @text: the reason (changed in place), or NULL.
 *
 * The editor has no debug console: a sentence that sends the user there
 * leaves him with nowhere to look.  What the adapter said before it is kept.
 */
static void dap_cut_console_pointer(char *text)
{
 char *at;
 size_t n;

 if (!text)
  return;
 at = strstr(text, DAP_CONSOLE_POINTER);
 if (at)
  *at = '\0';
 n = strlen(text);
 while (n > 0 && (text[n - 1] == '\n' || text[n - 1] == '\r'))
  text[--n] = '\0';
}

/**
 * dap_start_refused - The adapter refused a step of the start: end it.
 * @s: the session; @m: the refusing response.
 *
 * Keeps the adapter's own words (dlv's build error, in body.error.format,
 * or the short "message") for the user, who sees why the program did not
 * start instead of a session that waits for a stop that never comes.
 */
static void dap_start_refused(e_dap_session *s, struct json_object *m)
{
 free(s->start_error);
 free(s->start_refusal);
 s->start_refusal = strdup(dap_refusal_text(m));
 dap_cut_console_pointer(s->start_refusal);
 s->start_is_build = s->start_refusal &&
                     (strstr(s->start_refusal, DAP_BUILD_WORD) ||
                      strstr(s->start_refusal, DAP_BUILD_WORD_CAPS));
 s->start_error = dap_start_text(s);
 s->start_failed = 1;
}

/**
 * dap_start_note_breakpoints - The launch's setBreakpoints was answered:
 * pass on which breakpoints the adapter took.
 * @s: the session; @m: the answer.
 *
 * Keeps the adapter's ids too, so a breakpoint gdb reports pending at the
 * launch is known when gdb later says it is set.
 */
static void dap_start_note_breakpoints(e_dap_session *s, struct json_object *m)
{
 const dap_start_file *sf;
 struct json_object *body, *list = NULL;

 if (s->step == DAP_STEP_ENTRY)
 {
  int first_panic = s->entry_func ? 1 : 0, i, n;

  body = obj_obj(m, "body");
  if (!body || !json_object_object_get_ex(body, "breakpoints", &list) ||
      json_object_array_length(list) == 0)
   return;
  if (s->entry_func)
   s->entry_bp_id = obj_int(json_object_array_get_idx(list, 0), "id", DAP_NO_BP_ID);
  n = (int)json_object_array_length(list);
  for (i = first_panic; i < n && s->n_panic_ids < DAP_PANIC_IDS_MAX; i++)
   s->panic_ids[s->n_panic_ids++] = obj_int(json_object_array_get_idx(list, i), "id",
                                            DAP_NO_BP_ID);
  return;
 }
 if (s->step != DAP_STEP_BREAKPOINTS)
  return;
 sf = &s->bp_start[s->bp_start_next];
 dap_breakpoints_answered(s, sf->file, sf->lines, sf->n, m);
}

/**
 * dap_start_feed - Take one message during the start.
 * @s: the session; @m: the message (not freed here).
 *
 * The awaited answer moves the start on, unless it is a refusal, which ends
 * the start; any other message goes to the dispatcher as at any other time
 * (gdb's late launch answer has no owner and is dropped there).
 */
static void dap_start_feed(e_dap_session *s, struct json_object *m)
{
 int ended_before = s->ended;

 if (dap_start_is_awaited(s, m) && dap_response_refused(m))
 {
  dap_start_refused(s, m);
  return;
 }
 if (dap_start_is_awaited(s, m))
 {
  dap_start_note_breakpoints(s, m);
  dap_start_advance(s);
  return;
 }
 dap_dispatch(s, m);
 if (!ended_before && s->ended && s->step == DAP_STEP_INITIALIZED)
  dap_start_advance(s);
}

/**
 * dap_start_status - Where the start stands.
 * @s: the session.
 * Return: E_DAP_START_READY at its goal, E_DAP_START_FAILED when the adapter
 * hung up or never dialled in, E_DAP_START_WAITING otherwise.
 */
static int dap_start_status(const e_dap_session *s)
{
 if (s->start_failed)
  return E_DAP_START_FAILED;
 if (s->step >= s->goal)
  return E_DAP_START_READY;
 return E_DAP_START_WAITING;
}

/**
 * dap_start_consume - Take the messages already read, up to the start's goal.
 * @s: the session.
 *
 * Messages past the goal stay queued: the first stop, for one, is read by
 * e_dap_run_to_first_stop.
 * Return: dap_start_status.
 */
static int dap_start_consume(e_dap_session *s)
{
 while (dap_start_status(s) == E_DAP_START_WAITING &&
        s->step != DAP_STEP_ACCEPT)
 {
  int err = 0;
  struct json_object *m = e_dap_reader_pop(&s->rd, &err);

  if (!m)
   break;
  dap_start_feed(s, m);
  json_object_put(m);
 }
 if (s->step == DAP_STEP_READY)
  dap_drain_queue(s);
 return dap_start_status(s);
}

/**
 * dap_start_fail - The adapter hung up, or never dialled in.
 * @s: the session.
 * Return: E_DAP_START_FAILED.
 */
static int dap_start_fail(e_dap_session *s)
{
 s->start_failed = 1;
 s->ended = 1;
 return E_DAP_START_FAILED;
}

/**
 * dap_start_hung_up - The adapter closed the transport during the start.
 * @s: the session.
 *
 * The transport is not read again, so a host that keeps watching it is
 * never handed the same end twice.
 * Return: E_DAP_START_FAILED.
 */
static int dap_start_hung_up(e_dap_session *s)
{
 s->eof = 1;
 return dap_start_fail(s);
}

/**
 * dap_start_accept - The reverse-TCP adapter dialled in: take the connection
 * and send it the initialize request.
 * @s: the session, waiting on its listening socket.
 * Return: dap_start_status.
 */
static int dap_start_accept(e_dap_session *s)
{
 s->sock = accept(s->listen_fd, NULL, NULL);
 close(s->listen_fd);
 s->listen_fd = DAP_NO_FD;
 if (s->sock < 0)
  return dap_start_fail(s);
 dap_socket_nonblocking(s->sock);
 dap_socket_send_at_once(s->sock);
 dap_send_initialize(s);
 return dap_start_status(s);
}

int e_dap_start_state(e_dap_session *s)
{
 if (!s)
  return E_DAP_START_FAILED;
 return dap_start_consume(s);
}

int e_dap_start_give_up(e_dap_session *s)
{
 if (!s)
  return E_DAP_START_FAILED;
 return dap_start_fail(s);
}

int e_dap_start_dialling(const e_dap_session *s)
{
 return s && s->step == DAP_STEP_ACCEPT;
}

void e_dap_start_hold_after_initialize(e_dap_session *s)
{
 if (s)
  s->goal = DAP_STEP_OPENED;
}

int e_dap_start_go_on(e_dap_session *s)
{
 if (!s)
  return E_DAP_START_FAILED;
 s->goal = DAP_STEP_READY;
 if (s->step == DAP_STEP_OPENED)
  dap_send_launch(s);
 return dap_start_consume(s);
}

/**
 * e_dap_start_pump - Go on with the start: the start's descriptor is readable.
 * @s: the session.
 *
 * Reads once, so it never blocks when called on readiness; the host calls it
 * from its event loop each time e_dap_start_fd(s) wakes it.
 * Return: E_DAP_START_WAITING, E_DAP_START_READY or E_DAP_START_FAILED.
 */
int e_dap_start_pump(e_dap_session *s)
{
 char buf[DAP_READ_CHUNK];
 ssize_t n;

 if (!s)
  return E_DAP_START_FAILED;
 if (dap_start_status(s) != E_DAP_START_WAITING)
  return dap_start_status(s);
 if (s->step == DAP_STEP_ACCEPT)
  return dap_start_accept(s);
 n = read(dap_rfd(s), buf, sizeof(buf));
 if (n < 0 && (errno == EINTR || errno == EAGAIN))
  return dap_start_consume(s);
 if (n <= 0)
  return dap_start_hung_up(s);
 e_dap_reader_push(&s->rd, buf, (size_t)n);
 return dap_start_consume(s);
}

/**
 * e_dap_start_fd - The descriptor the start waits on.
 * @s: the session.
 *
 * The listening socket until a reverse-TCP adapter has dialled in, then the
 * DAP transport; the host watches it and calls e_dap_start_pump.
 */
int e_dap_start_fd(const e_dap_session *s)
{
 if (!s)
  return DAP_NO_FD;
 if (s->step == DAP_STEP_ACCEPT)
  return s->listen_fd;
 return s->sock >= 0 ? s->sock : s->out_fd;
}

/**
 * e_dap_output_fd - The pty the debuggee writes to (reverse TCP), or -1.
 * @s: the session.
 */
int e_dap_output_fd(const e_dap_session *s)
{
 return s ? s->pty_master : DAP_NO_FD;
}

/**
 * e_dap_start_answered - Has the adapter answered initialize?
 * @s: the session.
 *
 * An adapter that has answered is alive: what it does next (dlv building
 * the package) may take as long as it needs, so a host stops counting a
 * deadline from here and leaves the end to the user.
 */
int e_dap_start_answered(const e_dap_session *s)
{
 return s && s->step >= DAP_STEP_OPENED;
}

/**
 * e_dap_start_waits_for - What the start waits for, in a word for the user.
 * @s: the session.
 *
 * "starting" until the adapter has answered, then "building" while dlv
 * builds the package, "launching" while the program is launched, and
 * "configuring" while the breakpoints are set.
 */
const char *e_dap_start_waits_for(const e_dap_session *s)
{
 if (!e_dap_start_answered(s))
  return "starting";
 if (s->step == DAP_STEP_LAUNCH && s->launch_mode_debug)
  return "building";
 if (s->step <= DAP_STEP_INITIALIZED)
  return "launching";
 return "configuring";
}

/**
 * e_dap_start_error - Why the adapter refused the start, in its own words,
 * or NULL when it did not refuse.
 * @s: the session.
 */
const char *e_dap_start_error(const e_dap_session *s)
{
 return s ? s->start_error : NULL;
}

/**
 * e_dap_start_refusal - The adapter's own reason for refusing the start,
 * without the sentence that sends the user to its console, or NULL.
 * @s: the session.
 */
const char *e_dap_start_refusal(const e_dap_session *s)
{
 return s ? s->start_refusal : NULL;
}

/**
 * e_dap_launch_refusal - Why the adapter refused to run the program after it
 * had accepted the start, or NULL when it did not.
 * @s: the session.
 */
const char *e_dap_launch_refusal(const e_dap_session *s)
{
 return s ? s->launch_refusal : NULL;
}

/**
 * e_dap_start_was_build - Did the adapter refuse because the build failed?
 * @s: the session.
 * Return: 1 when it did.
 */
int e_dap_start_was_build(const e_dap_session *s)
{
 return s && s->start_is_build;
}

/**
 * e_dap_adapter_pid - The adapter's process, when it is this process's own
 * child; 0 for an adapter hosted by a build server.
 * @s: the session.
 */
pid_t e_dap_adapter_pid(const e_dap_session *s)
{
 if (!s || !s->spawned)
  return 0;
 return (pid_t)s->adapter.pid;
}

/**
 * e_dap_signal - Send @sig to the adapter and the group it leads.
 * @s: the session; @sig: the signal.
 *
 * Nothing is sent once the adapter has been reaped, so a PID the system gave
 * to another process is never signalled.
 */
void e_dap_signal(e_dap_session *s, int sig)
{
 if (s && s->spawned)
  wpe_child_signal(&s->adapter, sig);
}

/**
 * e_dap_end_adapter - End the adapter without waiting for it.
 * @s: the session; @polite_sig: SIGTERM, or WPE_CHILD_NO_SIGNAL when it was
 * already asked to go (`disconnect` went out).
 *
 * The owner of the editor's children gives it WPE_CHILD_END_GRACE_MS, then
 * SIGKILL, on the loop; the host learns of the end from the function given
 * to e_dap_on_adapter_end.
 */
void e_dap_end_adapter(e_dap_session *s, int polite_sig)
{
 if (s && s->spawned)
  wpe_child_end(&s->adapter, polite_sig);
}

/**
 * e_dap_on_adapter_end - Who is told when the adapter has ended.
 * @s: the session; @fn: called once, from the loop, or NULL; @data: for it.
 *
 * Unlike the host's callbacks, it is not cleared by e_dap_host_forget: Quit
 * learns of the end of an adapter it is ending this way.
 */
void e_dap_on_adapter_end(e_dap_session *s, e_dap_adapter_end_fn fn, void *data)
{
 if (!s)
  return;
 s->end_fn = fn;
 s->end_data = data;
}

/**
 * e_dap_adapter_gone - Has the adapter exited?  Never waits.
 * @s: the session.
 *
 * Read from what the editor's SIGCHLD handler kept, so it is right the
 * moment the adapter is reaped, before its end is reported.  An adapter that
 * is not this process's child is never "gone" here.
 * Return: 1 once the adapter is gone.
 */
int e_dap_adapter_gone(e_dap_session *s)
{
 int st = 0;

 if (!s || !s->spawned)
  return 0;
 return(e_dap_adapter_end_status(s, &st) || s->adapter.pid <= 0 ||
        wpe_child_ended(&s->adapter, &st) != WPE_CHILD_RUNS);
}

/* The session whose adapter's end e_dap_learn_adapter_exit waits for: the
   loop's predicate has no argument. */
static e_dap_session *dap_exit_waited;

/** dap_exit_is_known - The predicate of e_dap_learn_adapter_exit. */
static int dap_exit_is_known(void)
{
 return e_dap_adapter_gone(dap_exit_waited);
}

void e_dap_learn_adapter_exit(e_dap_session *s)
{
 if (!s || e_dap_adapter_pid(s) <= 0 || e_dap_adapter_gone(s))
  return;
 dap_exit_waited = s;
 wpe_child_reap_install();
 wpe_fd_wait_for(dap_exit_is_known, E_DAP_EXIT_REPORT_MS, "the adapter's end");
 dap_exit_waited = NULL;
 if (!e_dap_adapter_gone(s))
  e_dap_end_adapter(s, SIGTERM);       /* it closed its output and lives on */
}

/**
 * e_dap_adapter_end_status - How the adapter ended, when that is known.
 * @s: the session; @status: receives its wait status.
 *
 * Known once its end was reported, and already when the SIGCHLD handler has
 * reaped it but the report is still to come: a Quit that comes in between
 * still tells the user that the adapter died, and how.
 * Return: 1 with *status set, else 0.
 */
int e_dap_adapter_end_status(const e_dap_session *s, int *status)
{
 if (!s || !s->spawned)
  return 0;
 if (s->adapter_end == WPE_CHILD_ENDED)
 {
  *status = s->adapter_status;
  return 1;
 }
 if (s->adapter_end != WPE_CHILD_RUNS || s->adapter.pid <= 0)
  return 0;
 return wpe_child_ended(&s->adapter, status) == WPE_CHILD_ENDED;
}

/* Allocate a session and set the transport-neutral defaults. */
static e_dap_session *dap_session_new(const char *program, const char *entry_func,
                                      const e_dap_host *host)
{
 e_dap_session *s = calloc(1, sizeof(*s));
 if (!s)
  return NULL;
 e_dap_reader_init(&s->rd);
 if (host)
  s->host = *host;
 s->program = program ? strdup(program) : NULL;
 s->entry_func = entry_func ? strdup(entry_func) : NULL;
 s->thread_id = 1;
 s->sock = -1;
 s->in_fd = -1;
 s->out_fd = -1;
 s->pty_master = -1;
 s->listen_fd = DAP_NO_FD;
 s->step = DAP_STEP_ACCEPT;
 s->goal = DAP_STEP_READY;
 s->await_seq = DAP_NO_SEQ;
 s->run = DAP_RUN_STARTING;
 if (wpe_sessend_init(&s->end, &dap_end_ops, s) != 0)
 {
  free(s->program);
  free(s->entry_func);
  free(s);
  return NULL;
 }
 return s;
}

/* ---- public API -------------------------------------------------------- */

/**
 * e_dap_start - Spawn a reverse-TCP adapter (dlv) and begin its start,
 * without waiting for it.
 *
 * The host adds its breakpoints, watches e_dap_start_fd and calls
 * e_dap_start_pump until it answers E_DAP_START_READY, then
 * e_dap_run_to_first_stop.  Returns the session, or NULL when the adapter
 * could not be spawned.
 */
e_dap_session *e_dap_start(char *const argv[], const char *program,
                           const char *entry_func, const char *cwd,
                           const e_dap_host *host)
{
 e_dap_session *s;
 int port;

 s = dap_session_new(program, entry_func, host);
 if (!s)
  return NULL;
 s->launch_mode_debug = 1;        /* dlv launch arg "mode":"debug" (builds pkg) */
 s->adapter_id = "dap";

 s->listen_fd = dap_listen_ephemeral(&port);
 if (s->listen_fd < 0)
 {
  e_dap_free(s);
  return NULL;
 }
 /* The adapter's controlling pty is the owner's to make: we keep its master
    to read the debuggee's output from (forwarded to the host's Messages
    window). */
 if (dap_spawn(s, argv, port, cwd) != 0)
 {
  e_dap_free(s);
  return NULL;
 }
 s->spawned = 1;
 return s;
}

/**
 * e_dap_start_stdio - Spawn a stdio adapter (gdb or lldb-dap speaking DAP)
 * and send it the initialize request, without waiting for the answer.
 *
 * `program` is a PREBUILT binary (the adapter launches it; it does not
 * build), `entry_func` may be NULL.  The host goes on as for e_dap_start.
 */
e_dap_session *e_dap_start_stdio(char *const argv[], const char *program,
                                 const char *entry_func, const char *cwd,
                                 const e_dap_host *host)
{
 e_dap_session *s = dap_session_new(program, entry_func, host);
 if (!s)
  return NULL;
 s->launch_mode_debug = 0;        /* program is a prebuilt binary, not a package */
 s->adapter_id = "gdb";
 if (dap_spawn_stdio(s, argv, cwd) != 0)
 {
  e_dap_free(s);
  return NULL;
 }
 s->spawned = 1;
 dap_send_initialize(s);
 return s;
}

/**
 * e_dap_start_tcp - Connect to a running DAP server (the Scala adapter that
 * Bloop hosts) and send it the initialize request, without waiting for the
 * answer.
 *
 * The connection is to a local endpoint the build server has just opened,
 * so connect() returns at once.  No spawn and no pty: the build server owns
 * the debuggee, and its output arrives as DAP "output" events.  The host
 * goes on as for e_dap_start.
 */
e_dap_session *e_dap_start_tcp(const char *host, int port, const char *program,
                               const char *entry_func, const e_dap_host *host_cb)
{
 e_dap_session *s = dap_session_new(program, entry_func, host_cb);
 struct sockaddr_in a;
 int fd;

 if (!s)
  return NULL;
 s->launch_mode_debug = 0;        /* build server already bound the main class */
 s->minimal_launch = 1;           /* launch carries no program/mode            */
 s->wait_init = 1;                /* strict order: wait `initialized` event     */
 s->adapter_id = "scala";

 fd = socket(AF_INET, SOCK_STREAM, 0);
 if (fd < 0)
 {  e_dap_free(s);  return NULL;  }
 memset(&a, 0, sizeof(a));
 a.sin_family = AF_INET;
 a.sin_port = htons((unsigned short)port);
 if (inet_pton(AF_INET, host, &a.sin_addr) != 1)
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
 if (connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0)
 {  close(fd);  e_dap_free(s);  return NULL;  }
 s->sock = fd;
 dap_socket_nonblocking(fd);
 dap_socket_send_at_once(fd);
 dap_send_initialize(s);
 return s;
}

/**
 * dap_start_file_for - The start's breakpoint list of @path, made when the
 * file has none yet.
 * @s: the session; @path: the file's absolute path.
 * Return: the list, or NULL when memory is short.
 */
static dap_start_file *dap_start_file_for(e_dap_session *s, const char *path)
{
 dap_start_file *sf;
 int i;

 for (i = 0; i < s->bp_start_n; i++)
  if (!strcmp(s->bp_start[i].file, path))
   return &s->bp_start[i];
 if (!dap_grow((void **)&s->bp_start, &s->bp_start_cap, s->bp_start_n + 1,
               sizeof(*s->bp_start)))
  return NULL;
 sf = &s->bp_start[s->bp_start_n];
 memset(sf, 0, sizeof(*sf));
 sf->file = strdup(path);
 if (!sf->file)
  return NULL;
 s->bp_start_n++;
 return sf;
}

/**
 * dap_start_files_free - Free the file names of the start's breakpoints.
 * @s: the session.
 */
static void dap_start_files_free(e_dap_session *s)
{
 while (s->bp_start_n > 0)
 {
  free(s->bp_start[--s->bp_start_n].lines);
  free(s->bp_start[s->bp_start_n].file);
 }
 free(s->bp_start);
 s->bp_start = NULL;
 s->bp_start_cap = 0;
}

/* The path is made absolute (see dap_absolute_path) so the adapter finds
   the source; each file gets its own list, sent as its own request. */
int e_dap_add_breakpoint(e_dap_session *s, const char *file, int line)
{
 char abspath[WPE_PATH_SIZE];
 dap_start_file *sf;

 if (!s)
  return -1;
 dap_absolute_path(file, abspath);
 sf = dap_start_file_for(s, abspath);
 if (!sf)
  return -1;
 if (!dap_grow((void **)&sf->lines, &sf->cap, sf->n + 1, sizeof(int)))
  return -1;
 sf->lines[sf->n++] = line;
 return 0;
}

/**
 * dap_breakpoints_args - The arguments of a setBreakpoints request.
 * @path: the file's absolute path; @lines, @n: every breakpoint line of it.
 */
static struct json_object *dap_breakpoints_args(const char *path,
                                                const int *lines, int n)
{
 struct json_object *args = json_object_new_object();
 struct json_object *src = json_object_new_object();
 struct json_object *bps = json_object_new_array();
 int i;

 json_object_object_add(src, "path", json_object_new_string(path));
 json_object_object_add(args, "source", src);
 for (i = 0; i < n; i++)
 {
  struct json_object *b = json_object_new_object();
  json_object_object_add(b, "line", json_object_new_int(lines[i]));
  json_object_array_add(bps, b);
 }
 json_object_object_add(args, "breakpoints", bps);
 return args;
}

/**
 * dap_absolute_path - The path the adapter knows @file by.
 * @file: as the host names it; @out: receives it (WPE_PATH_SIZE bytes).
 *
 * On macOS the build server compiles from the realpath()'d directory, so a
 * path through a symlink would be dropped as an unknown source.
 */
static void dap_absolute_path(const char *file, char *out)
{
 if (!realpath(file, out))
  snprintf(out, WPE_PATH_SIZE, "%s", file);
}

/**
 * dap_pending_keep_lines - Keep the file and lines a setBreakpoints asked
 * for, to name them when its answer comes.
 * @p: the request's slot; @path, @lines, @n: what was asked for.
 *
 * Without memory for them the answer is still taken, but not told.
 */
static void dap_pending_keep_lines(dap_pending *p, const char *path,
                                   const int *lines, int n)
{
 p->file = strdup(path);
 p->lines = malloc(sizeof(int) * (size_t)(n + 1));
 if (!p->file || !p->lines)
 {
  free(p->file);
  free(p->lines);
  p->file = NULL;
  p->lines = NULL;
  return;
 }
 if (n > 0)
  memcpy(p->lines, lines, sizeof(int) * (size_t)n);
 p->n = n;
}

/**
 * e_dap_set_file_breakpoints_async - Replace one file's breakpoints without
 * waiting for the adapter.
 * @s: the session; @file: the source file; @lines, @n: all its breakpoints.
 *
 * A breakpoint the user toggles reaches the adapter at once, running or
 * stopped (gdb-dap, lldb-dap and dlv all take it while running), and the
 * answer, verified or pending, comes later through on_breakpoints.  DAP has
 * no run-to-cursor request, so Go to cursor adds the cursor's line to the
 * file's breakpoints this way, continues, and sends the list again without
 * it at the next stop; setBreakpoints replaces every breakpoint of the
 * file, which is why the whole list is sent each time.  The adapter takes
 * requests in order, so a resume sent after it runs with the new list.
 * Return: 0 when sent, -1 otherwise.
 */
int e_dap_set_file_breakpoints_async(e_dap_session *s, const char *file,
                                     const int *lines, int n)
{
 char abspath[WPE_PATH_SIZE];
 int seq;

 if (!s || s->ended || s->eof || s->step < DAP_STEP_READY)
  return -1;
 if (s->run == DAP_RUN_DISCONNECTING || n < 0)
  return -1;
 dap_absolute_path(file, abspath);
 seq = dap_send_owned(s, "setBreakpoints",
                      dap_breakpoints_args(abspath, lines, n),
                      DAP_REQ_BREAKPOINTS);
 if (seq == DAP_NO_SEQ)
  return -1;
 dap_pending_keep_lines(dap_pending_find(s, seq), abspath, lines, n);
 dap_marks_sent(s, abspath, lines, n);
 return 0;
}

void e_dap_forward_output(e_dap_session *s)
{
 if (s)
  s->forward_output = 1;
}

/** dap_run_going - The program was told to go on: it runs, and the words of its last stop are gone. */
static void dap_run_going(e_dap_session *s)
{
 s->run = DAP_RUN_GOING;
 s->stop_reported = 0;
 memcpy(s->went_on_from, s->stop_desc, sizeof s->went_on_from);
 s->stop_desc[0] = s->stop_text[0] = '\0';
 s->step_ended = 0;
 s->held_for_hit = 0;
}

int e_dap_held_for_hit(const e_dap_session *s)
{
 return s ? s->held_for_hit : 0;
}

const char *e_dap_went_on_from(const e_dap_session *s)
{
 return s ? s->went_on_from : "";
}

/**
 * dap_shows_kept_hit - Run, a step or Finish finds another thread already at
 * a breakpoint: that stop is shown first, and the program has not gone on.
 * @s: the stopped session.
 *
 * All of them let the other threads run (a step does over a call), and lldb
 * never tells a hit again that its thread has gone on from.  A hit shown once
 * holds no command.
 * Return: 1 when there was one.
 */
static int dap_shows_kept_hit(e_dap_session *s)
{
 const dap_hit *kept = dap_hit_kept(s);

 if (!kept)
  return 0;
 dap_run_going(s);
 s->held_for_hit = 1;
 dap_locate_hit(s, kept);
 return 1;
}

/**
 * e_dap_resume - Let the stopped program go on: continue or one step.
 * @s: the session; @verb: "continue", "next", "stepIn" or "stepOut".
 *
 * Returns at once; the stop or the end comes through e_dap_run_pump, so
 * the editor takes keys while the program runs.  A breakpoint hit of this
 * stop that the user has not seen is shown first (e_dap_held_for_hit).
 * Return: 0 when sent, -1 when the program is not stopped or has ended.
 */
int e_dap_resume(e_dap_session *s, const char *verb)
{
 if (!s || s->ended || s->eof || s->run != DAP_RUN_STOPPED)
  return -1;
 if (dap_shows_kept_hit(s))
  return 0;
 if (dap_send_resume(s, verb) == DAP_NO_SEQ)
  return -1;
 dap_run_going(s);
 return 0;
}

/**
 * e_dap_run_out_to - Run the stopped thread out to a caller's instruction.
 * @s: the session; @frame: that caller's frameId; @here: the innermost frame's.
 *
 * The program runs once lldb has told where the caller stands and the
 * breakpoint there is set (dap_out_stack_answered and what follows it); for
 * the host it runs from now on.
 * Return: 0 when sent, -1 when the program is not stopped or has ended.
 */
int e_dap_run_out_to(e_dap_session *s, int frame, int here)
{
 if (!s || s->ended || s->eof || s->run != DAP_RUN_STOPPED)
  return -1;
 if (dap_shows_kept_hit(s))
  return 0;
 if (!dap_out_ask(s, frame, DAP_OUT_STACK, DAP_REQ_OUT_STACK))
  return -1;
 s->out_frame = frame;
 s->out_here = here;
 s->out_thread = s->thread_id;
 dap_run_going(s);
 return 0;
}

/**
 * e_dap_run_out_at - Run the stopped goroutine out to an instruction of a
 * caller of its own, whose address is known.
 * @s: the session, dlv's; @at: the address.
 *
 * Another goroutine that gets there does not stop.  A deeper call of the same
 * function does: the host sees by the depth that it is to go on.
 * Return: 0 when sent, -1 when the program is not stopped or has ended.
 */
int e_dap_run_out_at(e_dap_session *s, const char *at)
{
 char when[DAP_OUT_ASK_MAX] = "";

 if (!s || s->ended || s->eof || s->run != DAP_RUN_STOPPED)
  return -1;
 if (dap_shows_kept_hit(s))
  return 0;
 if (s->thread_id > 0 && WPE_FMT_WHOLE(when, DAP_OUT_GOROUTINE_FMT, s->thread_id) != WPE_FMT_OK)
  return -1;
 if (WPE_FMT_WHOLE(s->out_at, "%s", at) != WPE_FMT_OK ||
     dap_send_owned(s, "setInstructionBreakpoints", dap_out_break(at, when), DAP_REQ_OUT_SET) == DAP_NO_SEQ)
 {
  s->out_at[0] = '\0';
  return -1;
 }
 s->out_sp[0] = '\0';
 s->out_thread = s->thread_id;
 dap_run_going(s);
 return 0;
}

/**
 * dap_run_pump_start - The pump was called before the start was done: go
 * on with the start, and with the run once the start is ready.
 * @s: the session.
 */
static int dap_run_pump_start(e_dap_session *s)
{
 int st;

 /* The start pump reads (or accepts) blindly, on readiness; the run pump
    may be called at any time, so it looks first. */
 if (!dap_fd_readable_now(e_dap_start_fd(s)))
  return E_DAP_RUN_GOING;
 st = e_dap_start_pump(s);

 if (st == E_DAP_START_FAILED)
  return E_DAP_RUN_ENDED;
 if (st == E_DAP_START_READY)
  return dap_run_consume(s);
 return E_DAP_RUN_GOING;
}

/**
 * e_dap_run_pump - Follow the running program: read what the adapter sent.
 * @s: the session; called when its descriptor (e_dap_fd) is readable, and
 * once right after the start is ready.
 *
 * Reads once, and only when there is something to read, so it never
 * blocks; it takes every message read, so nothing waits for the adapter to
 * write again: output
 * goes to Messages, breakpoint answers to on_breakpoints, a stop is located
 * and told to on_stopped.  At the end of the transport (the adapter died,
 * even in the middle of a message) the run ends; the transport is not read
 * again.  Called before the start is done, it goes on with the start.
 * Return: E_DAP_RUN_GOING, E_DAP_RUN_STOPPED or E_DAP_RUN_ENDED.
 */
/**
 * dap_start_goes_on - Is the start still to be taken on by the pump?
 * @s: the session.
 *
 * Not once Quit has sent `disconnect`: an adapter that is going is asked
 * nothing more, and the answers the start waited for are only read, so the
 * answer to `disconnect` ends Quit's wait even before the start was done.
 */
static int dap_start_goes_on(const e_dap_session *s)
{
 if (s->run == DAP_RUN_DISCONNECTING)
  return 0;
 return dap_start_status(s) == E_DAP_START_WAITING;
}

int e_dap_run_pump(e_dap_session *s)
{
 if (!s)
  return E_DAP_RUN_ENDED;
 if (dap_start_goes_on(s))
  return dap_run_pump_start(s);
 if (dap_start_status(s) == E_DAP_START_FAILED)
  return E_DAP_RUN_ENDED;
 if (dap_transport_readable_now(s))
  dap_read_once(s);
 return dap_run_consume(s);
}

/**
 * e_dap_fd - The descriptor the run is read from.
 * @s: the session.
 *
 * The DAP transport once connected; -1 before a reverse-TCP adapter has
 * dialled in and after the transport ended.
 */
int e_dap_fd(const e_dap_session *s)
{
 if (!s || s->eof || s->step == DAP_STEP_ACCEPT)
  return DAP_NO_FD;
 if (s->sock >= 0)
  return s->sock;
 return s->out_fd;
}

/**
 * e_dap_running - Is the program running (resumed, no stop told yet)?
 * @s: the session.
 *
 * The editor refuses what needs a stopped program (a step, the stack)
 * while this is true.
 */
int e_dap_running(const e_dap_session *s)
{
 if (!s || s->ended)
  return 0;
 return s->run == DAP_RUN_GOING || s->run == DAP_RUN_LOCATING;
}

/**
 * dap_pause_keeps_stop - Pause while a stop is looked at that the program
 * would go on from (an old step's end, another thread at the end of a way
 * out): that stop is the Pause's.
 * @s: the session.
 * Return: 1 when it is.
 */
static int dap_pause_keeps_stop(e_dap_session *s)
{
 if (s->run != DAP_RUN_LOCATING || !(s->out_looks || dap_is_old_step(s)))
  return 0;
 s->out_looks = 0;
 s->step_ended = 0;
 (void)WPE_FMT_SHOWN(s->stop_reason, "%s", DAP_REASON_PAUSE);
 return 1;
}

/**
 * dap_pause_send - Send the request of a Pause to a program that runs.
 * @s: the session; @kind: DAP_PAUSE_HIS or DAP_PAUSE_AGAIN.
 * Return: 0, or -1 when it could not be sent.
 */
static int dap_pause_send(e_dap_session *s, int kind)
{
 struct json_object *args;

 dap_out_pause(s);
 args = json_object_new_object();
 json_object_object_add(args, "threadId", json_object_new_int(s->thread_id));
 if (dap_send_owned(s, "pause", args, DAP_REQ_PAUSE) == DAP_NO_SEQ)
  return -1;
 s->pauses_out++;
 s->pauses_sent++;
 s->pause_pending = kind;
 s->pause_wanted = kind;
 return 0;
}

/**
 * e_dap_pause - Ask the adapter to stop the running program.
 * @s: the session.
 *
 * The user pressed Pause: the stop that follows is told as "pause" whatever
 * reason the adapter gives, so the editor never takes it for a breakpoint
 * or an error.  A refused pause is forgotten.  At a stop the program would go
 * on from by itself nothing is sent: the program stays there.
 * Return: 0 when the Pause's stop comes, -1 when the program is not running.
 */
int e_dap_pause(e_dap_session *s)
{
 if (s && !s->ended && !s->eof && dap_pause_keeps_stop(s))
  return 0;
 if (!s || s->ended || s->eof || s->run != DAP_RUN_GOING)
  return -1;
 return dap_pause_send(s, DAP_PAUSE_HIS);
}

/**
 * e_dap_pause_pending - Is the user still waiting for the stop of a Pause?
 * @s: the session.
 *
 * Lets the editor ask again, or tell him that the adapter is silent, rather
 * than leave him at "Pausing".
 * Return: 0 when nothing is waited for; else, for a session whose program
 * runs on, E_DAP_PAUSE_UNANSWERED while the adapter has not answered the
 * request, E_DAP_PAUSE_LOST when it has and no stop came.
 */
int e_dap_pause_pending(const e_dap_session *s)
{
 if (!s || s->ended || s->eof || s->run != DAP_RUN_GOING || !s->pause_wanted)
  return 0;
 return s->pauses_out > 0 ? E_DAP_PAUSE_UNANSWERED : E_DAP_PAUSE_LOST;
}

/**
 * e_dap_pause_lost_again - Ask anew for a Pause the adapter has answered and
 * that stopped nothing.
 * @s: the session.
 *
 * gdb answers a pause that arrives just before the step it follows has
 * begun, and the step then runs on; others refuse one at such a moment.  A
 * request that is not answered yet is not repeated: a busy adapter would
 * find a row of them once it reads again.
 * Return: 0 when sent, -1 when there is none to repeat.
 */
int e_dap_pause_lost_again(e_dap_session *s)
{
 if (e_dap_pause_pending(s) != E_DAP_PAUSE_LOST)
  return -1;
 return dap_pause_send(s, s->pause_wanted);
}

/**
 * e_dap_pause_again - Ask once more for the stop of the user's Pause, after
 * the program was let go on from a place that shows nothing of theirs.
 * @s: the session.
 *
 * A stop of another cause that comes first (a breakpoint, a panic) is told
 * with the adapter's own reason: it is not the one the Pause made.
 * Return: 0 when sent, -1 when the program is not running.
 */
int e_dap_pause_again(e_dap_session *s)
{
 if (e_dap_pause(s) != 0)
  return -1;
 if (s->pause_pending)
  s->pause_pending = s->pause_wanted = DAP_PAUSE_AGAIN;
 return 0;
}

int e_dap_ended(const e_dap_session *s)
{
 return s ? s->ended : 1;
}

/**
 * e_dap_program_said_ended - Did the adapter say the program ended?
 * @s: the session.
 *
 * A `terminated` or `exited` event, as opposed to a transport that just
 * ended: the editor tells the user that an adapter that went away on its
 * own ended unexpectedly, and how.
 * Return: 1 or 0.
 */
int e_dap_program_said_ended(const e_dap_session *s)
{
 return s ? s->program_ended : 0;
}

/**
 * dap_disconnect_args - The arguments of Quit's `disconnect`: end the
 * program too, so none is left behind.
 */
static struct json_object *dap_disconnect_args(void)
{
 struct json_object *args = json_object_new_object();

 json_object_object_add(args, "terminateDebuggee",
                        json_object_new_boolean(1));
 return args;
}

/**
 * e_dap_disconnect - Quit: ask the adapter to end the program and exit.
 * @s: the session.
 *
 * Returns at once.  The pump answers E_DAP_RUN_ENDED once the adapter has
 * answered (or its transport ended); the host counts its deadline and shows
 * its status line meanwhile, and e_dap_close then waits, bounded, for the
 * adapter's exit.  An adapter that never answered initialize is not
 * spoken to: it would never read the request, and is ended by signal.
 * Return: 0 when sent (or already sent), -1 when there is no adapter to
 * speak to.
 */
int e_dap_disconnect(e_dap_session *s)
{
 if (!s)
  return -1;
 if (s->run == DAP_RUN_DISCONNECTING)
  return 0;
 if (s->eof || s->step < DAP_STEP_OPENED || dap_wfd(s) < 0 || s->input_lost)
  return -1;
 s->run = DAP_RUN_DISCONNECTING;
 dap_pause_over(s);
 if (dap_send_owned(s, "disconnect", dap_disconnect_args(),
                    DAP_REQ_DISCONNECT) != DAP_NO_SEQ)
  return 0;
 if (s->input_lost)
  return -1;
 /* No slot for its answer: sent all the same, and the adapter's exit (the
    end of its output) ends the wait instead. */
 if (dap_send(s, "disconnect", dap_disconnect_args()) == DAP_NO_SEQ)
  return -1;
 dap_close_write_side(s);
 return 0;
}

void e_dap_host_forget(e_dap_session *s)
{
 if (!s)
  return;
 memset(&s->host, 0, sizeof(s->host));
 s->rio = NULL;
}

int e_dap_disconnect_sent(const e_dap_session *s)
{
 return s && s->run == DAP_RUN_DISCONNECTING;
}

int e_dap_disconnect_answered(const e_dap_session *s)
{
 return s && s->disconnect_done;
}

void e_dap_hang_up(e_dap_session *s)
{
 if (s)
  dap_close_write_side(s);
}

/**
 * dap_close_fds - Close every descriptor the session holds; requests still
 * queued for the adapter go with its socket or its input.
 * @s: the session.
 */
static void dap_close_fds(e_dap_session *s)
{
 if (s->listen_fd >= 0)
  close(s->listen_fd);
 if (s->sock >= 0)
  wpe_fd_close(s->sock);
 if (s->in_fd >= 0)
  wpe_fd_close(s->in_fd);
 if (s->out_fd >= 0)
  close(s->out_fd);
 wpe_fd_close(s->pty_master);
 s->listen_fd = s->sock = s->in_fd = s->out_fd = s->pty_master = DAP_NO_FD;
}

/**
 * dap_free_now - Give the session's memory back: nothing of it is read after.
 * @s: the session, whose end is finished (e_dap_free, or the loop's close).
 */
static void dap_free_now(e_dap_session *s)
{
 wpe_sessend_release(&s->end);
 dap_close_fds(s);
 /* The owner keeps a pointer to the adapter's record, which goes with the
    session: no end is reported to it after this.  The host ends the
    adapter first (Quit's ladder); the SIGCHLD handler reaps it anyway. */
 if (s->spawned)
  wpe_child_release(&s->adapter);
 dap_pending_free_all(s);
 dap_bp_ids_free(s);
 dap_start_files_free(s);
 dap_stage_clear(s);
 e_dap_reader_free(&s->rd);
 free(s->start_error);
 free(s->start_words);
 free(s->start_refusal);
 free(s->launch_refusal);
 free(s->program);
 free(s->entry_func);
 free(s->program_tty);
 e_dap_set_arguments(s, NULL);
 free(s->panic_func);
 free(s->exit_query);
 dap_hits_drop(s->at_brk, &s->n_at_brk);
 dap_hits_drop(s->was_at_brk, &s->n_was_at_brk);
 free(s->at_brk);
 free(s->was_at_brk);
 free(s);
}

/** dap_end_closed - The loop finishes a close that was asked inside a call. */
static void dap_end_closed(void *session)
{
 dap_free_now(session);
}

void e_dap_free(e_dap_session *s)
{
 if (!s)
  return;
 /* The requests out are told the adapter is gone, as a close always did.  A
    close asked from a continuation told GONE, inside the owner's call, waits
    for the loop: the frame that runs still reads the session. */
 wpe_sessend_stop(&s->end);
 if (wpe_sessend_busy(&s->end))
  return;
 dap_free_now(s);
}
