/* we_child.h -- the editor's children: started, watched and ended in one place.
 *
 * A process the editor starts is forked, signalled and ended here.  Its end
 * is reported once, from the fd loop, to the callback given when it was
 * started; nobody waits for a child, and nobody asks waitpid whether one
 * ended.  The one waitpid stays in the SIGCHLD handler (we_unix.c), which
 * hands each reaped child to wpe_child_note_ended.
 *
 * Pure C, no display header: the C tests link it with we_fdloop.c alone.
 */
#ifndef WE_CHILD_H
#define WE_CHILD_H

#include <signal.h>
#include <stddef.h>
#include <sys/types.h>

#include "we_path.h"
#include "we_procid.h"

struct WpeStartPlan;

/* At most sixteen at once: the debugger or an adapter, jdb's program, four
   adapters closing, the build, two language servers (one ending), the build
   server and its setup, the AI host, its tool command and the CLI, a Run and
   a short capture.  Twice that, so a start is never refused in practice. */
#define WPE_CHILD_MAX            32
#define WPE_CHILD_REST_MAX       (2 * WPE_CHILD_MAX)   /* groups followed at once, the jobs a command left too */
#define WPE_CHILD_NO_FD          (-1)
#define WPE_CHILD_END_GRACE_MS   2000    /* after the polite signal, before SIGKILL */
#define WPE_CHILD_END_KILL_MS    1000    /* after SIGKILL, before "did not end" */
#define WPE_CHILD_NO_SIGNAL      0      /* wpe_child_end: the caller already said "quit" on the pipe */
#define WPE_CHILD_REST_POLL_MS   100     /* how often a record whose grace runs is looked at again */
#define WPE_CHILD_INIT_PID       1       /* wpe_child_end_named: init, and every lower number, is never ended */

/* How a child ended, for WpeChildEnded and the callbacks. */
#define WPE_CHILD_RUNS          0   /* still running */
#define WPE_CHILD_ENDED         1   /* ended, status known */
#define WPE_CHILD_ENDED_UNKNOWN 2   /* ended, status lost, or given up on */

/* The ladder of wpe_child_end. */
#define WPE_CHILD_END_NONE      0
#define WPE_CHILD_END_POLITE    1   /* the polite signal went out; the grace runs */
#define WPE_CHILD_END_KILL      2   /* SIGKILL went out; the kill grace runs */
#define WPE_CHILD_END_GIVEN_UP  3   /* it did not end; reported as such */

typedef enum {
 WPE_CHILD_IO_PIPES,             /* stdin/stdout pipes, stderr as the spec says */
 WPE_CHILD_IO_PTY,               /* one pty on 0/1/2, its controlling terminal:
                                    dlv, whose program runs on it */
 WPE_CHILD_IO_PIPES_AND_PTY,     /* command pipes, and a pty beside them for the
                                    program the child starts: a line debugger,
                                    which names the pty to its program */
 WPE_CHILD_IO_INHERIT_AND_PTY,   /* the editor's own 0/1/2, and the same pty:
                                    the graphical editors' debugger script */
 WPE_CHILD_IO_TTY_PATH,          /* a terminal the editor has, on 0/1/2: jdb's
                                    program, on the session's pty */
 WPE_CHILD_IO_INHERIT            /* the editor's own 0/1/2, no pipe and no pty:
                                    a command the user watches on the terminal
                                    the editor handed over, or in a window of
                                    its own */
} WpeChildIo;

typedef enum {
 WPE_CHILD_OWN_SESSION,          /* setsid: a signal to -pid ends the pipeline */
 WPE_CHILD_OWN_GROUP,            /* setpgid on both sides: the build */
 WPE_CHILD_EDITORS_GROUP         /* stays in the editor's group and session: the
                                    graphical editors' debugger script, which
                                    reads the terminal the editor came from */
} WpeChildGroup;

/* What becomes of what a start's group leaves running when its leader ends.
   Who chose the program decides: the user's own program leaves what it
   leaves to the user, a command the assistant ran keeps a background job
   until the editor ends, and the editor's own helpers leave nothing
   behind.  0 is "not said": such a start is refused, so a site that
   forgot the field never picks a side. */
typedef enum {
 WPE_CHILD_REST_UNSET,           /* not said: the start is refused */
 WPE_CHILD_REST_WITH_LEADER,     /* nothing of the start outlives its leader:
                                    what is left is ended at the leader's end */
 WPE_CHILD_REST_WITH_EDITOR,     /* what outlives the leader is kept, said once,
                                    and ended with the editor, or when the end
                                    of the start is asked: an assistant
                                    command's background job */
 WPE_CHILD_REST_USERS,           /* the user's program: what it leaves is the
                                    user's, said once; an asked end still ends
                                    its group, and so does the editor's end
                                    while the leader runs */
 WPE_CHILD_REST_SHARED           /* others share it: never signalled */
} WpeChildRestPolicy;

/* How far an end of a start goes.  0 is "not said", refused like the policy. */
typedef enum {
 WPE_CHILD_REACH_UNSET,          /* not said: the start is refused */
 WPE_CHILD_REACH_GROUP,          /* the process group */
 WPE_CHILD_REACH_TREE            /* the group and, where the system lets the
                                    editor find them, what the start made
                                    outside it; the group alone until then */
} WpeChildReach;

/* Room for one pin as the plan writes it: two numbers, two colons and a path. */
#define WPE_CHILD_PLACE_SIZE (WPE_PATH_SIZE + 64)

/* How an assistant child is held, prepared in the parent by we_contain.c and
   only read in the child: the program to run (resolved to an absolute path,
   never searched for after the fork), the environment it is given instead of
   the editor's, the limits it runs under, and, when the start must not
   happen, why.  A start that carries one runs through execve; the owner of
   the start (this file) calls setrlimit and the no_new_privs call itself, so
   the child path stays inside one object (tests/check-child-exec.sh). */
typedef struct WpeChildContain {
 const char *name;               /* the profile's name: the trace line, the status row */
 const char *prog;               /* execve's path; "" when the program was not found */
 char *const *envp;              /* the environment the child gets, NULL-terminated */
 unsigned long long fsize_limit; /* RLIMIT_FSIZE in bytes (soft and hard), 0 = leave */
 int core_zero;                  /* RLIMIT_CORE 0: a killed program leaves no dump */
 int no_new_privs;               /* the system is told the child may never gain privileges */
 const char *refusal;            /* not NULL: the start is refused and this is said */
 char *const *argv;              /* not NULL: what the exec is given instead of the
                                    spec's argv, the sandbox's wrapper around it */
 int own_pids;                   /* the sandbox gives it a process namespace of its own, so
                                    everything it starts ends with it */
 int supervised;                 /* the child runs under the sandbox's helper: its
                                    standard input is a socket pair the editor holds
                                    the other end of (we_contain_proto.h), so a polite
                                    end reaches the command and its exact wait
                                    status comes back */
 int unstarted_note;             /* WPE_CHILD_NOTE_*: what the plan knows that explains a start the
                                    sandbox never began (WpeChild.unstarted_note carries it to the end) */
 char *const *places;            /* the places the plan pinned ("DEV:INO:PATH", in the order of the
                                    helper's --same entries), or NULL: the start keeps a copy, so
                                    the end can name the place the helper found replaced */
 size_t places_n;                /* how many */
 int (*hold)(void *handle, char *place, size_t n);  /* a held start (the helper has --hold): called once, from
                                    the loop, when the helper wrote READY (or ended, or ran out of time),
                                    with the hold's handle and the room for a place's text; 1 lets the
                                    command go, 0 ends the start and @place names the folder whose way
                                    changed.  The owner of the containment lets go of its watch inside it,
                                    so a held start that ends first still calls it once to let go. */
 void *hold_ud;                  /* the owner's slot that holds the hold's handle (a WpeContainHold **): the
                                    start takes the handle out of it, so the owner may free its plan at
                                    once; the start then runs on the loop and wpe_child_start returns */
 int words_apart;                /* the programs the sandbox puts before the command write on
                                    the child's standard error, which the owner reads apart
                                    and sends to the trace (the helper stream, see
                                    we_contain_proto.h); the command's own standard error is
                                    made by the sandbox's last stage, so the spec's
                                    stderr_to_stdout / stderr_to_null name what it becomes */
 int errors_marked;              /* the spec's command_stderr_pipe in a sandbox: the programs
                                    before the command write on that pipe too, and the last
                                    stage writes WPE_CONTAIN_ERRORS_MARK before the command */
} WpeChildContain;

typedef struct {
 char *const *argv;              /* execvp, or execve when @contain is set */
 const char *cwd;                /* chdir in the child, or NULL */
 WpeChildIo io;
 WpeChildGroup group;
 int stdin_null;                 /* stdin from /dev/null, no pipe: the build */
 int stdout_to_null;             /* stdout to /dev/null, no pipe: a command
                                    run only for what it leaves on disk */
 const char *stdout_path;        /* stdout into this file, created or emptied
                                    (mode 0600), no pipe: a command run for
                                    the file it writes; NULL for none */
 int stderr_to_null;             /* servers are chatty */
 int stderr_to_stdout;           /* the build: one merged stream, in order */
 int stderr_inherit;             /* the editor's own stderr: a stdio debug adapter */
 int command_stderr_pipe;        /* the command's own standard error into a pipe the caller reads
                                    with wpe_child_command_errors(), in a sandbox too; the three
                                    stderr_* fields above stay 0.  The child's end stays
                                    blocking: a command that writes without end waits for the
                                    reader */
 int pty_raw;                    /* WPE_CHILD_IO_PTY: no output processing, so
                                    a program's "\n" is not read as "\r\n" */
 int die_with_editor;            /* the system ends it if the editor is killed */
 int signal_leader_only;         /* signals reach the child alone, never its
                                    group: the build server's launcher, whose
                                    group may hold a build server other editors
                                    share */
 int stderr_nonblocking;         /* the child's stderr pipe never makes it wait:
                                    a debugger whose errors the editor reads
                                    only between its answers */
 int side_pty_slave;             /* _PIPES_AND_PTY, _INHERIT_AND_PTY (set by
                                    their callers): the program's side of a pty
                                    from wpe_child_pty_make, kept open across
                                    exec for the program the child starts; or
                                    WPE_CHILD_NO_FD (jdb, whose program the
                                    editor starts itself) */
 int tty_fd;                     /* _TTY_PATH (set by its callers): a pty
                                    slave of the editor's, made the child's
                                    controlling terminal; or WPE_CHILD_NO_FD,
                                    and then tty_path.  The caller closes its
                                    copy once the start returned: the owner
                                    never closes it.  A terminal the system
                                    refuses the child is said, and the child
                                    is not run (see tty_or_without) */
 int tty_or_without;             /* _PTY, _TTY_PATH with tty_fd: when the
                                    system refuses the child its controlling
                                    terminal, say so on that terminal and run
                                    it with the terminal on 0, 1 and 2 anyway
                                    (the Run menu's program); otherwise the
                                    child is not run */
 int terminal_outlives;          /* with a terminal of its own: a process of the
                                    editor's leads the session, so the program's
                                    last text stays until it is read; ended by
                                    wpe_child_terminal_let_go */
 const char *tty_path;           /* _TTY_PATH without tty_fd: a terminal opened
                                    by name, not made the controlling one */
 int say_failed;                 /* a terminal, directory or program that fails
                                    is named on the child's stderr, "cannot run
                                    java: ...", where the user reads its output;
                                    the child writes bytes the editor prepared
                                    before the fork, and formats nothing */
 int outcome_from_report;        /* a program that cannot be exec'd, with no helper
                                    around it, is told as the outcome "not run"
                                    (WPE_CHILD_OUTCOME_NORUN, the errno) from the
                                    child's report, as a helper's channel tells
                                    it, and the child says nothing itself: the
                                    caller writes the one sentence (the sandbox's
                                    command line, on its standard error) */
 int echo_argv;                  /* the command line first on stderr (the build's
                                    Messages): bytes the editor prepares */
 const char *exec_failed;        /* written before argv when exec fails, or NULL
                                    (the same: prepared bytes) */
 const char *what;               /* "the build": every line the user reads names it */
 const char *give_file;          /* a file of the editor's own (a name it made in its run folder) that a
                                    contained engine is shown read-only at its own path, or NULL */
 const char *said_cwd;          /* the folder as "cannot enter <folder>: " names it,
                                    or NULL for cwd as it is: a maker that knows the
                                    row the words are read on (the debugger's
                                    Messages) fits the folder to it, so the reason
                                    after it is on that row */
 const struct WpeStartPlan *plan; /* what the editor decided this child is (we_startplan.c),
                                    or NULL for a start not converted yet */
 int origin;                     /* WPE_CHILD_ORIGIN_*: who asked for the child */
 WpeChildRestPolicy rest;        /* what becomes of the rest of its group; the
                                    makers of a spec (we_startplan.c,
                                    we_contain.c, the capture's) set it from a
                                    table, no call site names one */
 WpeChildReach reach;            /* how far an end of it goes */
 const WpeChildContain *contain; /* how an assistant child is held (we_contain.c),
                                    or NULL: required for WPE_CHILD_ORIGIN_AI,
                                    never set for a user's start */
 char *const *env;               /* the whole environment the child gets, NULL-terminated,
                                    made by the parent (the start plan's list added to
                                    the editor's); NULL: the editor's own, as it is */
 void (*about_to_start)(void *ud); /* an assistant start (wpe_contain_start): called
                                    once, at the last point before the fork, after
                                    every look the start asked for has run, so
                                    what it writes belongs to this start alone;
                                    NULL says nothing */
 void *about_to_start_ud;        /* its argument */
 const char *keeper;             /* an assistant start: the helper that stays in its
                                    group and ends it when the editor is killed
                                    (xwpe-contain --keep, xwpe-keep.c), set by
                                    wpe_contain_start; NULL for none */
} WpeChildSpec;

/* Who asked for a child.  0 is "not said", so a site that forgot the field
   never picks a side. */
#define WPE_CHILD_ORIGIN_UNSET 0
#define WPE_CHILD_ORIGIN_USER  1   /* a key the user pressed: its start plan is the control */
#define WPE_CHILD_ORIGIN_AI    2   /* the assistant: the containment profile is the control */

/* A start that does not come from a start plan and is not the assistant's:
   refused (EPERM), traced ("child unplanned <what>") and said with this
   text. */
#define WPE_CHILD_REFUSE_UNPLANNED_TEXT \
 "not started: a program the editor starts must come from a start plan"

/* An assistant start that names no containment profile: refused (EPERM),
   traced ("child uncontained <what>") and said with this text.  A profile
   that refuses the start itself (Strict) is traced the same way and says its
   own sentence. */
#define WPE_CHILD_REFUSE_UNCONTAINED_TEXT \
 "not started: an assistant command must name how it is contained"

/* A start whose spec names no policy or no reach: refused (EPERM), traced
   ("child unsaid <what>") and said with this text. */
#define WPE_CHILD_REFUSE_UNSAID_TEXT \
 "not started: a program the editor starts must say what becomes of what it leaves running"
void wpe_child_trace_set(void (*trace)(const char *line));
/* The open file in which the keepers of the assistant's commands say when the editor went (we_ai_gone.h): given to those
   that live and to each made later, until another takes its place.  Takes @fd, which is closed on exec; -1 when no run
   is open any more: the keepers give the last one back and say nothing. */
void wpe_child_keepers_note(int fd);
/* The same for the keeper of the command @id alone, in which it speaks while no run is open.  Takes @fd. */
void wpe_child_keeper_own_note(int id, int fd);
/* One line of the containment owner (we_contain.c) into the same trace and the same status row. */
void wpe_child_trace_note(const char *line);
void wpe_child_say_note(const char *line);

typedef struct {
 int pid;                        /* 0 once ended and reported */
 int in_fd, out_fd, err_fd;      /* the editor's ends: O_NONBLOCK, FD_CLOEXEC, or WPE_CHILD_NO_FD */
 int pty_fd;                     /* WPE_CHILD_IO_PTY: the master, or WPE_CHILD_NO_FD */
 int end_stage;                  /* WPE_CHILD_END_*: the ladder, on the owner's one timer */
 long end_due_ms;                /* when the ladder's next step is due */
 int leads_group;                /* signals go to -pid */
 int ctl_fd;                      /* a supervised child: the editor's end of the socket
                                    pair to the helper, or WPE_CHILD_NO_FD; closed
                                    when the end is reported or the child given up */
 int killed_by_end;              /* wpe_child_end sent it SIGKILL: an end that
                                    status 137 then reports is the editor's;
                                    kept after the report, until the next
                                    start */
 int outcome;                    /* WPE_CHILD_OUTCOME_*: what the helper's channel said
                                    about the start, set when the end is reported */
 int outcome_arg;                /* NORUN: the errno; REFUSED: the missing holds; CHANGED, and UNSTARTED
                                    with a place the owner of the containment found replaced: the number
                                    of that place */
 char *places;                   /* a supervised child: the plan's pins, each text ended by a NUL, kept
                                    until the end is read (or the child given up); a start no helper
                                    spoke for is judged against them first (wpe_child_unstarted_set) */
 size_t places_n;                /* how many texts */
 char changed_place[WPE_CHILD_PLACE_SIZE];  /* CHANGED, and UNSTARTED with a replaced place: its text */
 int unstarted_note;            /* WPE_CHILD_NOTE_*: copied from the plan at the start, said if the
                                    sandbox never began */
 int held[4];                    /* the helper's words read while the start was held (a word that is not
                                    READY), kept for the end's report */
 int held_n;                     /* how many */
 int (*hold)(void *handle, char *place, size_t n);   /* a held start still waiting for its helper (see
                                    WpeChildContain.hold), or NULL */
 void *hold_handle;              /* what @hold is given; NULL once it was asked */
 int hold_watched;               /* the channel is on the loop for the helper's READY */
 int hold_timer;                 /* the deadline of that wait (WPE_TIMER_NONE: none) */
 int hold_gate_on;               /* a test's gate holds the decision (the test seam WPE_TEST_HOLD_GATE) until it is opened */
 int hold_gate_fd;               /* its descriptor, while hold_gate_on */
 int hold_gate_keeper;           /* the writing end the editor keeps, so the gate never reads as hung up */
 int hold_ready;                 /* the helper said READY and the decision waits for the gate */
 int helper_stream;              /* err_fd is the owner's, not the caller's: the sandbox's
                                    own words, read at the child's end into the trace and
                                    closed there; the caller never reads or closes it */
 int command_errors_fd;          /* spec command_stderr_pipe: the editor's end (O_NONBLOCK,
                                    FD_CLOEXEC), the caller's to read through
                                    wpe_child_command_errors() and to close, or WPE_CHILD_NO_FD */
 int errors_mark_due;            /* the sandbox's words may still come first on it: its mark
                                    has not been read yet */
 int terminal_hold;              /* spec terminal_outlives: the editor's end of the pipe the
                                    leader of the session waits on (above 2), or 0 for none */
} WpeChild;

/**
 * wpe_child_command_errors - Read what the command wrote on its standard error.
 * @c: a child started with command_stderr_pipe; @buf, @max: where, max > 0.
 *
 * What the user gets: only the command's words.  What the sandbox said before
 * the command started goes to the trace, never into @buf.
 * Return: the bytes stored; 0 at the end of the stream; -1 with errno (EAGAIN:
 * nothing of the command's yet; EBADF: the child has no such stream).
 */
ssize_t wpe_child_command_errors(WpeChild *c, char *buf, size_t max);

/* What the plan knew when it made a start that the sandbox then never began. */
#define WPE_CHILD_NOTE_NONE          0
#define WPE_CHILD_NOTE_OVERLAY_DEEP  1   /* the hooks' private copy of git has options past the mount page */
#define WPE_CHILD_NOTE_HOLD_BOUND    2   /* the held start's helper was not ready within the bound */
#define WPE_CHILD_NOTE_HOLD_LOST     3   /* the hold could not say the way was kept (events lost, hold taken over) */

/* One line of the sandbox's own words into the trace, cut to a fixed length (the unit test of the cut). */
void wpe_child_helper_stream_line(const char *text, size_t len);

/* What a supervised child's channel said about its start (we_contain_proto.h),
   told once the end is reported.  A child with no helper has no channel and
   its outcome stays NONE: nothing is known, nothing is said. */
#define WPE_CHILD_OUTCOME_NONE      0   /* no channel, or the report has not been made */
#define WPE_CHILD_OUTCOME_RAN       1   /* started, and its wait status came */
#define WPE_CHILD_OUTCOME_NORUN     2   /* the helper could not execute the program (outcome_arg: errno) */
#define WPE_CHILD_OUTCOME_REFUSED   3   /* the helper would not hold the command (outcome_arg: holds) */
#define WPE_CHILD_OUTCOME_UNSTARTED 4   /* the helper said nothing: a wrapper failed before it ran */
#define WPE_CHILD_OUTCOME_LOST      5   /* started, and no end word: the helper was killed */
#define WPE_CHILD_OUTCOME_ENDED     6   /* the editor ended it (a deadline, Esc): never "not run" */
#define WPE_CHILD_OUTCOME_CHANGED   7   /* the helper found a planned place replaced and ran nothing (outcome_arg: its number) */

/* The end of a child started with wpe_child_start: reported once, from the
   fd loop.  @how is WPE_CHILD_ENDED, or WPE_CHILD_ENDED_UNKNOWN for one the
   ladder gave up on.  @c->pid is 0 already. */
typedef void (*WpeChildEndedFn)(WpeChild *c, int status, int how, void *data);

/* The owner of the containment is told when a helper refused to run a command
   (it could not hold it): @missing are the holds it lacked.  Only the helper's
   own message on the channel calls it, never a command's exit status. */
typedef void (*WpeChildRefusedFn)(unsigned missing);
void wpe_child_refused_set(WpeChildRefusedFn fn);

/* The owner of the containment is told of a start no helper spoke for, while the child still holds
   the plan's places: it looks at them once more and keeps in @c what its sentence of the end needs
   (wpe_child_place_keep, @c->outcome_arg), because the places are let go as soon as the end is read.
   A wrapper that ends before the helper runs says nothing of why, and one reason is a folder replaced
   after the plan, which the wrapper would not bind at all. */
typedef void (*WpeChildUnstartedFn)(WpeChild *c);
void wpe_child_unstarted_set(WpeChildUnstartedFn fn);
/* Keep the text of one place the start failed on in @c->changed_place, which outlives @c->places.
   A text that does not fit is not kept: the sentence then names no folder. */
void wpe_child_place_keep(WpeChild *c, const char *entry);
#define WPE_CHILD_STATUS_SHIFT 8     /* where a wait status keeps the exit number */

int  wpe_child_start(const WpeChildSpec *spec, WpeChild *c,
                     WpeChildEndedFn ended, void *data);
int  wpe_child_pty_make(int *master, int *slave, char *name, size_t n);
/* The command wpe_child_last_words_kept runs, for the plan it is started with. */
extern char *const wpe_child_last_words_argv[];
int  wpe_child_last_words_kept(const struct WpeStartPlan *plan);
void wpe_child_terminal_let_go(WpeChild *c);
int  wpe_child_signal(WpeChild *c, int sig);
int  wpe_child_signal_pid(WpeChild *c, int sig);
int  wpe_child_signal_named(WpeChild *c, int pid, int sig);
void wpe_child_end(WpeChild *c, int polite_sig);
void wpe_child_end_detached(WpeChild *c, int polite_sig);
void wpe_child_rest_end(int id, int polite_sig);
void wpe_child_rest_end_all(int polite_sig);
int  wpe_child_rest_gone(int id);
int  wpe_child_rest_of_commands(void);
void wpe_child_rest_look(void);
void wpe_child_rest_kill_commands(void);
int  wpe_child_group_gone(int pgid);
int  wpe_child_report_owed(int pid, WpeChildEndedFn ended, void *data);
int  wpe_child_process_exists(long long pid);
void wpe_child_end_named(const WpeProcidMark *mark, int polite_sig);
int  wpe_child_wake_fd(void);
void wpe_child_release(WpeChild *c);
int  wpe_child_ended(const WpeChild *c, int *status);
int  wpe_child_ending(void);
void wpe_child_say_set(void (*say)(const char *line));
void wpe_child_say_over_set(void (*over)(const char *line));

/* A short command the editor needs the answer of before it goes on, run and
   waited for on the loop.  The command is an argv, never shell text: what the
   editor adds (a path, a word) is an argument.  Every one has a deadline;
   @what names it on the status row when it takes longer than a moment. */
#define WPE_CAPTURE_ENDED       0    /* the command ended by itself */
#define WPE_CAPTURE_TIMED_OUT   1    /* the deadline came: it was ended */
#define WPE_CAPTURE_CANCELLED   2    /* the user stopped the wait: it was ended */
#define WPE_CAPTURE_NOT_STARTED (-1) /* it could not be started */
/* A short command of the editor's own that nobody waits for (the sandbox's probe): its output is taken on the
   loop and @done is called once when it ended, with its wait status and its output (valid until it returns). */
typedef void (*WpeChildAsyncFn)(void *data, int status, const char *out, size_t len);
#define WPE_CAPTURE_NO_LIMIT    0    /* wpe_child_capture_async: it may take as long as it likes */
int  wpe_child_capture_async(const struct WpeStartPlan *plan, const char *cwd, long limit_ms,
                             char *const argv[], size_t max,
                             const char *what, WpeChildAsyncFn done, void *data);
int  wpe_child_capture(char *const argv[], char *out, size_t max,
                       long deadline_ms, int *status, const char *what);
int  wpe_child_probe(char *const argv[], char *out, size_t max,
                     long deadline_ms, int *status, const char *what);
int  wpe_child_run_to_file(char *const argv[], const char *path,
                           long deadline_ms, int *status, const char *what);
/* The same for a command of the editor's own that asks the system what it can
   hold, started as an assistant child under @contain (only we_contain.c). */
int  wpe_child_probe_contained(const WpeChildContain *contain, char *const argv[],
                               char *out, size_t max, long deadline_ms, int *status,
                               const char *what);
/* The same, for a command a start plan describes (we_startplan.c calls
   these): the plan travels in the child's spec. */
int  wpe_child_capture_plan(const struct WpeStartPlan *plan, char *const argv[], char *out,
                            size_t max, long deadline_ms, int *status, const char *what);
int  wpe_child_probe_plan(const struct WpeStartPlan *plan, char *const argv[], char *out,
                          size_t max, long deadline_ms, int *status, const char *what);
int  wpe_child_probe_plan_in(const struct WpeStartPlan *plan, const char *cwd, char *const argv[],
                             char *out, size_t max, long deadline_ms, int *status, const char *what);
int  wpe_child_run_to_file_plan(const struct WpeStartPlan *plan, char *const argv[],
                                const char *path, long deadline_ms, int *status,
                                const char *what);
int  wpe_capture_succeeded(int result, int status);
void wpe_child_capture_display_set(int (*quiet_fd)(void), void (*serve)(void),
                                   int (*cancel_asked)(void));

/* For the SIGCHLD handler and the crash and end handlers (async-signal-safe),
   and the fd that wakes the loop. */
void wpe_child_note_ended(pid_t pid, int status);
void wpe_child_reap_now(void);
int  wpe_child_reap_install(void);
void wpe_child_end_from_handler(void);
int  wpe_child_fd_private(int fd);

/* A start whose exec failed: is @prog a script whose interpreter is missing
   (its path in @interp), and the exit a shell would give (127 not there, 126
   there but cannot be run, 126 for that script).  One rule for a child with
   no sandbox and for the one the helper starts. */
int  wpe_child_bad_interpreter(const char *prog, char *interp, size_t n);
int  wpe_child_exec_exit(const char *prog, int err);

/* The wake pipe and the SIGCHLD hold wpe_child_start is built on.  There is
   no pid-based watch: a caller that stops caring about a child releases it
   (wpe_child_release), so the owner keeps following what it let go of. */
void WpeChildWakeOpen(void);
int  wpe_child_sigchld_install(void (*handler)(int));
void WpeChildSignalBlock(sigset_t *saved);
void WpeChildSignalRestore(const sigset_t *saved);
/** wpe_child_close_from - In a forked child that runs no program: close every
 * descriptor from @lo up, so it holds no terminal and no display while it
 * waits.  Makes only calls such a child may make. */
void wpe_child_close_from(int lo);
int  WpeChildEnded(int pid, int *status);

/* The cells "cannot enter <folder>: <reason>" takes besides the folder: its
   fixed words and the longest reason the sentence names ("Too many levels of
   symbolic links"). */
#define WPE_CHILD_DIR_SAID_ROOM 50

#endif /* WE_CHILD_H */
