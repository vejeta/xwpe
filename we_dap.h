/* we_dap.h -- DAP debug session engine (spawn adapter, drive a session).
 *
 * Layer above we_dap_proto.c (the wire format).  It spawns a debug adapter
 * (Delve `dlv dap`, lldb-dap, Metals, ...), connects, and runs a source-level
 * debug session.  Every message read goes through one dispatcher that hands
 * each response to the owner of its request, so the host follows the run
 * and the answers from its event loop (the run pump and e_dap_request
 * below), and an answer never reaches the wrong owner or none.  The engine
 * itself never waits; we_dap_sync.c, linked into the C tests only, gives a
 * caller without a loop the same engine as calls that wait.  The host
 * (xwpe, or a test) supplies callbacks
 * for the UI side-effects, so the engine itself stays free of editor globals
 * and can be integration-tested against a real adapter.
 *
 * Transport for Go/Delve is reverse-connect TCP: the engine binds a local
 * port, launches `dlv dap --client-addr=127.0.0.1:PORT`, and the adapter dials
 * back in.  See FEATURE-dap-client.md (xwpe-dev) for the validated sequence.
 */
#ifndef WE_DAP_H
#define WE_DAP_H

#include <sys/types.h>

#include "we_child.h"
#include "we_debreq.h"

struct json_object;

/* How long Quit waits for the adapter to answer `disconnect` before it is
   ended by signal (the adapters measured answer within milliseconds).  What
   comes after is the ladder of the editor's children's owner: the grace to
   exit by itself (WPE_CHILD_END_GRACE_MS; lldb-dap takes about a second),
   SIGKILL, and WPE_CHILD_END_KILL_MS for the kernel to end it. */
#define E_DAP_DISCONNECT_MS 2000
/* How long a stop waits for a question it can do without (gdb's "info
 * program", which names the signal): past it the stop is shown without. */
#define E_DAP_QUICK_ANSWER_MS 3000L
/* The owner's lines name an adapter this way. */
#define E_DAP_ADAPTER_WHAT  "the debug adapter"

/* Side-effects the session asks the host to perform.  The callbacks only
 * record what they are told: they are called from inside the engine's reads,
 * so none of them may call back into a waiting e_dap_ function or close the
 * session.  Unused callbacks are NULL (zero the struct before filling it).
 * on_stopped gets the top frame's source; @file is NULL and @line 0 when
 * that frame has none (dlv's runtime, Go's pre-main entry stop) or the
 * adapter refused the stackTrace: the stop is told all the same, so the
 * host never waits for one that already came. */
typedef struct {
 void (*on_stopped)(const char *file, int line, const char *reason, void *ud);
 void (*on_output)(const char *text, void *ud);
 void (*on_terminated)(void *ud);
 /* The adapter's word on breakpoints: @n entries of one source @file (its
  * absolute path), each the @line the host asked for, whether the adapter
  * @verified it, and the adapter's @message (NULL when it gave none; for an
  * unverified one, why, e.g. "pending").  Fired for the answer to every
  * setBreakpoints and for each `breakpoint` event (n = 1), so a breakpoint
  * gdb first reports pending turns verified when gdb later says so.  The
  * arrays live for the call only. */
 void (*on_breakpoints)(const char *file, const int *line, const int *verified,
                        const char *const *message, int n, void *ud);
 void *ud;
} e_dap_host;

typedef struct e_dap_session e_dap_session;

/* ---- calls that wait (we_dap_sync.c, for callers with no event loop) ----
 * e_dap_open*, e_dap_run, e_dap_run_to_first_stop, e_dap_step,
 * e_dap_evaluate, e_dap_stack_trace, e_dap_set_file_breakpoints,
 * e_dap_close and e_dap_set_end_watch wait until the adapter has answered.
 * The editor never calls them: it follows the same engine from its loop
 * (e_dap_start*, the run pump, e_dap_request).
 *
 * The start, a request and the run wait on the fd loop (we_fdloop.c), each
 * with a budget, so an adapter that never answers ends the call with the
 * reason in e_dap_sync_last_wait() instead of holding the caller for ever,
 * and the end of an adapter ends the wait at once (the owner's SIGCHLD
 * reaper, installed by the first call).  The budgets are the editor's where
 * the editor has one (the start's answer) and are multiplied by
 * XWPE_TEST_WAIT_SCALE, a float, for slow machines.  What is the product's,
 * not the wait's (the owner's end ladder), is never scaled; the wait for
 * the adapter's answer to Quit is the caller's wait and is.
 * The editor's XWPE_DEBUG_START_TIMEOUT is not read here. */
#define E_DAP_START_ANSWER_MS 30000L   /* the adapter's answer to initialize */
#define E_DAP_SYNC_START   0           /* initialize's answer                 */
#define E_DAP_SYNC_LAUNCH  1           /* launch to the start's end (dlv builds) */
#define E_DAP_SYNC_REQUEST 2           /* evaluate, stackTrace, setBreakpoints */
#define E_DAP_SYNC_RUN     3           /* a run to its next stop              */
#define E_DAP_SYNC_ACCEPT  4           /* dlv dialling in                     */
/* Replace the budget of one kind of wait for the calls that follow (0 puts
 * the default back).  A caller that sets one puts the default back when it
 * is done. */
void e_dap_sync_budget_set(int which, long ms);
/* Wait on the loop until the run stops or ends, at most @budget_ms (0: the
 * run budget).  E_DAP_RUN_STOPPED, E_DAP_RUN_ENDED, or E_DAP_RUN_GOING when
 * the budget or the end request came first; the session stays open. */
int  e_dap_wait_stop(e_dap_session *s, long budget_ms);
/* How the last wait ended and what it waited for, for a failure line:
 * "initialize: no answer within 30 s (adapter alive, pid 123)", or
 * "(adapter exited, status 1)".  "" before any wait. */
const char *e_dap_sync_last_wait(void);

/* Spawn the adapter (argv NULL-terminated, e.g. {"dlv","dap","--client-addr=...",0}
 * -- but the engine appends --client-addr itself, so pass just {"dlv","dap",0}),
 * reverse-TCP connect, run the `initialize` handshake.  `program` is the dir or
 * file to debug; `entry_func` (may be NULL) is a function the program stops at
 * on Run, like gdb's "break main" -- "main.main" for Go.  `cwd` is the adapter's
 * working directory (NULL = inherit).  Returns a session or NULL on failure. */
e_dap_session *e_dap_open(char *const argv[], const char *program,
                          const char *entry_func, const char *cwd,
                          const e_dap_host *host);

/* Same, but over the STDIO transport: the adapter (e.g. {"gdb","--interpreter=dap"}
 * or {"lldb-dap"}) speaks DAP on its own stdin/stdout.  `program` is a PREBUILT
 * binary the adapter launches (it does not build it), so the caller compiles
 * first.  The debuggee's output arrives as DAP "output" events (no pty). */
e_dap_session *e_dap_open_stdio(char *const argv[], const char *program,
                                const char *entry_func, const char *cwd,
                                const e_dap_host *host);

/* Connect to an ALREADY-RUNNING DAP server at host:port (a forward TCP client,
 * no adapter spawned, no pty).  Used for the JVM/Scala path: a build server
 * (Bloop, driven over BSP -- see we_bsp.c) starts the debug session and hands
 * back a "tcp://HOST:PORT" endpoint; we connect to it here.  The launch
 * handshake follows the strict DAP order (launch -> wait the `initialized`
 * event -> setBreakpoints -> configurationDone), and the launch carries no
 * program/mode (the build server already bound the main class).  The debuggee's
 * output arrives as DAP "output" events.  Returns a session or NULL. */
e_dap_session *e_dap_open_tcp(const char *host, int port, const char *program,
                              const char *entry_func, const e_dap_host *host_cb);

/* The same three transports, started without waiting for the adapter.  Each
 * spawns or connects and returns at once (NULL when that failed); the whole
 * handshake (initialize, launch, breakpoints, configurationDone) then runs as
 * the host feeds it: the host adds its breakpoints, watches e_dap_start_fd()
 * (and e_dap_output_fd(), the debuggee's pty, when >= 0) on its event loop,
 * calls e_dap_start_pump() whenever the first is readable and
 * e_dap_drain_output() for the second, and once the pump answers
 * E_DAP_START_READY calls e_dap_run_pump() once and then watches
 * e_dap_fd() (a caller with no event loop may still use
 * e_dap_run_to_first_stop()).  The start descriptor
 * changes once, when a reverse-TCP adapter dials in: re-read it after each
 * pump.  An adapter that never answers is ended with e_dap_end_adapter();
 * e_dap_adapter_gone() says once it has gone. */
#define E_DAP_START_WAITING 0
#define E_DAP_START_READY   1
#define E_DAP_START_FAILED  (-1)
/* Asked, when set, before an adapter process starts: @argv its command line
 * (dlv's --client-addr included), @cwd where it runs.  It returns the start
 * plan the user answered for (we_startplan.h), whose words the adapter is
 * started with, or NULL, and then nothing starts.  The editor sets it (gdb
 * and lldb-dap read a start-up file from the folder they run in); a test
 * may leave it unset, and the command then runs as given.  @program is the
 * program the session debugs, the one its launch request names, so the
 * plan holds the path the adapter is given (NULL when the session has none). */
struct WpeStartPlan;
typedef struct WpeStartPlan *(*e_dap_plan_fn)(char *const argv[], const char *cwd,
                                              const char *program);
void e_dap_set_planner(e_dap_plan_fn fn);
e_dap_session *e_dap_start(char *const argv[], const char *program,
                           const char *entry_func, const char *cwd,
                           const e_dap_host *host);
e_dap_session *e_dap_start_stdio(char *const argv[], const char *program,
                                 const char *entry_func, const char *cwd,
                                 const e_dap_host *host);
e_dap_session *e_dap_start_tcp(const char *host, int port, const char *program,
                               const char *entry_func, const e_dap_host *host_cb);
int  e_dap_start_fd(const e_dap_session *s);
int  e_dap_output_fd(const e_dap_session *s);
int  e_dap_start_pump(e_dap_session *s);
void e_dap_drain_output(e_dap_session *s);
void e_dap_drain_output_waiting(e_dap_session *s);   /* all of it, at a stop or the program's end */
int  e_dap_run_to_first_stop(e_dap_session *s);
/* Once the adapter has answered initialize it is alive, and a host stops
 * counting a start deadline.  e_dap_start_waits_for() names the step for the
 * waiting line ("starting", "building", "launching", "configuring").  A
 * refused request ends the start with E_DAP_START_FAILED, and
 * e_dap_start_error() gives the adapter's words (dlv's build error). */
int  e_dap_start_answered(const e_dap_session *s);
const char *e_dap_start_waits_for(const e_dap_session *s);
const char *e_dap_start_error(const e_dap_session *s);
const char *e_dap_start_refusal(const e_dap_session *s);
int e_dap_start_was_build(const e_dap_session *s);
const char *e_dap_launch_refusal(const e_dap_session *s);
/* For a caller that drives the start itself (we_dap_sync.c):
 * e_dap_start_state() takes what was already read and says where the start
 * stands (E_DAP_START_*); e_dap_start_dialling() is true while a
 * reverse-TCP adapter has not dialled in; e_dap_start_give_up() ends a
 * start whose adapter never answered (E_DAP_START_FAILED);
 * e_dap_start_hold_after_initialize() makes the start stop once initialize
 * is answered, so breakpoints can be added before the launch, and
 * e_dap_start_go_on() sends the launch then and returns the state. */
int  e_dap_start_state(e_dap_session *s);
int  e_dap_start_dialling(const e_dap_session *s);
int  e_dap_start_give_up(e_dap_session *s);
void e_dap_start_hold_after_initialize(e_dap_session *s);
int  e_dap_start_go_on(e_dap_session *s);
/* Forward the program's output to on_output from now on, also before any
 * stop.  The engine already does this at the event that says the debuggee
 * runs, so a caller needs it only for an adapter that sends no such event
 * and a program that ends before its first stop. */
void e_dap_forward_output(e_dap_session *s);
/* The adapter's PID when it is this process's child, else 0 (Scala: the
 * build server hosts it). */
pid_t e_dap_adapter_pid(const e_dap_session *s);
void e_dap_signal(e_dap_session *s, int sig);
int  e_dap_adapter_gone(e_dap_session *s);
/* An adapter's end has two facts that come in either order: its output
 * closed, and the report of its end (the owner's SIGCHLD event).  Called with
 * the output closed, this waits on the loop for the report, at most
 * E_DAP_EXIT_REPORT_MS, so the line that says how the adapter ended names its
 * status.  An adapter that closed its output and lives on is ended through
 * the child owner at the bound. */
#define E_DAP_EXIT_REPORT_MS 2000
void e_dap_learn_adapter_exit(e_dap_session *s);
/* The adapter is the editor's child through we_child.c: ended without
 * waiting (SIGTERM or WPE_CHILD_NO_SIGNAL, then the owner's ladder), its end
 * told once, from the loop, to @fn (kept across e_dap_host_forget), and how
 * it ended known as soon as it is reaped. */
typedef void (*e_dap_adapter_end_fn)(e_dap_session *s, void *data);
void e_dap_end_adapter(e_dap_session *s, int polite_sig);
void e_dap_on_adapter_end(e_dap_session *s, e_dap_adapter_end_fn fn, void *data);
int  e_dap_adapter_end_status(const e_dap_session *s, int *status);
/* Did the adapter say the program ended (`terminated` or `exited`), as
 * opposed to a transport that just ended? */
int  e_dap_program_said_ended(const e_dap_session *s);
/* The program's end is said but not told yet: the session waits, for at
 * most E_DAP_DISCONNECT_MS, until the adapter can send no more output.  A
 * host whose clock the engine does not have gives up with e_dap_end_give_up
 * (it tells the end, once). */
int  e_dap_end_pending(const e_dap_session *s);
void e_dap_end_give_up(e_dap_session *s);

/* Record a source breakpoint to install on Run (DAP sets breakpoints per file
 * just before the program starts). */
int e_dap_add_breakpoint(e_dap_session *s, const char *file, int line);

/* Replace one file's breakpoints while stopped (setBreakpoints, waited for):
 * Go to cursor's temporary breakpoint is added and removed this way. */
int e_dap_set_file_breakpoints(e_dap_session *s, const char *file,
                               const int *lines, int n);

/* launch + setBreakpoints + setFunctionBreakpoints(entry_func) +
 * configurationDone, then run to the first stop (fires host->on_stopped with
 * the source line, or on_terminated if the program ended). */
int e_dap_run(e_dap_session *s);

/* Resume execution: verb is "continue", "next", "stepIn" or "stepOut".  Pumps
 * to the next stop and fires host->on_stopped (or on_terminated).  The
 * synchronous form of e_dap_resume + e_dap_run_pump, for tests and callers
 * that have nothing else to do meanwhile. */
int e_dap_step(e_dap_session *s, const char *verb);

/* Evaluate `expr` in the current top frame (a watch).  Returns a malloc'd
 * value string (caller frees), or NULL if it cannot be evaluated. */
char *e_dap_evaluate(e_dap_session *s, const char *expr);

/* One frame of the stopped thread's call stack, as stackTrace reports it. */
#define E_DAP_FRAME_NAME_MAX 128
#define E_DAP_ADDRESS_MAX    32     /* "0x" and the digits of an address */
typedef struct {
 int  id;                           /* the adapter's frameId, for evaluate  */
 int  line;                         /* 1-based, 0 when the frame has none   */
 char name[E_DAP_FRAME_NAME_MAX];   /* the function                         */
 char path[WPE_PATH_SIZE];          /* its source file, "" when it has none */
 char pc[E_DAP_ADDRESS_MAX];        /* the instruction it goes on at, or "" */
} e_dap_frame;

/* Every frame of the stopped thread, innermost first, in one stackTrace
 * request; at most `max` are written.  Returns how many, or -1 when the
 * session has ended or the adapter did not answer.  The Stack window and
 * Finish function read it. */
int e_dap_stack_trace(e_dap_session *s, e_dap_frame *frames, int max);

/* Evaluate later watches in frame `frame_id` (an id e_dap_stack_trace gave)
 * instead of the top one, until the next stop selects the top again. */
void e_dap_select_frame(e_dap_session *s, int frame_id);

/* The exit code the debuggee's `exited` event carried: 1 with *code set
 * when the adapter reported one, else 0 (`terminated` carries none). */
int e_dap_exit_code(const e_dap_session *s, int *code);

/* 1 when the code may be a signal's number: lldb-dap reports a program a
   signal ended with the signal's number as its exit code and says nothing
   else, for the signals it does not stop at. */
int e_dap_exit_code_may_be_signal(const e_dap_session *s);

/* The description of the stop the program was last resumed from ("signal
   SIGTERM" under lldb-dap), "" when the adapter gave none: a program that
   ends on the signal it stopped for reports only the signal's number. */
const char *e_dap_went_on_from(const e_dap_session *s);

/* An adapter whose `exited` event says code 0 for a program a signal ended
 * (gdb's): when the code is 0, @expr is asked of the adapter before the end
 * is told, and its answer "$N = S" with S > 0 makes the code 128 + S, as in
 * the shell.  NULL for an adapter that says the code itself. */
void e_dap_set_exit_query(e_dap_session *s, const char *expr);
WpeProcidMark e_dap_program_mark(const e_dap_session *s);

/* True once the debuggee has terminated/exited. */
int e_dap_ended(const e_dap_session *s);

/* ---- the run, pumped by the host's event loop ---------------------------
 *
 * Once the start is ready the program runs, and the host can follow it
 * without waiting: it watches e_dap_fd() (and e_dap_output_fd() for dlv's
 * pty) and calls e_dap_run_pump() each time the first is readable.  The
 * pump reads once and answers:
 *   E_DAP_RUN_GOING    nothing that ends the run yet (output and
 *                      breakpoint answers were passed on meanwhile)
 *   E_DAP_RUN_STOPPED  the program stopped and on_stopped has fired with
 *                      its source line; the run is over until a resume
 *   E_DAP_RUN_ENDED    the program or the adapter ended (on_terminated
 *                      fired for the former), or a disconnect is done
 * At a stop the host resumes with e_dap_resume() and goes on pumping.  The
 * synchronous calls (e_dap_step, e_dap_evaluate, e_dap_stack_trace, ...)
 * use the same reader, so an answer or event that comes during one of them
 * reaches its owner instead of being dropped.
 *
 * Every engine call hands on all it has read before it returns, so nothing
 * waits in the engine for the adapter to write again.  The pump never
 * blocks: it reads only what is there, and may be called at any time.  The
 * start's answer cannot carry a stop, so once e_dap_start_pump() answers
 * E_DAP_START_READY the host calls e_dap_run_pump() once, at once: a stop
 * read together with the start's last answer is answered there.
 *
 * On E_DAP_RUN_ENDED the host stops watching e_dap_fd() and calls
 * e_dap_close(): after a failed start, or a Scala session whose disconnect
 * was answered, the descriptor can still be open and readable. */
#define E_DAP_RUN_GOING   0
#define E_DAP_RUN_STOPPED 1
#define E_DAP_RUN_ENDED   2
int  e_dap_run_pump(e_dap_session *s);
/* The DAP transport the run is read from, or -1 when there is none. */
int  e_dap_fd(const e_dap_session *s);
/* True while the program runs (resumed, its stop not yet reported). */
int  e_dap_running(const e_dap_session *s);
/* At a stop: send "continue", "next", "stepIn" or "stepOut" and return at
 * once.  Returns 0, or -1 when the program is not stopped or has ended. */
int  e_dap_resume(e_dap_session *s, const char *verb);
/* The stop just told is another thread's breakpoint hit of the stop before:
 * the command (e_dap_resume, e_dap_run_out_to) showed it and the program has
 * not gone on.  The host says so, or a step would seem to do nothing. */
int  e_dap_held_for_hit(const e_dap_session *s);
/* The words the program is launched with, @words NULL-ended (copied), or NULL
 * for none.  Call it before the start goes on. */
void e_dap_set_arguments(e_dap_session *s, char *const words[]);
/* The adapter is lldb-dap, whose stepOut may run past the caller (see
 * e_dap_run_out_to).  Call it before the start goes on. */
void e_dap_set_lldb(e_dap_session *s);
/* Does a way out go to the caller's instruction instead of by stepOut? */
int  e_dap_runs_out_to_address(const e_dap_session *s);
/* At a stop: run the stopped thread out to a caller of its own, the frame
 * @frame, and not to a deeper call of the same function.  @here is the
 * innermost frame (both e_dap_frame.id): when the compiler put it into @frame
 * the adapter's step out leaves it.  The stop there is told as a step's end;
 * any other stop on the way is told as itself.  Returns 0, or -1 as
 * e_dap_resume does. */
int  e_dap_run_out_to(e_dap_session *s, int frame, int here);
/* The same under dlv, for the stopped goroutine and a caller's instruction
 * @at that is known.  A deeper call of the same function stops there too. */
int  e_dap_run_out_at(e_dap_session *s, const char *at);
/* While running: ask the adapter to pause.  The next stop is reported with
 * the reason "pause", whatever reason the adapter gives (lldb-dap says
 * "exception"/SIGSTOP).  Returns 0, or -1 when the program is not running. */
int  e_dap_pause(e_dap_session *s);
/* The same for a Pause whose stop was not shown and is asked for again: a stop
 * of another cause keeps the adapter's reason. */
int  e_dap_pause_again(e_dap_session *s);
/* Not 0 while a Pause was sent and no stop has come for it: the adapter has
 * not answered the request yet, or it has and the program runs on. */
#define E_DAP_PAUSE_UNANSWERED 1
#define E_DAP_PAUSE_LOST       2
int  e_dap_pause_pending(const e_dap_session *s);
/* Ask anew for a Pause that is E_DAP_PAUSE_LOST.  Returns 0, or -1 when there
 * is none. */
int  e_dap_pause_lost_again(e_dap_session *s);
/* 1 when the program met a stop of its own while a Pause was on its way, and
 * this is the first stop after it: gdb may have kept the interrupt and be
 * stopping for it now, in a run nobody paused. */
int  e_dap_stop_may_be_an_old_pause(const e_dap_session *s);
/* Replace one file's breakpoints without waiting, running or stopped; the
 * answer comes through the pump (or any later wait) as on_breakpoints.
 * Returns 0, or -1 when the session has ended, its start is not done, @n is
 * over the engine's limit or too many requests are unanswered. */
int  e_dap_set_file_breakpoints_async(e_dap_session *s, const char *file,
                                      const int *lines, int n);
/* Quit without waiting: send `disconnect` (terminate the program) and
 * return.  The pump answers E_DAP_RUN_ENDED once the adapter has answered
 * (or its transport ended); the host counts its own deadline and shows its
 * own status line meanwhile, then calls e_dap_close().  Returns 0, or -1
 * when there is no adapter to speak to (close at once). */
int  e_dap_disconnect(e_dap_session *s);
/* Quit has ended the session for the user: nothing the adapter still says
 * (output, a stop, a breakpoint) is told to the host any more, and the
 * host's clock and timers, which the next session's requests use, are not
 * touched again. */
void e_dap_host_forget(e_dap_session *s);
/* The longest an adapter Quit ended in the background may take to go: no
 * answer to `disconnect`, SIGTERM ignored for the owner's grace, SIGKILL and
 * its kill grace (we_child.h). */
#define E_DAP_CLOSE_MAX_MS \
 (E_DAP_DISCONNECT_MS + WPE_CHILD_END_GRACE_MS + WPE_CHILD_END_KILL_MS)
/* Has Quit's `disconnect` gone out, and has the adapter answered it? */
int  e_dap_disconnect_sent(const e_dap_session *s);
int  e_dap_disconnect_answered(const e_dap_session *s);
/* Tell the adapter nothing more will be asked (its input closes, or the
 * socket's sending side): some adapters exit on that. */
void e_dap_hang_up(e_dap_session *s);
/* Read once what the adapter has sent and drop it, without waiting: while
 * Quit waits for its exit, an adapter that writes never blocks on a full
 * pipe, and what it writes does not grow the editor's memory. */
void e_dap_discard_input(e_dap_session *s);
/* Free the session without waiting for anything: its descriptors are
 * closed, every request still out is told E_D_REQ_GONE, and the adapter's
 * end is told to nobody any more.  The host ends the adapter first
 * (e_dap_disconnect, then e_dap_end_adapter); a host without a loop uses
 * e_dap_close. */
void e_dap_free(e_dap_session *s);

/* ---- requests answered by callback --------------------------------------
 *
 * What the editor asks the adapter at a stop (a watch's value, the stack,
 * a breakpoint list) goes out at once and is answered later, through the
 * same reads the run pump and e_dap_read_now() do, so the editor keeps its
 * keys meanwhile.  Events read meanwhile (output, stopped, breakpoint,
 * terminated, exited) go where they always go and are never taken for the
 * answer: a response is matched to its request by request_seq.
 *
 * e_dap_requests_init() gives the session the host's clock and one-shot
 * timers (the line engine's E_D_REQ_IO: now_ms, arm_timer, waiting,
 * notice, name, io; the rest is unused) and the user's deadline override
 * (XWPE_DEBUG_ANSWER_TIMEOUT's text, or NULL).  The oldest request out
 * then gets the waiting line after E_D_REQ_QUIET_MS and is given up at the
 * deadline with the line debuggers' sentence; the host calls
 * e_dap_request_timer() when a timer it was asked for goes off.  Without
 * it there is no waiting line and no deadline (the C tests).
 *
 * e_dap_request() sends @command with @args (taken over, may be NULL) and
 * calls @fn exactly once: E_D_REQ_DONE with the response as the answer's
 * text (its error flag set for "success": false), E_D_REQ_TIMED_OUT at the
 * deadline, E_D_REQ_CANCELLED or E_D_REQ_GONE from e_dap_requests_cancel()
 * or the end of the transport.  Returns E_D_SEND_OK, or why it was not sent
 * (then @fn is never called).  A response to a request given up on is
 * dropped; a setBreakpoints given up on still tells on_breakpoints.  @fn
 * may send the next request; it must not free the session.
 *
 * e_dap_req_request() is the same engine as an E_D_REQUESTER (its engine is
 * the session), so a table of E_D_STEP runs over it with e_d_chain_run
 * exactly as over the line debuggers' engine.  A step builds its request
 * with an e_dap_stage_*() function, which keeps the arguments in the
 * session (so a long expression or a long breakpoint list goes out whole)
 * and writes the command's name as the step's command.  The answer readers
 * take a DONE answer: e_dap_answer_result() an evaluate's value (malloc'd,
 * or NULL), e_dap_answer_frames() a stackTrace's frames (how many, or -1
 * when the answer holds no response). */
void e_dap_requests_init(e_dap_session *s, const E_D_REQ_IO *io,
                         const char *timeout_text);
int  e_dap_request(e_dap_session *s, const char *command,
                   struct json_object *args, e_d_answered_fn fn, void *ctx);
void e_dap_request_timer(e_dap_session *s, int which);
void e_dap_requests_cancel(e_dap_session *s, E_D_REQ_END why);
/* Is a request answered by callback out?  Is any answer owed (one of
 * those, or a breakpoint list sent with e_dap_set_file_breakpoints_async)? */
int  e_dap_requests_pending(const e_dap_session *s);
int  e_dap_answers_owed(const e_dap_session *s);
/* A program with no terminal: is the mark gdb was asked to write after its
 * unfinished line still to be read?  It owes no answer and holds no key, so a
 * caller that stops reading for it says so, until the next question. */
int  e_dap_mark_awaited(const e_dap_session *s);
void e_dap_mark_give_up(e_dap_session *s);
/* The command of the oldest request out, and the seconds it has waited,
 * for a refusal that names it; NULL when none is out. */
const char *e_dap_request_waited(const e_dap_session *s, long *secs);
/* Read what has come, without waiting and without taking the run's
 * answer; returns 0 once the transport has ended. */
int  e_dap_read_now(e_dap_session *s);
int  e_dap_req_request(void *engine, const char *cmd,
                       e_d_answered_fn answered, void *ctx);
/* The adapter's own words for the stop that came last: the description
 * ("signal SIGABRT") and the text of its stopped event, "" when it gave none. */
const char *e_dap_stop_description(const e_dap_session *s);
const char *e_dap_stop_text(const e_dap_session *s);
/* Stage a command of the debugger's own (gdb's "info program"), run as typed
 * in its console; the answer is read as an evaluate's. */
int  e_dap_stage_command(e_dap_session *s, const char *text, char *cmd,
                         size_t n);
int  e_dap_stage_evaluate(e_dap_session *s, const char *expr, char *cmd,
                          size_t n);
/* Another thread's stack, the threads' ids, and the thread later requests
 * name: a Pause that stopped a thread of the runtime looks at the others for
 * the one that runs the user's code. */
int  e_dap_stage_stack_trace_of(e_dap_session *s, int thread, int levels, char *cmd,
                                size_t n);
int  e_dap_stage_threads(e_dap_session *s, char *cmd, size_t n);
int  e_dap_answer_threads(const E_D_ANSWER *ans, int *ids, int max);
void e_dap_select_thread(e_dap_session *s, int thread);
/* The runtime's panic entry (Rust's rust_panic): a stop there is the program
 * panicking, set with the start's function breakpoints and never listed as
 * one of the user's.  Call it before the start goes on. */
void e_dap_set_panic_function(e_dap_session *s, const char *name);
void e_dap_set_program_terminal(e_dap_session *s, const char *tty);
/* The last stop was a hit on the panic entry's breakpoint, by the adapter's id. */
int  e_dap_stopped_at_panic(const e_dap_session *s);
/* ... and only on those: no breakpoint of the user's was hit at the same time. */
int  e_dap_stop_only_panic_entry(const e_dap_session *s);
int  e_dap_thread(const e_dap_session *s);
int  e_dap_stage_stack_trace(e_dap_session *s, int levels, char *cmd,
                             size_t n);
int  e_dap_stage_breakpoints(e_dap_session *s, const char *file,
                             const int *lines, int count, char *cmd,
                             size_t n);
char *e_dap_answer_result(const E_D_ANSWER *ans);
int  e_dap_answer_frames(const E_D_ANSWER *ans, e_dap_frame *frames, int max);
/* The line the instruction at @pc belongs to, where the line of its frame is
 * not exact: 0 when the adapter does not say, or names another file. */
int  e_dap_stage_instruction(e_dap_session *s, const char *pc, char *cmd, size_t n);
int  e_dap_answer_instruction_line(const E_D_ANSWER *ans, const char *file);

/* Disconnect and reap the adapter; frees the session (we_dap_sync.c).  It
 * WAITS, with nothing on the screen, each wait on the fd loop with its own
 * bound, the adapter's end reaching it through the owner's SIGCHLD reaper
 * (we_child.h), the same on every system, and the editor's own ladder
 * (e_dap_end_adapter) doing the ending:
 *   - when no disconnect was sent yet: for its answer, up to 2 s;
 *   - after an answer: for the adapter to exit by itself, up to 2 s
 *     (lldb-dap takes about a second), then SIGKILL;
 *   - for an adapter that did not answer: SIGTERM, up to 2 s for it to exit,
 *     then SIGKILL.
 * All of it within E_DAP_CLOSE_MAX_MS.  A session with no adapter of its
 * own (a socket peer) is not waited for.
 * The editor's end request does not cut these waits short: lldb-dap ends a
 * running program only on `disconnect` (killed by SIGTERM or SIGKILL it
 * leaves the program running), and giving up sends it SIGTERM before it
 * has acted on `disconnect`, which leaves the program behind (measured).
 * When the end request comes during them, the save given to
 * e_dap_set_end_watch runs at once instead.  Either way the adapter is
 * reaped, so no adapter and no program is left behind.  A host that must
 * not wait (the editor while a program runs) disconnects first with
 * e_dap_disconnect() and pumps to ENDED. */
void e_dap_close(e_dap_session *s);

/* Let every blocking wait of every session also watch @fd, and give up as
 * soon as @requested() answers non-zero: the editor's end was asked for
 * (SIGTERM, SIGHUP), so a program that never stops cannot hold the editor.
 * Quit's own waits inside e_dap_close are the exception: they are bounded
 * and go on, so the adapter still ends its program; but when the end comes
 * during them, @save (may be NULL) is called once, at once, so the user's
 * work is on disk before anything else can end the editor (a second
 * signal ends it without a save).  @save must be safe to call again later
 * (the editor's own end calls its save too).  Without this call (a test
 * program) the waits are unchanged. */
void e_dap_set_end_watch(int fd, int (*requested)(void), void (*save)(void));

#endif /* WE_DAP_H */
