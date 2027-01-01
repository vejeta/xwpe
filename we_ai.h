/* we_ai.h - optional AI assistant integration for xwpe (Chat / Edit / Agent).
 *
 * The whole feature is compiled only when configure was run with --enable-ai
 * (which defines WPE_AI).  A build without it contains no AI code at all, so the
 * editor is byte-for-byte the classic one.  This header stays empty-but-valid
 * when the feature is off.
 */
#ifndef WE_AI_H
#define WE_AI_H

#ifdef WPE_AI

#include <stddef.h>   /* size_t */
#include <time.h>     /* time_t */
#include "we_path.h"  /* WPE_PATH_SIZE: the room a quoted path is sized from */
#include "we_ai_http.h"
#include "we_ai_usage.h"
#include "we_ai_conn.h"      /* which key may go to which server */
#include "we_ai_live.h"      /* the phases and verdicts of a wait */
#include "we_ai_session.h"   /* wpe_ai_turn_role, wpe_ai_session_id_valid */
#include "we_write.h" /* WpeWriteExpect, WpeWriteOutcome: what an assistant write is held to */
#include "we_read.h"  /* WpeReadOutcome: why a file was not read */
#include "we_ai_toolcall.h" /* WpeNativeCall: the call a model made through the server */
#include "we_ai_ckrec.h" /* WpeCkOld, WpeCkText: where the text a write replaces is held */
#include "we_testseam.h" /* WpeTestFault: the step a test makes a swap at */

/* ----- backend selection ------------------------------------------------- */
enum {
  WPE_AI_OLLAMA    = 0, /* native Ollama HTTP API on localhost (default)       */
  WPE_AI_OPENAI    = 1, /* generic OpenAI-compatible /v1/chat/completions      */
  WPE_AI_CLAUDE    = 2, /* Anthropic Messages API (needs an API key)           */
  WPE_AI_MOCK      = 3, /* in-process canned stream: deterministic, no network */
  WPE_AI_CLAUDECLI = 4  /* subprocess: the `claude` CLI, using its own login   */
};

/* True if the Claude Code CLI (`claude`) is on PATH -- lets the UI offer the
 * subprocess backend only when it can actually work. */
int  wpe_ai_claude_cli_available(void);

/* ----- permission dial (agent / plan modes) ------------------------------ */
enum { WPE_AI_POLICY_ASK = 0, WPE_AI_POLICY_EDITS = 1, WPE_AI_POLICY_AUTO = 2 };
extern int  e_ai_policy;               /* persisted AIPolicy; XWPE_AI_POLICY   */
int         wpe_ai_policy_from_name(const char *name);
const char *wpe_ai_policy_name(int policy);

/* ----- web access (the chat's and the agent's web tools) ------------------
 * One saved switch, AIWeb, with a third state for "never asked": the chat
 * asks once at the first turn that wants the web and remembers the answer.
 * XWPE_AI_WEB=0|1 overrides it for one session the way XWPE_AI_ENABLE does;
 * the override never lands in xwperc. */
enum { WPE_AI_WEB_UNSET = -1, WPE_AI_WEB_OFF = 0, WPE_AI_WEB_ON = 1 };
extern int  e_ai_web;                  /* persisted AIWeb, or WPE_AI_WEB_UNSET */
int         wpe_ai_web_from_name(const char *name);
const char *wpe_ai_web_name(int state);
int         wpe_ai_web_state(void);    /* effective: XWPE_AI_WEB, else e_ai_web */

/* claudecli control: how much the CLI may do on its own, and session resume.
 * The UI sets these before each call; the CLI cannot prompt in -p mode, so the
 * permission must be pre-granted according to the policy. */
enum { WPE_AI_CLI_TEXTONLY = 0, WPE_AI_CLI_EDITS = 1, WPE_AI_CLI_AUTO = 2 };
extern int   e_ai_cli_mode;

/* Which engine runs the Agent (Alt-A g): the built-in tool loop (works with any
   completion backend), or a hosted external agent CLI -- Claude Code -- that runs
   its own tools (only usable in a --enable-ai-agent-host build).  Persisted as
   AIAgentEngine; overridable with XWPE_AI_AGENT_ENGINE=builtin|claude-code. */
enum { WPE_AI_ENGINE_BUILTIN = 0, WPE_AI_ENGINE_CLAUDE_HOST = 1 };
extern int   e_ai_agent_engine;
extern char *e_ai_resume_session;      /* passed as --resume <id>, or NULL     */
extern char *e_ai_last_session_id;     /* session_id from the last CLI reply   */
/* The one writer of the two ids above: it keeps @s (a copy) only when it is a
   session id (wpe_ai_session_id_valid), else the slot is NULL, so no word of
   a file's or a program's choice ever follows --resume.  @s NULL clears. */
void  wpe_ai_resume_id_take(char **slot, const char *s);
/* The same for the id the tool last answered with (nothing when it gave none). */
void  wpe_ai_resume_id_take_last(char **slot);

/* How much of a tool result the model gets: a command's output and a file read
 * with read_file are both cut here, and a cut result ends with a line saying
 * so (wpe_ai_tool_result_mark_cut), so the model asks for less instead of
 * taking the first part for the whole. */
#define WPE_AI_TOOL_OUT_MAX 6000

/* How long a command run for a tool result may take, in seconds, before the
 * editor ends it and tells the model it timed out: the AIToolTimeout key,
 * overridable with XWPE_AI_TOOL_TIMEOUT.  Every command the assistant runs
 * (the agent's run_command, the read tools, the post-edit hook) shares it.
 * Ten minutes, so a cold build or a test suite is not ended half way; Esc ends
 * a command at any time. */
#define WPE_AI_TOOL_TIMEOUT_DEFAULT 600
/* The largest timeout accepted, a day: a longer value is a typing slip, and a
 * day's milliseconds still fit the 32-bit arithmetic a deadline is counted in
 * on every platform (86400000), where a value past 2147483 s does not. */
#define WPE_AI_TOOL_TIMEOUT_MAX 86400
extern int e_ai_tool_timeout;

/* How long a chat, Edit, Complete or agent turn may wait for the server's
 * FIRST byte, in seconds; the connect and the TLS handshake share that one
 * deadline.  Once a byte arrives there is no bound at all, so a slow model may
 * take its time between tokens and Esc is the user's say.  AIAnswerTimeout in
 * the options file sets it; XWPE_AI_TIMEOUT overrides that for one session.
 * The default is sized for a local model, which loads its weights and reads
 * the whole prompt before it emits anything: 120 s ended requests a 27b model
 * on a seeded context was still working on.  A server that is really dead is
 * caught far sooner anyway -- nothing listening refuses the connect at once,
 * and the reachability probe allows 3 s. */
#define WPE_AI_ANSWER_TIMEOUT_DEFAULT 600
extern int e_ai_answer_timeout;
/* The largest timeout accepted, a day: a longer value is a typing slip, and a
 * day's milliseconds still fit the 32-bit arithmetic a deadline is counted in
 * on every platform (86400000), where a value past 2147483 s does not. */
#define WPE_AI_ANSWER_TIMEOUT_MAX 86400
/* How long a reply that has begun may go without a byte before the request
 * ends, in seconds; 0 (the default) means never, so a slow local model is not
 * cut off and Esc stays the user's say.  AIStallLimit in the options file
 * sets it, XWPE_AI_STALL_LIMIT overrides that for one session.  The line
 * that ends a stalled request names the key.  It bounds the HTTP backends
 * only: a command-line backend's silence is its child's to explain. */
#define WPE_AI_STALL_DEFAULT 0
/* The largest limit accepted, a day: a longer value is a typing slip. */
#define WPE_AI_STALL_MAX 86400
extern int e_ai_stall_limit;
/* A value that is not all digits, or is above WPE_AI_STALL_MAX, keeps the
 * default. */
int   wpe_ai_stall_limit_from_text(const char *text);
/* How many tool calls an agent run may make before it stops and says so
 * (AIAgentMaxSteps in the options file, XWPE_AI_AGENT_MAX_STEPS for one
 * session); a plan run gets four more. */
#define WPE_AI_STEPS_DEFAULT 40
/* The largest limit accepted: a longer value is a typing slip. */
#define WPE_AI_STEPS_MAX 1000
extern int e_ai_agent_max_steps;
/* A value that is not all digits, is 0, or is above WPE_AI_STEPS_MAX keeps
 * the default: a mistyped key never leaves a run with no step to take. */
int   wpe_ai_agent_max_steps_from_text(const char *text);
/* AIStallNotice (xwperc) / XWPE_AI_STALL_NOTICE: the seconds of silence
 * before the editor tells the user, 0 = the built-in 15 s before the first
 * byte and 10 s inside an answer.  Read by the same strict rule as
 * AIStallLimit: a value that is not all digits keeps the built-in times. */
#define WPE_AI_STALL_NOTICE_DEFAULT 0
extern int e_ai_stall_notice;
int   wpe_ai_stall_notice_from_text(const char *text);
int   wpe_ai_stall_notice_seconds(void);
/* AIStallPolicy (xwperc) / XWPE_AI_STALL_POLICY: what the editor does at a
 * notice when nobody answers it: ask (the default) leaves it to the user,
 * wait, retry (with less context, bounded) or cancel.  Anything else is ask,
 * so a mistyped value never cancels or retries a run. */
extern int e_ai_stall_policy;
int         wpe_ai_stall_policy_from_name(const char *name);
const char *wpe_ai_stall_policy_name(int policy);
/* AIToolForm (xwperc) / XWPE_AI_TOOL_FORM: how the agent asks a model for its
 * calls.  text (the default) is the TOOL line, which every server reads;
 * native sends the tools to a server of the OpenAI shape and reads the calls
 * it returns, and falls back to the TOOL line when the server refuses or
 * ignores them.  Anything else is text, so a mistyped value never starts a
 * form the server may not take. */
#define WPE_AI_TOOL_FORM_TEXT   0
#define WPE_AI_TOOL_FORM_NATIVE 1
extern int e_ai_tool_form;
int         wpe_ai_tool_form_from_name(const char *name);
const char *wpe_ai_tool_form_name(int form);
/* How many times a run may send a held turn again with less context, at the
 * user's key or by AIStallPolicy.  Its own counter: a retry for a stall never
 * spends one for a cut reply. */
#define WPE_AI_STALL_RETRIES_RUN  3
/* The model listing's own deadline (connect, handshake and the whole reply). */
#define WPE_AI_LIST_DEADLINE_MS   5000
/* The look for a server on this machine: each one it asks has this long. */
#define WPE_AI_FIND_DEADLINE_MS   1000
/* The reachability check before a request: a TCP connect only, no TLS. */
#define WPE_AI_REACH_DEADLINE_MS  3000
/* A web page fetched for the agent: connect, handshake and the whole page. */
#define WPE_AI_WEB_DEADLINE_MS    20000
/* The seconds an AIAnswerTimeout or XWPE_AI_TIMEOUT value names: only a whole
 * string of digits from 1 to WPE_AI_ANSWER_TIMEOUT_MAX counts, so "30s", "-5",
 * an empty value and "99999999" keep the default.  A mistyped value then never
 * removes the bound and never becomes a deadline the editor's own arithmetic
 * wraps. */
int   wpe_ai_answer_timeout_from_text(const char *text);
/* The seconds an AIToolTimeout or XWPE_AI_TOOL_TIMEOUT value names: only a
 * whole string of digits from 1 to WPE_AI_TOOL_TIMEOUT_MAX counts, so "30s",
 * "-5", an empty value and "99999999" keep the default.  A mistyped value then
 * never removes the bound and never becomes a deadline the editor's own
 * arithmetic wraps. */
int   wpe_ai_tool_timeout_from_text(const char *text);

/* ----- the model's window and the room it may answer in ------------------- */
/* The window a request to a local model is sized for when neither the model
 * nor AIContextTokens says otherwise (tokens).  Ollama's own default is 4096,
 * which silently cuts a prompt the assistant composed for a larger one. */
#define WPE_AI_CTX_DEFAULT        32768
/* The most tokens one reply may run to unless AIMaxOutputTokens says otherwise. */
#define WPE_AI_OUTPUT_DEFAULT     4096
/* The room left for the reply's own framing when the window is split between
 * the prompt and the answer (tokens). */
#define WPE_AI_CTX_SAFETY         1024
/* The smallest AIContextTokens that is used (tokens); a smaller value is
 * ignored, as is one that leaves no input room beside AIMaxOutputTokens. */
#define WPE_AI_CTX_MIN            2048
/* The least an Edit or a completion may be given to answer in (tokens). */
#define WPE_AI_OUTPUT_FLOOR       256
/* How long the server keeps the model loaded after the last request. */
#define WPE_AI_KEEP_ALIVE_DEFAULT "30m"
/* Bytes per token the room for an answer is estimated with, before a reply
 * has taught the real figure. */
#define WPE_AI_BYTES_PER_TOKEN    3
/* The most a reply may be given to run to when a cut one is asked again, and
 * how many times one turn, and one run, may ask again before the run ends
 * saying the task is too large for the window. */
#define WPE_AI_OUTPUT_MAX         16384
#define WPE_AI_CUT_RETRIES_TURN   2
#define WPE_AI_CUT_RETRIES_RUN    3
/* AIContextTokens, AIMaxOutputTokens: tokens; 0 for the context means "the
 * model's own window, or WPE_AI_CTX_DEFAULT". */
extern int   e_ai_context_tokens;
extern int   e_ai_max_output;
/* What to raise when a task does not fit the window of @model: the user's own AIContextTokens when that
 * is the smaller, llama-server's -c when the server's list says llama.cpp, else the server's context size. */
const char *wpe_ai_window_raise_words(const char *model);/* AIKeepAlive and AITemperature as typed ("30m", "300", "-1", "0.2"); NULL, or
 * a value the server would not accept, means the default (and, for the
 * temperature, the one that suits the kind of request). */
extern char *e_ai_keep_alive;
extern char *e_ai_temperature;
/* AIThink: whether a model that can think is asked to.  auto thinks for a chat
 * and a multi-file plan and not for a tool turn, edit or completion (a tool
 * turn that thinks first is slow and gains little); on and off force it.  A
 * model that does not report the capability is never sent the field. */
enum { WPE_AI_THINK_AUTO = 0, WPE_AI_THINK_ON = 1, WPE_AI_THINK_OFF = 2 };
extern int   e_ai_think;
/* The setting a name or an xwperc value stands for; anything unknown is auto. */
int          wpe_ai_think_from_name(const char *name);
const char  *wpe_ai_think_name(int think);
int   wpe_ai_tokens_from_text(const char *text, int fallback);
/* The window one request is sized for: the smaller of the model's own (known
 * once wpe_ai_profile_start answered) and AIContextTokens, or the default.
 * Every mode sends this same value, so the server never reloads the model. */
int   wpe_ai_window_tokens(void);
/* The same for a named model (a fallback), NULL meaning the configured one. */
int   wpe_ai_window_of_model(const char *model);
/* 1 when the server itself told @model's window (a profile was read), else 0:
 * only such a window is trusted to move a task to another model. */
int   wpe_ai_window_measured(const char *model);
/* True when a header should name the window: Ollama always, any other
 * backend only when the user set AIContextTokens. */
int   wpe_ai_window_known(void);
/* "32k" for a window of 32768 tokens, into @buf. */
void  wpe_ai_tokens_short(int tokens, char *buf, size_t n);

/* wpe_ai_usage, what a server said about one reply, is in we_ai_usage.h. */

/* The words that make a `claude` of ours read the user's own settings only (never the folder's), added
   at @a of @argv; returns where the next word goes.  The chat's `claude -p` and the hosted engine both
   take them from here. */
int wpe_ai_cli_user_settings(char **argv, int a);

/* How long a task waits for the server to tell the model's window before it
 * starts without it.  A server answers in a few milliseconds; one that does
 * not must not hold the user's request, and keys typed during the wait would
 * miss the prompt.  When the wait runs out the model is sized with
 * AIContextTokens or the default for the rest of the session: the window is
 * read once per model and never changes afterwards, because a server reloads a
 * model whose window changes. */
#define WPE_AI_PROFILE_WAIT_MS    250
/* The model's own facts, read once from the server before the first request. */
typedef void (*wpe_ai_profile_fn)(int window, const char *why, void *ud);
typedef struct wpe_ai_profile_get wpe_ai_profile_get;
/* Ask an Ollama server for the window of the current model (POST /api/show)
 * on the editor's loop.  done(window, why, ud) is called once, from the loop:
 * window is the model's context length in tokens or 0 when it did not say.
 * Another backend, or a model already asked about, calls done at once and
 * returns NULL.  Return: the pending ask, or NULL. */
wpe_ai_profile_get *wpe_ai_profile_start(wpe_ai_profile_fn done, void *ud);
/* The same for the model @named (the fallback's window, read at launch), waiting @wait_ms for the answer.  The
 * fallback is asked once and its answer decides whether a task can move to it for the rest of the session, so it is
 * given a longer wait than the model a prompt waits for. */
#define WPE_AI_PROFILE_FALLBACK_WAIT_MS 3000
wpe_ai_profile_get *wpe_ai_profile_start_for(const char *named, int wait_ms, wpe_ai_profile_fn done, void *ud);
void  wpe_ai_profile_cancel(wpe_ai_profile_get *p);
/* After a reply: is the model held partly on the CPU?  Reads GET /api/ps once
 * per model; done(size, size_vram, ud) is called once, from the loop, only
 * when the server gave both figures. */
typedef void (*wpe_ai_placement_fn)(long size, long size_vram, void *ud);
void  wpe_ai_placement_check(wpe_ai_placement_fn done, void *ud);

/* Where the project's instructions file (.xwpe-ai.md, else AGENTS.md, in the
 * working directory) is folded into the prompt: the AIProjectInstructions key,
 * overridable with XWPE_AI_PROJECT_INSTRUCTIONS.  agent, the default: the
 * Agent, the Multi-file edit and Build & fix carry it, and the chat carries it
 * from the turn in which it first uses a tool; all: every chat turn as well;
 * off: never.  The file exists for work that acts on the repository; on the
 * current file it is context spent for nothing, a tenth of a local model's
 * window.  Any other name reads as agent. */
enum { WPE_AI_PROJECT_AGENT = 0, WPE_AI_PROJECT_ALL = 1, WPE_AI_PROJECT_OFF = 2 };
extern int   e_ai_project_scope;
int          wpe_ai_project_scope_from_name(const char *name);
const char  *wpe_ai_project_scope_name(int scope);

/* How many bytes of the instructions file the prompt carries: the
 * AIProjectInstructionsMax key, overridable with
 * XWPE_AI_PROJECT_INSTRUCTIONS_MAX.  Unnamed, the bound is an eighth of the
 * model's window and never less than the number below; the pane line that reports a cut names the
 * key.  The buffers are allocated from the bound, so the cap only keeps a
 * mistyped value from asking for memory no instructions file needs. */
#define WPE_AI_PROJECT_MAX_DEFAULT 4095
#define WPE_AI_PROJECT_MAX_CAP     65536
extern int   e_ai_project_max;
/* Where the user named the bound (bits): whether he did is known from where, not from the number, so a
   4095 he wrote is a bound and the same number from no one is the default. */
#define WPE_AI_NAMED_FILE 1
#define WPE_AI_NAMED_ENV  2
extern int   e_ai_project_max_named;
/* The bytes a configuration value names; a value that is not a positive
 * number gives the default, one above the cap gives the cap. */
int          wpe_ai_project_max_from_text(const char *text);

/* Run a shell command; capture bounded stdout+stderr (malloc'd, never NULL on
 * a spawn failure -- returns a short note instead).  The command runs in a
 * session of its own, so it cannot reach the editor's screen, and is ended
 * after e_ai_tool_timeout seconds (TERM, then KILL).
 *
 * One face per kind of command, because the kind decides what the command is
 * given (we_contain.h): its environment, its limits.  A caller names its kind
 * by the function it calls; there is no face that takes none.
 *   _git_status:  the checkpoint's and the review's git reads and reverts;
 *   _git_commit:  the review's stage and commit, hooks off; @signing
 *                 (WPE_CONTAIN_SIGN_*) shows the agent a signed commit
 *                 reaches: the ssh agent's socket, or gpg's folder and agent;
 *   _git_hooks:   the user's hooks at `c`, in a private copy;
 *   _hook:        the post-edit hook.
 * The _status faces also hand back the command's exit status (0 = success, a
 * shell-style 128+signal when it was killed, 127 when it could not start),
 * for a caller that must know whether the command did its job. */
char *wpe_ai_run_capture_git_status(const char *cmd, int *status);
/* The review's question to git, what it reads and runs: a short time limit, and
 * no override of the hooks folder.  @user_files: 1 outside any repository, to list
 * the user's own config files; 0 inside one, in the git view. */
#define WPE_AI_FACTS_TIMEOUT_S 10
char *wpe_ai_run_capture_git_facts_status(const char *cmd, int *status, int user_files);
char *wpe_ai_run_capture_git_commit_status(const char *cmd, int *status, int signing);
/* Append the "(output cut at N bytes)" line to a result that was cut at
 * WPE_AI_TOOL_OUT_MAX.  Takes the malloc'd result and its length; returns the
 * (possibly reallocated) result, or the input unchanged when memory is short. */
char *wpe_ai_tool_result_mark_cut(char *result, size_t len);

/* A command's output longer than WPE_AI_TOOL_OUT_MAX reaches the model as its
 * head, a note and its tail (a test runner's verdict is on its last line), and
 * the whole of it, up to WPE_AI_SPILL_BYTES_MAX, is kept in a private file of
 * the editor's state folder under a number the note gives.  The model asks for
 * the middle with read_result <n>[:<from>-<to>].  Only the newest
 * WPE_AI_SPILL_MAX_FILES are kept; Clear conversation takes them all away. */
#define WPE_AI_SPILL_BYTES_MAX (4 * 1024 * 1024)
#define WPE_AI_SPILL_MAX_FILES 200
/* The kept result number @n of the conversation in use (malloc'd, @len bytes), NULL when there is none
 * by that number: a model can only read what its own folder's conversation kept, never a path. */
char *wpe_ai_spill_read(long n, size_t *len);
/* The place the kept result number @n came from ("file a.c"), or "" when it is not known. */
const char *wpe_ai_spill_origin(long n);
/* How many results the conversation in use has kept (the number of the last one). */
long  wpe_ai_spill_count(void);
/* Single-quote one argument for /bin/sh -c, so a path with a space or a
 * quote in it reaches a command as the one argument it is. */
void  wpe_ai_shell_quote(char *dst, size_t sz, const char *src);
/* The same, but 0 only when all of src fits in dst; -1 and nothing cut when
 * it does not. */
int   wpe_ai_shell_quote_whole(char *dst, size_t sz, const char *src);
/* One shell word of any length, in memory of its own (free it); NULL when
 * memory ran out. */
char *wpe_ai_shell_quote_dup(const char *src);
/* The most plain parts a command line is split into. */
#define WPE_AI_SHELL_PARTS_MAX 32
/* Which plain part of the command line (split at &&, ; and newline) says exactly these words, or -1 when none
 * does, when two do, or when the line holds anything the shell would read in another way. */
int   wpe_ai_shell_plain_part(const char *line, int argc, char *const *argv);
/* The room a path of any length the editor holds needs once quoted for the
 * shell: a quote inside it is written as four bytes, and the closing quote
 * and the end of the text come on top.  Every command that names a path
 * quotes it into a buffer of this size with wpe_ai_shell_quote_whole. */
#define WPE_AI_QUOTE_GROWTH 4
#define WPE_AI_QUOTE_SLACK  5
#define WPE_AI_QUOTED_PATH_SIZE (WPE_AI_QUOTE_GROWTH * WPE_PATH_SIZE + WPE_AI_QUOTE_SLACK)

/* A command run for a tool step, its result handed back on the editor's loop:
 * the editor takes keys while it runs.  The command runs in a session of its
 * own, so it cannot reach the editor's screen; after timeout_s seconds its
 * group gets SIGTERM, and SIGKILL after the children's grace.  @done gets the
 * malloc'd result (bounded, the cut note, or the timeout line), the status in
 * a shell's terms and whether the bound fired, once.  NULL when the command
 * could not be started (nothing runs, @done never comes). */
typedef struct wpe_ai_capture wpe_ai_capture;
typedef void (*wpe_ai_captured_fn)(char *result, int status, int timed_out, void *ud);
/* @with_net: the command has the network the web switch gives (the open one with the switch on); 0 closes it, as it
   is when the switch is off; WPE_AI_NET_THIS_COMMAND opens it for this command, whatever the switch says. */
#define WPE_AI_NET_THIS_COMMAND 2
wpe_ai_capture *wpe_ai_capture_start_tool(const char *cmd, int timeout_s, int with_git, int with_net,
                                          wpe_ai_captured_fn done, void *ud);
/* Esc or the task's end: the command is ended, @done never comes. */
void  wpe_ai_capture_cancel(wpe_ai_capture *c);
/** wpe_ai_capture_holds_web - Does a running command of a tool still have the network the web switch gave it? */
int   wpe_ai_capture_holds_web(const wpe_ai_capture *c);
/**
 * wpe_ai_capture_end_with - End a running command, its whole group, and go on: @done still comes.
 * @c: the run; @result: what @done is given instead of the command's output, a string that outlives the run.
 */
void  wpe_ai_capture_end_with(wpe_ai_capture *c, const char *result);
/* @watch is told when a tool's command or an edit hook begins (1) and when it is over (0); NULL for nobody. */
void  wpe_ai_capture_watch_runs(void (*watch)(int begins));
/* The process number of the command's leader, kept so the owner of the children can be asked
   (wpe_child_rest_gone) whether it and its group have ended after the capture was cancelled; 0 for none. */
int   wpe_ai_capture_leader(const wpe_ai_capture *c);
/* Ask to be told, once, when a run that is cancelled has nothing left holding its output (end of file of the
   pipe every program of the command inherits).  Called at once when the output had ended already.  The call
   may come from the loop's descriptors: it only asks for work, it starts nothing. */
void  wpe_ai_capture_on_gone(wpe_ai_capture *c, void (*fn)(void *ud), void *ud);

/* The waiting box (we_ai_ui.c): the title, one body row and the key row on the border, three rows in all.
 * It reads no key.  The caller says the body again as it changes, lays the box out again after a resize
 * and closes it, which puts the saved screen back.  It keeps no window: the one on top is asked for each
 * time.  open returns NULL when memory is short or no window is open. */
struct wpe_ai_wait_box;
struct wpe_ai_wait_box *wpe_ai_wait_box_open(const char *title, const char *body, const char *hint);
void wpe_ai_wait_box_say(struct wpe_ai_wait_box *b, const char *body);
void wpe_ai_wait_box_relayout(struct wpe_ai_wait_box *b);
void wpe_ai_wait_box_close(struct wpe_ai_wait_box *b);

/* The user's hooks at `c`, in a private copy (see _git_hooks above), run on the loop as a tool step is.
 * Its output is kept as a ring of the LAST WPE_AI_HOOK_SAID_MAX bytes and never written to the disk;
 * @done gets those bytes whatever the end (a timeout keeps them too, timed_out says it).  The bytes that
 * fell out of the ring are WPE_AI_HOOK_SAID_MAX's complement, said by wpe_ai_capture_dropped() inside @done. */
#define WPE_AI_HOOK_SAID_MAX (256 * 1024)
/* @own: the user asked for his own network and his home to read, for this one run. */
wpe_ai_capture *wpe_ai_capture_start_hooks(const char *cmd, int timeout_s, int own, wpe_ai_captured_fn done, void *ud);
/* The user's edit hook (AIEditHook) on a file, run on the loop: the editor takes keys while it runs.
 * @done gets the first bytes of its output, its status and whether the bound fired, once; NULL when it
 * could not be started.  wpe_ai_capture_cancel ends it and @done never comes. */
wpe_ai_capture *wpe_ai_capture_start_hook(const char *cmd, int timeout_s, wpe_ai_captured_fn done, void *ud);
size_t wpe_ai_capture_dropped(void);
/* Inside @done: 1 when the command left a job running whose output from now on is read and dropped. */
int wpe_ai_capture_left_job(void);
/* Why the last start that returned NULL did not start: ECANCELED when Esc (or the editor's end) stopped the
 * check of the index before the command, ETIMEDOUT when that check ran out of time, else another errno.  Read
 * right after the NULL; 0 after a start that ran. */
int wpe_ai_capture_start_errno(void);

/* Effective config (defaults baked in so an EMPTY config file just works).
 * Persisted in the Programming section as AIBackend/AIEndpoint/AIModel and
 * overridable at run time by XWPE_AI_BACKEND / _ENDPOINT / _MODEL. */
extern int   e_ai_backend;    /* one of the enum values; default OLLAMA        */
extern char *e_ai_endpoint;   /* base URL; default http://localhost:11434      */
extern char *e_ai_model;      /* model name; "" => auto-pick first from server */
extern char *e_ai_model_fallback; /* retried once when the primary model fails (or NULL) */
extern char *e_ai_edit_hook;      /* command run on a file after an AI edit (or NULL) */
extern char *e_ai_host_command;   /* agent-host CLI, e.g. "claude"/"aider" (or NULL => claude) */
extern char *e_ai_read_roots;     /* extra directories the assistant may read, colon separated (or NULL) */
/* Which host adapter parses the CLI's output: stream-json (Claude Code) or a
   plain "prompt in -> text out" CLI whose stdout is rendered as the answer. */
#define WPE_AI_HOST_ADAPTER_CLAUDE 0
#define WPE_AI_HOST_ADAPTER_TEXT   1
extern int   e_ai_host_adapter;
extern char *e_ai_cafile;     /* extra CA/self-signed cert to trust; NULL=system */
extern char *e_ai_search_url; /* web_search URL template, "%s" = query; NULL=default */

/* Named OpenAI-compatible provider profiles the user can switch between (Groq,
 * OpenRouter, a local bridge, ...).  Each carries its own endpoint, model and CA
 * file; its API key lives in ~/.config/xwpe/openai-api-key-<name> (falling back
 * to the generic key).  e_ai_provider is the active profile name, or NULL for an
 * ad-hoc endpoint typed straight into the dialog. */
struct wpe_ai_provider { char *name, *endpoint, *model, *cafile; int backend; };  /* WPE_AI_OLLAMA or _OPENAI */
extern char *e_ai_provider;
/* The longest provider name the configuration carries.  Also the width of the
 * name labels in the provider picker. */
#define WPE_AI_PROVIDER_NAME_MAX 79
/* True when a typed name can be stored: non-empty, within the limit, and
 * without '|' (the field separator of the AIProvider line in xwperc) or '/'
 * (the key file is named openai-api-key-<name>, so '/' would make a path). */
int         wpe_ai_provider_name_usable(const char *name);
extern char *e_ai_key;        /* session OpenAI key from the dialog; NULL=use files */
/* The address e_ai_key was typed for: it is sent to that server only (NULL: none was noted). */
extern char *e_ai_key_for;
/* e_ai_key was typed for the Claude API: it is no OpenAI-compatible server's, and it is saved as Claude's. */
extern int   e_ai_key_claude;
/** wpe_ai_key_to_keep - The OpenAI-compatible key that may go to @endpoint under @provider and may be written to
 * a file: the stored one, and with @with_typed the one typed this session first; never the variable's, which the
 * user keeps out of files.  free it; NULL if none may. */
char       *wpe_ai_key_to_keep(const char *provider, const char *endpoint, int with_typed);
/** wpe_ai_openai_variable_set - Does OPENAI_API_KEY, or the file it names, give a key? */
int         wpe_ai_openai_variable_set(void);
/** wpe_ai_key_held_tell - After a question was sent: say in the pane, once an address, that a key stayed behind. */
void        wpe_ai_key_held_tell(void);
/** wpe_ai_note_ok - Ok in Options > AI: the address shown is the one OPENAI_API_KEY may go to from now on. */
void        wpe_ai_note_ok(void);
/** wpe_ai_provider_forget - Take the profile @name out of the list, as after a save of it that failed. */
void        wpe_ai_provider_forget(const char *name);
/* Write a key for <config folder>/openai-api-key[-<provider>] (or anthropic-api-key when @claude) with the
 * server @address it is for, beside its place, readable by you alone.  0, or -1 with @o saying why (no home
 * folder, a link or another user's file in the way).  See wpe_write_own_aside_make. */
WPE_WRITE_RESULT int wpe_ai_key_aside_make(WpeWriteAside *a, int claude, const char *provider, const char *key,
                                           const char *address, WpeWriteOutcome *o);
/** wpe_ai_cfg_marks - Which saved settings a variable of the environment still covers, one bit each. */
unsigned    wpe_ai_cfg_marks(void);
/** wpe_ai_cfg_marks_put_back - A save that did not happen: the covered settings are covered as before. */
void        wpe_ai_cfg_marks_put_back(unsigned marks);
/* Read the stored key file for a provider (NULL => generic) or for Claude; NULL if none. */
char       *wpe_ai_read_key_file(int claude, const char *provider);
/** wpe_ai_key_file_lacks_address - Is there a key file @leaf that does not name its server itself? */
int         wpe_ai_key_file_lacks_address(const char *leaf);
int         wpe_ai_provider_count(void);
const struct wpe_ai_provider *wpe_ai_provider_get(int i);
const struct wpe_ai_provider *wpe_ai_provider_find(const char *name);
void        wpe_ai_provider_set(const char *name, const char *endpoint,
                                const char *model, const char *cafile, int backend);

int         wpe_ai_backend_from_name(const char *name);
const char *wpe_ai_backend_name(int backend);
/* The ports model servers usually take on this machine: llama.cpp (and Strata) 8080, LM Studio 1234, vLLM 8000,
 * Ollama 11434, OmniRoute 20128. */
#define WPE_AI_LOCAL_PORTS 5
extern const int wpe_ai_local_ports[WPE_AI_LOCAL_PORTS];
/* 1 when @url names this machine by its loopback (localhost, 127.x, ::1); nothing is resolved to tell. */
int wpe_ai_address_local(const char *url);
/* The protocol to try first at @url, an address no server has answered at yet: WPE_AI_OPENAI for one that ends in
 * /v1 or is a usual port of such a server here, WPE_AI_OLLAMA for Ollama's port on another machine, else
 * @otherwise.  The list of models then tells for sure (wpe_ai_list_models_start). */
int wpe_ai_protocol_guess(const char *url, int otherwise);
/* The server at the Endpoint answered in e_ai_backend: the protocol of that address is known in this session. */
void wpe_ai_protocol_learnt(void);
/* The user confirmed the Endpoint and e_ai_backend: unless that protocol is known or the address says it, the
 * first request asks for the list of models before it goes out, so that a guess never sends it the wrong way. */
void wpe_ai_protocol_guessed(void);
/* 1 while the protocol of the Endpoint is such a guess; _settled: it has been asked for, whatever came of it. */
int  wpe_ai_protocol_is_guess(void);
void wpe_ai_protocol_guess_settled(void);
/* The address Ollama is asked at in place of @url (free it): without a path that is exactly /v1, or the local
 * server for another provider's address with a path (@left_over); NULL to keep @url.  @why: what was done. */
char *wpe_ai_ollama_address(const char *url, int left_over, const char **why);

/* True when the assistant is on for this session: XWPE_AI_ENABLE=1 in the
 * environment, else the ED_AI_ENABLE edopt bit on the desktop (the saved
 * toggle).  The effective state, which the Options dialog's Enable box shows. */
int  wpe_ai_enabled(void);

/* Apply built-in defaults + XWPE_AI_* env overrides over whatever the config
 * file loaded.  Call once at startup, after the config file has been read. */
void wpe_ai_config_init(void);

/* ----- what the file carries vs. what the session uses ------------------- */
/* The xwperc keys an XWPE_AI_* variable can shadow for one session.  The
 * file's own value of each is kept apart from the effective e_ai_* global, so
 * Save Options never turns a one-session override into configuration: the
 * writer gets the file's value for a key the environment still shadows, and
 * the effective value once the user has changed that key in the dialog. */
enum wpe_ai_cfg_key {
  WPE_AI_CFG_BACKEND = 0,     /* AIBackend     <- XWPE_AI_BACKEND      (int)    */
  WPE_AI_CFG_POLICY,          /* AIPolicy      <- XWPE_AI_POLICY       (int)    */
  WPE_AI_CFG_ENDPOINT,        /* AIEndpoint    <- XWPE_AI_ENDPOINT     (string) */
  WPE_AI_CFG_MODEL,           /* AIModel       <- XWPE_AI_MODEL        (string) */
  WPE_AI_CFG_CAFILE,          /* AICAFile      <- XWPE_AI_CAFILE       (string) */
  WPE_AI_CFG_AGENT_ENGINE,    /* AIAgentEngine <- XWPE_AI_AGENT_ENGINE (int)    */
  WPE_AI_CFG_HOST_ADAPTER,    /* AIHostAdapter <- XWPE_AI_HOST_ADAPTER (int)    */
  WPE_AI_CFG_SEARCH_URL,      /* AISearchURL   <- XWPE_AI_SEARCH_URL   (string) */
  WPE_AI_CFG_TOOL_TIMEOUT,    /* AIToolTimeout <- XWPE_AI_TOOL_TIMEOUT (int)    */
  WPE_AI_CFG_ANSWER_TIMEOUT,  /* AIAnswerTimeout <- XWPE_AI_TIMEOUT    (int)    */
  WPE_AI_CFG_PROJECT_SCOPE,   /* AIProjectInstructions <- XWPE_AI_PROJECT_INSTRUCTIONS (int) */
  WPE_AI_CFG_PROJECT_MAX,     /* AIProjectInstructionsMax <- XWPE_AI_PROJECT_INSTRUCTIONS_MAX (int) */
  WPE_AI_CFG_WEB,             /* AIWeb         <- XWPE_AI_WEB          (int)    */
  WPE_AI_CFG_CONTEXT_TOKENS,  /* AIContextTokens <- XWPE_AI_CONTEXT_TOKENS (int) */
  WPE_AI_CFG_MAX_OUTPUT,      /* AIMaxOutputTokens <- XWPE_AI_MAX_OUTPUT_TOKENS (int) */
  WPE_AI_CFG_KEEP_ALIVE,      /* AIKeepAlive   <- XWPE_AI_KEEP_ALIVE   (string) */
  WPE_AI_CFG_TEMPERATURE,     /* AITemperature <- XWPE_AI_TEMPERATURE  (string) */
  WPE_AI_CFG_STALL_LIMIT,     /* AIStallLimit <- XWPE_AI_STALL_LIMIT (int)      */
  WPE_AI_CFG_AGENT_MAX_STEPS, /* AIAgentMaxSteps <- XWPE_AI_AGENT_MAX_STEPS (int) */
  WPE_AI_CFG_THINK,           /* AIThink <- XWPE_AI_THINK (int: WPE_AI_THINK_*) */
  WPE_AI_CFG_STALL_NOTICE,    /* AIStallNotice <- XWPE_AI_STALL_NOTICE (int)    */
  WPE_AI_CFG_STALL_POLICY,    /* AIStallPolicy <- XWPE_AI_STALL_POLICY (int: WPE_AI_LIVE_POLICY_*) */
  WPE_AI_CFG_TOOL_FORM,       /* AIToolForm <- XWPE_AI_TOOL_FORM (int: WPE_AI_TOOL_FORM_*) */
  WPE_AI_CFG_KEYS
};
/* The value Save Options writes for a key (int keys / string keys; a string
 * key answers "" when it has no value). */
int         wpe_ai_cfg_int_to_save(enum wpe_ai_cfg_key key);
const char *wpe_ai_cfg_str_to_save(enum wpe_ai_cfg_key key);
/* The user changed this key in the dialog: from now on its effective value is
 * what the file should carry, environment override or not. */
void        wpe_ai_cfg_user_changed(enum wpe_ai_cfg_key key);

/* True when the model name is one the Claude backends accept (a CLI alias or a
 * claude-* id); false for a model from another backend.  wpe_ai_normalize_model
 * drops a model incompatible with the active backend (Claude only -- Ollama /
 * OpenAI take any name), resetting it to the backend default. */
int  wpe_ai_model_is_claude(const char *m);
void wpe_ai_normalize_model(void);
/* The model the last normalize set aside (malloc'd, the caller frees), once;
 * NULL when none was.  The chat names it in the pane. */
char *wpe_ai_take_dropped_model(void);

/* ----- observability ----------------------------------------------------- */
/* Append one line to $XWPE_AI_TRACE, if set (same idiom as XWPE_UI_TRACE).    */
void wpe_ai_trace(const char *fmt, ...) WPE_FMT_PRINTF(1, 2);

/* ----- chat request model ------------------------------------------------ */
typedef struct { const char *role; const char *content; } wpe_ai_msg;
/* What a message carries besides its text when the run uses native tool calls:
 * an assistant message the call the server sent (its id, name and arguments,
 * as sent), a message that answers a call the id of that call.  NULL fields
 * mean a plain message.  One entry per message of a request. */
typedef struct {
 const char *call_id;
 const char *call_name;
 const char *call_args;
 const char *result_id;
} wpe_ai_part;
/* What a request is for: it picks the sampling temperature (a chat may wander,
 * a tool turn or an edit must not) and the room the answer is given (an Edit
 * returns the whole file). */
enum { WPE_AI_REQ_CHAT = 0, WPE_AI_REQ_TOOL, WPE_AI_REQ_EDIT, WPE_AI_REQ_COMPLETE,
       WPE_AI_REQ_PLAN };
typedef struct {
 const char       *model;      /* NULL/"" => use e_ai_model                    */
 const wpe_ai_msg *msgs;       /* conversation so far (system first, then turns)*/
 int               nmsgs;
 int               mode;       /* WPE_AI_REQ_*                                 */
 int               max_output; /* tokens the reply may run to; 0 = AIMaxOutputTokens
                                  (a run that asked again after a cut raises it) */
 const wpe_ai_part *parts;     /* one per message, or NULL: no native calls      */
 int               tools;      /* 1: send the tools array (OpenAI shape only)     */
} wpe_ai_req;

/* ----- reachability / models (zero-config plug-and-play) ----------------- */
/* Is the backend there at all?  For the HTTP backends a TCP connect on the
 * editor's loop, bounded by WPE_AI_REACH_DEADLINE_MS; the mock and the claude
 * CLI answer at once.  Returns WPE_AI_REACH_OK or _FAILED (the reason in
 * errbuf, with what to do: "Ollama not reachable at ... - is it running? (try
 * `ollama serve`)"), or _PENDING with *out set: done(ok, why, ud) is then
 * called once from the loop, why worded the same way, unless
 * wpe_ai_preflight_cancel comes first. */
enum { WPE_AI_REACH_FAILED = -1, WPE_AI_REACH_PENDING = 0, WPE_AI_REACH_OK = 1 };
typedef void (*wpe_ai_reached_fn)(int ok, const char *why, void *ud);
typedef struct wpe_ai_reach wpe_ai_reach;
int  wpe_ai_preflight_start(int backend, wpe_ai_reached_fn done, void *ud,
                            wpe_ai_reach **out, char *errbuf, size_t errsz);
void wpe_ai_preflight_cancel(wpe_ai_reach *r);

/* A web page for the built-in agent's web_fetch and web_search tools, read on
 * the editor's loop: a model with no web tool of its own (Ollama, or a
 * Groq/Lumo endpoint reached over the plain OpenAI protocol) can still read a
 * page the user points it at, via the same TLS HTTP client the backends use.
 * done(page, why, ud) is called once, from the loop: page is the body bounded
 * to maxbytes (malloc'd, the callee frees it; a >= 400 status comes as content
 * prefixed with "(HTTP nnn)"), or NULL with the reason in why ("timed out"
 * after WPE_AI_WEB_DEADLINE_MS).  start returns NULL with the reason in errbuf
 * when the fetch could not begin (done is then never called); cancel gives it
 * up and done is not called. */
typedef void (*wpe_ai_page_fn)(char *page, const char *why, void *ud);
typedef struct wpe_ai_fetch wpe_ai_fetch;
wpe_ai_fetch *wpe_ai_web_fetch_start(const char *url, size_t maxbytes,
                                     wpe_ai_page_fn done, void *ud,
                                     char *errbuf, size_t errsz);
void          wpe_ai_web_fetch_cancel(wpe_ai_fetch *f);

/* ----- the models a backend offers ----------------------------------------- */
/* The most names a backend lists without asking a server (an endpoint's own
 * list has no such bound: it is as long as the reply). */
#define WPE_AI_MODELS_MAX 32
/* wpe_ai_list_models_now / wpe_ai_ensure_model_now: the list is the server's. */
#define WPE_AI_LIST_ONLINE (-2)
/* A listing's count when no HTTP answer came: nothing listens, or what does is silent or speaks something else. */
#define WPE_AI_LIST_SILENT (-3)
/* Does a listing's reason say the server asked for a key (HTTP 401 or 403)? */
int wpe_ai_listing_wants_key(const char *why);

/* The names a backend offers without asking a server (mock: one; the Claude
 * backends: their aliases), into names[0..max) as malloc'd strings.  Returns
 * the count, or WPE_AI_LIST_ONLINE for Ollama and OpenAI-compatible, whose
 * lists come from the endpoint (wpe_ai_list_models_start). */
int  wpe_ai_list_models_now(int backend, char **names, int max);

/* Ask the endpoint for its models (Ollama /api/tags, OpenAI /v1/models) on the
 * editor's loop, bounded by WPE_AI_LIST_DEADLINE_MS.  done(n, names, why, ud)
 * is called once, from the loop: names[0..n) are valid for the call only; n is
 * -1 with the reason in why ("HTTP 401 from host:port: ...", "no answer from
 * host:port within 5 s"), or WPE_AI_LIST_SILENT, also with the reason, when
 * nothing at the address answered in HTTP.  start returns NULL with the reason in errbuf when
 * the listing could not begin (a refused local connect); done is then never
 * called.  cancel gives it up and done is not called. */
typedef void (*wpe_ai_models_fn)(int n, char **names, const char *why, const char *maker, void *ud);
typedef struct wpe_ai_listing wpe_ai_listing;
/* @endpoint NULL asks the server the settings name, with the user's key, for up to WPE_AI_LIST_DEADLINE_MS.  When
 * its answer shows that it speaks the other protocol (Ollama's or the OpenAI shape), the same address is asked in
 * that one, and e_ai_backend is the protocol it answered in when done is called.
 * A given @endpoint (a base URL such as http://127.0.0.1:8080/v1, of the OpenAI shape) is asked for its
 * models without the user's key and for up to WPE_AI_FIND_DEADLINE_MS: a server found on this machine is
 * never sent a key that belongs to another.  @maker, in done, names what the server's list says it is
 * ("llama.cpp", "vLLM", "LM Studio", "Ollama") and is "" when it says nothing. */
wpe_ai_listing *wpe_ai_list_models_start(int backend, const char *endpoint, wpe_ai_models_fn done, void *ud,
                                         char *errbuf, size_t errsz);
void            wpe_ai_list_models_cancel(wpe_ai_listing *l);

/* 1 while the endpoint is, letter for letter, the address a configuration that never named one holds.  The
 * configuration file writes that address on every save, so its text is what tells it apart, not where it was
 * read from.  What the user gets: an address he wrote himself, also this machine's in another spelling, is
 * taken as his and never replaced by a search. */
int  wpe_ai_endpoint_untouched(void);

/* Must a request learn the backend's models first?  1 when AIModel is empty
 * and the backend needs one named (the claude CLI picks its own). */
int  wpe_ai_model_missing(void);
/* Make the best of names[0..n) the session's model (a code model first, then
 * the larger).  0, or -1 with the reason in errbuf when n <= 0 (an empty
 * errbuf gets "No Ollama models found ... ollama pull ...", or "no models
 * available"). */
int  wpe_ai_take_model(char **names, int n, char *errbuf, size_t errsz);
/* The same for a backend whose list needs no server: 0 when the model is
 * set (or was already), -1 with the reason, WPE_AI_LIST_ONLINE when the
 * server must be asked first. */
int  wpe_ai_ensure_model_now(char *errbuf, size_t errsz);

/* ----- streaming chat ---------------------------------------------------- */
typedef struct wpe_ai_stream wpe_ai_stream;

/* Connect + POST; returns an in-flight stream (fd ready for the fd-loop) or
 * NULL with a reason in errbuf. */
wpe_ai_stream *wpe_ai_stream_start(const wpe_ai_req *req, char *errbuf, size_t errsz);
int   wpe_ai_stream_fd(wpe_ai_stream *st);
/* The poll() events to watch the fd for now: POLLOUT while the connect or the
 * TLS handshake waits to write, else POLLIN.  Re-read after every pump. */
int   wpe_ai_stream_events(wpe_ai_stream *st);
/* True once the server let the deadline (connect, handshake, first byte) pass
 * without a byte: the next pump fails with "no answer from host:port ...". */
int   wpe_ai_stream_overdue(wpe_ai_stream *st);
/* 1 when the stream ended because AIStallLimit seconds passed without a byte. */
int   wpe_ai_stream_stalled(const wpe_ai_stream *st);
/* Why the open or the wait failed (host:port and the reason), or NULL when
 * the stream failed some other way (the peer hung up mid-answer). */
const char *wpe_ai_stream_transport_error(wpe_ai_stream *st);
/* The editor cannot watch the stream's fd: the next pump fails with @why. */
void  wpe_ai_stream_abandon(wpe_ai_stream *st, const char *why);
/* The same, for a stream the stall policy ends: the run's end reason reads
 * `stall`, as it does for AIStallLimit. */
void  wpe_ai_stream_abandon_stalled(wpe_ai_stream *st, const char *why);

/* What a wait says about itself (we_ai_live.c words it).  The phase
 * (WPE_AI_LIVE_PHASE_*) and the silence in milliseconds at @now
 * (wpe_http_now_ms()): from the end of the send until the first byte, then
 * from the last byte.  Read by the one function of we_ai_ui.c that drives
 * the notice, and nowhere else. */
int   wpe_ai_stream_phase(const wpe_ai_stream *st);
long  wpe_ai_stream_silence_ms(const wpe_ai_stream *st, long now);
/* The model the request named, the bytes of the request, the stream's own
 * number (a later stream never has an earlier one's), whether it is the test
 * backend, whether its command-line child still runs, and host:port. */
const char *wpe_ai_stream_model(const wpe_ai_stream *st);
long  wpe_ai_stream_request_bytes(const wpe_ai_stream *st);
long  wpe_ai_stream_id(const wpe_ai_stream *st);
int   wpe_ai_stream_is_test(const wpe_ai_stream *st);
int   wpe_ai_stream_child_alive(const wpe_ai_stream *st);
void  wpe_ai_stream_peer(const wpe_ai_stream *st, char *buf, size_t n);

/* One ask of the server what it is doing (Ollama's list of loaded models),
 * answered from the editor's loop: done is called once with the verdict
 * unless the probe is cancelled first, and the probe is freed after it.
 * NULL with *now set when it failed at once.  Only an Ollama backend can be
 * asked (wpe_ai_live_can_probe). */
typedef struct wpe_ai_live_probe wpe_ai_live_probe;
typedef void (*wpe_ai_live_probe_fn)(const wpe_ai_live_verdict *v, void *ud);
int   wpe_ai_live_can_probe(const wpe_ai_stream *st);
wpe_ai_live_probe *wpe_ai_live_probe_start(const wpe_ai_stream *st, wpe_ai_live_probe_fn done,
                                           void *ud, wpe_ai_live_verdict *now);
void  wpe_ai_live_probe_cancel(wpe_ai_live_probe *p);

/* Drain what is readable now (non-blocking).  For every new assistant text
 * delta, calls cb(delta, ud).  Sets *done=1 when the reply is complete.
 * Returns 0, or -1 on a transport error. */
int   wpe_ai_stream_pump(wpe_ai_stream *st,
                         void (*cb)(const char *delta, void *ud), void *ud,
                         int *done);
/* 1 when the turn's whole text is a thought (reasoning, thinking,
 * reasoning_content): what the pump then hands to cb is that thought, to be
 * shown and never acted on (no tool call, plan, new file or suggestion is
 * taken from it).  Valid while cb runs and after the turn is complete. */
int   wpe_ai_stream_thought_only(const wpe_ai_stream *st);
/* Did the turn's reply open with a think block (already taken out of what the sink was given)?  Then a
 * closing think tag later in it is text, not the end of a thought whose opening tag a server ate. */
int   wpe_ai_stream_had_block(const wpe_ai_stream *st);
/* The first tool call the server sent in the turn, read strictly (see
 * we_ai_toolwire.h), or how = WPE_NATIVE_NO_CALL when it sent none.  *out is
 * cleared first; free it with wpe_native_call_free.  Valid once the turn is
 * complete, before the stream is closed. */
void  wpe_ai_stream_native_call(const wpe_ai_stream *st, WpeNativeCall *out);
int   wpe_ai_stream_http_status(wpe_ai_stream *st);
/* What the finished stream's server said about the reply (the three backends
 * differ in where it sits).  *u is cleared first; u->have is 0 when the server
 * gave no figure.  Read it before the stream is freed. */
void  wpe_ai_stream_usage(const wpe_ai_stream *st, wpe_ai_usage *u);
/* True when the server stopped the reply at the output limit ("length" from
 * Ollama and OpenAI, "max_tokens" from Claude): what came is not the whole
 * answer and must never be acted on. */
int   wpe_ai_usage_is_cut(const wpe_ai_usage *u);
/* The room to ask a cut reply again with: twice @current (0 = AIMaxOutputTokens),
 * at most WPE_AI_OUTPUT_MAX; 0 when there is no more room to give. */
int   wpe_ai_output_room_after_cut(int current);
/* Human message if the finished stream carried an HTTP error; NULL when OK. */
char *wpe_ai_stream_error_message(wpe_ai_stream *st);
/* True when a completed stream reported a backend failure rather than a reply
 * (e.g. the claude CLI is not logged in); callers that write files or run tools
 * must refuse to act on it. */
int   wpe_ai_stream_had_error(wpe_ai_stream *st);
/**
 * wpe_ai_stream_holds_web - Was the program that answers this request started with the web?
 *
 * What the user gets: a reply that could still search or fetch is stopped when he switches the web off; one that
 * could not goes on.  Return: 1 for a CLI started with its web tools, else 0.
 */
int   wpe_ai_stream_holds_web(const wpe_ai_stream *st);
void  wpe_ai_stream_free(wpe_ai_stream *st);

/* ----- line diff (we_ai_diff.c) ----------------------------------------- */
/* Unified-style line diff of a -> b (space/-/+ prefixes).  A last line that has
 * no newline on one side and has one on the other is a changed line, and the
 * side that lacks it is followed by git's own row "\ No newline at end of
 * file".  Malloc'd; NULL on allocation failure.  Editor-free (unit-testable). */
char *wpe_ai_diff(const char *a, const char *b);

/* Does wpe_ai_diff give up on a and b (too many lines to compare), answering one summary
 * line instead of the changed lines?  The line counts of both texts are given back. */
int wpe_ai_diff_is_large(const char *a, const char *b, int *old_lines, int *new_lines);

/* What the split and the segments answer when memory ran short at any point:
 * no lines and no segments, never part of them. */
#define WPE_AI_DIFF_NO_MEMORY (-1)
/* Tests only: from the n-th allocation of the diff owner on, every one fails (0: none). */
void wpe_ai_diff_test_fail_allocs(int n);

/* Split text into its lines, the '\n' removed; a last line without '\n' still
 * counts.  *lines is a malloc'd array of malloc'd strings, the same shape as a
 * segment's a[]/b[] below (free with wpe_ai_free_lines).  Returns the count, or
 * WPE_AI_DIFF_NO_MEMORY with *lines NULL. */
int  wpe_ai_split_lines(const char *t, char ***lines);
void wpe_ai_free_lines(char **lines, int n);

/* Structured diff for per-hunk accept/reject.  A segment is either kept context
 * (is_change=0, lines in a[]) or a change hunk (is_change=1, old lines in a[],
 * new lines in b[]).  Returns the segment count with *segs malloc'd, or
 * WPE_AI_DIFF_NO_MEMORY with *segs NULL. */
typedef struct {
 int    is_change;
 char **a; int an;
 char **b; int bn;
} wpe_ai_seg;
int  wpe_ai_diff_segments(const char *a, const char *b, wpe_ai_seg **segs);
/* The same for a window's text and a model's reply for it: a line that
 * differs only by a carriage return at its end is the same line. */
int  wpe_ai_diff_reply_segments(const char *window, const char *reply, wpe_ai_seg **segs);
void wpe_ai_segs_free(wpe_ai_seg *segs, int n);

/* The text a file becomes when an engine's Edit replaces @old_text by @new_text: literal, left to
 * right, the new text never searched again.  *out is malloc'd and set only for _DONE.  *times is
 * how many places held the old text.  @changed_max, when not 0, is the most bytes the replacement
 * may change (places times the old and the new text's lengths); more gives _TOO_BIG and no text,
 * before anything is allocated. */
enum wpe_ai_replace { WPE_AI_REPLACE_DONE, WPE_AI_REPLACE_ABSENT, WPE_AI_REPLACE_MANY,
                      WPE_AI_REPLACE_NOTHING, WPE_AI_REPLACE_NO_MEMORY, WPE_AI_REPLACE_TOO_BIG };
enum wpe_ai_replace wpe_ai_text_replace(const char *text, const char *old_text,
                                        const char *new_text, int all, size_t changed_max,
                                        size_t *times, char **out);
/* The bytes a replacement of @times places needs, end mark included, with every step checked
 * against overflow.  1 and *size set, or 0 when it does not fit. */
int wpe_ai_replace_size(size_t tlen, size_t olen, size_t nlen, size_t times, size_t *size);
/* 1 when a new text holds `$&`, "$`", `$'` or `$$`, which a pattern-replacing engine would expand. */
int wpe_ai_replacement_expands(const char *new_text);

/* ----- editor entry points (we_ai_ui.c) --------------------------------- */
struct FNST;                        /* editor window (edit.h)                 */
int  e_ai_ui_key(struct FNST *f);   /* Alt-B: open/prompt the AI assistant    */
int  e_ai_first_look(struct FNST *f, int c, int pasted);   /* every key of the key loop, before anything else: 1 when it was the assistant's */
int  e_ai_menu(struct FNST *f);     /* bottom-bar "Alt-B AI" click: action menu */
int  wpe_ai_busy(void);             /* a background AI task (async Edit) is running */
void wpe_ai_cancel(void);           /* tear down the running background task       */
/* Is the running task's promise in the window on top: the chat pane's
 * spinner, or a window an Edit or a Complete locked and said so in?  Asked by
 * the owner of the key (we_cancel.c). */
int  wpe_ai_task_in_front(const struct FNST *top);
/* The hosted agent engine (Alt-A g on an external CLI) is streaming a turn.
 * Esc then asks the engine to stop that turn and keeps the session alive, the
 * same key the built-in loop cancels with; all three are 0 / a no-op in a
 * build without the agent host. */
int  wpe_ai_host_turn_active(void);
/* Is a hosted agent engine's session alive?  0 in a build without the agent host. */
int  wpe_ai_host_active(void);
/* Is an interrupt the user asked for still waiting for the engine to end its
 * turn?  While it is, a second Esc belongs to this turn and ends nothing
 * else.  Asked by the owner of the key (we_cancel.c). */
int  wpe_ai_host_interrupt_pending(void);
void wpe_ai_host_interrupt(void);
/* The armed chat pane: is there one, is it the window on top, and the close
 * that Esc in it asks for.  The owner of the key (we_cancel.c) reads the two
 * questions for the pane's claim and calls the close as that claim's cancel,
 * so the pane's own key handler no longer reads Esc. */
int  wpe_ai_chat_pane_open(void);
/* Look at what the run changed, without a box and without reading a key: 1 when
 * there is something to review (a change, or a place not seen), else 0. */
int  wpe_ai_changeset_has_rows(void);
/* The review he has not seen (we_ai_ws.c, who holds the checkpoint).  A checkpoint is unseen from the moment
 * it is taken until a review of it was shown and answered; nothing takes its place before that. */
int  wpe_ai_changeset_unseen(void);
int  wpe_ai_changeset_seen(void);      /* its review was shown and answered (0 too when there is none) */
/* The number of the checkpoint that is held: another number is another checkpoint, taken by another run. */
unsigned long wpe_ai_checkpoint_serial(void);
/* Look at what the run changed and keep the review on disk, for the next start.  Returns as
 * wpe_ai_changeset_has_rows.  @whole: copy every old text, as the editor ends; 0 copies the
 * first ones now and the rest at the next turns of the key loop.  With @whole, WPE_AI_KEEP_CUT when
 * he stopped it: he leaves without it. */
#define WPE_AI_KEEP_CUT (-1)
int  wpe_ai_changeset_keep(struct FNST *f, int whole);
/* A turn of a hosted engine ended, and the engine lives on: look at the files, so that what changes before
 * his next task can be named.  Only where git keeps the workspace. */
void wpe_ai_rest_begins(void);
/* His next task has its checkpoint: which files changed since that look, but by his own Save or r?  @line receives
 * the words, that they are in no review and not whose they are: his git or any program may have written them.
 * Return: 1 when there is something to say. */
int  wpe_ai_rest_ends(char *line, size_t n);
/* How many files the unseen review names, from the last look when the run did not write since. */
int  wpe_ai_changeset_files(void);
/* 1 when nobody could count them: a command of the run holds the workspace, so git is not asked now, or
 * the look found no file and could not see everything either. */
int  wpe_ai_changeset_uncounted(void);
/* After a keep: the files r can put back now and could not at the next start (no room for a copy, no
 * folder for them, a link in the file's place).  Only reads.  @first: receives the name of the first. */
int  wpe_ai_changeset_unkept(char *first, size_t sz);
/* The run may have written: the next keep, or question how many files, looks again. */
void wpe_ai_changeset_stale(void);
/* The run is over and was looked at, and an engine was told at @since to end, so it may have written after that
   look: the next look reads the files again, and names what was written from @since on. */
void wpe_ai_changeset_look_again(time_t since);
/* At a start, and after each review he answered: take up the newest review of this window's workspace that
 * waits on disk, put aside by this editor or left by an earlier one, unanswered or cut off in the middle of the
 * run.  @left: receives what is known of it.  Returns 1 when one is held and waits for him, else 0: @left->engine
 * then names an engine that outlived its editor, whose run is offered once it has ended.  No git is asked. */
typedef struct {
 int  files;      /* how many files it names */
 int  cut_off;    /* the editor ended while the assistant worked: how many files is not known before he opens it */
 int  unread;     /* with cut_off: he quit after the run, and git had not told what it changed */
 long engine;
 long age_s;      /* how many seconds ago it was left */
} WpeAiLeftReview;
int  wpe_ai_changeset_load_kept(struct FNST *f, WpeAiLeftReview *left);
int  wpe_ai_chat_pane_in_front(const struct FNST *top);
void wpe_ai_chat_pane_close(struct FNST *top);
/* True while an Edit or a Complete started from `f` is waiting for its reply.
 * The reply is spliced over the lines that were sent, at the line numbers
 * captured when the request left, so the editor refuses the keys that would
 * move them until the task ends. */
int  wpe_ai_window_locked(const struct FNST *f);
/* Say on the status row why the window will not take the key, and that Esc
 * cancels the task that holds it. */
void wpe_ai_report_window_locked(struct FNST *f);
/* e_window_close calls this before freeing a window: every pending AI task,
 * stream or queued request that targets it is dropped so nothing paints or
 * applies through the freed window. */
void wpe_ai_window_closing(struct FNST *closing);
/* 1 while closing this window would end a running task, chat or hosted turn: the user is asked first. */
int  wpe_ai_window_holds_work(const struct FNST *f);
/* The row painter asks this for the colour of line `y` of window `f` before
 * it paints the line in the editor text colour `base`: in the AI pane the
 * answer is the scheme entry of the role that wrote the line (user,
 * machinery, attention, error), so the pane tells who said what on every
 * repaint, under every backend; any other window gets `base` back. */
int  wpe_ai_pane_line_attr(struct FNST *f, int y, int base);
/* The row painter leaves this many cells at the head of line `y` of window
 * `f` for a mark (0: none), and paints the mark in the colour of
 * wpe_ai_pane_lead_attr: in the AI pane a row that goes on a line carries it,
 * so text that wraps onto a row cannot pass for a row the editor wrote.  Any
 * other window has none.  The cells are not in the row's text. */
int  wpe_ai_pane_row_lead(struct FNST *f, int y);
int  wpe_ai_pane_lead_attr(struct FNST *f, int base);
/* What the mark's first cell shows; the second is a blank. */
#define WPE_AI_PANE_LEAD_GLYPH '|'
/* The window painter calls this before it paints the rows of window `f`: in
 * the AI pane the transcript is laid out again at the pane's present width
 * when that width changed (Messages opened beside it, a resize), so the user
 * never reads a transcript cut at the new border; any other window is left
 * alone. */
void wpe_ai_pane_before_paint(struct FNST *f);
/* The lines of Messages were wrapped again at another width: the open
 * question and the review still begin at their own rows. */
struct WPE_ROW_MAP;
void wpe_ai_rows_follow(const struct WPE_ROW_MAP *m);
/* Saving the pane.  The pane backs no file, so F2, File > Save and File >
 * Save As write its transcript instead: wpe_ai_is_pane says whether a window
 * is the pane; wpe_ai_pane_save is F2 and File > Save (asks a name the first
 * time, then writes there); wpe_ai_pane_save_as opens the Save As dialog
 * under the title "Save transcript"; the dialog calls
 * wpe_ai_pane_write_transcript with the confirmed name and, once it is
 * closed, wpe_ai_pane_report_save to put "saved <name>" on the status row. */
int  wpe_ai_is_pane(struct FNST *f);
int  wpe_ai_pane_save(struct FNST *f);
int  wpe_ai_pane_save_as(struct FNST *f);
int  wpe_ai_pane_write_transcript(struct FNST *pane, const char *name);
void wpe_ai_pane_report_save(struct FNST *f);
/* The one way a failure reaches the user: a line in the pane's error colour,
 * with the pane raised so it is seen, and no dialog in the way.  Code outside
 * the pane's own file reports through it, so every failure reads the same way. */
void wpe_ai_pane_error(struct FNST *f, const char *line);
/* A plain line of the pane (the machinery's colour): it opens no window and raises nothing.  What
 * the run says of itself, once, reaches the user through it. */
void wpe_ai_pane_note(struct FNST *f, const char *line);
/* A key the changeset review hands to the pane while it waits for its answer:
 * PgUp, PgDn and the arrows browse the transcript.  Returns 1 when the key
 * was used, 0 when it is the review's own or no pane is open. */
int wpe_ai_pane_browse_key(struct FNST *f, int c);
/* One-shot status-line message (Turbo Vision style): takes the bottom bar row;
 * the next keystroke restores the key hints.  wpe_ai_flash_clear returns 1 if it
 * cleared a flash (called from the editor key loop on every key). */
void wpe_ai_flash(struct FNST *f, const char *msg);
/* Something happened to a file he has open: a notice box when the task stands still.  1 while a task works. */
int  wpe_ai_run_news(const char *text);
int  wpe_ai_flash_clear(struct FNST *f);
struct CNT;                         /* desktop (ECNT, edit.h)                  */
void e_refresh_editor_bars(struct CNT *cn); /* re-pick editor bars after a change */

/* ----- workspace layer (we_ai_ws.c, editor-side) ------------------------ */
/* Scope: the full paths the agent may study -- the open text windows, plus
 * the open .prj members (with_project) and the current file's directory
 * (with_folder, bounded).  Returns count; *out = malloc'd array of malloc'd
 * paths (free with wpe_ai_free_list). */
int   wpe_ai_scope_files(struct FNST *f, int with_project, int with_folder,
                         char ***out);
void  wpe_ai_free_list(char **list, int n);
/* Test-only hook: with the step's seam armed (we_testseam.h), put a link where
   the file or folder XWPE_TEST_SWAP_DIR names was.  Does nothing otherwise. */
void  wpe_ai_test_swap_at(WpeTestFault step);
/* The workspace folder the scope uses, malloc'd. */
char *wpe_ai_workspace_root(struct FNST *f);
/* Hand the identity git would commit as (the name and address of the user's own git in this workspace's
   repository) to the next git-work start, and nothing else.  The first git work in a workspace pays one
   sandboxed question to git (kept while the config files are untouched); a question that fails, a missing
   identity or nested repositories that disagree hand nothing.  The values reach no trace, pane or report. */
void  wpe_ai_git_identity_hand(struct FNST *f);
/* A command marked as git work starts, and has ended.  Between the two the editor reads where HEAD stands, so
   the review can name the commits such a command made: they stay after r.  A commit made outside these two is
   not counted as the assistant's, and one made between them is called the assistant's only when @output, what the
   command printed (NULL when that is not known), holds git's own line about it.  Each asks git once; nothing is
   asked for a command without git work.  _never_ran: the command was refused before it started; asks nothing.
   _ends returns what to tell the model and the user when HEAD moved and files outside the opened folder were
   left as they were (below the top of a repository), else NULL; the text stands until the next _ends. */
void  wpe_ai_git_work_begins(void);
/* Any command of the assistant's starts, git work or not: a push is remembered for the run, because it may leave
   nothing in the repository that shows it, and then r does not offer to take the commits back. */
void  wpe_ai_command_may_push(const char *command);
const char *wpe_ai_git_work_ends(const char *output);
void  wpe_ai_git_work_never_ran(void);
/* Who a commit in this workspace would be made as when the project's own configuration names another than the
   user's files do for this folder: "NAME <ADDRESS>", with the committer when that is another, malloc'd; NULL when
   it does not, or when git could not be asked.  Shown on the screen only: it reaches no trace and no report. */
char *wpe_ai_git_identity_of_project(struct FNST *f);
/* The user's own Save wrote a window's file (the outcome says which file and which .bak): during a
   run the review knows it for the editor's own and does not list it as a change of the run. */
void  wpe_ai_user_saved(struct FNST *f, const WpeWriteOutcome *o);
/* The user's own Save is about to write @path. */
void  wpe_ai_user_saving(const char *path);
/* A prompt block naming the files currently open in the editor (working set),
 * the focused one marked.  Writes into buf and returns it ("" if none). */
char *wpe_ai_open_windows_block(struct FNST *f, char *buf, size_t n);
/* The one question Edit, Complete and Multi-file ask before anything is sent:
 * is this a real file window whose text the user may change (not the AI pane,
 * not Messages, not a read-only viewer or tool pane)?  1 when it is. */
int   wpe_ai_window_is_editable_file(struct FNST *w);
/* Text of a scope file: the in-memory buffer when it is open (so unsaved
 * edits count), else the file on disk.  Malloc'd, or NULL. */
char *wpe_ai_read_scope_file(struct FNST *f, const char *path);
/* The same for a caller that has judged where @path leads: the disk is read at
 * @place and @path is never resolved again; @o says why nothing was read. */
char *wpe_ai_read_scope_place(struct FNST *f, const char *path, const char *place,
                              unsigned long *state, WpeReadOutcome *o);
int   wpe_ai_path_outside_workspace(struct FNST *f, const char *path);
/* The same question, and where the file really lands when a link on the way
 * leads elsewhere (empty when the path names the place itself). */
int   wpe_ai_path_landing(struct FNST *f, const char *path, char *real, size_t sz);
/* Only where the path really lands (empty when it names the place itself): no judgement of the place, so
 * git is not asked anything. */
void  wpe_ai_path_real(struct FNST *f, const char *path, char *real, size_t sz);
/* The one scope judge: where does a path land for a read (access
 * WPE_SCOPE_READ) or a write (WPE_SCOPE_WRITE), as WPE_SCOPE_INSIDE (the
 * workspace), WPE_SCOPE_GRANTED (outside, but a directory the user allowed
 * for reads) or WPE_SCOPE_OUTSIDE, and for a write inside the workspace to a
 * file that changes how git, the editor or the engine runs code,
 * WPE_SCOPE_PROTECTED, or into a folder of the editor's own (its state or
 * run folder), WPE_SCOPE_OWN_PLACE.  @real receives the place the path really leads to
 * when that is not the place it names; may be NULL.  Constants are in
 * we_ai_path.h. */
int   wpe_ai_scope_judge(struct FNST *f, const char *path, int access,
                         char *real, size_t sz);
/* 1 when a path the judge calls outside is only a name too long to be made
 * absolute; for the words of the write box, never for a decision. */
int   wpe_ai_scope_unplaced_too_long(const char *path);
/* The workspace's folder, absolute and malloc'd (NULL when it cannot be
 * formed): the root wpe_ai_scope_judge compares against. */
char *wpe_ai_workspace_dir(struct FNST *f);
/* Read grants for this session: directories the user answered "Yes for this
 * folder" for.  They end with the session (Clear conversation, or leaving the
 * editor) and can be withdrawn one by one. */
#define WPE_AI_GRANTS_MAX 16        /* folders one session can open for reading */
int   wpe_ai_scope_can_grant(const char *dir);   /* 0 for "/" and for what cannot be followed */
int   wpe_ai_scope_grant(const char *dir);
int   wpe_ai_scope_grant_count(void);
const char *wpe_ai_scope_grant_at(int i);
void  wpe_ai_scope_grant_withdraw(int i);
/* The folders the user keeps open for reading in every session (AIReadRoots):
 * his "always" in a read box adds one, the Read folders menu takes one back.
 * wpe_ai_scope_can_keep is 0 for his home folder, for "/" and for a name the
 * colon separated key cannot hold. */
int   wpe_ai_scope_can_keep(const char *dir);
int   wpe_ai_scope_keep(const char *dir);
int   wpe_ai_scope_kept_count(void);
char *wpe_ai_scope_kept_at(int i);               /* malloc'd, NULL when there is none */
int   wpe_ai_scope_kept_remove(int i);
/* The directories the hosted engine is told it may read (the session's
 * grants and the persistent roots), as a NULL-terminated malloc'd array of
 * malloc'd paths (free with wpe_ai_free_list(list, n)); returns the count. */
int   wpe_ai_scope_read_dirs(char ***out);
/* Tell the containment owner what only the assistant's workspace code knows:
   the folders the user granted for reading and the editor's own state folder,
   which a sandbox never shows.  Called before every command the assistant
   starts. */
void  wpe_ai_contain_places_register(void);
/* The replay of an apply of the hooks' changes that an editor left in the middle (we_journal.h's
   record kind `apply`), and the folder this editor works in, which it must be told before the records
   are looked at: an apply made in another folder is kept for the editor started there. */
int   wpe_ai_apply_replay(const char *path, char *text, size_t len,
                          void (*say)(const char *line, void *data), void *data);
void  wpe_ai_apply_replay_workspace(struct FNST *f);
/* The directory a "Yes for this folder" answer grants for a path that was
 * read: the place the path leads to when it is a directory, else the one that
 * holds it ("" when the path cannot be followed). */
void  wpe_ai_scope_folder_of(const char *path, char *dir, size_t sz);
/* How many links below a folder lead out of it (0 for a path that is not a
 * folder); the depth is WPE_SCAN_ONE_LEVEL or WPE_SCAN_ALL_LEVELS and
 * *truncated says the look stopped at its entry bound. */
int   wpe_ai_scope_count_skipped_links(const char *path, int depth, int *truncated);
/* What the file at a place is, to the open window that read it: the file the
 * window read, another file (replaced), or a file that is not proven to be
 * either (changed: its status moved and the system has no birth time to say
 * whether it is a new file).  The box words them differently. */
typedef enum {
 WPE_AI_WINDOW_FILE_UNCHANGED = 0,
 WPE_AI_WINDOW_FILE_REPLACED,
 WPE_AI_WINDOW_FILE_CHANGED
} WpeAiWindowFile;
struct FNST *wpe_ai_window_of_file(struct FNST *f, const char *real, const WpeWriteExpect *x);
WpeAiWindowFile wpe_ai_window_file_state(struct FNST *f, const char *real, const WpeWriteExpect *x);
/* The assistant's whole text for the file at @real with the file's byte
 * order mark first: @made gets a malloc'd copy, or NULL when @text goes as it
 * is.  0, or -1 out of memory.  See we_ai_ws.c. */
int   wpe_ai_signed_write_text(struct FNST *f, const char *real, const WpeWriteExpect *x,
                               const char *text, char **made);
/* Write a whole file the assistant's way: a Save, at the place the look
 * resolved (@real, written as it is, the last link not followed) and into
 * the file the look saw (@x).  0 when the file holds @text, -1 with the
 * outcome @o saying why, WPE_AI_WRITE_STOPPED when the user stopped the
 * check against the checkpoint (nothing written).  See we_ai_ws.c. */
int   wpe_ai_write_judged_file(struct FNST *f, const char *real, const char *text,
                               const WpeWriteExpect *x, const WpeFileIdentity *asked,
                               WpeWriteOutcome *o);
/* The words of a refusal the checkpoint's record owns (a write that names a copy the run kept,
 * or one that needs its copy and could not make it); 0 when the outcome @o is the write owner's own. */
int   wpe_ai_write_refused_words(const char *real, const WpeWriteOutcome *o, char *out, size_t n);
/* The hosted engine asks to write @real: ask the door where the old text is held and, when nothing
 * else holds it, keep it in its copy before the yes goes back.  1 to allow; 0 to refuse, with the
 * sentence in @words (the engine and the pane read it).  See we_ai_ws.c. */
int   wpe_ai_hosted_write_allowed(struct FNST *f, const char *real, char *words, size_t n);
/* Checkpoint before an edits/auto run: a git ref (stash create / HEAD) when
 * the workspace is a git tree, else snapshot copies of the scope files.
 * Returns WPE_AI_CK_TAKEN when the checkpoint is active, WPE_AI_CK_NOT_TAKEN
 * when it was not taken because it could hold no before image at all (the pane
 * says why; a caller must not promise the user a revert then: there would be
 * nothing to revert to), WPE_AI_CK_STOPPED when Esc (or the editor's end)
 * stopped the wait and WPE_AI_CK_LATE when git ran past the tool limit.  After
 * the last two no checkpoint is held and the task that asked for it does not go on. */
#define WPE_AI_CK_TAKEN       0
#define WPE_AI_CK_NOT_TAKEN (-1)
#define WPE_AI_CK_STOPPED   (-2)
#define WPE_AI_CK_LATE      (-3)
int   wpe_ai_checkpoint_create(struct FNST *f, int with_project);
int   wpe_ai_checkpoint_active(void);
/* Finish the checkpoint's folder below the state folder: removed when its review was answered or found
 * nothing, kept when changes wait in it (the next start names it).  The editor's end calls it. */
void  wpe_ai_checkpoint_end(void);
/* At a start: the folders of editors that are gone and have nothing unreviewed are removed; the
 * pane names the ones that stay, once (wpe_ai_checkpoint_left_say). */
void  wpe_ai_checkpoint_folders_sweep(void);
/* At a start, with the windows open: the review an earlier editor left in this workspace waits for his key. */
void  wpe_ai_review_left_say(struct CNT *cn);
/* The assistant's part of the question before the editor ends (we_endwork.h): a review nobody answered. */
void  wpe_ai_endwork_register(void);
/* A task of the user's begins (an agent run, a Multi-file change, a hosted session), whatever the dial and
 * whether or not it takes a checkpoint: a question to git about writes that an earlier task's Esc or limit
 * ended is asked again. */
void  wpe_ai_task_begins(void);
/* What the checkpoint does for a file that is about to be written (the door). */
typedef enum {
 WPE_AI_COVER_NONE,       /* no checkpoint is active */
 WPE_AI_COVER_HELD,       /* a copy is kept (taken now or earlier): r restores it */
 WPE_AI_COVER_ELSEWHERE,  /* nothing to copy: git holds the file, or the run made it */
 WPE_AI_COVER_NO_COPY     /* no copy could be kept: the review lists it as changed, no copy */
} WpeAiCover;
/* Who writes the file: the assistant's own tools, or the hosted engine. */
typedef enum { WPE_AI_WRITER_TOOL, WPE_AI_WRITER_HOSTED } WpeAiWriter;
/* What the door found out about the text a write is about to replace, besides its cover.
 * @asked is 0 when no checkpoint is active (nothing below it is then meant).  @old says where
 * that text is held (WPE_CK_OLD_*), @from who holds the checkpoint's copy, @now the digest of the
 * file as it is, @reason the words of NOT_CHECKED and NO_COPY.  @stopped is 1 when the user's Esc
 * (or the editor's end) stopped the question put to git: the caller writes nothing. */
#define WPE_AI_DOOR_REASON_MAX 200
typedef struct {
 WpeAiCover   cover;
 int          asked;
 WpeCkOld     old;
 WpeCkSource  from;
 WpeCkText    now;
 int          stopped;
 char         reason[WPE_AI_DOOR_REASON_MAX];
} WpeAiDoor;
/* The result of wpe_ai_write_judged_file when the door's question to git was stopped: nothing was
 * written and @o is empty.  A write that failed is -1 with @o saying why. */
#define WPE_AI_WRITE_STOPPED (-2)
/* Before a file is written: copy it, whatever the checkpoint's mode, as the checkpoint
 * knows it, and say where the text it replaces is held (@d).  The one door
 * (wpe_ai_write_judged_file and the hosted engine's permission answer call it); it never
 * writes the file itself.  Returns d->cover. */
WpeAiCover wpe_ai_checkpoint_before_write(struct FNST *f, const char *real, WpeAiWriter who, WpeAiDoor *d);
/* A write the editor learns of after it happened: the review lists it as changed, no copy. */
void  wpe_ai_checkpoint_wrote(struct FNST *f, const char *path, WpeAiWriter who, const char *sha);
/* A writer the editor does not write for was just let write the text with digest @sha at @path.
   Until that write is noted (wpe_ai_checkpoint_wrote), a copy kept of those bytes is not said
   to be somebody else's change. */
void  wpe_ai_checkpoint_may_write(const char *path, const char *sha);
/* The same listing for a file whose new bytes are not known to be the writer's: nothing is noted
 * as the writer's own text, so a later write keeps the text it replaces in a .bak. */
int   wpe_ai_checkpoint_changed(struct FNST *f, const char *path, WpeAiWriter who);
/* The run the checkpoint covers (a task, a hosted session) writes no more: what stands on disk about an
 * open run goes once its review is kept whole.  Until then an end of the editor, however it comes, leaves
 * it for the next start. */
void  wpe_ai_checkpoint_run_over(void);
/* Nothing of the run is at work (a hosted session waits for his next words): the next look is of files that stand
 * still, and after an end of the editor the review is that look's.  wpe_ai_changeset_stale ends it. */
void  wpe_ai_checkpoint_run_rests(void);
/* The hosted engine of that run has started with this pid (0: it has ended): a next start asks nothing
 * about the run while an engine of a dead editor still writes. */
void  wpe_ai_checkpoint_engine(long pid);
/* A command or tool of the run begins (@begins 1) or one of them is over (0).  While any is at work, the file of
   the open run says so once a second: a change made in such a time is the run's also when nobody looked. */
void  wpe_ai_checkpoint_work(int begins);
/* A tool begins, told by an engine that did not wait for the editor to read it: it may have begun, and changed a file,
   up to @ago_ms milliseconds before now. */
void  wpe_ai_checkpoint_work_told(long ago_ms);
/* What a hosted engine's turn says of itself.  A turn that reports no tool is one time of work as a whole, so
   that r takes back what such an engine wrote. */
typedef enum { WPE_AI_TURN_BEGINS, WPE_AI_TURN_REPORTS, WPE_AI_TURN_OVER } WpeAiTurn;
void  wpe_ai_checkpoint_turn(WpeAiTurn says);
/* After the run: compute what changed on disk, write it to Messages as
 * `path:line: [AI] ...` lines registered for Alt-T / Alt-V, and run the
 * review loop (a = keep all, r = revert all, f = file by file, c = commit).
 * wpe_ai_changeset_unseen stays true after it when git did not say everything
 * (it was stopped, or did not answer) or a place could not be opened: only a
 * review that was seen whole is over. */
int   wpe_ai_changeset_review(struct FNST *f);
/* How many files the way back from his last revert holds, 0 when there is none.  @brought: receives 1 when they
 * were brought back already and the way back reverts them again. */
int   wpe_ai_changeset_back(int *brought);
/* The engine a checkpoint was taken for never ran: the checkpoint goes and nothing is reviewed.  What changed
 * meanwhile is the user's, or another program's. */
void  wpe_ai_changeset_no_run(void);
/* The next task is over: the revert can no longer be taken back. */
void  wpe_ai_changeset_back_over(void);
/* He left the last review for later with Esc: it is not over (wpe_ai_changeset_unseen). */
int   wpe_ai_changeset_left(void);
/* Why the last round of the review did not see everything ("git did not answer"), "" when it did. */
const char *wpe_ai_changeset_unread_words(void);
/* Another task begins with the review not read: let go of the checkpoint, and leave its list and copies on
 * disk.  @when: receives its time ("14:05").  Returns 1 when the list is there to be offered again. */
int   wpe_ai_changeset_put_aside(char *when, size_t n);
/* Does an older review of this workspace wait on disk, put aside by this editor or left by one that is gone (what
 * wpe_ai_changeset_load_kept would find)?  Only reads. */
int   wpe_ai_changeset_older_waits(void);
/* Before the folder @folder of an earlier run is dropped: take back the `git add -N` marks a commit of that run left
 * when the editor was killed in his hooks.  0: nothing of it stays in an index, drop it; -1: git did not take them
 * back now, and the folder holds the only list of them. */
int   wpe_ai_changeset_run_unmark(struct FNST *f, const char *folder);
/* What a question says when it ignored what was typed before it.  Each
 * sentence is also given in two halves, for the 38-column Messages window
 * the docked pane leaves at 80 columns. */
#define WPE_AI_IGNORED_KEYS_1   "[AI] keys typed before this"
#define WPE_AI_IGNORED_KEYS_2   "question were ignored"
#define WPE_AI_IGNORED_KEYS_LINE  WPE_AI_IGNORED_KEYS_1 " " WPE_AI_IGNORED_KEYS_2
#define WPE_AI_IGNORED_PASTE_1  "[AI] pasted text ignored:"
#define WPE_AI_IGNORED_PASTE_2  "answer the question first"
#define WPE_AI_IGNORED_PASTE_LINE WPE_AI_IGNORED_PASTE_1 " " WPE_AI_IGNORED_PASTE_2
/* The test backend's hold: stops the editor once at "review", "approve" or
 * "write" until a test opens the fifo $XWPE_AI_MOCK_HOLD names for that point. */
void  wpe_ai_mock_hold(const char *point);
/* One line of the assistant's for Messages.  Every such line goes through here:
 * Messages opened for it stays behind the window the user types in. */
void  wpe_ai_message(char *line, struct FNST *f);
/* The same for a row that ends in @answers (the end of @line itself), the
 * answers of the question about to open; @letters: we_asktext.h.  In a Messages
 * too narrow for the row each answer has a row of its own, so all can be read
 * and clicked.  wpe_asktext_begin comes before the first. */
void  wpe_ai_message_answers(char *line, const char *answers, const char *letters, struct FNST *f);
/* The review asks for a key: as wpe_ai_question_opens, for a question whose
 * rows are in Messages. */
int   wpe_ai_question_opens_in_messages(struct FNST *f);
/* Before a run's first Messages row (the plan checklist, the review): empties
 * the window once per run, so Messages holds one run the way it holds one
 * compile, while a run that writes nothing leaves it as it was. */
void  wpe_ai_messages_run_output_begins(struct FNST *f);
/* Reload an open window from disk after a tool wrote its file, so the agent's
 * change is visible immediately, as one undo step.  Returns 1 when a window
 * showed the file, 0 when the path is not open (nothing happens). */
int   wpe_ai_reload_open_window(struct FNST *f, const char *path);
/* A command of the assistant's ended: every window with no words of the user's own shows what its file holds
 * now, as one undo step.  One with words he has not saved keeps them, and his Save asks first, as for any file
 * changed outside. */
void  wpe_ai_windows_follow_disk(struct FNST *f);
/* Does the window showing `path` hold text the user has not saved?  What an
 * earlier write of the assistant's left there is not the user's. */
int   wpe_ai_window_unsaved(struct FNST *f, const char *path);
/* The window's buffer written to a temporary copy beside its file (same
 * directory and extension), for a hook that must not touch the file itself
 * before the user saves.  Fills `tmp` with the copy's path; 1 on success. */
int   wpe_ai_window_hook_copy(struct FNST *w, char *tmp, size_t sz);
/* The hook's copy of an accepted change goes into the window in place of the
 * accept's own undo step (`last`, the newest record the accept left), so one
 * Ctrl-U takes back the change and its reformatting.  0 and nothing changed
 * when the copy cannot be read or the text moved on meanwhile. */
struct WpeStepToken;
#define WPE_AI_FOLD_REFUSED  0   /* nothing applied: unreadable copy, or the text moved on */
#define WPE_AI_FOLD_JOINED   1   /* the hook's text joined the accept's undo step */
#define WPE_AI_FOLD_OWN_STEP 2   /* the accept left no step: the hook's text is a step of its own */
int   wpe_ai_window_fold_file_into_last_step(struct FNST *w, const char *path, const struct WpeStepToken *t);
void  wpe_ai_window_step_token(struct FNST *w, struct WpeStepToken *t);
/* The window showing `path`, or NULL when it is not open: the post-edit hook
 * of an agent's write keeps it closed to the user's keys until the hook ends. */
struct FNST *wpe_ai_open_window(struct FNST *f, const char *path);
/* The text `path` has on disk right after the agent's write, when a window
 * shows it (malloc'd), else NULL; and the same text put back into that window
 * as one undo step.  A hook that fails or is stopped leaves the window
 * showing what the agent wrote; when no window can hold that whole, the
 * window keeps its text and the next Save asks (.._unread). */
char *wpe_ai_open_window_snapshot(struct FNST *f, const char *path);
int   wpe_ai_open_window_put_text(struct FNST *f, const char *path, const char *text);
void  wpe_ai_open_window_unread(struct FNST *f, const char *path);
/* A task is running, or the edit hook of an accepted change is running on the
 * loop (its window is closed to the user's keys): what Esc can end. */
int   wpe_ai_cancellable(void);
/* Sessions tied to the workspace (claudecli session id and/or a transcript). */
/* One conversation for each folder or project, kept in memory and in the state folder.  A chat pane, an agent run
   and a plan each hold the one they began in, from wpe_conv_open to wpe_conv_close, and every turn, read and save goes
   through it: no function asks for "the current one", so a save never writes another folder's talk. */
typedef struct WpeConv WpeConv;
/* The conversation of this window's folder or project, loaded from its file when it was not in memory, and held for
   the caller.  NULL when its place does not fit or every one of the six slots is held. */
WpeConv *wpe_conv_open(struct FNST *f);
/* The talk with a hosted engine in this window's folder or project: a conversation of its own, with the engine's name
   and its session word in its record, never the built-in chat's or another engine's.  NULL for no name, no place or no
   free slot; give it back with wpe_conv_close.  Kept by wpe_conv_save as every conversation is. */
WpeConv *wpe_conv_open_hosted(struct FNST *f, const char *engine);
const char *wpe_conv_engine(const WpeConv *c);            /* "" for the built-in conversation */
int   wpe_conv_count(const WpeConv *c);                   /* the turns it holds */
const char *wpe_conv_engine_session(const WpeConv *c);    /* the engine's own session word, "" when none */
void  wpe_conv_set_engine_session(WpeConv *c, const char *id);   /* only a hosted talk takes one; only an id is kept */
const char *wpe_conv_program(const WpeConv *c);          /* the real path of the program the talk was with, "" when none */
void  wpe_conv_set_program(WpeConv *c, const char *path);
/* 1: the engine could not go on with the kept session (it ended before its first event with an exit that is not 0):
   the talk is not offered again by itself in this editor; /resume tries it once more. */
int   wpe_conv_declined(const WpeConv *c);
void  wpe_conv_set_declined(WpeConv *c, int declined);
int   wpe_conv_ended(const WpeConv *c);                  /* 1: the engine no longer knows the session, nothing to resume */
void  wpe_conv_set_ended(WpeConv *c, int ended);
/* A turn of a hosted talk, cut at a whole letter with a mark when longer than the record holds. */
void  wpe_conv_append_bounded(WpeConv *c, wpe_ai_turn_role role, const char *content);
/* "Clear conversation" takes the talks with every hosted engine of this window's folder away too: the files and the
   session words.  Returns how many were removed; *failed (when given) how many could not be. */
int   wpe_conv_clear_hosted(struct FNST *f, int *failed);
/* The tools that run from here speak for this conversation: the folders granted for reading and the long results kept for
   the model are its own, so another folder's run or chat never reads them.  Returns the one that was in use, to put back. */
WpeConv *wpe_conv_use(WpeConv *c);
/* The conversation in use now (NULL when none). */
WpeConv *wpe_conv_in_use(void);
/* The folder a relative path, a command and a search mean now: the folder of the conversation in use, or NULL (the
   editor's own folder).  The editor's own folder never changes. */
const char *wpe_conv_work_folder(void);
/* The same for one conversation (a command records the one that started it). */
const char *wpe_conv_folder_of(const WpeConv *c);
/* Why that folder cannot be worked in (gone, not enterable), or NULL: the step is refused and says which folder. */
#define WPE_CONV_REFUSAL_MAX 512
const char *wpe_conv_folder_refusal(char *buf, size_t sz);
/* What the conversation read, the a and the y's of the user: the state that is its own (made when it had none). */
struct WpeAiTaint *wpe_conv_taint(WpeConv *c);
/* Where the long results of the conversation in use are numbered (NULL: none in use, nothing is kept) and the number of
   their folder; and the clearing of one conversation's. */
long *wpe_conv_spill_of_use(int *id);
void  wpe_ai_spill_forget(long *count, int id);
/* 1 once after a conversation that was let go for room is opened again: what it had read and the folders opened for
   reading were not kept, so the questions are asked again and the pane says so. */
int   wpe_conv_came_back(WpeConv *c);
/* One more holder for a conversation already held (a queued question keeps its folder's talk until it starts). */
void  wpe_conv_hold(WpeConv *c);
/* The holder is done; the conversation stays in memory until its slot is needed (the oldest at rest goes first). */
void  wpe_conv_close(WpeConv *c);
/* Keep it in the file of its own place; @f is only for saying the save failed. */
void  wpe_conv_save(WpeConv *c, struct FNST *f);
/* Clear it: the file first, then the memory.  1 when it was cleared; 0 when the record is held or the file cannot be
   written, and then nothing is changed (the talk stays whole). */
int   wpe_conv_reset(WpeConv *c);
/* The file the last refused clear could not write, "" when the record was held instead. */
const char *wpe_conv_clear_failed_file(void);
/* A clear holds the record's lock from begin to end: one try, no wait.  0 when another editor holds the record: nothing
   is to be changed then, and the line says "press again".  With no state folder there is no lock and begin succeeds. */
int   wpe_conv_clear_begin(void);
void  wpe_conv_clear_end(void);
/* As the editor ends: one last try, with no wait, for each save that found the record held by another editor.  A notice
   is kept (printed after the display's end) when one still could not be made.  Return: how many were not kept. */
int   wpe_conv_flush_pending(void);
/* The next request of the CLI backend resumes this conversation's session id, and no other's. */
void  wpe_conv_arm_cli(WpeConv *c);
/* Add a turn to the conversation.  The role is one of the two the editor
   writes (we_ai_session.h), so no other role can enter the store. */
void  wpe_conv_append(WpeConv *c, wpe_ai_turn_role role, const char *content);
/* 1 once per project when its folder holds the conversation file an older
   editor kept there (asked by name, never opened). */
int   wpe_ai_old_session_file_due(struct FNST *f);
int   wpe_conv_messages(const WpeConv *c, wpe_ai_msg *buf, int max);
/* The stored messages a turn sends: the newest that fit a byte budget, whole,
   always at least the newest one, and what was left out and why. */
typedef struct {
 int start;        /* index of the oldest stored message sent             */
 int count;        /* stored messages sent (the newest `count`)           */
 int over_budget;  /* stored messages left out by the budget              */
 int dropped;      /* messages the store dropped in this session          */
 int pin;          /* a question older than the window that is sent with it,
                      else -1                                             */
} wpe_ai_history_window;
void  wpe_conv_window(const WpeConv *c, size_t budget, wpe_ai_history_window *w);
/* The same, keeping the newest question the user typed (not a tool result,
   which opens with @result_head) when the budget would leave it out. */
void  wpe_conv_window_pinned(const WpeConv *c, size_t budget, const char *result_head,
                             wpe_ai_history_window *w);
/* Message @index of the store, 0 when there is none. */
int   wpe_conv_message_at(const WpeConv *c, int index, wpe_ai_msg *m);
/* Messages the store dropped, oldest first, since the session was last
   cleared or loaded. */
int   wpe_conv_dropped(const WpeConv *c);
/* Whether the pane has named this session's project instructions (.xwpe-ai.md,
   else AGENTS.md) yet; the chat says it once per session.  Cleared with the
   session. */
int   wpe_conv_project_announced(const WpeConv *c);
/* What the chat had read ("file notes.txt"), kept with its saved conversation and given back with it; NULL for
   nothing.  Never an allowed host or command. */
const char *wpe_conv_read(const WpeConv *c);
/* The project file or folder the conversation was loaded for: what the assistant's state about it (what it read, the
   a and the y's of the user) is tied to. */
const char *wpe_conv_place(const WpeConv *c);
void  wpe_conv_set_read(WpeConv *c, const char *source);
void  wpe_conv_mark_project_announced(WpeConv *c);
/* Whether a chat turn of this session has answered with a tool line yet: from
   that turn on the chat acts on the repository and, under the default scope,
   carries the project instructions.  Cleared with the session. */
int   wpe_conv_tool_turn_opened(const WpeConv *c);
void  wpe_conv_mark_tool_turn(WpeConv *c);

#endif /* WPE_AI */

#endif /* WE_AI_H */
