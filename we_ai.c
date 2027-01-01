/* we_ai.c - AI assistant core: configuration, backend selection, observability.
 * Compiled only under --enable-ai (WPE_AI).  The transport lives in
 * we_ai_http.c, the UI in we_ai_ui.c, the diff in we_ai_diff.c and the agent
 * tool harness in we_ai_agent.c. */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef WPE_AI

#include "messages.h"
#include "edit.h"
#include "WeExpArr.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#include <limits.h>
#include <time.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <signal.h>
#include <json-c/json.h>

#include "we_ai.h"
#include "we_ai_http.h"
#include "we_ai_egress.h"   /* the address of a configuration that names no server */
#include "we_ai_wait.h"  /* the one wait of the assistant for a command it ran for itself */
#include "we_fmt.h"
#include "we_testseam.h"     /* the one hold on a fifo for the test backend */
#include "we_traceline.h"    /* the assistant's trace lines: the one trace writer */
#include "we_ai_path.h"     /* a kept result is read back through the read owner */
#include "we_ai_toolread.h"  /* the size of one window of lines */
#include "we_ai_toolwire.h"  /* the tools array, and the calls of an answer */
#include "we_read.h"
#include "we_optval.h"   /* one line of a trace is an escaped value */
#include "we_optline.h"  /* a model name a server lists must be a name */
#include "we_child.h"    /* every command and CLI the assistant runs */
#include "we_contain.h"  /* ... started only through its profile */
#include "we_contain_face.h"   /* WPE_FACE_EXIT_REFUSED */
#include "we_fdloop.h"   /* the mock's delay is a timer on the editor's loop */
#include "we_startplan.h"
#include "we_ai_budget.h"
#include "we_ai_hostinit.h"  /* what an engine says it started with, judged for the one-shot request too */
#include "we_ai_live.h"  /* the phases and verdicts of a wait */

static char *ai_strdup(const char *s);            /* defined below; used early */
static void ai_notes_from_settings(void);         /* defined below; used early */

/* ----- configuration globals (defaults chosen so an empty config works) --- */
int   e_ai_backend  = WPE_AI_OLLAMA;
char *e_ai_endpoint = NULL;            /* filled by wpe_ai_config_init()       */
char *e_ai_model    = NULL;            /* "" => auto-pick the first model       */
char *e_ai_model_fallback = NULL;      /* retried once when the primary fails    */
char *e_ai_edit_hook = NULL;           /* command run on a file after an AI edit  */
char *e_ai_host_command = NULL;        /* agent-host CLI to run (default: claude)  */
char *e_ai_read_roots = NULL;          /* directories the user lets the assistant read beyond the workspace, colon separated (xwperc AIReadRoots) */
int   e_ai_host_adapter = 0;           /* 0 = claude-code (stream-json), 1 = text  */
char *e_ai_search_url = NULL;          /* web_search URL template ("%s" = query);
                                          NULL => the built-in keyless default      */
int   e_ai_answer_timeout = WPE_AI_ANSWER_TIMEOUT_DEFAULT;  /* seconds a request
                                         waits for the server's first byte */
int   e_ai_stall_limit = WPE_AI_STALL_DEFAULT;  /* seconds a begun reply may go
                                         without a byte; 0 = never */
int   e_ai_stall_notice = WPE_AI_STALL_NOTICE_DEFAULT;  /* seconds of silence before the
                                         user is told; 0 = the built-in pair */
int   e_ai_stall_policy = WPE_AI_LIVE_POLICY_ASK;  /* what a notice nobody answers does */
int   e_ai_tool_form = WPE_AI_TOOL_FORM_TEXT;     /* how the agent asks for its calls */
int   e_ai_agent_max_steps = WPE_AI_STEPS_DEFAULT;  /* tool calls an agent run may make */
int   e_ai_tool_timeout = WPE_AI_TOOL_TIMEOUT_DEFAULT;  /* seconds a tool command
                                          may run before the editor ends it         */
int   e_ai_context_tokens = 0;         /* the window the user sizes requests for; 0 = the model's */
int   e_ai_max_output = WPE_AI_OUTPUT_DEFAULT;  /* tokens one reply may run to        */
char *e_ai_keep_alive = NULL;          /* how long the server keeps the model loaded   */
char *e_ai_temperature = NULL;         /* sampling temperature as typed; NULL = by mode */
int   e_ai_think = WPE_AI_THINK_AUTO;  /* AIThink: auto, on or off for a model that thinks */
int   e_ai_project_scope = WPE_AI_PROJECT_AGENT;  /* where the project instructions
                                          are folded in: the modes that act, every
                                          mode, or nowhere                          */
int   e_ai_project_max = WPE_AI_PROJECT_MAX_DEFAULT;  /* bytes of the instructions
                                          file the prompt carries                   */
int   e_ai_project_max_named = 0;      /* the user named that bound: in his file (WPE_AI_NAMED_FILE)
                                          or in the environment (WPE_AI_NAMED_ENV); 0 when he did not,
                                          whatever the number is                    */
char *e_ai_cafile   = NULL;            /* extra CA/self-signed cert to trust (TLS),
                                          for a local HTTPS bridge; NULL => system
                                          CA store only                          */
char *e_ai_provider = NULL;            /* active provider profile name, or NULL   */
char *e_ai_key      = NULL;            /* OpenAI key typed in the dialog this
                                          session; overrides the key files/env so
                                          Alt-M works before the provider is saved */
char *e_ai_key_for  = NULL;            /* the address e_ai_key was typed for     */
int   e_ai_key_claude = 0;             /* e_ai_key was typed for the Claude API  */

/* ---- provider profiles: named OpenAI-compatible endpoints ---------------- */
static struct wpe_ai_provider *g_ai_providers;
static int                     g_ai_provider_n;

int wpe_ai_provider_count(void) { return g_ai_provider_n; }

const struct wpe_ai_provider *wpe_ai_provider_get(int i)
{
 return (i >= 0 && i < g_ai_provider_n) ? &g_ai_providers[i] : NULL;
}

const struct wpe_ai_provider *wpe_ai_provider_find(const char *name)
{
 int i;
 if (!name) return NULL;
 for (i = 0; i < g_ai_provider_n; i++)
  if (!strcmp(g_ai_providers[i].name, name)) return &g_ai_providers[i];
 return NULL;
}

/* Add a named provider, or replace the fields of one that already has that name.
 * Copies every value; a NULL model/cafile is stored as "", and any @backend but
 * Ollama's is the OpenAI shape, which a profile had before it said which. */
void wpe_ai_provider_set(const char *name, const char *endpoint,
                         const char *model, const char *cafile, int backend)
{
 int i;
 struct wpe_ai_provider *p = NULL;
 if (!name || !*name || !endpoint) return;
 for (i = 0; i < g_ai_provider_n; i++)
  if (!strcmp(g_ai_providers[i].name, name)) { p = &g_ai_providers[i]; break; }
 if (!p) {
  struct wpe_ai_provider *na = realloc(g_ai_providers,
                                       (size_t)(g_ai_provider_n + 1) * sizeof *na);
  if (!na) return;
  g_ai_providers = na;
  p = &g_ai_providers[g_ai_provider_n++];
  memset(p, 0, sizeof *p);
  p->name = ai_strdup(name);
 }
 p->backend = backend == WPE_AI_OLLAMA ? WPE_AI_OLLAMA : WPE_AI_OPENAI;
 free(p->endpoint); p->endpoint = ai_strdup(endpoint);
 free(p->model);    p->model    = ai_strdup(model  ? model  : "");
 free(p->cafile);   p->cafile   = ai_strdup(cafile ? cafile : "");
}

void wpe_ai_provider_forget(const char *name)
{
 int i;
 for (i = 0; name && i < g_ai_provider_n; i++) {
  if (strcmp(g_ai_providers[i].name, name) != 0) continue;
  free(g_ai_providers[i].name);
  free(g_ai_providers[i].endpoint);
  free(g_ai_providers[i].model);
  free(g_ai_providers[i].cafile);
  g_ai_provider_n--;
  memmove(&g_ai_providers[i], &g_ai_providers[i + 1], (size_t)(g_ai_provider_n - i) * sizeof *g_ai_providers);
  return;
 }
}

int wpe_ai_provider_name_usable(const char *name)
{
 if (!name || !*name) return 0;
 if (strlen(name) > WPE_AI_PROVIDER_NAME_MAX) return 0;
 if (strchr(name, '|') || strchr(name, '/')) return 0;
 return 1;
}

int wpe_ai_backend_from_name(const char *name)
{
 if (!name)                          return WPE_AI_OLLAMA;
 if (!strcasecmp(name, "openai"))    return WPE_AI_OPENAI;
 if (!strcasecmp(name, "claude") ||
     !strcasecmp(name, "anthropic")) return WPE_AI_CLAUDE;
 if (!strcasecmp(name, "claudecli") ||
     !strcasecmp(name, "claude-cli") ||
     !strcasecmp(name, "cli"))       return WPE_AI_CLAUDECLI;
 if (!strcasecmp(name, "mock"))      return WPE_AI_MOCK;
 return WPE_AI_OLLAMA;
}

const char *wpe_ai_backend_name(int backend)
{
 switch (backend) {
  case WPE_AI_OPENAI:    return "openai";
  case WPE_AI_CLAUDE:    return "claude";
  case WPE_AI_CLAUDECLI: return "claudecli";
  case WPE_AI_MOCK:      return "mock";
  default:               return "ollama";
 }
}

/* Search PATH for an executable (small, self-contained). */
static int ai_which(const char *prog)
{
 const char *path = getenv("PATH");
 char found[WPE_PATH_SIZE];
 if (!path || !*path) path = "/usr/bin:/bin:/usr/local/bin";
 return wpe_path_search_in(path, prog, found, sizeof found) == 0;
}

int wpe_ai_claude_cli_available(void) { return ai_which("claude"); }

/* True when `m` names a model the Claude backends understand: one of the CLI
   aliases or a full claude-* id.  A model left over from another backend (an
   Ollama name like "qwen3:8b", a Groq id) is NOT one -- passing it to
   `claude --model` fails with "the selected model may not exist / no access",
   so the Claude paths must not send it. */
int wpe_ai_model_is_claude(const char *m)
{
 if (!m || !*m) return 0;
 return !strcmp(m, "default") || !strcmp(m, "sonnet") || !strcmp(m, "opus") ||
        !strcmp(m, "haiku") || !strncmp(m, "claude", 6);
}

/* The model wpe_ai_normalize_model set aside, until the pane has named it. */
static char *g_ai_model_dropped = NULL;

/* Drop a model that cannot belong to the active backend, so a stale value from
   a previous backend does not break it: only the Claude backends can validate
   (their model set is fixed); Ollama / OpenAI-compatible take any name the
   server offers, so those are left alone.  Reset to "" = the backend's default
   (auto-pick / the login default).  Called after the config file and the env
   overrides have both been applied. */
void wpe_ai_normalize_model(void)
{
 if ((e_ai_backend == WPE_AI_CLAUDECLI || e_ai_backend == WPE_AI_CLAUDE) &&
     e_ai_model && *e_ai_model && !wpe_ai_model_is_claude(e_ai_model)) {
  free(g_ai_model_dropped);
  g_ai_model_dropped = e_ai_model;      /* kept to be named in the pane once */
  e_ai_model = ai_strdup("");
 }
}

char *wpe_ai_take_dropped_model(void)
{
 char *m = g_ai_model_dropped;
 g_ai_model_dropped = NULL;
 return m;
}

/* ----- permission dial + claudecli control globals ----------------------- */
int   e_ai_policy          = WPE_AI_POLICY_ASK;
int   e_ai_agent_engine    = WPE_AI_ENGINE_BUILTIN;
int   e_ai_cli_mode        = WPE_AI_CLI_TEXTONLY;
char *e_ai_resume_session;          /* written only by wpe_ai_resume_id_take */
char *e_ai_last_session_id;         /* likewise */

/**
 * wpe_ai_resume_id_take - Keep a session id, or nothing.
 * @slot: e_ai_resume_session or e_ai_last_session_id; @s: the word offered,
 * or NULL to clear the slot.
 *
 * What the user gets: the word after --resume on the Claude command line
 * tool's command line is always an id of the shape the tool gives, whether it
 * came from a saved conversation or from the tool's own answer; a word that
 * is not one (a flag, a forged file's choice) is dropped and the next turn
 * simply starts a fresh conversation.  @s may be the slot's own word.
 */
void wpe_ai_resume_id_take(char **slot, const char *s)
{
 char *old = *slot;

 *slot = NULL;
 if (s != NULL && *s != '\0') {
  if (wpe_ai_session_id_valid(s))
   *slot = ai_strdup(s);
  else
   wpe_ai_trace("resume id refused");
 }
 free(old);
}

/**
 * wpe_ai_resume_id_take_last - Keep the session id the command line tool last answered with.
 * @slot: where it is kept (a conversation's).
 *
 * What the user gets: a conversation goes on in the session the tool gave it, through the one setter, so what stands
 * after --resume is an id or nothing; a turn that gave none leaves the slot as it was.
 */
void wpe_ai_resume_id_take_last(char **slot)
{
 if (e_ai_last_session_id && *e_ai_last_session_id)
  wpe_ai_resume_id_take(slot, e_ai_last_session_id);
}

int wpe_ai_policy_from_name(const char *name)
{
 if (!name)                        return WPE_AI_POLICY_ASK;
 if (!strcasecmp(name, "edits"))   return WPE_AI_POLICY_EDITS;
 if (!strcasecmp(name, "auto"))    return WPE_AI_POLICY_AUTO;
 return WPE_AI_POLICY_ASK;
}

const char *wpe_ai_policy_name(int policy)
{
 switch (policy) {
  case WPE_AI_POLICY_EDITS: return "edits";
  case WPE_AI_POLICY_AUTO:  return "auto";
  default:                  return "ask";
 }
}

/* ----- web access switch ------------------------------------------------- */
int e_ai_web = WPE_AI_WEB_UNSET;

/**
 * wpe_ai_web_from_name - Read an AIWeb value as it stands in xwperc.
 * @name: "on" or "off" (any case); anything else reads as off.
 *
 * A key the user wrote by hand with a stray value keeps the web off, the
 * safe side of a switch about what leaves the machine.
 * Return: WPE_AI_WEB_ON or WPE_AI_WEB_OFF.
 */
int wpe_ai_web_from_name(const char *name)
{
 if (name && !strcasecmp(name, "on")) return WPE_AI_WEB_ON;
 return WPE_AI_WEB_OFF;
}

/**
 * wpe_ai_web_name - The word xwperc carries for a web switch state.
 * Return: "on" or "off".
 */
const char *wpe_ai_web_name(int state)
{
 if (state == WPE_AI_WEB_ON) return "on";
 return "off";
}

/**
 * wpe_ai_web_state - The web switch as this session sees it.
 *
 * XWPE_AI_WEB=1 or 0 in the environment wins for the session (a test, or a
 * user who wants the web off today without touching the file); otherwise
 * the saved AIWeb, which may still be unanswered.  The variable is applied
 * once at startup, like every other XWPE_AI_* override, so the file's own
 * value stays with the config layer and Save Options cannot turn a
 * one-session override into configuration.
 * Return: WPE_AI_WEB_ON, WPE_AI_WEB_OFF or WPE_AI_WEB_UNSET.
 */
int wpe_ai_web_state(void)
{
 return e_ai_web;
}

/* ----- running one command for a tool result ----------------------------- */

/* How much of a command's output the result carries.  Everything past it is
 * read and dropped, never stored: the model gets a bounded result and the
 * command still reaches its own end instead of stalling on a full pipe.  A
 * result that lost bytes this way ends with the cut note, so the model knows
 * it saw the beginning only. */
#define AI_CAPTURE_MAX   WPE_AI_TOOL_OUT_MAX
/* The cut note, one text for every bounded result; the number is the bound. */
#define AI_CAPTURE_CUT_NOTE_FMT "\n(output cut at %d bytes)"
/* Room the note needs after the bounded output, with its NUL. */
#define AI_CAPTURE_CUT_NOTE_ROOM 64
/* One read() at a time, and the scratch buffer it reads into. */
#define AI_CAPTURE_CHUNK 4096
#define AI_CAPTURE_READS_PER_WAKE 16 /* chunks taken per wake: 64 KiB, then the loop runs */
/* What the model reads when a command outlived its time limit. */
#define AI_CAPTURE_TIMEOUT_FMT "TOOL ERROR: timed out after %d s"
#define AI_CAPTURE_MS_PER_S 1000
/* How the command is named in the owner's lines ("... did not end"). */
#define AI_CAPTURE_WHAT "the tool command"
#define AI_CAPTURE_WHAT_HOOK "the edit hook"
#define AI_CAPTURE_WHAT_GIT  "the git command"
/* What the caller reads for a command that could not be started. */
#define AI_CAPTURE_NOT_STARTED "(could not run command)"
#define AI_CAPTURE_NOT_RUN_MAX 512   /* room for the sentence of a start that did not run the command */
#define AI_CAPTURE_NO_MEMORY   "(out of memory)"
/* Exit status of a child whose shell could not be executed, the convention
 * every shell uses for "command not found". */
#define AI_CAPTURE_NOEXEC 127
/* Shells report a child killed by a signal as 128 plus the signal number. */
#define AI_CAPTURE_SIGNAL_BASE 128

/* One command run for the assistant: started by the children's owner, its
 * output read from the editor's loop (or, for the callers that need the
 * answer before they return, from the one bounded wait below), its end
 * reported by the owner. */
struct wpe_ai_capture {
 WpeChild child;           /* the shell, on the owner                          */
 int    leader;            /* its pid, kept after the report: the group's id    */
 char  *out;               /* the bounded output, NUL-terminated                */
 size_t len;               /* bytes kept in out                                 */
 int    cut;               /* bytes past the bound were read and dropped        */
 int    out_open;          /* the output has not reached end of file            */
 int    most_reads;        /* the most chunks one wake took, for the end's trace */
 int    ended;             /* the owner reported the shell's end                */
 int    status;            /* its status in a shell's terms, once ended         */
 int    timed_out;         /* the deadline passed before the command was done   */
 int    timeout_s;         /* the bound, for the result the model reads         */
 int    timer;             /* the deadline on the loop, or WPE_TIMER_NONE       */
 int    tail;              /* keep the LAST bytes (a ring), not the first       */
 int    keep_all;          /* a tool's run: keep its head, its tail and a spill */
 WpeConv *conv;            /* keep_all: the conversation that started it; its long output is kept for that one */
 char  *all;               /* keep_all: the first bytes, up to the spill bound  */
 size_t all_len;           /* bytes in all                                      */
 size_t all_cap;           /* bytes all has room for                            */
 size_t total;             /* keep_all: every byte the command wrote            */
 char  *ring;              /* keep_all: the last AI_KEEP_TAIL bytes             */
 size_t ring_len;          /* bytes in ring                                     */
 size_t max;               /* the most bytes kept                               */
 size_t dropped;           /* tail mode: bytes pushed out of the ring           */
 int    typed_refusal;     /* a start the sandbox would not hold or begin ends with WPE_FACE_EXIT_REFUSED (the git runs) */
 int    waited;            /* the caller waits for it in the one wait: a limit finishes it at once */
 int    start_serial;      /* the number its start was given in the trace (ai_capture_announce_start) */
 int    deadline_owed;     /* the limit passed while the shell's end was known but not yet reported */
 wpe_ai_captured_fn done;  /* the continuation                                  */
 void  *ud;
 void (*gone)(void *ud);   /* asked for: called once, when a cancelled run's output reaches end of file */
 void  *gone_ud;
 int    of_the_run;        /* a tool's command or the hook after an edit: it may change the files of the run */
 int    counted;           /* and the watcher was told that it began */
 int    holds_web;         /* started with the open network: the web switch turned off ends it */
 const char *ended_with;   /* ended by the editor while it ran: what the model reads instead of its output */
 char  *cmd;               /* the command line and its kind, for a start that has to be made once more */
 const WpeContainProfile *profile;
 int    started_again;     /* it was: never a third time */
 int    left_job;          /* a job it left running holds its output, which is dropped from now on */
};

/** Who is told that a command of the run begins (1) and is over (0). */
static void (*ai_capture_runs_watch)(int begins);

void wpe_ai_capture_watch_runs(void (*watch)(int begins))
{
 ai_capture_runs_watch = watch;
}

/** ai_capture_count - Tell the watcher that the command of the run begins, before it is started. */
static void ai_capture_count(struct wpe_ai_capture *c)
{
 if (!c->of_the_run || !ai_capture_runs_watch) return;
 c->counted = 1;
 ai_capture_runs_watch(1);
}

/** What watches the output of a run that is over until the last holder of it is gone. */
struct ai_gone_watch {
 void (*fn)(void *ud);     /* NULL: nobody asked */
 void  *ud;
};

/** The bytes the last finished run of the tail mode pushed out of its ring (valid inside its done). */
static size_t ai_last_dropped;
/** 1 when the last finished run left a job that holds its output (valid inside its done). */
static int ai_last_left_job;

/** The errno of the last start that failed, 0 after one that ran (read through wpe_ai_capture_start_errno). */
static int ai_last_start_errno;

/**
 * ai_bytes_no_nul - Put a question mark in place of every NUL byte of a stretch.
 * @p/@n: the bytes.
 *
 * What the user gets: the output of a hook is read as text by everything after the capture, and a NUL
 * would end it there, hiding the lines after it, where the hook says why it refused.  A NUL is shown as
 * a question mark, as every other control byte is.
 */
static void ai_bytes_no_nul(char *p, size_t n)
{
 size_t i;

 for (i = 0; i < n; i++)
  if (p[i] == '\0') p[i] = '?';
}

/**
 * ai_capture_store_tail - Keep the last bytes of the output, and count the ones that fell out.
 * @c: the run, in tail mode; @buf/@n: the bytes just read.
 *
 * What the user gets: a hook that prints a great deal is shown by its end, where its verdict is,
 * and nothing of the output is ever written to the disk.
 */
static void ai_capture_store_tail(struct wpe_ai_capture *c, const char *buf, size_t n)
{
 size_t over;

 if (n >= c->max) {
  c->dropped += c->len + (n - c->max);
  memcpy(c->out, buf + (n - c->max), c->max);
  ai_bytes_no_nul(c->out, c->max);
  c->len = c->max;
  c->out[c->len] = '\0';
  return;
 }
 over = c->len + n > c->max ? c->len + n - c->max : 0;
 if (over) {
  memmove(c->out, c->out + over, c->len - over);
  c->len -= over;
  c->dropped += over;
 }
 memcpy(c->out + c->len, buf, n);
 ai_bytes_no_nul(c->out + c->len, n);
 c->len += n;
 c->out[c->len] = '\0';
}

/* ----- the whole of a long result, kept for read_result ------------------ */

/* The head and the tail a cut result shows: two thirds and one third of the
 * bound, because the line a failing command ends with is the one that says
 * what failed. */
#define AI_KEEP_HEAD (WPE_AI_TOOL_OUT_MAX * 2 / 3)
#define AI_KEEP_TAIL (WPE_AI_TOOL_OUT_MAX - AI_KEEP_HEAD)
/* The first size of the buffer that holds the output while it is read. */
#define AI_KEEP_FIRST_CAP 16384
/* The note between the head and the tail, with and without a spill to name. */
#define AI_SPILL_NOTE_FMT "\n... (%lu bytes omitted; read_result %ld:%ld-%ld for more) ...\n"
#define AI_SPILL_NOTE_LONG_FMT \
  "\n... (%lu bytes omitted; the first 4 MiB are kept: read_result %ld:%ld-%ld for more) ...\n"
#define AI_SPILL_NOTE_NONE_FMT "\n... (%lu bytes omitted) ...\n"
/* Room for the note's words and numbers, and the lines one read_result window shows. */
#define AI_SPILL_NOTE_ROOM 160
#define AI_SPILL_WINDOW_LINES WPE_AI_READ_LINES
/* Where the kept results live below the state folder: one folder per editor
 * run, one numbered file per cut result. */
#define AI_SPILL_SUB_FMT  "ai-tool-results/s%ld-%d"
#define AI_SPILL_LEAF_FMT "%ld.txt"

/**
 * ai_spill_names - The folder that holds a conversation's kept results and the file name of one of them.
 * @id: the conversation's number for it; @n: the result's number (0 when only the folder is wanted);
 * @sub/@subsz: receive the folder's name below the state folder (one per
 * editor run and conversation, so two editors never share a number and one
 * folder's results are not another's);
 * @leaf/@leafsz: receive the file's name.
 * Return: 0, or -1 when a name did not fit (nothing is then kept or read).
 */
static int ai_spill_names(int id, long n, char *sub, size_t subsz, char *leaf, size_t leafsz)
{
 if (wpe_fmt_whole(sub, subsz, AI_SPILL_SUB_FMT, (long)getpid(), id) != WPE_FMT_OK) return -1;
 if (wpe_fmt_whole(leaf, leafsz, AI_SPILL_LEAF_FMT, n) != WPE_FMT_OK) return -1;
 return 0;
}

/**
 * ai_spill_remove - Take kept result number @n of a conversation away.
 * @id: the conversation's number for its results; @n: the result's number.
 */
static void ai_spill_remove(int id, long n)
{
 char sub[WPE_NAME_MAX], leaf[WPE_NAME_MAX];
 if (n < 1) return;
 if (ai_spill_names(id, n, sub, sizeof sub, leaf, sizeof leaf) != 0) return;
 wpe_write_own_remove(WPE_OWN_STATE, sub, leaf);
}

/**
 * ai_spill_write - Keep the whole of a long result in a file of the editor's own.
 * @bytes/@len: what to keep.
 *
 * What the user gets: the model can read the part of a long command's output
 * that the result had to leave out, by number, with read_result, and nothing
 * of it is ever written outside the editor's own private state folder.  Only
 * the newest WPE_AI_SPILL_MAX_FILES results are kept.
 * Return: the result's number, or 0 when the file could not be written (no
 * home folder, no room): the result then names no number.
 */
static long ai_spill_write(const char *bytes, size_t len)
{
 char sub[WPE_NAME_MAX], leaf[WPE_NAME_MAX];
 WpeWriteOutcome o;
 int id;
 long *count = wpe_conv_spill_of_use(&id);
 long n;
 if (!count) return 0;                      /* no conversation speaks for this step: nothing is kept */
 n = *count + 1;
 if (ai_spill_names(id, n, sub, sizeof sub, leaf, sizeof leaf) != 0) return 0;
 if (wpe_write_own_bytes(WPE_OWN_STATE, sub, leaf, bytes, len, &o) != 0) return 0;
 *count = n;
 wpe_ai_result_origin_keep(id, n);          /* read_result gives the same place back */
 ai_spill_remove(id, n - WPE_AI_SPILL_MAX_FILES);
 return n;
}

/** wpe_ai_spill_origin - See we_ai.h. */
const char *wpe_ai_spill_origin(long n)
{
 int id;
 if (!wpe_conv_spill_of_use(&id)) return "";
 return wpe_ai_result_origin_kept(id, n);
}

char *wpe_ai_spill_read(long n, size_t *len)
{
 char sub[WPE_NAME_MAX], leaf[WPE_NAME_MAX], path[WPE_PATH_SIZE];
 WpeOwnDir d;
 WpeWriteOutcome wo;
 WpeReadOutcome ro;
 int id;
 long *count = wpe_conv_spill_of_use(&id);
 if (!count) return NULL;
 if (n < 1 || n > *count || n <= *count - WPE_AI_SPILL_MAX_FILES) return NULL;
 if (ai_spill_names(id, n, sub, sizeof sub, leaf, sizeof leaf) != 0) return NULL;
 if (wpe_own_dir(WPE_OWN_STATE, sub, WPE_OWN_LOOK, &d, &wo) != 0) return NULL;
 if (wpe_path_join(path, sizeof path, d.path, leaf) != 0) return NULL;
 return wpe_path_read_judged(path, WPE_AI_SPILL_BYTES_MAX, WPE_READ_CUT, len, &ro);
}

long wpe_ai_spill_count(void)
{
 int id;
 long *count = wpe_conv_spill_of_use(&id);
 return count ? *count : 0;
}

/** wpe_ai_spill_forget - Take away every long result a conversation kept and start its numbering again. */
void wpe_ai_spill_forget(long *count, int id)
{
 char sub[WPE_NAME_MAX], leaf[WPE_NAME_MAX];
 long n;
 for (n = *count - WPE_AI_SPILL_MAX_FILES + 1; n <= *count; n++)
  ai_spill_remove(id, n);
 *count = 0;
 if (ai_spill_names(id, 0, sub, sizeof sub, leaf, sizeof leaf) != 0) return;
 wpe_write_own_remove_dir(WPE_OWN_STATE, sub);
}

/**
 * ai_keep_ring - Keep the last AI_KEEP_TAIL bytes of the output.
 * @c: the run; @buf/@n: the bytes just read.
 */
static void ai_keep_ring(struct wpe_ai_capture *c, const char *buf, size_t n)
{
 size_t over;
 if (!c->ring) return;
 if (n >= AI_KEEP_TAIL) {
  memcpy(c->ring, buf + (n - AI_KEEP_TAIL), AI_KEEP_TAIL);
  ai_bytes_no_nul(c->ring, AI_KEEP_TAIL);
  c->ring_len = AI_KEEP_TAIL;
  return;
 }
 over = c->ring_len + n > AI_KEEP_TAIL ? c->ring_len + n - AI_KEEP_TAIL : 0;
 if (over) {
  memmove(c->ring, c->ring + over, c->ring_len - over);
  c->ring_len -= over;
 }
 memcpy(c->ring + c->ring_len, buf, n);
 ai_bytes_no_nul(c->ring + c->ring_len, n);
 c->ring_len += n;
}

/**
 * ai_keep_grow - Make room in the run's buffer for @need more bytes, up to the spill bound.
 * @c: the run; @need: the bytes about to be added.
 * Return: how many of them there is room for (all of them unless the bound is reached).
 */
static size_t ai_keep_grow(struct wpe_ai_capture *c, size_t need)
{
 size_t want = c->all_len + need, cap = c->all_cap;
 char *bigger;
 if (want > WPE_AI_SPILL_BYTES_MAX) want = WPE_AI_SPILL_BYTES_MAX;
 if (want <= c->all_len) return 0;
 if (want > cap) {
  if (cap == 0) cap = AI_KEEP_FIRST_CAP;
  while (cap < want) cap *= 2;
  if (cap > WPE_AI_SPILL_BYTES_MAX) cap = WPE_AI_SPILL_BYTES_MAX;
  bigger = realloc(c->all, cap + 1);
  if (!bigger) return 0;
  c->all = bigger;
  c->all_cap = cap;
 }
 return want - c->all_len;
}

/**
 * ai_capture_store_keep - Keep a tool's output: its head, its tail, and all of it up to the bound.
 * @c: the run, in keep_all mode; @buf/@n: the bytes just read.
 */
static void ai_capture_store_keep(struct wpe_ai_capture *c, const char *buf, size_t n)
{
 size_t room = ai_keep_grow(c, n);
 if (room > n) room = n;
 if (room > 0) {
  memcpy(c->all + c->all_len, buf, room);
  ai_bytes_no_nul(c->all + c->all_len, room);
  c->all_len += room;
 }
 c->total += n;
 ai_keep_ring(c, buf, n);
}

/**
 * ai_keep_lines_before - How many whole lines come before @n bytes of the kept output.
 * @c: the run; @n: the bytes.
 * Return: the newlines in them.
 */
static long ai_keep_lines_before(const struct wpe_ai_capture *c, size_t n)
{
 long lines = 0;
 size_t i;
 for (i = 0; i < n && i < c->all_len; i++)
  if (c->all[i] == '\n') lines++;
 return lines;
}

/**
 * ai_keep_note - The words between the head and the tail of a cut result.
 * @c: the run; @spill: the kept result's number, 0 when none could be kept;
 * @note: receives the words.
 */
static void ai_keep_note(const struct wpe_ai_capture *c, long spill, char *note)
{
 unsigned long omitted = (unsigned long)(c->total - AI_KEEP_HEAD - AI_KEEP_TAIL);
 long from = ai_keep_lines_before(c, AI_KEEP_HEAD) + 1;
 long to = from + AI_SPILL_WINDOW_LINES - 1;
 int said;
 if (spill == 0)
  said = wpe_fmt_whole(note, AI_SPILL_NOTE_ROOM, AI_SPILL_NOTE_NONE_FMT, omitted);
 else if (c->total > c->all_len)
  said = wpe_fmt_whole(note, AI_SPILL_NOTE_ROOM, AI_SPILL_NOTE_LONG_FMT, omitted, spill, from, to);
 else
  said = wpe_fmt_whole(note, AI_SPILL_NOTE_ROOM, AI_SPILL_NOTE_FMT, omitted, spill, from, to);
 if (said != WPE_FMT_OK) note[0] = '\0';
}

/**
 * ai_keep_result - The result of a tool's run: whole when short, else head, note and tail.
 * @c: the settled run; its buffers are read, not handed over.
 *
 * What the user gets: a long output keeps the line its command ended with (a
 * test runner's failure is at the end), and the model is told the number to
 * give read_result for the middle.
 * Return: the malloc'd result, NULL out of memory.
 */
static char *ai_keep_result(struct wpe_ai_capture *c)
{
 char note[AI_SPILL_NOTE_ROOM], *out;
 size_t nl, at = 0;
 long spill;
 WpeConv *was;
 if (c->total <= WPE_AI_TOOL_OUT_MAX) return wpe_fmt_dup_bytes(c->all, c->all_len);   /* a command that printed nothing has no buffer */
 if (c->all_len < AI_KEEP_HEAD || c->ring_len < AI_KEEP_TAIL) return NULL;
 was = wpe_conv_use(c->conv);                /* the long output belongs to the conversation that ran the command */
 spill = ai_spill_write(c->all, c->all_len);
 (void)wpe_conv_use(was);
 ai_keep_note(c, spill, note);
 nl = strlen(note);
 out = malloc(AI_KEEP_HEAD + nl + c->ring_len + 1);
 if (!out) return NULL;
 memcpy(out, c->all, AI_KEEP_HEAD);
 at = AI_KEEP_HEAD;
 memcpy(out + at, note, nl);
 at += nl;
 memcpy(out + at, c->ring, c->ring_len);
 at += c->ring_len;
 out[at] = '\0';
 return out;
}

/**
 * ai_capture_store - Keep as much of one read as the bounded result allows.
 * @c: the run; @buf/@n: the bytes just read.
 *
 * Notes when bytes had to be dropped, so the finished result can say it was
 * cut instead of passing the first part off as the whole.
 */
static void ai_capture_store(struct wpe_ai_capture *c, const char *buf, size_t n)
{
 size_t room;

 if (c->keep_all) {
  ai_capture_store_keep(c, buf, n);
  return;
 }
 if (c->tail) {
  ai_capture_store_tail(c, buf, n);
  return;
 }
 room = c->max - c->len;
 if (n > room) { c->cut = 1; n = room; }
 if (n == 0) return;
 memcpy(c->out + c->len, buf, n);
 c->len += n;
 c->out[c->len] = '\0';
}

/**
 * ai_capture_exit_status - The command's exit status in the shell's terms.
 * @wstatus: the wait status the owner reported for the shell.
 *
 * A command that exited gives its own status; one killed by a signal is
 * reported as 128 plus the signal number, the convention a shell uses, so a
 * caller that shows the status to the user shows what their own shell would.
 */
static int ai_capture_exit_status(int wstatus)
{
 if (WIFEXITED(wstatus)) return WEXITSTATUS(wstatus);
 if (WIFSIGNALED(wstatus)) return AI_CAPTURE_SIGNAL_BASE + WTERMSIG(wstatus);
 return AI_CAPTURE_NOEXEC;
}

/**
 * ai_capture_take_end - Note the shell's end and its status.
 * @c: the run; @wstatus: the wait status; @how: WPE_CHILD_ENDED, or
 * WPE_CHILD_ENDED_UNKNOWN when even SIGKILL did not end it in time.
 *
 * What the user gets: a git of the editor that the sandbox would not hold or
 * could not start ends with the exit number the sandbox's own refusal has
 * (WPE_FACE_EXIT_REFUSED), so the pane tells it from a git that failed by
 * the number and not by the words of the output.
 */
static void ai_capture_take_end(struct wpe_ai_capture *c, int wstatus, int how)
{
 c->ended = 1;
 if (how == WPE_CHILD_ENDED)
  c->status = ai_capture_exit_status(wstatus);
 else
  c->status = AI_CAPTURE_SIGNAL_BASE + SIGKILL;
 if (c->typed_refusal && how == WPE_CHILD_ENDED &&
     (c->child.outcome == WPE_CHILD_OUTCOME_UNSTARTED || c->child.outcome == WPE_CHILD_OUTCOME_REFUSED ||
      c->child.outcome == WPE_CHILD_OUTCOME_CHANGED))
  c->status = WPE_FACE_EXIT_REFUSED;
}

/**
 * ai_capture_close_output - The command's output is done with: stop reading it.
 * @c: the run.
 */
static void ai_capture_close_output(struct wpe_ai_capture *c)
{
 if (!c->out_open) return;
 wpe_fd_close(c->child.out_fd);
 c->child.out_fd = WPE_CHILD_NO_FD;
 c->out_open = 0;
}

/**
 * ai_capture_read_chunk - Take one chunk of the output, and close it at its end.
 * @c: the run.
 * Return: the bytes taken, 0 when nothing waits or the output is closed.
 */
static long ai_capture_read_chunk(struct wpe_ai_capture *c)
{
 char buf[AI_CAPTURE_CHUNK];
 ssize_t n;

 if (!c->out_open) return 0;
 do n = read(c->child.out_fd, buf, sizeof buf);
 while (n < 0 && errno == EINTR);
 if (n > 0) {
  ai_capture_store(c, buf, (size_t)n);
  return (long)n;
 }
 if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
  ai_capture_close_output(c);          /* end of file, or the pipe failed */
 return 0;
}

/**
 * ai_capture_read_ready - Take what the command has written so far.
 * @c: the run, its output open.
 *
 * Reads on even once the result is full, so a chatty command finishes its
 * work instead of blocking on a pipe nobody empties, but takes at most
 * AI_CAPTURE_READS_PER_WAKE chunks and then returns: the loop wakes again
 * for the rest.  A command that floods its output therefore never keeps the
 * editor from reading a key or running a timer.  The descriptor never
 * blocks: the owner made it non-blocking.
 */
static void ai_capture_read_ready(struct wpe_ai_capture *c)
{
 int reads = 0;

 while (reads < AI_CAPTURE_READS_PER_WAKE && ai_capture_read_chunk(c) > 0) {
  reads++;
  if (reads > c->most_reads) c->most_reads = reads;
 }
}

/**
 * ai_capture_settled - Is there nothing more to wait for?
 * @c: the run.
 *
 * A command is done when its shell has ended and its output is done with: at
 * end of file, or left to the jobs that run on (ai_capture_leave_to_jobs).
 * Once the deadline has passed, the shell's end is enough: whatever still
 * holds the output is ended with the shell's group.
 */
static int ai_capture_settled(const struct wpe_ai_capture *c)
{
 if (!c->ended) return 0;
 if (c->timed_out || c->ended_with) return 1;
 return !c->out_open;
}

/**
 * ai_capture_end_command - End a command that outlived its time limit.
 * @c: the run.
 *
 * SIGTERM to its group, so a command that cleans up on it may; the owner's
 * ladder sends SIGKILL after its grace, so one that ignores TERM ends all the
 * same, and reports the end.  A shell that has exited while something it put
 * in the background still holds the output gets the same ladder for what is
 * left of its group.  Nothing waits here.
 */
static void ai_capture_end_command(struct wpe_ai_capture *c)
{
 if (c->child.pid > 0) {
  wpe_child_end(&c->child, SIGTERM);
  return;
 }
 if (c->out_open) wpe_child_rest_end(c->leader, SIGTERM);
}

/** ai_gone_tell - Nothing holds the output any more: tell whoever asked, and free the watch. */
static void ai_gone_tell(struct ai_gone_watch *w)
{
 if (w->fn) w->fn(w->ud);
 free(w);
}

/**
 * ai_gone_on_output - The output of a run that is over: drain it, and tell when the last holder is gone.
 * @fd: the output; @data: the watch, freed here at end of file.
 *
 * As much a wake as a run's own output gets, so a job that floods it never keeps the editor from its keys.
 */
static void ai_gone_on_output(int fd, void *data)
{
 char buf[AI_CAPTURE_CHUNK];
 int reads;

 for (reads = 0; reads < AI_CAPTURE_READS_PER_WAKE; reads++) {
  ssize_t n = read(fd, buf, sizeof buf);

  if (n > 0 || (n < 0 && errno == EINTR)) continue;
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
  wpe_fd_close(fd);                        /* end of file, or the pipe failed */
  ai_gone_tell(data);
  return;
 }
}

/**
 * ai_capture_hand_output_over - Give a run's open output to a watch that drains it to its end.
 * @c: the run, its output open; @fn, @ud: called once when nothing holds the output any more; @fn may be NULL.
 * Return: 1, or 0 when there is no memory for the watch and the output stays the run's.
 */
static int ai_capture_hand_output_over(struct wpe_ai_capture *c, void (*fn)(void *ud), void *ud)
{
 struct ai_gone_watch *w = malloc(sizeof *w);

 if (!w) return 0;
 w->fn = fn;
 w->ud = ud;
 wpe_fd_del(c->child.out_fd);
 if (wpe_fd_add(c->child.out_fd, POLLIN, ai_gone_on_output, w) != 0) {
  wpe_fd_close(c->child.out_fd);
  ai_gone_tell(w);
 }
 c->child.out_fd = WPE_CHILD_NO_FD;      /* the watch owns it now */
 c->out_open = 0;
 return 1;
}

/**
 * ai_capture_leave_to_jobs - The shell ended by itself: its output is what was written until now.
 * @c: the run, its end taken.
 *
 * What the user gets: `server &' answers the assistant at once, and the server runs on until the editor ends,
 * as one whose output goes to a file does.  Which shells leave a job a copy of their output, and for how long,
 * makes no difference.  The job's later output is read and dropped, so a job that writes is not ended by a
 * closed pipe.  Only where the owner keeps what a command leaves running; the jobs of a hook or of git end
 * with it, and their output ends by itself.
 */
static void ai_capture_leave_to_jobs(struct wpe_ai_capture *c)
{
 int waiting = 0;
 long left, n;

 if (!c->out_open || c->timed_out || c->ended_with) return;
 if (!c->profile || c->profile->rest != WPE_CHILD_REST_WITH_EDITOR) return;
 if (ioctl(c->child.out_fd, FIONREAD, &waiting) != 0) return;
 left = waiting;
 do {                                    /* one look more than what waited: it finds the end of the output */
  n = ai_capture_read_chunk(c);
  left -= n;
 } while (n > 0 && left >= 0);
 if (c->out_open) c->left_job = ai_capture_hand_output_over(c, NULL, NULL);
}

/**
 * ai_capture_watch_until_gone - Keep a cancelled run's output watched until nothing holds it, if asked.
 * @c: the run, about to be handed over.
 *
 * Every program the command started holds the pipe its output goes through, so its end of file says that the
 * last of them is gone, with no clock and no signal of the editor's own child.  A program that closed its
 * output lets go early; the caller asks the group once when this tells it.  A run whose output already ended
 * tells at once.
 */
static void ai_capture_watch_until_gone(struct wpe_ai_capture *c)
{
 if (!c->gone) return;
 wpe_ai_trace("agent tool output watched until gone open=%d", c->out_open);
 if (!c->out_open || !ai_capture_hand_output_over(c, c->gone, c->gone_ud))
  c->gone(c->gone_ud);
}

/**
 * ai_capture_let_go - Hand a command still running over to the owner.
 * @c: the run, about to be freed.
 *
 * Esc, the task's end, or a bounded wait that ran out: the command is ended
 * on the owner's ladder with nobody called back, so freeing @c is safe at
 * once and nothing of the command is left behind.  This is an asked end, so
 * what the shell left running in its group goes with it, whether the output
 * is still held or not: only a command that ended by itself leaves a
 * background job, which is kept until the editor ends.
 */
static void ai_capture_let_go(struct wpe_ai_capture *c)
{
 if (c->timer != WPE_TIMER_NONE) wpe_timer_del(c->timer);
 c->timer = WPE_TIMER_NONE;
 ai_capture_watch_until_gone(c);
 if (c->child.pid > 0) {
  wpe_contain_run_let_go(c->child.pid);
  wpe_child_end_detached(&c->child, SIGTERM);
 } else if (c->out_open) {
  wpe_contain_run_let_go(c->leader);
  wpe_child_rest_end(c->leader, SIGTERM);
 }
 ai_capture_close_output(c);
}

/**
 * ai_capture_free - Give a run's memory back; the command is gone or let go.
 */
static void ai_capture_free(struct wpe_ai_capture *c)
{
 if (c->counted && ai_capture_runs_watch) ai_capture_runs_watch(0);
 free(c->out);
 free(c->all);
 free(c->ring);
 free(c->cmd);
 free(c);
}

/* The same for a git of the editor's own, in words for the user: they are the reason a commit was not made. */
#define AI_CAPTURE_GIT_LATE_FMT "git did not finish within %d s"
#define AI_CAPTURE_GIT_LATE_WHERE " (Command limit in Options > AI > Advanced)"

/**
 * ai_capture_git_late_result - What a git of the editor's own that ran out of time leaves as its words.
 * @timeout_s: the bound that was exceeded.
 * Return: a malloc'd line, or NULL out of memory.
 *
 * What the user gets: "could not commit the changeset: git did not finish within 60 s", and where the limit
 * is set when it is theirs, for a signing program that waits for a password for instance.
 */
static char *ai_capture_git_late_result(int timeout_s)
{
 char line[sizeof AI_CAPTURE_GIT_LATE_FMT + sizeof AI_CAPTURE_GIT_LATE_WHERE + 16];
 const char *where = timeout_s == e_ai_tool_timeout ? AI_CAPTURE_GIT_LATE_WHERE : "";

 WPE_FMT_SHOWN(line, AI_CAPTURE_GIT_LATE_FMT "%s", timeout_s, where);
 return ai_strdup(line);
}

/**
 * ai_capture_timeout_result - The result the model reads for a command that timed out.
 * @timeout_s: the bound that was exceeded.
 *
 * Names the limit, so the model can split the work or the user can raise
 * AIToolTimeout, instead of a silent empty result.
 * Return: a malloc'd line, or NULL out of memory.
 */
static char *ai_capture_timeout_result(int timeout_s)
{
 char line[80];
 snprintf(line, sizeof line, AI_CAPTURE_TIMEOUT_FMT, timeout_s);
 return ai_strdup(line);
}

char *wpe_ai_tool_result_mark_cut(char *result, size_t len)
{
 char note[AI_CAPTURE_CUT_NOTE_ROOM];
 size_t need;
 char *grown;
 snprintf(note, sizeof note, AI_CAPTURE_CUT_NOTE_FMT, WPE_AI_TOOL_OUT_MAX);
 need = len + strlen(note) + 1;
 grown = realloc(result, need);
 if (!grown) return result;
 memcpy(grown + len, note, strlen(note) + 1);
 return grown;
}

/**
 * ai_capture_not_run_result - The result of a start whose command was never run.
 * @c: the settled run.
 * Return: the malloc'd sentence, or NULL when the command ran (or nothing is
 * known about it), or when it was ended by the deadline.
 *
 * What the user gets: when the sandbox could not run a command, the model
 * reads one sentence of the editor's own saying why, instead of whatever a
 * sandbox program wrote on the way.  The command wrote nothing, so the
 * sentence is the whole result.
 */
static char *ai_capture_not_run_result(struct wpe_ai_capture *c)
{
 char sentence[AI_CAPTURE_NOT_RUN_MAX];

 if (c->timed_out) return NULL;
 if (!wpe_contain_outcome_text(&c->child, WPE_STARTPLAN_SHELL, sentence, sizeof sentence))
  return NULL;
 return ai_strdup(sentence);
}

/**
 * ai_capture_take_result - Turn what was read into the result the model gets.
 * @c: the settled run; its output buffer is handed over.
 *
 * A command that ran out of time answers the timeout line; one the sandbox
 * never ran answers the editor's sentence for that; a cut result ends with
 * the cut note; an untouched one is returned as read.
 * Return: the malloc'd result, never NULL (a short note out of memory).
 */
static char *ai_capture_take_result(struct wpe_ai_capture *c)
{
 char *out = c->out;
 char *not_run = ai_capture_not_run_result(c);

 c->out = NULL;
 if (c->ended_with) {                 /* what it had written came over a network the user has taken back */
  free(out);
  free(not_run);
  out = ai_strdup(c->ended_with);
 } else if (not_run) {
  free(out);
  out = not_run;
 } else if (c->timed_out && !c->tail) {
  free(out);
  out = c->waited ? ai_capture_git_late_result(c->timeout_s) : ai_capture_timeout_result(c->timeout_s);
 } else if (c->keep_all) {
  free(out);
  out = ai_keep_result(c);
 } else if (out && c->cut) {
  out = wpe_ai_tool_result_mark_cut(out, c->len);
 }
 if (!out) return ai_strdup(AI_CAPTURE_NO_MEMORY);
 return out;
}

/**
 * ai_capture_new_sized - A run with its result buffer, nothing started yet.
 * @timeout_s: the bound in seconds; @max: the bytes kept; @tail: keep the last bytes, not the first.
 * Return: the run, or NULL out of memory.
 */
static struct wpe_ai_capture *ai_capture_new_sized(int timeout_s, size_t max, int tail)
{
 struct wpe_ai_capture *c = calloc(1, sizeof *c);

 if (!c) return NULL;
 c->out = malloc(max + AI_CAPTURE_CUT_NOTE_ROOM);
 if (!c->out) { free(c); return NULL; }
 c->out[0] = '\0';
 c->max = max;
 c->tail = tail;
 c->timeout_s = timeout_s;
 c->timer = WPE_TIMER_NONE;
 c->child.pid = 0;
 c->child.out_fd = WPE_CHILD_NO_FD;
 return c;
}

/** ai_capture_new - A run that keeps the first bytes of its output, up to the tool bound. */
static struct wpe_ai_capture *ai_capture_new(int timeout_s)
{
 return ai_capture_new_sized(timeout_s, AI_CAPTURE_MAX, 0);
}

/**
 * ai_capture_new_keeping - A run for a tool step: keeps the head, the tail and the whole of the output.
 * @timeout_s: the bound in seconds.
 * Return: the run, or NULL out of memory.
 */
static struct wpe_ai_capture *ai_capture_new_keeping(int timeout_s)
{
 struct wpe_ai_capture *c = ai_capture_new(timeout_s);
 if (!c) return NULL;
 c->ring = malloc(AI_KEEP_TAIL);
 if (!c->ring) {
  ai_capture_free(c);
  return NULL;
 }
 c->keep_all = 1;
 c->conv = wpe_conv_in_use();
 return c;
}

static void ai_capture_progress(struct wpe_ai_capture *c);
static int ai_capture_time_out(struct wpe_ai_capture *c);
static int ai_capture_again(struct wpe_ai_capture *c);

/**
 * ai_capture_pay_deadline - The shell's end is reported: pay a limit that passed while it was waiting to be.
 * @c: the run, its end taken.
 *
 * What the user gets: a command that ended in time is answered with its own status; a hook or a git whose
 * output something still holds is ended at its limit.
 * Return: 1 when the run was finished and freed.
 */
static int ai_capture_pay_deadline(struct wpe_ai_capture *c)
{
 if (!c->deadline_owed) return 0;
 c->deadline_owed = 0;
 if (ai_capture_settled(c)) return 0;
 return ai_capture_time_out(c);
}

/**
 * ai_capture_on_ended - The owner reports the shell's end.
 * @child: the shell; @wstatus: its wait status; @how: how it ended;
 * @data: the run.
 */
static void ai_capture_on_ended(WpeChild *child, int wstatus, int how, void *data)
{
 struct wpe_ai_capture *c = data;

 (void)child;
 if (wpe_contain_layer_again() && ai_capture_again(c)) return;
 ai_capture_take_end(c, wstatus, how);
 ai_capture_leave_to_jobs(c);
 if (ai_capture_pay_deadline(c)) return;
 ai_capture_progress(c);
}

/**
 * ai_capture_what - How the owner's lines name a command of @profile.
 * @profile: the kind of command it is.
 *
 * The status row says what left programs running or did not end, so the
 * hook and git are named as such and not as the model's tool command.
 * Return: a string that outlives the start.
 */
static const char *ai_capture_what(const WpeContainProfile *profile)
{
 if (profile == &wpe_contain_hook) return AI_CAPTURE_WHAT_HOOK;
 if (profile == &wpe_contain_git || profile == &wpe_contain_git_commit ||
     profile == &wpe_contain_git_commit_ssh)
  return AI_CAPTURE_WHAT_GIT;
 return AI_CAPTURE_WHAT;
}

/** The starts the editor has announced, the serial of the next trace line pair. */
static int ai_start_serial;

/**
 * ai_capture_announce_start - Say in the trace which family the start about to be made belongs to.
 * @ud: the run.
 *
 * What a test reads to know where the editor is: `agent tool start n=<serial> family=<word>`, written at the
 * last point before the fork (the containment layer calls it after every look the start asked for, which
 * may have started commands of its own), so the line is the last start line when this command starts and
 * its pid line follows it.  Free when no trace is on.
 */
static void ai_capture_announce_start(void *ud)
{
 struct wpe_ai_capture *c = ud;

 c->start_serial = ++ai_start_serial;
 wpe_ai_trace("agent tool start n=%d family=%s", c->start_serial, wpe_ai_wait_start_family(c->waited));
}

/**
 * ai_capture_spawn - Start the command in a session of its own.
 * @c: the run; @cmd: the command line, handed to `/bin/sh -c` as written;
 * @profile: what kind of command it is, which decides what it is given.
 *
 * Its own session: no controlling terminal, so the command cannot paint on
 * the editor's screen through /dev/tty, and a signal to its group ends a
 * pipeline whole.  Its input is /dev/null, so a command that reads input
 * fails at once instead of taking the user's keys; its standard error joins
 * standard output, the one stream every caller parses.  It dies with the
 * editor.  Only the capture faces below call it, each with its own profile.
 * Return: 0 when it runs, -1 when it could not be started.
 */
static int ai_capture_spawn(struct wpe_ai_capture *c, const char *cmd,
                            const WpeContainProfile *profile)
{
 char *argv[4];
 WpeChildSpec spec;

 argv[0] = WPE_STARTPLAN_SHELL;
 argv[1] = "-c";
 argv[2] = (char *)cmd;
 argv[3] = NULL;
 memset(&spec, 0, sizeof spec);
 spec.argv = argv;
 spec.io = WPE_CHILD_IO_PIPES;
 spec.group = WPE_CHILD_OWN_SESSION;
 spec.stdin_null = 1;
 spec.stderr_to_stdout = 1;
 spec.die_with_editor = 1;
 spec.side_pty_slave = WPE_CHILD_NO_FD;
 spec.tty_fd = WPE_CHILD_NO_FD;
 spec.what = ai_capture_what(profile);
 if (c->keep_all)                     /* a tool's command: the folder of the conversation that runs it, not the editor's own */
  spec.cwd = wpe_conv_folder_of(c->conv);
 spec.about_to_start = ai_capture_announce_start;
 spec.about_to_start_ud = c;
 wpe_ai_contain_places_register();   /* the sandbox shows what the user granted, and never the state folder */
 if (wpe_contain_start(profile, &spec, &c->child, ai_capture_on_ended, c) != 0) {
  ai_last_start_errno = errno;       /* the frees that follow a failed start may not keep it */
  return -1;
 }
 c->leader = c->child.pid;
 c->out_open = 1;
 wpe_ai_trace("agent tool pid=%d n=%d", c->leader, c->start_serial);
 return 0;
}

/* ---- a run whose result comes back on the loop: a tool step ---- */

/**
 * ai_capture_finish - Hand the settled run's result to its continuation.
 * @c: the run, freed here before the continuation runs (which may start the
 * next command).
 *
 * The end line carries the editor's own instant, so whoever reads the trace
 * measures the command's end against the deadline on the editor's clock and
 * not against a clock of theirs that a slow machine moves.
 */
static void ai_capture_finish(struct wpe_ai_capture *c)
{
 wpe_ai_captured_fn done = c->done;
 void *ud = c->ud;
 int status = c->status, timed_out = c->timed_out, most_reads = c->most_reads;
 long at_ms = (long)wpe_clock_ms();
 char *result;

 if (c->timer != WPE_TIMER_NONE) wpe_timer_del(c->timer);
 c->timer = WPE_TIMER_NONE;
 ai_capture_close_output(c);
 ai_last_dropped = c->dropped;
 ai_last_left_job = c->left_job;
 result = ai_capture_take_result(c);
 ai_capture_free(c);
 wpe_ai_trace("agent tool done status=%d timed_out=%d most_reads=%d at_ms=%ld",
              status, timed_out, most_reads, at_ms);
 done(result, status, timed_out, ud);
}

/**
 * ai_capture_progress - A run on the loop moved on: finish it when settled.
 * @c: the run.  The bounded wait asks ai_capture_settled itself.
 */
static void ai_capture_progress(struct wpe_ai_capture *c)
{
 if (!c->done) return;
 if (ai_capture_settled(c)) ai_capture_finish(c);
}

/** ai_capture_on_output - The loop's callback: the command wrote, or ended its output. */
static void ai_capture_on_output(int fd, void *data)
{
 struct wpe_ai_capture *c = data;

 (void)fd;
 ai_capture_read_ready(c);
 ai_capture_progress(c);
}

/**
 * ai_capture_end_is_known - Did the shell end, with its end not yet handed to the run?
 * @c: the run.
 *
 * Two states: the owner has set the child's pid to 0 and is running the layer's look before it calls the
 * run back; or the owner's handler reaped the shell and its report waits behind another child's.
 * What the user gets: a command that ended in time is never answered as timed out because the look after
 * it ran past the limit.
 */
static int ai_capture_end_is_known(const struct wpe_ai_capture *c)
{
 if (c->ended) return 0;
 if (c->child.pid <= 0) return 1;
 return wpe_child_ended(&c->child, NULL) == WPE_CHILD_ENDED;
}

/**
 * ai_capture_settle_late - The limit ran out on a command that is waited for: end it, answer now.
 * @c: the run, freed here.
 *
 * The command is handed to the owner's ladder and the caller gets its answer
 * now; one that had not ended counts as ended by the editor's SIGTERM, so a
 * caller that checks the status never takes a command cut short for one
 * that did its job.
 */
static void ai_capture_settle_late(struct wpe_ai_capture *c)
{
 ai_capture_let_go(c);
 if (!c->ended) c->status = AI_CAPTURE_SIGNAL_BASE + SIGTERM;
 ai_capture_finish(c);
}

/**
 * ai_capture_time_out - The command's limit has passed: mark it and end it.
 * @c: the run.
 * Return: 1 when the run was finished and freed (a run that is waited for), 0 when it goes on to its end report.
 *
 * A run on the loop is ended on the ladder and its result comes with the owner's report; a run its caller
 * waits for is answered at once.  The line carries the editor's instant of the deadline, which is the
 * instant the ladder's polite signal goes out: the grace a command got is the end line's instant less this
 * one, on the editor's clock.
 */
static int ai_capture_time_out(struct wpe_ai_capture *c)
{
 long at_ms = (long)wpe_clock_ms();

 c->timed_out = 1;
 wpe_ai_trace("agent tool deadline after %d s at_ms=%ld", c->timeout_s, at_ms);
 if (c->waited) {
  ai_capture_settle_late(c);
  return 1;
 }
 ai_capture_end_command(c);
 return 0;
}

/**
 * ai_capture_on_deadline - AIToolTimeout ran out with the command not done.
 * @data: the run.
 *
 * A command whose end is known but not yet reported is not late: the limit is owed until the report.
 * Otherwise the command is ended; a step's result comes when the owner reports the end, at most its grace and
 * the kill grace later, and a run that is waited for is answered at once.
 */
static void ai_capture_on_deadline(void *data)
{
 struct wpe_ai_capture *c = data;

 c->timer = WPE_TIMER_NONE;
 if (ai_capture_end_is_known(c)) {
  c->deadline_owed = 1;
  return;
 }
 if (ai_capture_time_out(c)) return;
 ai_capture_progress(c);
}

/**
 * ai_capture_watch - Put the run's output and deadline on the editor's loop.
 * @c: a started run.
 *
 * The bound the deadline is armed with goes to the trace under the start's
 * own serial, so a command that was ended early, or one that ran on past the
 * limit the user meant, can be told which limit held it without waiting that
 * limit out.
 * Return: 1, or 0 when the loop has no room for one of them.
 */
static int ai_capture_watch(struct wpe_ai_capture *c)
{
 long ms = (long)c->timeout_s * AI_CAPTURE_MS_PER_S;

 if (wpe_fd_add(c->child.out_fd, POLLIN, ai_capture_on_output, c) != 0) return 0;
 c->timer = wpe_timer_add(ms, 0, ai_capture_on_deadline, c);
 if (c->timer <= WPE_TIMER_NONE) {
  c->timer = WPE_TIMER_NONE;
  return 0;
 }
 wpe_ai_trace("agent tool bound=%d s n=%d", c->timeout_s, c->start_serial);
 return 1;
}

/**
 * ai_capture_again - Start the command of @c once more: it never ran, with the session's downloads it was
 * given.  What the failed start wrote goes with it, and its limit counts anew.
 * Return: 1 when it runs again, 0 when the run ends as it is.
 */
static int ai_capture_again(struct wpe_ai_capture *c)
{
 if (c->started_again || !c->done || !c->cmd || c->timed_out || c->ended_with) return 0;
 c->started_again = 1;
 ai_capture_close_output(c);
 if (c->timer != WPE_TIMER_NONE) wpe_timer_del(c->timer);
 c->timer = WPE_TIMER_NONE;
 c->len = c->all_len = c->ring_len = c->total = c->dropped = 0;
 c->cut = c->most_reads = 0;
 c->deadline_owed = 0;                /* the limit of the start that failed is not this one's */
 if (c->out) c->out[0] = '\0';
 if (ai_capture_spawn(c, c->cmd, c->profile) != 0) return 0;
 if (ai_capture_watch(c)) return 1;
 ai_capture_let_go(c);
 c->out_open = 0;
 return 0;
}

/**
 * ai_capture_start - Start a command on the loop, held as @profile says.
 * @cmd, @timeout_s, @done, @ud: as wpe_ai_capture_start; @profile: the kind
 * of command it is.
 * Return: the run, or NULL when it could not be started.
 */
static wpe_ai_capture *ai_capture_start_with(struct wpe_ai_capture *c, const char *cmd,
                                             wpe_ai_captured_fn done, void *ud,
                                             const WpeContainProfile *profile)
{
 ai_last_start_errno = 0;             /* a start that fails before the spawn says nothing of an older one */
 if (!c) return NULL;
 ai_capture_count(c);
 if (ai_capture_spawn(c, cmd, profile) != 0) {
  ai_capture_free(c);
  return NULL;
 }
 ai_last_start_errno = 0;             /* the look before the command ran the loop: a start made inside it may have failed */
 c->done = done;
 c->ud = ud;
 c->cmd = ai_strdup(cmd);             /* without it a command that never ran is told as that, not started again */
 c->profile = profile;
 if (!ai_capture_watch(c)) {
  ai_capture_let_go(c);
  ai_capture_free(c);
  return NULL;
 }
 return c;
}

static wpe_ai_capture *ai_capture_start(const char *cmd, int timeout_s,
                                        wpe_ai_captured_fn done, void *ud,
                                        const WpeContainProfile *profile)
{
 struct wpe_ai_capture *c = ai_capture_new_keeping(timeout_s);

 if (c) {
  c->of_the_run = 1;                  /* a tool's command and an edit hook: both may change the files of the run */
  c->holds_web = profile->net == WPE_CONTAIN_NET_OPEN;
 }
 return ai_capture_start_with(c, cmd, done, ud, profile);
}

size_t wpe_ai_capture_dropped(void)
{
 return ai_last_dropped;
}

int wpe_ai_capture_left_job(void)
{
 return ai_last_left_job;
}

int wpe_ai_capture_start_errno(void)
{
 return ai_last_start_errno;
}

wpe_ai_capture *wpe_ai_capture_start_hooks(const char *cmd, int timeout_s, int own, wpe_ai_captured_fn done, void *ud)
{
 return ai_capture_start_with(ai_capture_new_sized(timeout_s, WPE_AI_HOOK_SAID_MAX, 1), cmd, done, ud,
                              own ? &wpe_contain_git_hooks_own : &wpe_contain_git_hooks);
}

wpe_ai_capture *wpe_ai_capture_start_hook(const char *cmd, int timeout_s, wpe_ai_captured_fn done, void *ud)
{
 return ai_capture_start(cmd, timeout_s, done, ud, &wpe_contain_hook);
}

wpe_ai_capture *wpe_ai_capture_start_tool(const char *cmd, int timeout_s, int with_git, int with_net,
                                          wpe_ai_captured_fn done, void *ud)
{
 /* the web switch opens the network of the command, behind the blackholes, unless the caller closes it */
 int web = with_net == WPE_AI_NET_THIS_COMMAND || (with_net && wpe_ai_web_state() == WPE_AI_WEB_ON);

 if (with_git && web)
  return ai_capture_start(cmd, timeout_s, done, ud, &wpe_contain_tool_web_git);
 if (with_git)
  return ai_capture_start(cmd, timeout_s, done, ud, &wpe_contain_tool_git);
 if (web)
  return ai_capture_start(cmd, timeout_s, done, ud, &wpe_contain_tool_web);
 return ai_capture_start(cmd, timeout_s, done, ud, &wpe_contain_tool);
}

int wpe_ai_capture_leader(const wpe_ai_capture *c)
{
 return c ? c->leader : 0;
}

void wpe_ai_capture_on_gone(wpe_ai_capture *c, void (*fn)(void *ud), void *ud)
{
 if (!c) return;
 c->gone = fn;
 c->gone_ud = ud;
}

void wpe_ai_capture_cancel(wpe_ai_capture *c)
{
 if (!c) return;
 wpe_ai_trace("agent tool cancelled pid=%d", c->leader);
 ai_capture_let_go(c);
 ai_capture_free(c);
}

int wpe_ai_capture_holds_web(const wpe_ai_capture *c)
{
 return c && c->holds_web && !(ai_capture_end_is_known(c) && !c->out_open);
}

void wpe_ai_capture_end_with(wpe_ai_capture *c, const char *result)
{
 if (!c || c->ended_with) return;
 c->ended_with = result;
 wpe_ai_trace("agent tool ended by the editor pid=%d", c->leader);
 if (c->timer != WPE_TIMER_NONE) wpe_timer_del(c->timer);
 c->timer = WPE_TIMER_NONE;
 ai_capture_end_command(c);
 ai_capture_progress(c);
}

/* ---- a run whose caller needs the result before it returns ----
 * The checkpoint, the changeset review and the look after a command read the command's answer inline, so
 * they wait for it in the one wait of the assistant (we_ai_wait.c): the command runs on the loop like a
 * tool step's, and the loop is served while the caller waits.  The end and its status come from the owner. */

/**
 * ai_capture_report - Hand the caller the status and whether the bound fired.
 */
static void ai_capture_report(int *status, int exited, int *timed_out, int fired)
{
 if (status) *status = exited;
 if (timed_out) *timed_out = fired;
}

/**
 * ai_capture_not_started - The answer of a command that was not started.
 * @status/@timed_out: the caller's; @kind: why the start was not made.
 *
 * What the user gets: a start that Strict containment refused on a system that cannot hold it (or that the
 * host plan cannot hold, PLAN_HOST, which today only a capture outside a git workspace can reach) ends with
 * the sandbox's own refusal number (WPE_FACE_EXIT_REFUSED), like a helper that would not hold the command, so
 * the pane says the sandbox could not be started instead of that git failed.  Every other reason (busy, a
 * record that could not be kept, a system failure, a stop) keeps status 127.
 * Return: the malloc'd sentence of a start that failed.
 */
static char *ai_capture_not_started(int *status, int *timed_out, WpeContainNotMade kind)
{
 int exited = AI_CAPTURE_NOEXEC;

 if (kind == WPE_CONTAIN_NOT_MADE_PLAN_STRICT || kind == WPE_CONTAIN_NOT_MADE_PLAN_HOST)
  exited = WPE_FACE_EXIT_REFUSED;
 ai_capture_report(status, exited, timed_out, 0);
 return ai_strdup(AI_CAPTURE_NOT_STARTED);
}

/**
 * ai_capture_start_failure - Why a waited start returned no run.
 * @had_run: 1 when a run was made for it (and the containment was asked), 0 when none could be.
 *
 * Read right after the failed start, while the reason wpe_contain_start recorded is still its own.  A
 * start the containment made and the loop then could not watch is a system failure.
 * Return: the reason.
 */
static WpeContainNotMade ai_capture_start_failure(int had_run)
{
 WpeContainNotMade why = wpe_contain_start_not_made();

 if (!had_run || why == WPE_CONTAIN_NOT_MADE_NONE)
  return WPE_CONTAIN_NOT_MADE_SYSTEM;
 return why;
}

/**
 * ai_capture_stopped - The answer of a command that Esc, the end of its family or the editor's end cut short.
 * @status/@timed_out: the caller's.
 * Return: the empty text, with the status of a command ended by SIGTERM and the timeout flag, as a command
 * that ran out of time is answered, so every caller already knows the path.
 */
static char *ai_capture_stopped(int *status, int *timed_out)
{
 ai_capture_report(status, AI_CAPTURE_SIGNAL_BASE + SIGTERM, timed_out, 1);
 return ai_strdup("");
}

/**
 * ai_run_capture - Run a command and wait for it on the loop, held as
 * @profile says.
 * @cmd: the command line; @timeout_s: the bound; @status, @timed_out: as
 * wpe_ai_run_capture_git_status (either may be NULL); @profile: the kind of
 * command it is.
 * Return: the malloc'd result (never NULL: a start that failed gives a note).
 *
 * The door of every command the assistant waits for: a start of a family that was stopped or ran out of
 * time is refused before it spawns; the command otherwise runs on the loop and is waited for in the one wait.
 */
static char *ai_run_capture(const char *cmd, int timeout_s, int *status,
                            int *timed_out, const WpeContainProfile *profile)
{
 WpeAiWaitRun run;
 struct wpe_ai_capture *c;
 int had_run;

 if (wpe_ai_wait_start_refused()) return ai_capture_not_started(status, timed_out, WPE_CONTAIN_NOT_MADE_NONE);
 c = ai_capture_new(timeout_s);
 had_run = c != NULL;      /* the start frees c when it fails */
 if (c) {
  c->waited = 1;
  c->typed_refusal = 1;
 }
 wpe_ai_wait_run_init(&run);
 run.cap = ai_capture_start_with(c, cmd, wpe_ai_wait_run_done, &run, profile);
 if (!run.cap) {
  WpeContainNotMade why = ai_capture_start_failure(had_run);

  if (why == WPE_CONTAIN_NOT_MADE_STOPPED) return ai_capture_stopped(status, timed_out);   /* Esc ended the wait for the command that was stopped */
  return ai_capture_not_started(status, timed_out, why);
 }
 wpe_ai_wait_run(&run);
 if (!run.done) return ai_capture_stopped(status, timed_out);
 ai_capture_report(status, run.status, timed_out, run.timed_out);
 return run.result;
}

char *wpe_ai_run_capture_git_status(const char *cmd, int *status)
{
 return ai_run_capture(cmd, e_ai_tool_timeout, status, NULL, &wpe_contain_git);
}

char *wpe_ai_run_capture_git_facts_status(const char *cmd, int *status, int user_files)
{
 if (user_files)
  return ai_run_capture(cmd, WPE_AI_FACTS_TIMEOUT_S, status, NULL, &wpe_contain_git_facts_user);
 return ai_run_capture(cmd, WPE_AI_FACTS_TIMEOUT_S, status, NULL, &wpe_contain_git_facts);
}

char *wpe_ai_run_capture_git_commit_status(const char *cmd, int *status, int signing)
{
 if (signing == WPE_CONTAIN_SIGN_SSH)
  return ai_run_capture(cmd, e_ai_tool_timeout, status, NULL, &wpe_contain_git_commit_ssh);
 if (signing == WPE_CONTAIN_SIGN_GPG)
  return ai_run_capture(cmd, e_ai_tool_timeout, status, NULL, &wpe_contain_git_commit_gpg);
 return ai_run_capture(cmd, e_ai_tool_timeout, status, NULL, &wpe_contain_git_commit);
}

int wpe_ai_enabled(void)
{
 const char *e = getenv("XWPE_AI_ENABLE");   /* test/dev force-enable override */
 if (e && *e == '1') return 1;
 return (WpeEditor && (WpeEditor->edopt & ED_AI_ENABLE)) ? 1 : 0;
}

/* strdup that never returns the same buffer we are about to leak; small and
 * self-contained so this file does not depend on WpeStrdup's semantics. */
static char *ai_strdup(const char *s)
{
 char *p;
 size_t n;
 if (!s) s = "";
 n = strlen(s) + 1;
 p = malloc(n);
 if (p) memcpy(p, s, n);
 return p;
}

/* ----- the file's values vs. the session's ------------------------------- */
/* One xwperc key an XWPE_AI_* variable may shadow for the session.  The value
 * the file carried is kept here while the e_ai_* global holds the effective
 * one, so Save Options can write the file's value back unchanged. */
struct ai_file_value {
 int   shadowed;   /* the session value came from the environment, not the file */
 int   ival;       /* the file's value of an int key                             */
 char *sval;       /* the file's value of a string key, or NULL                  */
};
static struct ai_file_value g_ai_file[WPE_AI_CFG_KEYS];

/* The global each key lives in: one pointer is set, by the key's type. */
struct ai_cfg_binding { int *ival; char **sval; };
static const struct ai_cfg_binding g_ai_cfg_bind[WPE_AI_CFG_KEYS] = {
 { &e_ai_backend,      NULL },              /* WPE_AI_CFG_BACKEND      */
 { &e_ai_policy,       NULL },              /* WPE_AI_CFG_POLICY       */
 { NULL,               &e_ai_endpoint },    /* WPE_AI_CFG_ENDPOINT     */
 { NULL,               &e_ai_model },       /* WPE_AI_CFG_MODEL        */
 { NULL,               &e_ai_cafile },      /* WPE_AI_CFG_CAFILE       */
 { &e_ai_agent_engine, NULL },              /* WPE_AI_CFG_AGENT_ENGINE */
 { &e_ai_host_adapter, NULL },              /* WPE_AI_CFG_HOST_ADAPTER */
 { NULL,               &e_ai_search_url },  /* WPE_AI_CFG_SEARCH_URL   */
 { &e_ai_tool_timeout, NULL },              /* WPE_AI_CFG_TOOL_TIMEOUT */
 { &e_ai_answer_timeout, NULL },            /* WPE_AI_CFG_ANSWER_TIMEOUT */
 { &e_ai_project_scope, NULL },             /* WPE_AI_CFG_PROJECT_SCOPE */
 { &e_ai_project_max,  NULL },              /* WPE_AI_CFG_PROJECT_MAX   */
 { &e_ai_web,          NULL },              /* WPE_AI_CFG_WEB           */
 { &e_ai_context_tokens, NULL },            /* WPE_AI_CFG_CONTEXT_TOKENS */
 { &e_ai_max_output,   NULL },              /* WPE_AI_CFG_MAX_OUTPUT    */
 { NULL,               &e_ai_keep_alive },  /* WPE_AI_CFG_KEEP_ALIVE    */
 { NULL,               &e_ai_temperature }, /* WPE_AI_CFG_TEMPERATURE   */
 { &e_ai_stall_limit, NULL },               /* WPE_AI_CFG_STALL_LIMIT */
 { &e_ai_agent_max_steps, NULL },           /* WPE_AI_CFG_AGENT_MAX_STEPS */
 { &e_ai_think,        NULL },              /* WPE_AI_CFG_THINK       */
 { &e_ai_stall_notice, NULL },              /* WPE_AI_CFG_STALL_NOTICE */
 { &e_ai_stall_policy, NULL },              /* WPE_AI_CFG_STALL_POLICY */
 { &e_ai_tool_form,    NULL },              /* WPE_AI_CFG_TOOL_FORM    */
};

/**
 * ai_file_remember - Keep the current value of one key as the file's value.
 */
static void ai_file_remember(enum wpe_ai_cfg_key key)
{
 struct ai_file_value *v = &g_ai_file[key];
 const struct ai_cfg_binding *b = &g_ai_cfg_bind[key];
 v->shadowed = 0;
 v->ival = b->ival ? *b->ival : 0;
 free(v->sval);
 v->sval = (b->sval && *b->sval) ? ai_strdup(*b->sval) : NULL;
}

/**
 * ai_file_remember_all - Snapshot the overridable keys as the file loaded them.
 *
 * Taken with the built-in defaults already baked in and BEFORE the environment
 * is read, so what is remembered is exactly what Save Options would write
 * without any XWPE_AI_* variable set.
 */
static void ai_file_remember_all(void)
{
 int key;
 for (key = 0; key < WPE_AI_CFG_KEYS; key++)
  ai_file_remember((enum wpe_ai_cfg_key)key);
}

/**
 * ai_file_shadow - Note that the session value of a key is not the file's.
 */
static void ai_file_shadow(enum wpe_ai_cfg_key key)
{
 g_ai_file[key].shadowed = 1;
}

int wpe_ai_cfg_int_to_save(enum wpe_ai_cfg_key key)
{
 if (g_ai_file[key].shadowed)
  return g_ai_file[key].ival;
 return *g_ai_cfg_bind[key].ival;
}

const char *wpe_ai_cfg_str_to_save(enum wpe_ai_cfg_key key)
{
 const char *s;
 if (g_ai_file[key].shadowed)
  s = g_ai_file[key].sval;
 else
  s = *g_ai_cfg_bind[key].sval;
 return s ? s : "";
}

void wpe_ai_cfg_user_changed(enum wpe_ai_cfg_key key)
{
 g_ai_file[key].shadowed = 0;
}

unsigned wpe_ai_cfg_marks(void)
{
 unsigned marks = 0;
 int key;
 for (key = 0; key < WPE_AI_CFG_KEYS; key++)
  if (g_ai_file[key].shadowed)
   marks |= 1u << key;
 return marks;
}

void wpe_ai_cfg_marks_put_back(unsigned marks)
{
 int key;
 for (key = 0; key < WPE_AI_CFG_KEYS; key++)
  g_ai_file[key].shadowed = (marks & (1u << key)) != 0;
}

/**
 * ai_config_bake_defaults - Give the keys a value an empty config can run with.
 */
static void ai_config_bake_defaults(void)
{
 if (!e_ai_endpoint)
  e_ai_endpoint = ai_strdup(WPE_OLLAMA_DEFAULT_ENDPOINT);
 if (!e_ai_model)
  e_ai_model = ai_strdup("");
}

int wpe_ai_endpoint_untouched(void)
{
 return e_ai_endpoint && strcmp(e_ai_endpoint, WPE_OLLAMA_DEFAULT_ENDPOINT) == 0;
}

static void ai_config_apply_env_sizes(void);

/**
 * ai_config_apply_env - Let the XWPE_AI_* variables override the file for this run.
 *
 * Each key a variable replaces is marked shadowed, so Save Options keeps the
 * file's own value for it: the override is for this session, not configuration.
 */
static void ai_config_apply_env(void)
{
 const char *e;

 if ((e = getenv("XWPE_AI_BACKEND"))) {
  e_ai_backend = wpe_ai_backend_from_name(e);
  ai_file_shadow(WPE_AI_CFG_BACKEND);
 }
 if ((e = getenv("XWPE_AI_POLICY"))) {
  e_ai_policy = wpe_ai_policy_from_name(e);
  ai_file_shadow(WPE_AI_CFG_POLICY);
 }
 if ((e = getenv("XWPE_AI_WEB")) && (*e == '0' || *e == '1')) {
  e_ai_web = (*e == '1') ? WPE_AI_WEB_ON : WPE_AI_WEB_OFF;
  ai_file_shadow(WPE_AI_CFG_WEB);
 }
 if ((e = getenv("XWPE_AI_AGENT_ENGINE"))) {
  e_ai_agent_engine = (!strcmp(e, "claude-code") || !strcmp(e, "host"))
                        ? WPE_AI_ENGINE_CLAUDE_HOST : WPE_AI_ENGINE_BUILTIN;
  ai_file_shadow(WPE_AI_CFG_AGENT_ENGINE);
 }
 if ((e = getenv("XWPE_AI_HOST_ADAPTER"))) {
  e_ai_host_adapter = !strcmp(e, "text") ? WPE_AI_HOST_ADAPTER_TEXT
                                         : WPE_AI_HOST_ADAPTER_CLAUDE;
  ai_file_shadow(WPE_AI_CFG_HOST_ADAPTER);
 }
 if ((e = getenv("XWPE_AI_ENDPOINT"))) {
  free(e_ai_endpoint);
  e_ai_endpoint = ai_strdup(e);
  ai_file_shadow(WPE_AI_CFG_ENDPOINT);
 }
 if ((e = getenv("XWPE_AI_MODEL"))) {
  free(e_ai_model);
  e_ai_model = ai_strdup(e);
  ai_file_shadow(WPE_AI_CFG_MODEL);
 }
 if ((e = getenv("XWPE_AI_CAFILE"))) {
  free(e_ai_cafile);
  e_ai_cafile = (*e) ? ai_strdup(e) : NULL;
  ai_file_shadow(WPE_AI_CFG_CAFILE);
 }
 if ((e = getenv("XWPE_AI_SEARCH_URL"))) {
  free(e_ai_search_url);
  e_ai_search_url = (*e) ? ai_strdup(e) : NULL;
  ai_file_shadow(WPE_AI_CFG_SEARCH_URL);
 }
 if ((e = getenv("XWPE_AI_TOOL_TIMEOUT"))) {
  e_ai_tool_timeout = wpe_ai_tool_timeout_from_text(e);
  ai_file_shadow(WPE_AI_CFG_TOOL_TIMEOUT);
 }
 if ((e = getenv("XWPE_AI_TIMEOUT"))) {
  e_ai_answer_timeout = wpe_ai_answer_timeout_from_text(e);
  ai_file_shadow(WPE_AI_CFG_ANSWER_TIMEOUT);
 }
 if ((e = getenv("XWPE_AI_STALL_LIMIT"))) {
  e_ai_stall_limit = wpe_ai_stall_limit_from_text(e);
  ai_file_shadow(WPE_AI_CFG_STALL_LIMIT);
 }
 if ((e = getenv("XWPE_AI_STALL_NOTICE"))) {
  e_ai_stall_notice = wpe_ai_stall_notice_from_text(e);
  ai_file_shadow(WPE_AI_CFG_STALL_NOTICE);
 }
 if ((e = getenv("XWPE_AI_STALL_POLICY"))) {
  e_ai_stall_policy = wpe_ai_stall_policy_from_name(e);
  ai_file_shadow(WPE_AI_CFG_STALL_POLICY);
 }
 if ((e = getenv("XWPE_AI_TOOL_FORM"))) {
  e_ai_tool_form = wpe_ai_tool_form_from_name(e);
  ai_file_shadow(WPE_AI_CFG_TOOL_FORM);
 }
 if ((e = getenv("XWPE_AI_AGENT_MAX_STEPS"))) {
  e_ai_agent_max_steps = wpe_ai_agent_max_steps_from_text(e);
  ai_file_shadow(WPE_AI_CFG_AGENT_MAX_STEPS);
 }
 if ((e = getenv("XWPE_AI_PROJECT_INSTRUCTIONS"))) {
  e_ai_project_scope = wpe_ai_project_scope_from_name(e);
  ai_file_shadow(WPE_AI_CFG_PROJECT_SCOPE);
 }
 if ((e = getenv("XWPE_AI_PROJECT_INSTRUCTIONS_MAX"))) {
  e_ai_project_max = wpe_ai_project_max_from_text(e);
  e_ai_project_max_named |= WPE_AI_NAMED_ENV;
  ai_file_shadow(WPE_AI_CFG_PROJECT_MAX);
 }
 ai_config_apply_env_sizes();
}

/**
 * ai_config_apply_env_sizes - Let the environment size the window and the reply.
 *
 * XWPE_AI_CONTEXT_TOKENS, XWPE_AI_MAX_OUTPUT_TOKENS, XWPE_AI_KEEP_ALIVE and
 * XWPE_AI_TEMPERATURE replace the file's values for this session only, so a
 * test or a one-off run can size a request without touching the user's file.
 */
static void ai_config_apply_env_sizes(void)
{
 const char *e;
 if ((e = getenv("XWPE_AI_CONTEXT_TOKENS"))) {
  e_ai_context_tokens = wpe_ai_tokens_from_text(e, 0);
  ai_file_shadow(WPE_AI_CFG_CONTEXT_TOKENS);
 }
 if ((e = getenv("XWPE_AI_MAX_OUTPUT_TOKENS"))) {
  e_ai_max_output = wpe_ai_tokens_from_text(e, WPE_AI_OUTPUT_DEFAULT);
  ai_file_shadow(WPE_AI_CFG_MAX_OUTPUT);
 }
 if ((e = getenv("XWPE_AI_KEEP_ALIVE"))) {
  free(e_ai_keep_alive);
  e_ai_keep_alive = *e ? ai_strdup(e) : NULL;
  ai_file_shadow(WPE_AI_CFG_KEEP_ALIVE);
 }
 if ((e = getenv("XWPE_AI_TEMPERATURE"))) {
  free(e_ai_temperature);
  e_ai_temperature = *e ? ai_strdup(e) : NULL;
  ai_file_shadow(WPE_AI_CFG_TEMPERATURE);
 }
 if ((e = getenv("XWPE_AI_THINK"))) {
  e_ai_think = wpe_ai_think_from_name(e);
  ai_file_shadow(WPE_AI_CFG_THINK);
 }
}

/**
 * wpe_ai_think_from_name - The AIThink setting a value names.
 * @name: the value from xwperc or XWPE_AI_THINK (NULL allowed).
 *
 * "on" and "off" force thinking; anything else, a typing slip included, is
 * auto, so a mistyped value never turns a model's thinking on or off by
 * accident.
 * Return: WPE_AI_THINK_ON, WPE_AI_THINK_OFF or WPE_AI_THINK_AUTO.
 */
int wpe_ai_think_from_name(const char *name)
{
 if (!name)                     return WPE_AI_THINK_AUTO;
 if (!strcasecmp(name, "on"))   return WPE_AI_THINK_ON;
 if (!strcasecmp(name, "off"))  return WPE_AI_THINK_OFF;
 return WPE_AI_THINK_AUTO;
}

/**
 * wpe_ai_think_name - The word Save Options writes for an AIThink setting.
 */
const char *wpe_ai_think_name(int think)
{
 switch (think) {
  case WPE_AI_THINK_ON:  return "on";
  case WPE_AI_THINK_OFF: return "off";
  default:               return "auto";
 }
}

static int ai_whole_seconds_from_text(const char *text, int fallback);
static int ai_bounded_seconds_from_text(const char *text, int max, int fallback);

/**
 * wpe_ai_tool_timeout_from_text - The seconds an AIToolTimeout value names.
 * @text: the key's or variable's value.
 *
 * Only a whole string of digits from 1 to WPE_AI_TOOL_TIMEOUT_MAX counts:
 * "30s", "-5", an empty value and "99999999" keep the default.  So a mistyped
 * key never removes the bound, which a command would then outlive for as long
 * as it likes, and a number too big to count in milliseconds on a 32-bit
 * platform never becomes a deadline that wraps and never fires.
 * XWPE_AI_TOOL_TIMEOUT for one session is read the same way.
 * Return: the seconds a command the assistant runs may take.
 */
int wpe_ai_tool_timeout_from_text(const char *text)
{
 return ai_bounded_seconds_from_text(text, WPE_AI_TOOL_TIMEOUT_MAX,
                                     WPE_AI_TOOL_TIMEOUT_DEFAULT);
}

/**
 * wpe_ai_answer_timeout_from_text - The seconds an XWPE_AI_TIMEOUT value names.
 * @text: the variable's value.
 *
 * Only a whole string of digits from 1 to WPE_AI_ANSWER_TIMEOUT_MAX counts:
 * "30s", "-5", an empty value and "99999999" keep the default.  So a mistyped
 * variable never removes the bound (a request can never wait for ever, which a
 * timeout of 0 would mean), and a number too big to count in milliseconds on a
 * 32-bit platform never becomes a deadline that wraps and ends the request at
 * once.  AIAnswerTimeout in the options file is read the same way.
 * Return: the seconds a request waits for the server's first byte.
 */
int wpe_ai_answer_timeout_from_text(const char *text)
{
 return ai_bounded_seconds_from_text(text, WPE_AI_ANSWER_TIMEOUT_MAX,
                                     WPE_AI_ANSWER_TIMEOUT_DEFAULT);
}

/**
 * wpe_ai_stall_limit_from_text - The seconds an AIStallLimit value names.
 * @text: the key's or variable's value.
 *
 * Zero means no bound.  Only a whole string of digits not above
 * WPE_AI_STALL_MAX counts: "1m" or "-1" or "99999999" keeps the default, so a
 * mistyped key never starts ending replies after a second the user did not
 * mean, and a user who wrote "1m" is not silently given one second.
 * Return: the seconds a begun reply may go without a byte, 0 for never.
 */
int wpe_ai_stall_limit_from_text(const char *text)
{
 return ai_whole_seconds_from_text(text, WPE_AI_STALL_DEFAULT);
}

/**
 * ai_whole_seconds_from_text - The seconds a stall key's value names, strictly.
 * @text: the value; @fallback: what a value that is not whole seconds gives.
 *
 * The one reading of AIStallLimit and AIStallNotice: only a whole string of
 * digits not above WPE_AI_STALL_MAX counts.
 * Return: the seconds, or @fallback.
 */
static int ai_whole_seconds_from_text(const char *text, int fallback)
{
 long seconds = 0;
 if (!text || !*text) return fallback;
 for (; *text; text++) {
  if (*text < '0' || *text > '9') return fallback;
  seconds = seconds * 10 + (*text - '0');
  if (seconds > WPE_AI_STALL_MAX) return fallback;
 }
 return (int)seconds;
}

/**
 * ai_bounded_seconds_from_text - The seconds a timeout's value names, strictly.
 * @text: the value; @max: the largest seconds taken; @fallback: what a value
 * that is not whole seconds gives.
 *
 * The reading of a bound that has to stay inside the arithmetic the editor
 * counts it in: only a whole string of digits from 1 to @max counts, so "30s"
 * keeps @fallback instead of becoming 30, and a number above @max keeps
 * @fallback instead of becoming a bound the editor cannot represent.  Zero
 * keeps @fallback too, because for a timeout it would mean "wait for ever".
 * Return: the seconds, or @fallback.
 */
static int ai_bounded_seconds_from_text(const char *text, int max, int fallback)
{
 long seconds = 0;
 if (!text || !*text) return fallback;
 for (; *text; text++) {
  if (*text < '0' || *text > '9') return fallback;
  seconds = seconds * 10 + (*text - '0');
  if (seconds > max) return fallback;
 }
 if (seconds <= 0) return fallback;
 return (int)seconds;
}

/**
 * wpe_ai_agent_max_steps_from_text - The step limit an AIAgentMaxSteps value names.
 * @text: the key's or variable's value.
 *
 * Only a whole string of digits from 1 to WPE_AI_STEPS_MAX counts; "0",
 * "20 steps" or "99999" keeps the default, so a mistyped key never leaves a
 * run that stops before its first tool call.
 * Return: the number of tool calls an agent run may make.
 */
int wpe_ai_agent_max_steps_from_text(const char *text)
{
 long steps = 0;
 if (!text || !*text) return WPE_AI_STEPS_DEFAULT;
 for (; *text; text++) {
  if (*text < '0' || *text > '9') return WPE_AI_STEPS_DEFAULT;
  steps = steps * 10 + (*text - '0');
  if (steps > WPE_AI_STEPS_MAX) return WPE_AI_STEPS_DEFAULT;
 }
 return steps > 0 ? (int)steps : WPE_AI_STEPS_DEFAULT;
}

/**
 * wpe_ai_stall_notice_from_text - The seconds an AIStallNotice value names.
 * @text: the key's or variable's value.
 *
 * Whole seconds for both phases, read by the same strict rule as AIStallLimit
 * ("1m" keeps the built-in times, so a mistyped value never makes the editor
 * chatter).  0: the built-in pair, 15 s before the first byte and 10 s inside
 * an answer.
 * Return: seconds, 0 for the built-in pair.
 */
int wpe_ai_stall_notice_from_text(const char *text)
{
 return ai_whole_seconds_from_text(text, WPE_AI_STALL_NOTICE_DEFAULT);
}

/**
 * wpe_ai_stall_notice_seconds - How long a silence lasts before the user is told.
 *
 * AIStallNotice in the options file, or XWPE_AI_STALL_NOTICE for one session.
 * Only the notice depends on it: nothing ends because of it.
 * Return: seconds, 0 for the built-in pair.
 */
int wpe_ai_stall_notice_seconds(void)
{
 return e_ai_stall_notice;
}

/**
 * wpe_ai_stall_policy_from_name - The AIStallPolicy a value names.
 * @name: the value from xwperc or XWPE_AI_STALL_POLICY (NULL allowed).
 *
 * "wait", "retry" and "cancel"; anything else, a typing slip included, is
 * "ask", so a mistyped value never cancels or retries a run by accident.
 * Return: WPE_AI_LIVE_POLICY_*.
 */
int wpe_ai_stall_policy_from_name(const char *name)
{
 if (!name)                        return WPE_AI_LIVE_POLICY_ASK;
 if (!strcasecmp(name, "wait"))    return WPE_AI_LIVE_POLICY_WAIT;
 if (!strcasecmp(name, "retry"))   return WPE_AI_LIVE_POLICY_RETRY;
 if (!strcasecmp(name, "cancel"))  return WPE_AI_LIVE_POLICY_CANCEL;
 return WPE_AI_LIVE_POLICY_ASK;
}

/**
 * wpe_ai_stall_policy_name - The word Save Options writes for an AIStallPolicy.
 * @policy: WPE_AI_LIVE_POLICY_*.
 */
const char *wpe_ai_stall_policy_name(int policy)
{
 switch (policy) {
  case WPE_AI_LIVE_POLICY_WAIT:   return "wait";
  case WPE_AI_LIVE_POLICY_RETRY:  return "retry";
  case WPE_AI_LIVE_POLICY_CANCEL: return "cancel";
  default:                        return "ask";
 }
}

/**
 * wpe_ai_tool_form_from_name - The AIToolForm a value names.
 * @name: the value from xwperc or XWPE_AI_TOOL_FORM (NULL allowed).
 *
 * "native" asks a server of the OpenAI shape for its own calls; anything else,
 * a typing slip included, is "text", the TOOL line every server reads.
 * Return: WPE_AI_TOOL_FORM_*.
 */
int wpe_ai_tool_form_from_name(const char *name)
{
 if (name && !strcasecmp(name, "native")) return WPE_AI_TOOL_FORM_NATIVE;
 return WPE_AI_TOOL_FORM_TEXT;
}

/**
 * wpe_ai_tool_form_name - The word Save Options writes for an AIToolForm.
 * @form: WPE_AI_TOOL_FORM_*.
 */
const char *wpe_ai_tool_form_name(int form)
{
 if (form == WPE_AI_TOOL_FORM_NATIVE) return "native";
 return "text";
}

/**
 * wpe_ai_project_scope_from_name - The scope an AIProjectInstructions value names.
 * @name: the value from xwperc or the environment (NULL allowed).
 *
 * A user who mistypes the key keeps the default, agent, rather than losing the
 * instructions where the assistant acts or paying for them on every turn.
 * Return: WPE_AI_PROJECT_ALL, WPE_AI_PROJECT_OFF, else WPE_AI_PROJECT_AGENT.
 */
int wpe_ai_project_scope_from_name(const char *name)
{
 if (!name)                      return WPE_AI_PROJECT_AGENT;
 if (!strcasecmp(name, "all"))   return WPE_AI_PROJECT_ALL;
 if (!strcasecmp(name, "off"))   return WPE_AI_PROJECT_OFF;
 return WPE_AI_PROJECT_AGENT;
}

/**
 * wpe_ai_project_scope_name - The word Save Options and the trace write for a scope.
 */
const char *wpe_ai_project_scope_name(int scope)
{
 switch (scope) {
  case WPE_AI_PROJECT_ALL: return "all";
  case WPE_AI_PROJECT_OFF: return "off";
  default:                 return "agent";
 }
}

/**
 * wpe_ai_project_max_from_text - The bound an AIProjectInstructionsMax value names.
 * @text: the value from xwperc or the environment (NULL allowed).
 *
 * The prompt's buffers are allocated from this bound, so a value that is not
 * a positive number means the default and one above WPE_AI_PROJECT_MAX_CAP
 * means the cap: a mistyped key neither drops the instructions nor asks for
 * memory no instructions file needs.
 */
int wpe_ai_project_max_from_text(const char *text)
{
 long bytes = text ? atol(text) : 0;
 if (bytes <= 0) return WPE_AI_PROJECT_MAX_DEFAULT;
 if (bytes > WPE_AI_PROJECT_MAX_CAP) return WPE_AI_PROJECT_MAX_CAP;
 return (int)bytes;
}

/**
 * ai_endpoint_now - The user's model server as it is set now (the dialog changes it while the editor runs).
 *
 * Handed to the Ollama filter, which relays an engine's requests to that server and nowhere else.
 */
static const char *ai_endpoint_now(void)
{
 return e_ai_endpoint;
}

void wpe_ai_config_init(void)
{
 /* a key an editor that was killed in the middle of a save left beside its file */
 wpe_write_own_aside_sweep(WPE_OWN_CONFIG, WPE_AI_FILE_OPENAI, wpe_child_process_exists);
 wpe_write_own_aside_sweep(WPE_OWN_CONFIG, WPE_AI_FILE_ANTHROPIC, wpe_child_process_exists);
 wpe_contain_ollama_endpoint_set(ai_endpoint_now);
 ai_config_bake_defaults();
 ai_file_remember_all();
 ai_notes_from_settings();       /* before the environment: the addresses are the settings' own */
 ai_config_apply_env();

 /* Both the file and the env overrides are in now -- drop a model that cannot
    belong to the resolved backend (e.g. an Ollama name left over from a previous
    session while the backend is now Claude CLI), so it does not break the run. */
 wpe_ai_normalize_model();
 /* A model goes with its backend: under an environment backend the session's
    model (dropped just above, or auto-picked later) is not the file's, whose
    own backend needs it again on the next plain launch. */
 if (g_ai_file[WPE_AI_CFG_BACKEND].shadowed)
  ai_file_shadow(WPE_AI_CFG_MODEL);
}

/* ----- observability ----------------------------------------------------- */
void wpe_ai_trace(const char *fmt, ...)
{
 va_list ap;

 va_start(ap, fmt);
 wpe_trace_vline(getenv("XWPE_AI_TRACE"), fmt, ap);
 va_end(ap);
}

/* ===================== backend request/response shaping =================== */

/* The path prefix carried by the configured endpoint URL (e.g. "/v1",
 * "/openai/v1", "/api/v1") and the query behind it, as written; empty for a bare host.
 * Lets the OpenAI-compatible endpoint include the version segment the way Groq
 * (/openai/v1) and OpenRouter (/api/v1) do, instead of assuming /v1 at the root.
 * However long it is, it is whole: with a part of it, or with /v1 in its place, the
 * request would go to an address the user did not write.
 * Return: the prefix (free it), or NULL out of memory. */
static char *ai_endpoint_prefix(void)
{
 char host[256];
 int port = 0, https = 0;
 if (!e_ai_endpoint ||
     wpe_http_parse_url(e_ai_endpoint, host, sizeof host, &port, &https, NULL, 0) != 0)
  return strdup("");
 return wpe_http_path_dup(e_ai_endpoint);
}

/* The path an OpenAI-compatible server has at its root.  Ollama has it too, beside its own API, but its own
 * requests (/api/tags, /api/chat) go to the root itself. */
#define AI_COMPATIBLE_ROOT "/v1"
/* The port Ollama listens on unless it is told another. */
#define AI_OLLAMA_PORT 11434

/** ai_without_path - @url without its path, its query kept (free it); NULL when memory was refused. */
static char *ai_without_path(const char *url, const char *path)
{
 const char *host = strstr(url, "://") + strlen("://");      /* the caller has read a scheme */
 int upto = (int)(host - url + strcspn(host, "/"));
 const char *query = strchr(path, '?');

 if (query) return wpe_fmt_dup("%.*s/%s", upto, url, query);
 return wpe_fmt_dup("%.*s", upto, url);
}

/**
 * wpe_ai_ollama_address - The address Ollama is asked at, when it is not the one in the field.
 * @url: the address in the field; @left_over: it was there for another kind of server and he did not touch it;
 * @why: receives what was done to it, the first half of the sentence that tells him.
 *
 * What the user gets: his host and his path stay, a proxy's http://box/ollama included.  Only a path that is
 * exactly /v1, which another kind of server has at its root, is taken off.  An address with a path that another
 * provider left in the field gives way to the local server, so that what he asks Ollama never goes to that
 * provider; at Ollama's own port it was an Ollama already, and its host stays.  An address that cannot be read
 * here stays as he wrote it, so that the connection names what is wrong with it.
 * Return: the address (free it), or NULL to keep the one there is.
 */
char *wpe_ai_ollama_address(const char *url, int left_over, const char **why)
{
 char host[256], *path, *instead = NULL;
 int port = 0, https = 0;
 int compatible_root, is_ollamas;
 size_t l;
 if (!url || wpe_http_parse_url(url, host, sizeof host, &port, &https, NULL, 0) != 0) return NULL;
 path = wpe_http_path_dup(url);
 if (!path) return NULL;
 l = strcspn(path, "?");
 while (l && path[l - 1] == '/') l--;
 compatible_root = l == strlen(AI_COMPATIBLE_ROOT) && strncmp(path, AI_COMPATIBLE_ROOT, l) == 0;
 is_ollamas = !left_over || port == AI_OLLAMA_PORT;
 if (compatible_root && is_ollamas) {
  *why = AI_COMPATIBLE_ROOT " is taken off";
  instead = ai_without_path(url, path);
 } else if ((l || https) && left_over) {      /* a bare https:// address is a provider's too */
  *why = "The address was another server's";
  instead = strdup("http://localhost:11434");
 }
 free(path);
 return instead;
}

int wpe_ai_address_local(const char *url)
{
 char host[256];
 int port = 0, https = 0;
 if (!url || wpe_http_parse_url(url, host, sizeof host, &port, &https, NULL, 0) != 0) return 0;
 return !strcasecmp(host, "localhost") || !strcmp(host, "::1") || !strcmp(host, "[::1]") ||
        !strncmp(host, "127.", strlen("127."));
}

/** ai_path_is_compatible - Does @path (its query aside) end in /v1, as the address of a server of the OpenAI shape does? */
static int ai_path_is_compatible(const char *path)
{
 size_t l = strcspn(path, "?"), root = strlen(AI_COMPATIBLE_ROOT);
 while (l && path[l - 1] == '/') l--;
 return l >= root && !strncmp(path + l - root, AI_COMPATIBLE_ROOT, root);
}

/** ai_port_is_compatible - Do servers of the OpenAI shape usually listen at @port of this machine? */
static int ai_port_is_compatible(int port)
{
 int i;
 for (i = 0; i < WPE_AI_LOCAL_PORTS; i++)
  if (wpe_ai_local_ports[i] == port) return port != AI_OLLAMA_PORT;
 return 0;
}

const int wpe_ai_local_ports[WPE_AI_LOCAL_PORTS] = { 8080, 1234, 8000, AI_OLLAMA_PORT, 20128 };

/* The address whose protocol a list of models told this session, and that protocol. */
static char *g_ai_learnt_at;
static int   g_ai_learnt;
/* The address confirmed with a guessed protocol, until its first request has asked; NULL for none. */
static char *g_ai_guessed_at;

/** ai_address_is - Is @kept the address the settings name now? */
static int ai_address_is(const char *kept)
{
 return kept && e_ai_endpoint && strcmp(kept, e_ai_endpoint) == 0;
}

void wpe_ai_protocol_learnt(void)
{
 free(g_ai_learnt_at);
 g_ai_learnt_at = e_ai_endpoint ? strdup(e_ai_endpoint) : NULL;
 g_ai_learnt = e_ai_backend;
 if (ai_address_is(g_ai_guessed_at)) wpe_ai_protocol_guess_settled();
}

void wpe_ai_protocol_guessed(void)
{
 char *path;
 int certain;
 wpe_ai_protocol_guess_settled();
 if ((e_ai_backend != WPE_AI_OLLAMA && e_ai_backend != WPE_AI_OPENAI) || !e_ai_endpoint || !*e_ai_endpoint) return;
 if (ai_address_is(g_ai_learnt_at) && g_ai_learnt == e_ai_backend) return;
 path = wpe_http_path_dup(e_ai_endpoint);
 certain = !path || (e_ai_backend == WPE_AI_OPENAI && ai_path_is_compatible(path));
 free(path);
 if (!certain) g_ai_guessed_at = strdup(e_ai_endpoint);
}

int wpe_ai_protocol_is_guess(void)
{
 return (e_ai_backend == WPE_AI_OLLAMA || e_ai_backend == WPE_AI_OPENAI) && ai_address_is(g_ai_guessed_at);
}

void wpe_ai_protocol_guess_settled(void)
{
 free(g_ai_guessed_at);
 g_ai_guessed_at = NULL;
}

int wpe_ai_protocol_guess(const char *url, int otherwise)
{
 char host[256], *path;
 int port = 0, https = 0, guess = otherwise;
 if (url && g_ai_learnt_at && strcmp(url, g_ai_learnt_at) == 0) return g_ai_learnt;
 if (!url || wpe_http_parse_url(url, host, sizeof host, &port, &https, NULL, 0) != 0) return otherwise;
 path = wpe_http_path_dup(url);
 if (!path) return otherwise;
 if (port == AI_OLLAMA_PORT) {
  if (!*path && !wpe_ai_address_local(url)) guess = WPE_AI_OLLAMA;
 } else if (ai_path_is_compatible(path) || (wpe_ai_address_local(url) && ai_port_is_compatible(port)))
  guess = WPE_AI_OPENAI;
 free(path);
 return guess;
}

/**
 * ai_key_leaf - The name of a key file.
 * @claude: 1 for the Claude API's; @provider: the profile, or NULL or "" for none; @out/@n: receive it.
 * Return: 0, or -1 when it does not fit.
 */
static int ai_key_leaf(int claude, const char *provider, char *out, size_t n)
{
 int named = !claude && provider && *provider;
 if (wpe_fmt_whole(out, n, "%s%s%s", claude ? WPE_AI_FILE_ANTHROPIC : WPE_AI_FILE_OPENAI,
                   named ? "-" : "", named ? provider : "") != WPE_FMT_OK)
  return -1;
 return 0;
}

/**
 * ai_config_file - The path of a file in the user's configuration folder.
 * @leaf: the file's name; @out/@n: receive the path.
 * Return: 0, or -1 when the editor has no configuration folder (no home
 * folder is known) or the path does not fit.
 *
 * A configuration folder is the user's own, or there is none: a key is never
 * looked for in a ".config" under the folder the editor was started in.
 */
static int ai_config_file(const char *leaf, char *out, size_t n)
{
 char dir[WPE_PATH_SIZE];
 if (wpe_config_dir(dir, sizeof dir) != 0) return -1;
 return wpe_path_join(out, n, dir, leaf);
}

/* The second line of a key file: the address its key is for. */
#define AI_KEY_FOR_LEAD "# for "

/**
 * wpe_ai_key_aside_make - Write a key typed in the settings dialog beside its file, with the address it was
 * typed for.
 * @a: the side file, put in place with wpe_write_own_aside_commit or removed with wpe_write_aside_drop;
 * @claude: 1 for a Claude API key; @provider: the profile (NULL or "" for none); @key: the key;
 * @address: the server it is for; @o: receives why it cannot be kept.
 * Return: 0 when the key is on the disk beside its place, -1 when not.
 *
 * What the user gets: a key that cannot be kept is known before any setting is saved. In place it is
 * <config folder>/openai-api-key[-<provider>] or anthropic-api-key, readable by you alone from its first
 * byte, and it says which server the key may go to. A link at that name, or a file of another user, is
 * never written through.
 */
int wpe_ai_key_aside_make(WpeWriteAside *a, int claude, const char *provider, const char *key,
                          const char *address, WpeWriteOutcome *o)
{
 char leaf[WPE_NAME_SIZE], path[WPE_PATH_SIZE], *text;
 int rc, addressed = address && *address && !strpbrk(address, "\r\n");
 memset(a, 0, sizeof *a);
 a->fd = -1;
 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 o->err = EINVAL;
 if (!key || ai_key_leaf(claude, provider, leaf, sizeof leaf) != 0) return -1;
 if (ai_config_file(leaf, path, sizeof path) == 0)  /* what an editor that ended left beside it */
  (void)wpe_write_aside_sweep(path, wpe_child_process_exists, NULL, 0);
 text = wpe_fmt_dup("%s\n%s%s%s", key, addressed ? AI_KEY_FOR_LEAD : "", addressed ? address : "",
                    addressed ? "\n" : "");
 if (!text) {
  o->err = ENOMEM;
  return -1;
 }
 rc = wpe_write_own_aside_make(a, WPE_OWN_CONFIG, leaf, text, o);
 free(text);
 return rc;
}

/** ai_key_line - The line of @len bytes at @text without the blanks at its end (free it), or NULL. */
static char *ai_key_line(const char *text, size_t len)
{
 while (len && (text[len-1] == '\r' || text[len-1] == ' ' || text[len-1] == '\t')) len--;
 return len ? wpe_fmt_dup_bytes(text, len) : NULL;
}

/** ai_key_for_line - The address named by the second line of a key file's @text (free it), or NULL. */
static char *ai_key_for_line(const char *text)
{
 const char *second = strchr(text, '\n');

 if (!second || strncmp(second + 1, AI_KEY_FOR_LEAD, strlen(AI_KEY_FOR_LEAD)) != 0)
  return NULL;
 second += 1 + strlen(AI_KEY_FOR_LEAD);
 return ai_key_line(second, strcspn(second, "\n"));
}

/**
 * ai_read_key_path - The key of the file at @path, and the address the file names for it.
 * @address: receives the address (free it) or NULL; may be NULL.
 *
 * A name that holds a pipe or a terminal gives no key and never waits for one: the file is judged before
 * a byte is read and is refused when it is not a regular file or is over a megabyte.
 * Return: the first line (free it), or NULL when the file cannot be read or is blank.
 */
static char *ai_read_key_path(const char *path, char **address)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG("key file");
 WpeReadOutcome o;
 size_t len = 0;
 char *text = wpe_read_text(path, &ask, &len, &o), *key;

 if (address) *address = NULL;
 if (!text) return NULL;
 key = ai_key_line(text, strcspn(text, "\n"));
 if (key && address) *address = ai_key_for_line(text);
 free(text);
 return key;
}

/** ai_read_key_leaf - ai_read_key_path for the file @leaf of the configuration folder. */
static char *ai_read_key_leaf(const char *leaf, char **address)
{
 char path[WPE_PATH_SIZE];
 if (address) *address = NULL;
 if (ai_config_file(leaf, path, sizeof path) != 0) return NULL;
 return ai_read_key_path(path, address);
}

/* The stored key of a provider (NULL/"" => the unnamed file) or of the Claude API, whatever address it is
 * for.  Does NOT consult the environment.  Returns a malloc'd string or NULL. */
char *wpe_ai_read_key_file(int claude, const char *provider)
{
 char leaf[WPE_NAME_SIZE];
 if (ai_key_leaf(claude, provider, leaf, sizeof leaf) != 0) return NULL;
 return ai_read_key_leaf(leaf, NULL);
}

/** wpe_ai_key_file_lacks_address - Is there a key file @leaf that does not name its server itself? */
int wpe_ai_key_file_lacks_address(const char *leaf)
{
 char *address = NULL, *key = ai_read_key_leaf(leaf, &address);
 int lacks = key && !address;
 free(key);
 free(address);
 return lacks;
}

/* Build the request path for a backend, honouring the endpoint's path prefix.
 * OpenAI-compatible and Claude take their path relative to that prefix (a bare
 * host defaults to /v1); Ollama's paths are absolute from the host root.
 * Return: the path (free it), or NULL out of memory. */
static char *ai_make_path(int backend, const char *suffix)
{
 char *pfx = ai_endpoint_prefix(), *path;
 const char *base = pfx;
 int len;
 if (!pfx) return NULL;
 /* The suffix belongs to the path, and what the user wrote after a "?" (a gateway's version) stays behind it. */
 len = (int)strcspn(pfx, "?");
 path = pfx + len;
 while (len && pfx[len - 1] == '/') len--;
 if (!len && (backend == WPE_AI_OPENAI || backend == WPE_AI_CLAUDE)) {
  base = "/v1";
  len = (int)strlen(base);
 }
 path = wpe_fmt_dup("%.*s%s%s", len, base, suffix, path);
 free(pfx);
 return path;
}

/* The chat/completion request path for a backend, as ai_make_path gives it. */
static char *ai_chat_path(int backend)
{
 switch (backend) {
  case WPE_AI_OPENAI: return ai_make_path(backend, "/chat/completions");
  case WPE_AI_CLAUDE: return ai_make_path(backend, "/messages");
  default:            return ai_make_path(backend, "/api/chat");
 }
}

/** ai_variable_value - What <env_name> or the file <env_name>_FILE gives (free it), or NULL. */
static char *ai_variable_value(const char *env_name)
{
 const char *e = getenv(env_name);
 char fenv[80];
 if (e && *e) return ai_strdup(e);
 (void) WPE_FMT_SHOWN(fenv, "%s_FILE", env_name);
 e = getenv(fenv);
 return e && *e ? ai_read_key_path(e, NULL) : NULL;
}

/* Resolve a value by the expectable convention: the standard env var first
 * (e.g. ANTHROPIC_WORKSPACE_ID), then <ENV>_FILE, then the XDG config file
 * $XDG_CONFIG_HOME/xwpe/<file_base> (default ~/.config/xwpe/<file_base>).
 * Returns malloc'd value or NULL. */
static char *ai_get_api_key(const char *env_name, const char *file_base)
{
 char *v = ai_variable_value(env_name);
 return v ? v : ai_read_key_leaf(file_base, NULL);
}

#define AI_HEADER_CHAR_MIN 0x20   /* below: control characters, CR and LF */
#define AI_HEADER_CHAR_DEL 0x7f

/**
 * ai_header_value_safe - Whether a configured value may go on a header line.
 * @v: the value, as read from the environment or a file.
 *
 * A value pasted with a line break would end its header line and start
 * another, so the server would receive a request the user never configured.
 * Refusing it leaves the request well formed, and the server's own refusal
 * then tells the user the value is wrong.
 * Return: 1 when no byte is a control character, 0 otherwise.
 */
static int ai_header_value_safe(const char *v)
{
 const unsigned char *p;
 for (p = (const unsigned char *)v; *p; p++)
  if (*p < AI_HEADER_CHAR_MIN || *p == AI_HEADER_CHAR_DEL)
   return 0;
 return 1;
}

/**
 * ai_add_workspace_header - Name the Claude workspace on each request.
 * @hdrs: the header array being filled; @n: headers already in it;
 * @max: capacity, not counting the trailing NULL.
 *
 * The ID is looked up like the API key: ANTHROPIC_WORKSPACE_ID, then the
 * file named by ANTHROPIC_WORKSPACE_ID_FILE, then
 * ~/.config/xwpe/anthropic-workspace-id.  Someone whose Console key belongs
 * to the organization rather than to one workspace needs it, or every
 * request is refused; a workspace-scoped key needs nothing and then no
 * header is sent.  A value with a control character is not sent.
 * Return: the new header count.
 */
static int ai_add_workspace_header(char *hdrs[], int n, int max)
{
 char *w = ai_get_api_key("ANTHROPIC_WORKSPACE_ID", "anthropic-workspace-id");
 if (w && !ai_header_value_safe(w)) {
  wpe_ai_trace("workspace id ignored: it holds a control character");
  free(w);
  return n;
 }
 if (w && n < max) hdrs[n++] = wpe_fmt_dup("anthropic-workspace-id: %s", w);
 free(w);
 return n;
}

/* Room for the host named in a line about a key. */
#define AI_KEY_HOST_SHOWN 256
#define AI_HTTP_STATUS_UNAUTHORIZED 401
#define AI_HTTP_STATUS_FORBIDDEN    403
#define AI_HTTP_STATUS_NOT_FOUND    404
#define AI_HTTP_STATUS_NO_METHOD    405
#define AI_HTTP_STATUS_SERVER_ERROR_MIN 500
#define AI_WHERE_TO_TYPE "the API key field of Options > AI, then Ok"
/* Room for the sentence that says no key was sent. */
#define AI_NO_KEY_ROOM 512

/** ai_shown_server - The host and port of @url as a line for the user names them, else @url itself. */
static void ai_shown_server(const char *url, char *out, size_t n)
{
 char host[AI_KEY_HOST_SHOWN];
 int port = 0, https = 0;

 if (wpe_http_parse_url(url ? url : "", host, sizeof host, &port, &https, NULL, 0) == 0)
  wpe_http_hostport(out, n, host, port);
 else
  (void) wpe_fmt_shown(out, n, "%s", url ? url : "");
}

/**
 * ai_key_held_words - The line that says which key stayed behind and how to send it.
 * @claude: 1 for the Claude API; @whose: the provider's name, else the key file's; @url: where the request
 * goes; @held: what the rule held back; @out/@n: receive the line, "" when nothing was held.
 */
static void ai_key_held_words(int claude, const char *whose, const char *url, const WpeAiKeyHeld *held,
                              char *out, size_t n)
{
 char to[AI_KEY_HOST_SHOWN + 8], owner[AI_KEY_HOST_SHOWN + 8];

 (void) wpe_fmt_shown(out, n, "%s", "");
 if (held->from == WPE_AI_KEY_NONE) return;
 ai_shown_server(url, to, sizeof to);
 if (held->from == WPE_AI_KEY_VARIABLE && !claude)
  (void) wpe_fmt_shown(out, n, WPE_AI_VAR_OPENAI " was not sent to %s: press Ok in Options > AI to send it there", to);
 else if (claude && !held->for_server && held->from != WPE_AI_KEY_TYPED)
  (void) wpe_fmt_shown(out, n, "%s was not sent to %s, only to api.anthropic.com: set ANTHROPIC_BASE_URL, "
                       "or type a key for %s in Options > AI",
                       held->from == WPE_AI_KEY_VARIABLE ? WPE_AI_VAR_ANTHROPIC : whose, to, to);
 else if (held->for_server) {
  ai_shown_server(held->for_server, owner, sizeof owner);
  (void) wpe_fmt_shown(out, n, "the key saved for %s is for %s: type one for this address in " AI_WHERE_TO_TYPE,
                       whose, owner);
 } else
  (void) wpe_fmt_shown(out, n, "the key saved for %s was not sent to %s: type one for this address in "
                       AI_WHERE_TO_TYPE, whose, to);
}

/* What ai_key_pick_at looks at beside the key file. */
#define AI_KEY_TYPED_TOO    1     /* the key typed this session */
#define AI_KEY_VARIABLE_TOO 2     /* the key variable */

/**
 * ai_key_pick_at - The one key that may go to the server of @url, from where the user keeps them.
 * @claude: 1 for the Claude API; @provider: the active profile or NULL; @sources: AI_KEY_TYPED_TOO,
 * AI_KEY_VARIABLE_TOO, the sources that count beside the key file; @url: where the request goes;
 * @words/@n: receive the line about a key held back, or ""; @words may be NULL.
 *
 * What the user gets: a key reaches the server it was typed for or the one they confirmed, and no other.
 * Return: the key (free it), or NULL when none may go there.
 */
static char *ai_key_pick_at(int claude, const char *provider, int sources, const char *url,
                            char *words, size_t n)
{
 const struct wpe_ai_provider *p;
 WpeAiKeyFacts f;
 WpeAiKeyHeld held;
 char leaf[WPE_NAME_SIZE], *variable, *file_key, *file_for = NULL, *key = NULL;
 const char *name = !claude && provider && *provider ? provider : NULL, *picked;

 if (words && n) (void) wpe_fmt_shown(words, n, "%s", "");
 if (ai_key_leaf(claude, name, leaf, sizeof leaf) != 0) return NULL;
 p = name ? wpe_ai_provider_find(name) : NULL;
 variable = NULL;
 if (sources & AI_KEY_VARIABLE_TOO)
  variable = ai_variable_value(claude ? WPE_AI_VAR_ANTHROPIC : WPE_AI_VAR_OPENAI);
 file_key = ai_read_key_leaf(leaf, &file_for);
 memset(&f, 0, sizeof f);
 f.claude = claude;
 f.name = name;
 f.typed = (sources & AI_KEY_TYPED_TOO) ? e_ai_key : NULL;
 f.typed_for = e_ai_key_for;
 f.typed_claude = e_ai_key_claude;
 f.variable = variable;
 f.variable_note = wpe_ai_note_get(WPE_AI_VAR_OPENAI);
 f.file_key = file_key;
 f.file_for = file_for;
 f.file_note = wpe_ai_note_get(leaf);
 f.profile_at = p && p->endpoint && *p->endpoint ? p->endpoint : NULL;
 f.loaded_at = wpe_ai_loaded_endpoint();
 f.base = getenv(claude ? "ANTHROPIC_BASE_URL" : "OPENAI_BASE_URL");
 f.env_endpoint = getenv("XWPE_AI_ENDPOINT");
 picked = wpe_ai_key_pick(&f, url, &held);
 if (picked)
  key = ai_strdup(picked);
 else if (words && n)
  ai_key_held_words(claude, name ? name : leaf, url, &held, words, n);
 free(variable);
 free(file_key);
 free(file_for);
 return key;
}

char *wpe_ai_key_to_keep(const char *provider, const char *endpoint, int with_typed)
{
 return ai_key_pick_at(0, provider, with_typed ? AI_KEY_TYPED_TOO : 0, endpoint, NULL, 0);
}

int wpe_ai_openai_variable_set(void)
{
 char *value = ai_variable_value(WPE_AI_VAR_OPENAI);
 int set = value != NULL;

 free(value);
 return set;
}

/** ai_backend_key - ai_key_pick_at for what @backend asks of @url under the settings of now. */
static char *ai_backend_key(int backend, const char *url, char *words, size_t n)
{
 if (words && n) (void) wpe_fmt_shown(words, n, "%s", "");
 if (backend != WPE_AI_OPENAI && backend != WPE_AI_CLAUDE) return NULL;
 return ai_key_pick_at(backend == WPE_AI_CLAUDE, e_ai_provider, AI_KEY_TYPED_TOO | AI_KEY_VARIABLE_TOO, url,
                       words, n);
}

/* The most servers a session remembers having told the user about. */
#define AI_KEY_SAID_MAX 16

/** ai_key_held_say - Put @words about a key held back from @url in the pane, once a session for a server. */
static void ai_key_held_say(const char *url, const char *words)
{
 static char *said[AI_KEY_SAID_MAX];
 static int next;
 int i;

 if (!words[0] || !url || !*url) return;
 for (i = 0; i < AI_KEY_SAID_MAX; i++)
  if (wpe_ai_same_server(said[i], url)) return;
 free(said[next]);
 said[next] = ai_strdup(url);
 next = (next + 1) % AI_KEY_SAID_MAX;
 wpe_ai_trace("key held back: %s", words);
 if (WpeEditor && WpeEditor->f[WpeEditor->mxedt])
  wpe_ai_pane_note(WpeEditor->f[WpeEditor->mxedt], words);
}

void wpe_ai_key_held_tell(void)
{
 char words[AI_NO_KEY_ROOM];
 char *key = ai_backend_key(e_ai_backend, e_ai_endpoint, words, sizeof words);

 free(key);
 ai_key_held_say(e_ai_endpoint, words);
}

/** ai_note_provider - Note where the key file of profile @name went, when it does not say so itself. */
static void ai_note_provider(const char *name, const char *profile_at, int unclear)
{
 char leaf[WPE_NAME_SIZE];

 if (name && *name && ai_key_leaf(0, name, leaf, sizeof leaf) == 0 && wpe_ai_key_file_lacks_address(leaf))
  wpe_ai_note_provider_loaded(leaf, profile_at && *profile_at ? profile_at : NULL, unclear);
}

/** ai_notes_from_settings - Give the keys the settings were loaded with the address they were used at. */
static void ai_notes_from_settings(void)
{
 const char *active = e_ai_provider ? e_ai_provider : "";
 int i, old = wpe_ai_notes_loaded(e_ai_backend == WPE_AI_OPENAI, active);

 for (i = 0; i < wpe_ai_provider_count(); i++) {
  const struct wpe_ai_provider *p = wpe_ai_provider_get(i);
  ai_note_provider(p->name, p->endpoint, old && strcmp(p->name, active) == 0);
 }
 if (!wpe_ai_provider_find(active))
  ai_note_provider(active, NULL, old);
}

void wpe_ai_note_ok(void)
{
 const char *env = getenv("XWPE_AI_ENDPOINT"), *noted = wpe_ai_note_get(WPE_AI_VAR_OPENAI);

 if (e_ai_backend != WPE_AI_OPENAI || (e_ai_provider && *e_ai_provider) || !e_ai_endpoint || !*e_ai_endpoint)
  return;
 if (e_ai_key && *e_ai_key && !e_ai_key_claude && wpe_ai_same_server(e_ai_key_for, e_ai_endpoint)) {
  if (wpe_ai_same_server(noted, e_ai_endpoint))
   wpe_ai_note_set(WPE_AI_VAR_OPENAI, "");   /* the typed one is the key of this server from now on */
  return;
 }
 if (wpe_ai_same_server(env, e_ai_endpoint))
  return;
 wpe_ai_note_set(WPE_AI_VAR_OPENAI, e_ai_endpoint);
 noted = wpe_ai_note_get(WPE_AI_FILE_OPENAI);
 if ((!noted || !*noted) && wpe_ai_key_file_lacks_address(WPE_AI_FILE_OPENAI))
  wpe_ai_note_set(WPE_AI_FILE_OPENAI, e_ai_endpoint);
}

/**
 * ai_no_key_words - Why a request went without a key, for a server that refused it.
 * @backend: the backend asked; @status: the server's answer; @out/@n: receive "" or the sentence, led by "; ".
 *
 * What the user gets: a refusal of a request whose key stayed behind names the key and how to send it, and
 * one from a provider that has no key at all says where to type one.
 */
static void ai_no_key_words(int backend, int status, char *out, size_t n)
{
 char *k, words[AI_NO_KEY_ROOM];

 (void) wpe_fmt_shown(out, n, "%s", "");
 if (status != AI_HTTP_STATUS_UNAUTHORIZED && status != AI_HTTP_STATUS_FORBIDDEN) return;
 if (backend != WPE_AI_OPENAI && backend != WPE_AI_CLAUDE) return;
 k = ai_backend_key(backend, e_ai_endpoint, words, sizeof words);
 if (k) { free(k); return; }
 if (words[0])
  (void) wpe_fmt_shown(out, n, "; %s", words);
 else if (backend == WPE_AI_OPENAI && e_ai_provider && *e_ai_provider)
  (void) wpe_fmt_shown(out, n, "; no key is saved for %s: type it in " AI_WHERE_TO_TYPE, e_ai_provider);
}

/**
 * ai_key_refusal - Would this request carry a key to a host that must not get it?
 * @backend: the backend asked; @why: where the line for the user goes, or NULL.
 *
 * A key goes over https:// to any host, and over http:// only to this machine
 * or a private network, where local model servers started with --api-key
 * live.  A server that needs no key is not affected: http:// without a key
 * is allowed everywhere.  Nothing is connected or resolved to decide this.
 * Return: 1 when the key must not be sent (the line says so and how to fix
 * it), else 0.
 */
static int ai_key_refusal(int backend, const char *url, char *why, size_t whysz)
{
 char host[AI_KEY_HOST_SHOWN];
 char shown[AI_KEY_HOST_SHOWN + 2];
 char *k = ai_backend_key(backend, url, NULL, 0);
 int refuse;
 if (!k) return 0;
 free(k);
 refuse = !wpe_http_endpoint_may_carry_key(url, host, sizeof host);
 wpe_http_hostport(shown, sizeof shown, host, 0);
 if (refuse && why && whysz)
  (void) wpe_fmt_shown(why, whysz,
           "The API key goes only over https:// to %s. Use an https:// endpoint, "
           "or remove the API key for a server that needs none.",
           shown[0] ? shown : "this host");
 return refuse;
}

/* Fill hdrs[] (NULL-terminated) with malloc'd "Key: Value" strings for a request to @url; count.
   The one sender of a key: it gets only the one that may go to the server of @url, one that must not
   cross to it in clear is left out too; wpe_ai_key_held_tell says when a key stayed behind. */
static int ai_headers(int backend, const char *url, char *hdrs[], int max)
{
 int n = 0, carries = 0;
 char *k = NULL;
 if (n < max) hdrs[n++] = ai_strdup("Content-Type: application/json");
 if (backend == WPE_AI_OPENAI || backend == WPE_AI_CLAUDE) {
  k = ai_backend_key(backend, url, NULL, 0);
  if (k && ai_key_refusal(backend, url, NULL, 0)) { free(k); k = NULL; }
  /* A key goes whole, however long: a token of a login service can be some thousand bytes. */
  if (k && n < max) {
   hdrs[n++] = backend == WPE_AI_OPENAI ? wpe_fmt_dup("Authorization: Bearer %s", k) : wpe_fmt_dup("x-api-key: %s", k);
   carries = 1;
  }
  free(k);
 }
 if (backend == WPE_AI_CLAUDE) {
  if (n < max) hdrs[n++] = ai_strdup("anthropic-version: 2023-06-01");
  if (carries) n = ai_add_workspace_header(hdrs, n, max);   /* it belongs to the key's account */
 }
 hdrs[n] = NULL;
 return n;
}

/* ----- the window and the room to answer in ------------------------------- */
/* What was learnt about each model asked about this session: its name, the
   window it reported (0 when none) and the window its Modelfile gave it (its
   num_ctx, 0 when none).  An entry is made once and never changed, so a model's
   window cannot differ between two tasks; switching models and back keeps both. */
#define AI_PROFILES_MAX 8
struct ai_profile_entry {
 char *model;
 char *endpoint;  /* the server it was learnt from: the same name on another server is another model */
 int   window;
 int   num_ctx;
 int   think;     /* /api/show lists the "thinking" capability */
 int   openai;    /* a server of the OpenAI shape: its window is its start-up setting, asked again at each task */
 int   llamacpp;  /* and its list or /props says it is llama.cpp's, whose own setting is -c */
};
/* What kind of server a profile was learnt from. */
enum { AI_PROFILE_OLLAMA = 0, AI_PROFILE_SERVER, AI_PROFILE_LLAMACPP };
static struct ai_profile_entry g_profiles[AI_PROFILES_MAX];
static int g_profiles_used = 0;
static int g_profiles_next = 0;

/**
 * ai_profile_server - The server the settings name now, never NULL.
 */
static const char *ai_profile_server(void)
{
 return e_ai_endpoint ? e_ai_endpoint : "";
}

/**
 * ai_profile_find_at - The entry of @model on the server at @endpoint, if it was asked about.
 * Return: the entry, or NULL.
 */
static struct ai_profile_entry *ai_profile_find_at(const char *endpoint, const char *model)
{
 int i;
 for (i = 0; i < g_profiles_used; i++)
  if (!strcmp(g_profiles[i].model, model) && !strcmp(g_profiles[i].endpoint, endpoint))
   return &g_profiles[i];
 return NULL;
}

/**
 * ai_profile_find - The entry of @model on the server the settings name now.
 * Return: the entry, or NULL.
 */
static struct ai_profile_entry *ai_profile_find(const char *model)
{
 return ai_profile_find_at(ai_profile_server(), model);
}

/**
 * ai_profile_remember - Record @model's window and Modelfile window.
 * @endpoint: the server it was learnt from; @model: its name; @window: what the server reported
 * (0: nothing); @num_ctx: what its Modelfile sets (0: nothing); @think: 1 when the server lists the
 * "thinking" capability; @kind: AI_PROFILE_OLLAMA, AI_PROFILE_SERVER (the OpenAI shape) or
 * AI_PROFILE_LLAMACPP (the OpenAI shape, and the list or /props says llama.cpp).
 *
 * A model of Ollama already recorded keeps its first entry, so its window cannot differ between two
 * tasks.  A server of the OpenAI shape holds the window it was started with and may be restarted with
 * another, so a window it names again replaces the old one; a silence never erases a figure.  When the
 * table is full the oldest entry makes room.
 */
static void ai_profile_remember(const char *endpoint, const char *model, int window, int num_ctx,
                                int think, int kind)
{
 struct ai_profile_entry *e = ai_profile_find_at(endpoint, model);
 if (e) {
  if (e->openai && window > 0)
   e->window = window;
  if (e->openai && kind == AI_PROFILE_LLAMACPP)
   e->llamacpp = 1;
  return;
 }
 if (g_profiles_used < AI_PROFILES_MAX)
  e = &g_profiles[g_profiles_used++];
 else {
  e = &g_profiles[g_profiles_next];
  g_profiles_next = (g_profiles_next + 1) % AI_PROFILES_MAX;
  free(e->model);
  free(e->endpoint);
 }
 e->model = ai_strdup(model);
 e->endpoint = ai_strdup(endpoint);
 e->window = window;
 e->num_ctx = num_ctx;
 e->think = think;
 e->openai = kind != AI_PROFILE_OLLAMA;
 e->llamacpp = kind == AI_PROFILE_LLAMACPP;
}

/* One k in a token count is 1024 tokens, as the pane header writes it. */
#define AI_TOKENS_PER_K 1024

/**
 * wpe_ai_tokens_from_text - A token count as the settings and the header write it.
 * @text: plain digits ("32768") or digits and k ("32k" = 32768), then only blanks.
 * @fallback: what to return when @text is anything else.
 *
 * Anything else, such as "lots", "32 k" or "1e5", is refused instead of read
 * as its leading digits: "32k" read as 32 tokens would give the model a window
 * it cannot hold a prompt in.
 * Return: the tokens (always above zero), or @fallback.
 */
int wpe_ai_tokens_from_text(const char *text, int fallback)
{
 char *end = NULL;
 long v;
 if (!text || *text < '0' || *text > '9')
  return fallback;
 v = strtol(text, &end, 10);
 if (v > INT_MAX)
  return fallback;
 if (*end == 'k' || *end == 'K') {
  v *= AI_TOKENS_PER_K;
  end++;
 }
 while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')
  end++;
 if (*end || v <= 0 || v > INT_MAX)
  return fallback;
 return (int)v;
}

/**
 * ai_configured_window_usable - Whether AIContextTokens can size a request.
 *
 * A window below WPE_AI_CTX_MIN holds no useful prompt, and one that does not
 * exceed the answer room (AIMaxOutputTokens) plus WPE_AI_CTX_SAFETY leaves no
 * room for the input at all; such a value is ignored, so the model's own or
 * the default window is used and the assistant still works.
 * Return: 1 when e_ai_context_tokens is a window to send, else 0.
 */
static int ai_configured_window_usable(void)
{
 long input_room;
 if (e_ai_context_tokens < WPE_AI_CTX_MIN)
  return 0;
 input_room = (long)e_ai_context_tokens - (long)e_ai_max_output - WPE_AI_CTX_SAFETY;
 return input_room > 0;
}

/**
 * ai_window_of - The window requests to @model are sized for.
 * @model: the model's name, or NULL for the configured one.
 *
 * AIContextTokens (else the default) capped by the window the model itself
 * reported.  One value per model for chat, Edit, completion and agent alike:
 * a server reloads a model whose window changes, and the user waits for that.
 * Return: tokens.
 */
static int ai_window_of(const char *model)
{
 int w = WPE_AI_CTX_DEFAULT;
 const struct ai_profile_entry *known;
 if (!model || !*model)
  model = e_ai_model ? e_ai_model : "";
 known = ai_profile_find(model);
 if (ai_configured_window_usable())
  w = e_ai_context_tokens;
 else if (known && known->num_ctx > 0)
  w = known->num_ctx;
 else if (e_ai_backend != WPE_AI_OLLAMA && known && known->window > 0)
  w = known->window;          /* a server of the OpenAI shape holds the window it started with: that is it */
 if (known && known->window > 0 && known->window < w)
  w = known->window;
 return w;
}

int wpe_ai_window_tokens(void)
{
 return ai_window_of(NULL);
}

int wpe_ai_window_of_model(const char *model)
{
 return ai_window_of(model);
}

int wpe_ai_window_measured(const char *model)
{
 const struct ai_profile_entry *known = ai_profile_find(model);
 return known && known->window > 0;
}

int wpe_ai_window_known(void)
{
 if (e_ai_backend == WPE_AI_OLLAMA)
  return 1;
 if (ai_configured_window_usable())
  return 1;
 return e_ai_backend == WPE_AI_OPENAI && wpe_ai_window_measured(e_ai_model ? e_ai_model : "");
}

const char *wpe_ai_window_raise_words(const char *model)
{
 const struct ai_profile_entry *known = ai_profile_find(model ? model : "");
 int server_caps = e_ai_backend == WPE_AI_OPENAI && known && known->window > 0;
 if (server_caps && ai_configured_window_usable() && e_ai_context_tokens <= known->window)
  return "Raise AIContextTokens";                   /* the user's own figure is the smaller */
 if (!server_caps)
  return "Raise AIContextTokens";
 if (known->llamacpp)
  return "Start the server with a larger window (llama-server -c)";
 return "Raise the server's context size";
}

void wpe_ai_tokens_short(int tokens, char *buf, size_t n)
{
 wpe_fmt_shown(buf, n, "%ldk", ((long)tokens + 512) / 1024);
}

/** Bytes in a request's messages: what its input is estimated from. */
static size_t ai_req_bytes(const wpe_ai_req *req)
{
 size_t total = 0;
 int i;
 for (i = 0; i < req->nmsgs; i++)
  if (req->msgs[i].content)
   total += strlen(req->msgs[i].content);
 return total;
}

/**
 * ai_req_num_predict - The most tokens the reply to @req may run to.
 * @req: the request.
 *
 * A chat or tool turn gets AIMaxOutputTokens.  An Edit or a completion
 * returns the whole file or window, so it gets what the window leaves after
 * the input and a safety margin: a fixed 4096 would cut a long file mid-way
 * and the user would apply half of it.
 * Return: tokens, at least WPE_AI_OUTPUT_FLOOR.
 */
static int ai_req_num_predict(const wpe_ai_req *req)
{
 long room;
 if (req->mode != WPE_AI_REQ_EDIT && req->mode != WPE_AI_REQ_COMPLETE)
  return wpe_ai_answer_room(ai_window_of(req->model),
                            req->max_output > 0 ? req->max_output : e_ai_max_output);
 room = (long)ai_window_of(req->model) -
        (long)(ai_req_bytes(req) / WPE_AI_BYTES_PER_TOKEN) - WPE_AI_CTX_SAFETY;
 if (room < WPE_AI_OUTPUT_FLOOR)
  room = WPE_AI_OUTPUT_FLOOR;
 return (int)room;
}

/* The sampling temperatures by kind of request (text, so the body carries the
   digits as written). */
#define AI_TEMPERATURE_CHAT "0.7"
#define AI_TEMPERATURE_EXACT "0.2"
#define AI_TEMPERATURE_MAX 2.0
#define AI_TEMPERATURE_TEXT_MAX 16
#define AI_TEMPERATURE_MILLI 1000L

/**
 * ai_temperature_format - Write @v as a plain decimal JSON number.
 * @v: 0 to AI_TEMPERATURE_MAX; @buf, @n: where the text goes.
 *
 * Three decimals, trailing zeros dropped, built from integers so no locale
 * can put a comma in it: whatever the user typed (".5", "+0.5", "0x1p-1"),
 * the request body holds a number every JSON reader accepts.
 */
static void ai_temperature_format(double v, char *buf, size_t n)
{
 long milli = (long)(v * AI_TEMPERATURE_MILLI + 0.5);
 size_t len;
 wpe_fmt_shown(buf, n, "%ld.%03ld", milli / AI_TEMPERATURE_MILLI,
               milli % AI_TEMPERATURE_MILLI);
 len = strlen(buf);
 while (len > 2 && buf[len - 1] == '0' && buf[len - 2] != '.')
  buf[--len] = '\0';
}

/**
 * ai_req_temperature - The sampling temperature for @req, as text.
 * @req: the request.
 *
 * AITemperature wins when it names a number between 0 and 2; otherwise a chat
 * may wander (0.7) while a tool turn, an Edit and a completion stay exact
 * (0.2), so the same instruction gives the same edit.
 * Return: a string valid until AITemperature changes.
 */
static const char *ai_req_temperature(const wpe_ai_req *req)
{
 static char text[AI_TEMPERATURE_TEXT_MAX];
 char *end = NULL;
 double v;
 if (e_ai_temperature && *e_ai_temperature) {
  v = strtod(e_ai_temperature, &end);
  if (end && !*end && v >= 0 && v <= AI_TEMPERATURE_MAX) {
   ai_temperature_format(v, text, sizeof text);
   return text;
  }
 }
 if (req->mode == WPE_AI_REQ_CHAT)
  return AI_TEMPERATURE_CHAT;
 return AI_TEMPERATURE_EXACT;
}

/**
 * ai_model_can_think - Whether the server said @model can think.
 * @model: the model's name.  Return: 1 when /api/show listed "thinking".
 */
static int ai_model_can_think(const char *model)
{
 const struct ai_profile_entry *known = ai_profile_find(model);
 return known && known->think;
}

/**
 * ai_think_wanted - Whether a request of this kind should think, by AIThink.
 * @req: the request.
 *
 * auto thinks where the answer is prose or a plan (chat, multi-file plan) and
 * not for a tool turn, an edit or a completion, where thinking first only
 * makes each step slower.  on and off force the answer for every kind.
 * Return: 1 or 0.
 */
static int ai_think_wanted(const wpe_ai_req *req)
{
 if (e_ai_think == WPE_AI_THINK_ON)
  return 1;
 if (e_ai_think == WPE_AI_THINK_OFF)
  return 0;
 return req->mode == WPE_AI_REQ_CHAT || req->mode == WPE_AI_REQ_PLAN;
}

/**
 * ai_add_think - Tell a model that can think whether to, and leave the rest alone.
 * @root: the request body; @req: the request; @model: the model it goes to.
 *
 * A model without the "thinking" capability gets no field at all: servers
 * refuse "think" for models that cannot, and one refused request ends the
 * task.
 */
static void ai_add_think(struct json_object *root, const wpe_ai_req *req, const char *model)
{
 if (!ai_model_can_think(model))
  return;
 json_object_object_add(root, "think", json_object_new_boolean(ai_think_wanted(req)));
}

/**
 * ai_duration_valid - Whether @text is a duration the server's parser reads.
 * @text: digits with optional fraction, each followed by ns, us, ms, s, m or h,
 * one or more times ("5m", "1h30m"), after an optional sign.
 * Return: 1 when it is, else 0.
 */
static int ai_duration_valid(const char *text)
{
 static const char *const units[] = { "ns", "us", "ms", "s", "m", "h", NULL };
 int i, parts = 0;
 if (*text == '-' || *text == '+')
  text++;
 while (*text) {
  int digits = 0;
  while ((*text >= '0' && *text <= '9') || *text == '.') {
   text++;
   digits++;
  }
  if (!digits)
   return 0;
  for (i = 0; units[i]; i++)
   if (!strncmp(text, units[i], strlen(units[i])))
    break;
  if (!units[i])
   return 0;
  text += strlen(units[i]);
  parts++;
 }
 return parts > 0;
}

/**
 * ai_keep_alive_seconds - Whether @text is a whole number of seconds.
 * @text: AIKeepAlive; "300", "0" (unload now) and "-1" (keep for ever) are.
 * Return: 1 when it is, else 0.
 */
static int ai_keep_alive_seconds(const char *text)
{
 if (*text == '-')
  text++;
 if (!*text)
  return 0;
 while (*text >= '0' && *text <= '9')
  text++;
 return *text == '\0';
}

/**
 * ai_keep_alive_text - How long the server keeps the model after this request.
 *
 * AIKeepAlive when the server would accept it (a duration such as 5m, or a
 * number of seconds, -1 meaning for ever); otherwise the default, so a
 * mistyped value never makes the server refuse every request.
 * Return: the text to send.
 */
static const char *ai_keep_alive_text(void)
{
 if (e_ai_keep_alive && *e_ai_keep_alive &&
     (ai_keep_alive_seconds(e_ai_keep_alive) || ai_duration_valid(e_ai_keep_alive)))
  return e_ai_keep_alive;
 return WPE_AI_KEEP_ALIVE_DEFAULT;
}

/**
 * ai_add_keep_alive - Add keep_alive with the JSON type the server expects.
 * @root: the request body.
 *
 * A number of seconds goes as a JSON number and a duration as a string: a
 * string without a unit is not a duration, so "-1" (keep the model for ever)
 * and "0" (unload it now) only mean what they say as numbers.
 */
static void ai_add_keep_alive(struct json_object *root)
{
 const char *text = ai_keep_alive_text();
 if (ai_keep_alive_seconds(text))
  json_object_object_add(root, "keep_alive", json_object_new_int64(atoll(text)));
 else
  json_object_object_add(root, "keep_alive", json_object_new_string(text));
}

/**
 * ai_add_number_text - Add a JSON number written from @text's value.
 * @o: the object; @key: the field; @text: a number in plain decimal form.
 */
static void ai_add_number_text(struct json_object *o, const char *key, const char *text)
{
 json_object_object_add(o, key, json_object_new_double_s(atof(text), text));
}

/**
 * ai_body_ollama_options - Size the request for the model: window, answer, warmth.
 * @root: the request body; @req: the request.
 *
 * num_ctx is the same on every request to a model, so the server never
 * reloads it and never silently cuts a prompt to its own 4096 default
 * (truncate and shift are off, so an over-long prompt is an error the
 * assistant can act on).  keep_alive spares the user a reload between
 * questions.
 */
static void ai_body_ollama_options(struct json_object *root, const wpe_ai_req *req,
                                   const char *model)
{
 struct json_object *opt = json_object_new_object();
 json_object_object_add(opt, "num_ctx", json_object_new_int(ai_window_of(req->model)));
 json_object_object_add(opt, "num_predict", json_object_new_int(ai_req_num_predict(req)));
 ai_add_number_text(opt, "temperature", ai_req_temperature(req));
 json_object_object_add(root, "options", opt);
 ai_add_keep_alive(root);
 ai_add_think(root, req, model);
 json_object_object_add(root, "truncate", json_object_new_boolean(0));
 json_object_object_add(root, "shift", json_object_new_boolean(0));
}

/**
 * ai_body_openai_options - Cap the answer and ask for the token counts.
 * @root: the request body; @req: the request.
 */
static void ai_body_openai_options(struct json_object *root, const wpe_ai_req *req)
{
 struct json_object *so = json_object_new_object();
 json_object_object_add(root, "max_tokens", json_object_new_int(ai_req_num_predict(req)));
 ai_add_number_text(root, "temperature", ai_req_temperature(req));
 json_object_object_add(so, "include_usage", json_object_new_boolean(1));
 json_object_object_add(root, "stream_options", so);
}

/**
 * ai_message_json - One role/content message.
 * @role, @content: its parts.  Return: the new JSON object.
 */
static struct json_object *ai_message_json(const char *role, const char *content)
{
 struct json_object *m = json_object_new_object();
 json_object_object_add(m, "role", json_object_new_string(role));
 json_object_object_add(m, "content", json_object_new_string(content));
 return m;
}

/**
 * ai_claude_system_text - Every system message of @req as one text.
 * @req: the request.
 *
 * Claude takes one system field; keeping only the first dropped the identity,
 * the open files and the diagnostics the editor composed after it.
 * Return: a malloc'd text, or NULL when there is no system message.
 */
static char *ai_claude_system_text(const wpe_ai_req *req)
{
 static const char sep[] = "\n\n";
 size_t cap = 1, at = 0, len;
 char *text;
 int i, any = 0;
 for (i = 0; i < req->nmsgs; i++)
  if (!strcmp(req->msgs[i].role, "system"))
   cap += strlen(req->msgs[i].content) + sizeof sep - 1;
 text = malloc(cap);
 if (!text)
  return NULL;
 for (i = 0; i < req->nmsgs; i++) {
  if (strcmp(req->msgs[i].role, "system"))
   continue;
  if (any) {
   memcpy(text + at, sep, sizeof sep - 1);
   at += sizeof sep - 1;
  }
  len = strlen(req->msgs[i].content);
  memcpy(text + at, req->msgs[i].content, len);
  at += len;
  any = 1;
 }
 text[at] = '\0';
 if (!any) {
  free(text);
  return NULL;
 }
 return text;
}

/**
 * ai_request_message - The JSON of message @i of a request for the OpenAI shape.
 * @req: the request; @i: the message.
 *
 * A message that holds the call the server sent is written as that call, and
 * one that answers it as a result with the call's id, when the request sends
 * the tools; otherwise every message is its text, so a run that changed to
 * text form sends the same history as one that never left it.
 * Return: the new JSON object.
 */
static struct json_object *ai_request_message(const wpe_ai_req *req, int i)
{
 const wpe_ai_part *p = req->parts ? &req->parts[i] : NULL;
 if (req->tools && p && p->call_id)
  return wpe_toolwire_assistant_json("", p->call_id, p->call_name, p->call_args);
 if (req->tools && p && p->result_id)
  return wpe_toolwire_result_json(p->result_id, req->msgs[i].content);
 return ai_message_json(req->msgs[i].role, req->msgs[i].content);
}

static char *ai_build_body(int backend, const wpe_ai_req *req)
{
 struct json_object *root = json_object_new_object();
 struct json_object *arr  = json_object_new_array();
 const char *model = (req->model && *req->model) ? req->model
                     : (e_ai_model ? e_ai_model : "");
 char *out;
 int i;

 json_object_object_add(root, "model", json_object_new_string(model));
 json_object_object_add(root, "stream", json_object_new_boolean(1));

 if (backend == WPE_AI_CLAUDE) {
  char *sys = ai_claude_system_text(req);
  json_object_object_add(root, "max_tokens", json_object_new_int(ai_req_num_predict(req)));
  ai_add_number_text(root, "temperature", ai_req_temperature(req));
  for (i = 0; i < req->nmsgs; i++) {
   if (strcmp(req->msgs[i].role, "system"))
    json_object_array_add(arr, ai_message_json(req->msgs[i].role, req->msgs[i].content));
  }
  if (sys) json_object_object_add(root, "system", json_object_new_string(sys));
  free(sys);
  json_object_object_add(root, "messages", arr);
 } else {
  for (i = 0; i < req->nmsgs; i++)
   json_object_array_add(arr, ai_request_message(req, i));
  json_object_object_add(root, "messages", arr);
  if (backend == WPE_AI_OLLAMA)
   ai_body_ollama_options(root, req, model);
  else
   ai_body_openai_options(root, req);
  if (backend == WPE_AI_OPENAI && req->tools)
   json_object_object_add(root, "tools", wpe_toolwire_tools_array());
 }
 out = ai_strdup(json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN));
 json_object_put(root);
 return out;
}

/* The stop reason a reply the output limit cut carries, in the one vocabulary
   the usage readers write. */
#define AI_REASON_CUT WPE_AI_REASON_CUT

/* Parse one streamed body line.  On assistant text, *delta = malloc'd copy
 * (caller frees).  Sets *done when the stream signals completion; whatever
 * the line says about tokens and the stop reason goes into *usage. */
static void ai_parse_line(int backend, const char *line, size_t len,
                          char **delta, char **think, int *done,
                          wpe_ai_usage *usage, WpeToolStream *calls)
{
 const char *p = line;
 struct json_object *o, *tmp;
 (void)len;
 *delta = NULL;
 if (think) *think = NULL;
 if (backend == WPE_AI_MOCK) backend = WPE_AI_OLLAMA;

 if (backend == WPE_AI_OPENAI || backend == WPE_AI_CLAUDE) {
  if (!strncmp(p, "data:", 5)) { p += 5; while (*p == ' ') p++; }
  else return;                              /* event:/comment/blank */
  if (!strncmp(p, "[DONE]", 6)) { *done = 1; return; }
 }
 if (!*p) return;
 o = json_tokener_parse(p);
 if (!o) return;

 if (backend == WPE_AI_OLLAMA) {
  if (json_object_object_get_ex(o, "message", &tmp)) {
   struct json_object *c;
   if (json_object_object_get_ex(tmp, "content", &c))
    *delta = ai_strdup(json_object_get_string(c));
   if (think && json_object_object_get_ex(tmp, "thinking", &c))
    *think = ai_strdup(json_object_get_string(c));
  }
  wpe_ai_usage_read_ollama(o, usage);
  if (json_object_object_get_ex(o, "done", &tmp) && json_object_get_boolean(tmp))
   *done = 1;
 } else if (backend == WPE_AI_OPENAI) {
  struct json_object *ch;
  if (json_object_object_get_ex(o, "choices", &ch) &&
      json_object_get_type(ch) == json_type_array &&
      json_object_array_length(ch) > 0) {
   struct json_object *c0 = json_object_array_get_idx(ch, 0), *d, *cont, *rsn;
   if (json_object_object_get_ex(c0, "delta", &d)) {
    if (json_object_object_get_ex(d, "content", &cont)) {
     const char *s = json_object_get_string(cont);
     if (s) *delta = ai_strdup(s);
    }
    /* Reasoning models served over the OpenAI API (gpt-oss, deepseek-r1, ...)
       stream their chain of thought in a separate "reasoning" field, often for
       many deltas before any content -- and a reply can be reasoning-only.  Keep
       it as the fallback (same as Ollama's "thinking") so such a turn shows the
       reasoning rather than nothing ("(no answer)"). */
    if (calls) wpe_toolwire_stream_delta(calls, d);
    /* llama-server names the same stream reasoning_content (its default reasoning format). */
    if (think && (json_object_object_get_ex(d, "reasoning", &rsn) ||
                  json_object_object_get_ex(d, "reasoning_content", &rsn))) {
     const char *s = json_object_get_string(rsn);
     if (s && *s) *think = ai_strdup(s);
    }
   }
   wpe_ai_usage_read_openai(o, c0, usage);
   /* The finish reason alone does not end the turn: the counts ride a chunk
      after it (stream_options), so the turn ends at that chunk, at [DONE] or
      at the end of the body, whichever comes first. */
  } else {
   wpe_ai_usage_read_openai(o, NULL, usage);
   if (usage->reason[0] && (usage->in > 0 || usage->out > 0))
    *done = 1;                              /* the counts chunk: nothing follows but [DONE] */
  }
 } else if (backend == WPE_AI_CLAUDE) {
  struct json_object *ty;
  if (json_object_object_get_ex(o, "type", &ty)) {
   const char *t = json_object_get_string(ty);
   wpe_ai_usage_read_claude(o, t, usage);
   if (t && !strcmp(t, "content_block_delta")) {
    struct json_object *d, *txt;
    if (json_object_object_get_ex(o, "delta", &d) &&
        json_object_object_get_ex(d, "text", &txt))
     *delta = ai_strdup(json_object_get_string(txt));
   } else if (t && !strcmp(t, "message_stop")) {
    *done = 1;
   }
  }
 }
 json_object_put(o);
}

/* ===================== a web page for the agent ========================== */

/* The first HTTP status that is a refusal rather than an answer, and the first that points elsewhere. */
#define AI_HTTP_STATUS_ERROR_MIN 400
#define AI_HTTP_STATUS_REDIRECT_MIN 300

/* What a fetched page is handed over with: room for "(HTTP nnn)\n". */
#define AI_WEB_STATUS_ROOM 32

struct wpe_ai_fetch {
 wpe_http_get    *get;
 size_t           maxbytes;
 wpe_ai_page_fn   done;
 void            *ud;
 char            *url;       /* the address that was asked for: a relative Location is resolved against it */
};

/** ai_web_status_moved - Is this status one that says the page is somewhere else? (301, 302, 303, 307, 308) */
static int ai_web_status_moved(int status)
{
 return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

/**
 * ai_web_resolve - The address a Location names, whole, against the address that was asked for.
 * @base: the address fetched; @loc: the Location header.
 *
 * What the user gets: the model is told an address it can ask for as it stands, also when the page
 * answered "../new?x=1" or "/new".
 * Return: the address in memory of its own (free it), or NULL when memory ran out.
 */
static char *ai_web_resolve_path(const char *base, const char *loc)
{
 const char *auth = strstr(base, "://");
 const char *root, *end, *dir_end;
 char *joined, *out;
 size_t i, o = 0;

 if (strstr(loc, "://") && strstr(loc, "://") < loc + strcspn(loc, "/?#") + 3)
  return wpe_fmt_dup("%s", loc);
 if (!auth)
  return wpe_fmt_dup("%s", loc);
 auth += 3;
 root = auth + strcspn(auth, "/?#");               /* where the path starts, or the base's end */
 if (loc[0] == '/' && loc[1] == '/')
  return wpe_fmt_dup("%.*s%s", (int)(auth - base - 2), base, loc);
 if (loc[0] == '/')
  return wpe_fmt_dup("%.*s%s", (int)(root - base), base, loc);
 end = base + strcspn(base, "?#");
 dir_end = end;
 while (dir_end > root && dir_end[-1] != '/')
  dir_end--;
 if (dir_end == root)
  joined = wpe_fmt_dup("%.*s/%s", (int)(root - base), base, loc);
 else
  joined = wpe_fmt_dup("%.*s%s", (int)(dir_end - base), base, loc);
 if (!joined)
  return NULL;
 out = malloc(strlen(joined) + 1);                  /* "./" and "../" folded away, as a browser does */
 if (!out) {
  free(joined);
  return NULL;
 }
 root = joined + (root - base);                    /* the same place in the joined text: its head is the base's */
 for (i = 0; joined[i]; ) {
  if (i >= (size_t)(root - joined) && !strncmp(joined + i, "/./", 3)) {
   i += 2;
  } else if (i >= (size_t)(root - joined) && !strncmp(joined + i, "/../", 4)) {
   while (o > (size_t)(root - joined) && out[o - 1] != '/')
    o--;
   if (o > (size_t)(root - joined))
    o--;
   i += 3;
  } else {
   out[o++] = joined[i++];
  }
 }
 out[o] = '\0';
 free(joined);
 return out;
}

/** ai_web_scheme_letter - Is this byte an ASCII letter, the first of a scheme? */
static int ai_web_scheme_letter(char ch)
{
 return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

/** ai_web_scheme_char - May this byte stand after the first letter of a scheme (RFC 3986: letter, digit, + - .)? */
static int ai_web_scheme_char(char ch)
{
 return ai_web_scheme_letter(ch) || (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' || ch == '.';
}

/** ai_web_has_scheme - Does a Location begin with a scheme of its own ("https:", "mailto:")? */
static int ai_web_has_scheme(const char *loc)
{
 size_t i = 0;

 if (!ai_web_scheme_letter(loc[0]))
  return 0;
 while (ai_web_scheme_char(loc[i]))
  i++;
 return loc[i] == ':';
}

/**
 * ai_web_resolve - The address a Location names, whole, against the address that was asked for.
 * @base: the address fetched; @loc: the Location header.
 *
 * What the user gets: the model is told an address it can ask for as it stands, also when the page
 * answered "../new?x=1", "/new", "?x=1" or "#sec".  Only the path is folded ("./", "../"); a query or a
 * fragment is kept as written, and a Location with a scheme of its own is handed over as it is.
 * Return: the address in memory of its own (free it), or NULL when memory ran out.
 */
static char *ai_web_resolve(const char *base, const char *loc)
{
 size_t plen = strcspn(loc, "?#");
 char *path, *whole, *out;
 const char *keep;

 if (ai_web_has_scheme(loc) || !strstr(base, "://"))
  return wpe_fmt_dup("%s", loc);
 if (plen == 0) {                                    /* "?x=1" or "#sec": the page itself, with its own tail */
  keep = base + (loc[0] == '?' ? strcspn(base, "?#") : strcspn(base, "#"));
  path = wpe_fmt_dup_bytes(base, (size_t)(keep - base));
  out = path ? wpe_fmt_dup("%s%s", path, loc) : NULL;
  free(path);
  return out;
 }
 path = wpe_fmt_dup_bytes(loc, plen);
 whole = path ? ai_web_resolve_path(base, path) : NULL;
 free(path);
 if (!whole)
  return NULL;
 out = wpe_fmt_dup("%s%s", whole, loc + plen);
 free(whole);
 return out;
}

/**
 * ai_web_page_text - The page as the model reads it.
 * @got: the answer; @maxbytes: the most of the body to keep (0: all).
 *
 * A >= 400 status comes as content prefixed with its code, so the model can
 * react to it rather than seeing a bare failure.
 * Return: malloc'd text, or NULL out of memory.
 */
static char *ai_web_page_text(const wpe_http_got *got, size_t maxbytes, const char *base)
{
 size_t n = got->body_len;
 char *out, *moved;
 if (maxbytes && n > maxbytes) n = maxbytes;
 if (got->status >= AI_HTTP_STATUS_ERROR_MIN) {
  out = malloc(n + AI_WEB_STATUS_ROOM);
  if (out) snprintf(out, n + AI_WEB_STATUS_ROOM, "(HTTP %d)\n%.*s", got->status, (int)n, got->body);
  return out;
 }
 if (ai_web_status_moved(got->status)) {
  moved = got->location[0] ? ai_web_resolve(base, got->location) : NULL;
  out = moved ? wpe_fmt_dup("(HTTP %d: the page moved to %s; the editor does not follow it, so ask for that address)\n%.*s",
                            got->status, moved, (int)n, got->body)
              : wpe_fmt_dup("(HTTP %d: the page moved, but it gave no address to ask for)\n%.*s",
                            got->status, (int)n, got->body);
  free(moved);
  return out;
 }
 out = malloc(n + 1);
 if (out) { memcpy(out, got->body, n); out[n] = '\0'; }
 return out;
}

/**
 * ai_web_fetched - The page's GET ended: hand the page or the reason over.
 * @got: how it ended; @ud: the fetch.
 *
 * A deadline reads "timed out", the words the model has always been given
 * for a page that did not come.
 */
static void ai_web_fetched(const wpe_http_got *got, void *ud)
{
 struct wpe_ai_fetch *f = ud;
 char *page = NULL;
 const char *why = got->why;
 if (got->how == WPE_HTTP_GOT_DONE)
  page = ai_web_page_text(got, f->maxbytes, f->url);
 else if (got->how == WPE_HTTP_GOT_TIMED_OUT)
  why = "timed out";
 f->get = NULL;
 f->done(page, why, f->ud);
 free(f->url);
 free(f);
}

wpe_ai_fetch *wpe_ai_web_fetch_start(const char *url, size_t maxbytes,
                                     wpe_ai_page_fn done, void *ud,
                                     char *errbuf, size_t errsz)
{
 struct wpe_ai_fetch *f;
 char host[256], *path;
 int port = 0, https = 0;
 if (errbuf && errsz) errbuf[0] = '\0';
 if (!url || !*url) { if (errbuf) snprintf(errbuf, errsz, "empty URL"); return NULL; }
 if (strlen(url) > WPE_TOOL_URL_MAX) {
  if (errbuf)
   (void) wpe_fmt_shown(errbuf, errsz, "the URL is %zu bytes long, the most the editor sends is %d",
                        strlen(url), WPE_TOOL_URL_MAX);
  return NULL;
 }
 if (wpe_http_parse_url(url, host, sizeof host, &port, &https, NULL, 0)) {
  if (errbuf) snprintf(errbuf, errsz, "malformed URL (use http:// or https://)");
  return NULL;
 }
 f = calloc(1, sizeof *f);
 path = wpe_http_path_dup(url);
 if (f) f->url = wpe_fmt_dup("%s", url);
 if (!f || !path || !f->url) {
  if (f) free(f->url);
  free(f);
  free(path);
  if (errbuf) snprintf(errbuf, errsz, "out of memory");
  return NULL;
 }
 f->maxbytes = maxbytes;
 f->done = done;
 f->ud = ud;
 f->get = wpe_http_get_start(url, path, NULL, WPE_AI_WEB_DEADLINE_MS, maxbytes,
                             ai_web_fetched, f, errbuf, errsz);
 free(path);
 if (!f->get) { free(f->url); free(f); return NULL; }
 return f;
}

void wpe_ai_web_fetch_cancel(wpe_ai_fetch *f)
{
 if (!f) return;
 wpe_http_get_cancel(f->get);
 free(f->url);
 free(f);
}

/* ===================== reachability / models ============================= */

/* What is added to a refused connection to an OpenAI-compatible endpoint. */
#define AI_BRIDGE_HINT \
 " -- start the local server/bridge that serves this endpoint, " \
 "or set it in Options > AI > Endpoint (Alt-U)"

/* The words that tell the user which key lengthens the wait. */
#define AI_ANSWER_TIMEOUT_KEY " (AIAnswerTimeout)"
#define AI_STALL_LIMIT_KEY    " (AIStallLimit)"
/* Room for a server named as "host:port", brackets included. */
#define AI_PEER_MAX           300

/**
 * ai_append_shown - Add @tail to the sentence already in @buf.
 * @buf/@size: the sentence and its place; @tail: what follows it.
 *
 * Used where an error line is given the step that fixes it.  A line that
 * would not fit ends in "..." where a character ends, so the user sees it was
 * cut and never half a letter.
 */
static void ai_append_shown(char *buf, size_t size, const char *tail)
{
 char *head = wpe_fmt_dup("%s", buf);
 if (!head) return;
 (void) wpe_fmt_shown(buf, size, "%s%s", head, tail);
 free(head);
}

/**
 * ai_unreachable_hint - Turn "cannot reach host:port" into what to do about it.
 * @backend: the backend whose endpoint did not take the connection;
 * @errbuf: the transport's reason, rewritten in place; @errsz: its size.
 *
 * What the user gains: the line names the step that fixes it -- start the
 * server of this computer, whichever it is, or start the local server or bridge behind an OpenAI-compatible
 * endpoint (a Lumo bridge, vLLM, LM Studio, a Groq proxy...) -- the same
 * words whether the refusal came at once or the connect ran out of time.
 */
static void ai_unreachable_hint(int backend, char *errbuf, size_t errsz)
{
 if (!errbuf || !errsz) return;
 if (backend == WPE_AI_OLLAMA) {
  (void) wpe_fmt_shown(errbuf, errsz,
           "No model server answers at %s - is it running? (Ollama: `ollama serve`; another one: Model in "
           "Options > AI looks for it)",
           e_ai_endpoint ? e_ai_endpoint : "?");
  return;
 }
 if (backend != WPE_AI_OPENAI) return;
 ai_append_shown(errbuf, errsz, AI_BRIDGE_HINT);
}

/* Room for the line a failed reachability check gives the user. */
#define AI_REACH_WHY_MAX 400

struct wpe_ai_reach {
 wpe_http_reach    *reach;
 int                backend;
 wpe_ai_reached_fn  done;
 void              *ud;
};

/**
 * ai_reached - The reachability connect settled: tell the owner, with the hint.
 * @ok: 1 when something listens; @why: the transport's reason; @ud: the check.
 */
static void ai_reached(int ok, const char *why, void *ud)
{
 struct wpe_ai_reach *r = ud;
 char line[AI_REACH_WHY_MAX];
 wpe_ai_reached_fn done = r->done;
 void *owner = r->ud;
 snprintf(line, sizeof line, "%s", why ? why : "");
 if (!ok)
  ai_unreachable_hint(r->backend, line, sizeof line);
 free(r);
 done(ok, line, owner);
}

/*
 * wpe_ai_preflight_start - Is the backend there at all, before a request starts?
 *
 * For the HTTP backends this is a TCP connect on the editor's loop, bounded
 * by WPE_AI_REACH_DEADLINE_MS: a server that is down is named with what to
 * do, and the editor takes keys while the connect settles.  The TLS
 * handshake is left to the request itself, which also runs on the loop.
 */
int wpe_ai_preflight_start(int backend, wpe_ai_reached_fn done, void *ud,
                           wpe_ai_reach **out, char *errbuf, size_t errsz)
{
 struct wpe_ai_reach *r;
 int rc;
 *out = NULL;
 if (backend == WPE_AI_MOCK) return WPE_AI_REACH_OK;
 if (backend == WPE_AI_CLAUDECLI) {
  if (wpe_ai_claude_cli_available()) {
   /* On the editor's PATH, but maybe only in a workspace folder the engine's
      PATH drops: say which folder and why, instead of "produced no output". */
   char note[WPE_CONTAIN_NOTE_MAX];
   if (wpe_contain_engine_note(&wpe_contain_cli_text, "claude", NULL, note, sizeof note)) {
    if (errbuf) snprintf(errbuf, errsz, "%s", note);
    return WPE_AI_REACH_FAILED;
   }
   return WPE_AI_REACH_OK;
  }
  if (errbuf) snprintf(errbuf, errsz,
    "Claude Code CLI not found - install `claude` and log in (claude auth)");
  return WPE_AI_REACH_FAILED;
 }
 if (ai_key_refusal(backend, e_ai_endpoint, errbuf, errsz))
  return WPE_AI_REACH_FAILED;
 r = calloc(1, sizeof *r);
 if (!r) { if (errbuf) snprintf(errbuf, errsz, "out of memory"); return WPE_AI_REACH_FAILED; }
 r->backend = backend;
 r->done = done;
 r->ud = ud;
 rc = wpe_http_reach_start(e_ai_endpoint, WPE_AI_REACH_DEADLINE_MS, ai_reached, r,
                           &r->reach, errbuf, errsz);
 if (rc == WPE_HTTP_OPEN_PENDING) {
  *out = r;
  return WPE_AI_REACH_PENDING;
 }
 free(r);
 if (rc == WPE_HTTP_OPEN_READY)
  return WPE_AI_REACH_OK;
 ai_unreachable_hint(backend, errbuf, errsz);
 return WPE_AI_REACH_FAILED;
}

void wpe_ai_preflight_cancel(wpe_ai_reach *r)
{
 if (!r) return;
 wpe_http_reach_cancel(r->reach);
 free(r);
}

/* Room for a status line's reason phrase ("Unauthorized"). */
#define AI_STATUS_PHRASE_MAX     96

/*
 * ai_json_error_reason - The reason a JSON error body gives, if any.
 * @body: the response body (may be NULL); @out: destination; @sz: its size.
 *
 * Reads {"error":{"message":...}} (OpenAI), {"error":"..."} (Ollama) and a
 * top-level {"message":...}.  Return: 1 when a reason was found.
 */
static int ai_json_error_reason(const char *body, char *out, size_t sz)
{
 struct json_object *o, *err, *msg;
 int found = 0;
 if (!body || !*body) return 0;
 o = json_tokener_parse(body);
 if (!o) return 0;
 if (json_object_object_get_ex(o, "error", &err)) {
  if (json_object_get_type(err) == json_type_object &&
      json_object_object_get_ex(err, "message", &msg)) {
   (void) wpe_fmt_shown(out, sz, "%s", json_object_get_string(msg));
   found = 1;
  } else if (json_object_get_type(err) == json_type_string) {
   (void) wpe_fmt_shown(out, sz, "%s", json_object_get_string(err));
   found = 1;
  }
 } else if (json_object_object_get_ex(o, "message", &msg)) {
  (void) wpe_fmt_shown(out, sz, "%s", json_object_get_string(msg));
  found = 1;
 }
 json_object_put(o);
 return found;
}

/*
 * ai_endpoint_hostport - "host:port" of an endpoint.
 * @url: the endpoint asked, or NULL; @out: destination; @sz: its size.
 */
static void ai_endpoint_hostport(const char *url, char *out, size_t sz)
{
 char host[256];
 int port = 0, https = 0;
 if (wpe_http_parse_url(url ? url : "", host, sizeof host,
                        &port, &https, NULL, 0) != 0) {
  snprintf(out, sz, "%s", url ? url : "?");
  return;
 }
 wpe_http_hostport(out, sz, host, port);
}

/*
 * ai_listing_http_error - Say why the server refused the model listing.
 * @status: the HTTP status; @body: the reply; @phrase: the status line's words;
 * @asked: the endpoint that was asked; @errbuf, @errsz: destination.
 *
 * A refused listing read "no models found", which sent the user looking for
 * models instead of fixing the key: the line now reads "HTTP 401 from
 * host:port: <the server's reason>".
 */
static void ai_listing_http_error(int status, const char *body, const char *phrase,
                                  const char *asked, char *errbuf, size_t errsz)
{
 char where[300], reason[300];
 if (!errbuf || !errsz) return;
 ai_endpoint_hostport(asked, where, sizeof where);
 if (!ai_json_error_reason(body, reason, sizeof reason)) {
  if (phrase && *phrase)
   snprintf(reason, sizeof reason, "%s", phrase);
  else
   snprintf(reason, sizeof reason, "no reason given");
 }
 (void) wpe_fmt_shown(errbuf, errsz, "HTTP %d from %s: %s", status, where, reason);
}

int wpe_ai_listing_wants_key(const char *why)
{
 /* The head ai_listing_http_error writes for the two statuses that ask for a key. */
 static const char *const heads[] = { "HTTP 401 ", "HTTP 403 " };
 size_t i;
 for (i = 0; why && i < sizeof heads / sizeof heads[0]; i++)
  if (strncmp(why, heads[i], strlen(heads[i])) == 0)
   return 1;
 return 0;
}

int wpe_ai_list_models_now(int backend, char **names, int max)
{
 int cnt = 0;
 if (backend == WPE_AI_MOCK) {
  if (max > 0) { names[0] = ai_strdup("mock-model"); return 1; }
  return 0;
 }
 if (backend == WPE_AI_CLAUDECLI) {
  /* The Claude CLI takes --model with an alias; "default" means "no --model",
     i.e. whatever the Claude Code login selects. */
  if (cnt < max) names[cnt++] = ai_strdup("default");
  if (cnt < max) names[cnt++] = ai_strdup("sonnet");
  if (cnt < max) names[cnt++] = ai_strdup("opus");
  if (cnt < max) names[cnt++] = ai_strdup("haiku");
  return cnt;
 }
 if (backend == WPE_AI_CLAUDE) {
  if (cnt < max) names[cnt++] = ai_strdup("claude-sonnet-5");
  if (cnt < max) names[cnt++] = ai_strdup("claude-opus-5");
  return cnt;
 }
 return WPE_AI_LIST_ONLINE;
}

/* The most names a backend lists without asking a server. */
#define AI_LIST_NAMES_MAX WPE_AI_MODELS_MAX
/* The most headers a listing request carries. */
#define AI_LIST_HEADERS_MAX 8
/* Room for the reason a listing gave no names. */
#define AI_LISTING_WHY_MAX 400

/* The path a server found on this machine is asked for its models at: the OpenAI shape's. */
#define AI_PROBE_PATH "/v1/models"
/* And the most that is read of its answer: what holds a port may be no model server, and send without end. */
#define AI_PROBE_BYTES_MAX (1024 * 1024)

struct wpe_ai_listing {
 wpe_http_get   *get;
 int             backend;
 char           *path;
 char           *asked;       /* the endpoint it was started at: the reason names it */
 int             nh;
 int             probe;       /* 1: a server only found on this machine, asked once and without a key */
 int             first;       /* the protocol tried before this one, AI_LISTING_NO_FIRST while on the first */
 char           *first_why;   /* and what the server said to it, "" when nothing worth telling */
 wpe_ai_models_fn done;
 void           *ud;
};
#define AI_LISTING_NO_FIRST (-1)

/** ai_listing_free - Let go of a listing and the path it asked. */
static void ai_listing_free(struct wpe_ai_listing *l)
{
 free(l->path);
 free(l->asked);
 free(l->first_why);
 free(l);
}

/**
 * ai_listed_name_copy - Keep a model name a server listed, if it is a name.
 * @name: what the server sent; @len: the length the JSON gave it, so a name
 * with a NUL byte in it (which reads as a shorter one) is no name.
 * Return: a malloc'd copy, or NULL when it is not a name.
 *
 * What the user gets: a name with a line break or another control byte is
 * never offered, so it can never be picked and saved as a line of the option
 * file that then reads as other settings, and neither is a name of blanks
 * only, which would show as nothing.  The reason is in the trace.
 */
static char *ai_listed_name_copy(const char *name, size_t len)
{
 if (strlen(name) != len || !wpe_optline_name_ok(name) || strspn(name, " ") == len) {
  wpe_ai_trace("model listing: a name with a control byte or no name was left out");
  return NULL;
 }
 return ai_strdup(name);
}

/**
 * ai_listing_names - Read the model names out of a listing's JSON body.
 * @backend: whose shape the body has; @body: the JSON; @names: receives a
 * malloc'd array of malloc'd names, as many as the reply holds (NULL when
 * there are none); @errbuf, @errsz: the reason when the body is not a listing.
 *
 * What the user gains: every model the server lists is offered, however many.
 *
 * Return: how many names were read, or -1.
 */
static int ai_listing_names(int backend, const char *body, char ***names,
                            char *errbuf, size_t errsz)
{
 struct json_object *o, *arr, *it, *nm;
 const char *key = "models", *field = "name";      /* ollama /api/tags */
 char **list = NULL;
 int i, cnt = 0, len, unusable = 0;
 *names = NULL;
 o = json_tokener_parse(body);
 if (backend == WPE_AI_OPENAI) { key = "data"; field = "id"; }
 /* A list that is not an array (a number, a text, an object) is no answer a
    listing can read: json-c would abort on it.  A null is an empty list. */
 if (o && json_object_object_get_ex(o, key, &arr) && arr &&
     json_object_get_type(arr) != json_type_array) {
  json_object_put(o);
  o = NULL;
 }
 if (!o) { if (errbuf) snprintf(errbuf, errsz, "unexpected model-list reply"); return -1; }
 if (json_object_object_get_ex(o, key, &arr) && arr) {
  len = json_object_array_length(arr);
  if (len > 0) list = calloc((size_t)len, sizeof *list);
  if (len > 0 && !list) {
   json_object_put(o);
   if (errbuf) (void)wpe_fmt_shown(errbuf, errsz, "out of memory");
   return -1;
  }
  for (i = 0; i < len; i++) {
   it = json_object_array_get_idx(arr, i);
   if (json_object_object_get_ex(it, field, &nm) &&
       json_object_get_type(nm) == json_type_string)
    list[cnt] = ai_listed_name_copy(json_object_get_string(nm),
                                    (size_t)json_object_get_string_len(nm));
   if (list[cnt]) cnt++;
   else if (json_object_get_type(nm) == json_type_string) unusable++;
  }
 }
 json_object_put(o);
 if (cnt == 0 && unusable > 0) {
  /* The server has models, but every name holds a control byte: say so,
     not that it lists none. */
  if (errbuf) (void)wpe_fmt_shown(errbuf, errsz,
                                  "the names of the models this server lists cannot be used");
  free(list);
  return -1;
 }
 *names = list;
 return cnt;
}

/**
 * ai_listing_key_words - After a refusal for want of a key: what the user does about it.
 * @l: the listing; @status: the answer; @out, @n: receive the words, "" for any other answer.
 *
 * What the user gets: a server that wants a key is told apart from one that did not take the key it got, and
 * a key of his that stayed behind is named.
 */
static void ai_listing_key_words(const struct wpe_ai_listing *l, int status, char *out, size_t n)
{
 int sent = l->backend == WPE_AI_OPENAI && l->nh > 1;      /* the kind of content is the other header */
 (void) wpe_fmt_shown(out, n, "%s", "");
 if (status != AI_HTTP_STATUS_UNAUTHORIZED && status != AI_HTTP_STATUS_FORBIDDEN) return;
 if (wpe_ai_same_server(l->asked, e_ai_endpoint)) ai_no_key_words(l->backend, status, out, n);
 if (out[0] || l->probe) return;
 if (sent)
  (void) wpe_fmt_shown(out, n, ".  The key was refused: check it in API key (Alt-K) of Options > AI");
 else
  (void) wpe_fmt_shown(out, n, ".  It wants a key: type it in API key (Alt-K) of Options > AI, then press Alt-M "
                       "there");
}

/**
 * ai_listing_answer - Turn the listing's GET into names, or the reason none came.
 * @l: the listing; @got: how the GET ended; @names: receives the names (see
 * ai_listing_names); @why, @whysz: the reason when there are none.
 *
 * Return: the number of names, or -1.
 */
static int ai_listing_answer(const struct wpe_ai_listing *l, const wpe_http_got *got,
                             char ***names, char *why, size_t whysz)
{
 *names = NULL;
 if (got->how != WPE_HTTP_GOT_DONE) {
  snprintf(why, whysz, "%s", got->why);
  return -1;
 }
 if (got->status >= AI_HTTP_STATUS_ERROR_MIN) {
  char key_words[AI_NO_KEY_ROOM];
  ai_listing_http_error(got->status, got->body, got->phrase, l->asked, why, whysz);
  ai_listing_key_words(l, got->status, key_words, sizeof key_words);
  ai_append_shown(why, whysz, key_words);
  return -1;
 }
 return ai_listing_names(l->backend, got->body, names, why, whysz);
}

/**
 * ai_listing_trace - Record one listing's outcome, as the traces always read it.
 * @path: what was asked; @rc: 0 when an answer came, -1 when none;
 * @status: its HTTP status; @nh: the headers sent; @why: the reason or "";
 * @body: the answer or NULL.
 */
static void ai_listing_trace(const char *path, int rc, int status, int nh,
                             const char *why, const char *body)
{
 wpe_ai_trace("MODELS path=%s rc=%d status=%d nhdr=%d err=%s resp=%.160s",
              path, rc, status, nh, why && why[0] ? why : "-",
              body ? body : "(null)");
}

static const char *ai_list_maker(const char *body);
static int ai_listing_ask(struct wpe_ai_listing *l, char *errbuf, size_t errsz);

/**
 * ai_body_is_ollamas_list - Is @body the list Ollama itself gives at /api/tags?
 *
 * llama.cpp answers there too, with its own list ("data") beside the "models", but it speaks the OpenAI shape
 * in a conversation; LM Studio answers with an error and the status of a success.
 */
static int ai_body_is_ollamas_list(const char *body)
{
 struct json_object *o = json_tokener_parse(body ? body : ""), *part;
 int is = o && json_object_get_type(o) == json_type_object && json_object_object_get_ex(o, "models", &part) &&
          !json_object_object_get_ex(o, "data", &part);
 if (o) json_object_put(o);
 return is;
}

/**
 * ai_listing_other_protocol - The protocol to try next, when the answer shows the server does not speak this one.
 * @l: the listing; @got: the answer.
 *
 * A server that refused the list of the OpenAI shape for want of a key speaks it: its words stay.
 * Return: a WPE_AI_* backend, or -1 to take the answer as it is.
 */
static int ai_listing_other_protocol(const struct wpe_ai_listing *l, const wpe_http_got *got)
{
 char *prefix;
 int compatible;
 if (l->probe || l->first != AI_LISTING_NO_FIRST || got->how != WPE_HTTP_GOT_DONE) return -1;
 if (got->status >= AI_HTTP_STATUS_SERVER_ERROR_MIN) return -1;   /* it is in trouble, whatever it speaks */
 if (l->backend == WPE_AI_OLLAMA)
  return got->status < AI_HTTP_STATUS_ERROR_MIN && ai_body_is_ollamas_list(got->body) ? -1 : WPE_AI_OPENAI;
 if (l->backend != WPE_AI_OPENAI ||
     (got->status != AI_HTTP_STATUS_NOT_FOUND && got->status != AI_HTTP_STATUS_NO_METHOD))
  return -1;
 prefix = wpe_http_path_dup(l->asked);
 compatible = !prefix || ai_path_is_compatible(prefix);
 free(prefix);
 return compatible ? -1 : WPE_AI_OLLAMA;
}

/**
 * ai_listing_try_other - Ask the same server once more, in the other protocol.
 * @l: the listing; @got: the first answer; @why: what it came to.
 *
 * What the user gets: he names a server, not the protocol it speaks.  The second question goes to the address of
 * the first and nowhere else, and a key goes with it only when it was typed for that address.
 * Return: 1 when the question is out, 0 when the first answer stands.
 */
static int ai_listing_try_other(struct wpe_ai_listing *l, const wpe_http_got *got, const char *why)
{
 int first = l->backend, other = ai_listing_other_protocol(l, got);
 char *path, unsaid[AI_LISTING_WHY_MAX];
 if (other < 0 || !wpe_ai_same_server(l->asked, e_ai_endpoint)) return 0;
 path = ai_make_path(other, other == WPE_AI_OPENAI ? "/models" : "/api/tags");
 if (!path) return 0;
 free(l->path);
 l->path = path;
 l->first = first;
 l->first_why = ai_strdup(why);
 l->backend = other;
 if (ai_listing_ask(l, unsaid, sizeof unsaid)) return 1;
 l->backend = first;
 return 0;
}

/**
 * ai_listing_settle - The last answer is in: keep the protocol the server speaks, or the first reason.
 * @l: the listing; @n: what the last question came to; @why, @whysz: its reason, replaced by the first one's
 * unless the server asks for a key, which is the one thing the user can give it.
 *
 * A server that asks for a key speaks the OpenAI shape: Ollama's protocol carries none, so with it the key the
 * user confirms next would never go out.
 */
static void ai_listing_settle(const struct wpe_ai_listing *l, int n, char *why, size_t whysz)
{
 int second = l->first != AI_LISTING_NO_FIRST;
 int tried = second ? l->first : l->backend;
 int wants_key = n < 0 && wpe_ai_listing_wants_key(why);
 if (l->probe) return;
 if (second && n < 0 && !wants_key && l->first_why && *l->first_why)
  (void) wpe_fmt_shown(why, whysz, "%s", l->first_why);
 if (n < 0 && !(wants_key && l->backend == WPE_AI_OPENAI)) return;
 if (e_ai_backend != tried || !e_ai_endpoint || strcmp(l->asked, e_ai_endpoint) != 0) return;
 e_ai_backend = l->backend;
 wpe_ai_protocol_learnt();
 if (second) wpe_ai_trace("protocol of %s: %s", l->asked, wpe_ai_backend_name(l->backend));
}

/**
 * ai_listing_got - The listing's GET ended: hand the names to the owner.
 * @got: how it ended; @ud: the listing.
 */
static void ai_listing_got(const wpe_http_got *got, void *ud)
{
 struct wpe_ai_listing *l = ud;
 char **names = NULL;
 char why[AI_LISTING_WHY_MAX];
 int n, i, rc = 0;
 why[0] = '\0';
 n = ai_listing_answer(l, got, &names, why, sizeof why);
 if (got->how != WPE_HTTP_GOT_DONE)
  rc = -1;
 ai_listing_trace(l->path, rc, got->status, l->nh, why,
                  got->how == WPE_HTTP_GOT_DONE ? got->body : NULL);
 l->get = NULL;
 if (ai_listing_try_other(l, got, why)) {
  for (i = 0; i < n; i++)
   free(names[i]);
  free(names);
  return;
 }
 if (n < 0 && !got->status && l->first == AI_LISTING_NO_FIRST)
  n = WPE_AI_LIST_SILENT;
 ai_listing_settle(l, n, why, sizeof why);
 l->done(n, names, why, n > 0 && l->backend == WPE_AI_OPENAI ? ai_list_maker(got->body) : "", l->ud);
 for (i = 0; i < n; i++)
  free(names[i]);
 free(names);
 ai_listing_free(l);
}

/**
 * ai_listing_path - The path a list of models is asked at (free it).
 * @backend: whose list; @probe: 1 for a server found on this machine, which is asked at its own path and
 * not at the one behind the settings' endpoint.  Return: the path, or NULL out of memory.
 */
static char *ai_listing_path(int backend, int probe)
{
 if (probe) return ai_strdup(AI_PROBE_PATH);
 return ai_make_path(backend, backend == WPE_AI_OPENAI ? "/models" : "/api/tags");
}

/**
 * ai_listing_ask - Send the listing's question: @l's path at @l's server.
 * @errbuf, @errsz: the reason when it could not start, or NULL.  Return: 1 when it is out, else 0.
 */
static int ai_listing_ask(struct wpe_ai_listing *l, char *errbuf, size_t errsz)
{
 char *hdrs[AI_LIST_HEADERS_MAX + 1];
 int i, deadline = l->probe ? WPE_AI_FIND_DEADLINE_MS : WPE_AI_LIST_DEADLINE_MS;
 size_t most = l->probe ? AI_PROBE_BYTES_MAX : 0;   /* 0: the settings' server may answer as much as it has */
 /* The key belongs to the server the settings name: one that was only found listening is sent none. */
 if (l->probe) {
  hdrs[0] = ai_strdup("Content-Type: application/json");
  l->nh = hdrs[0] ? 1 : 0;
 } else {
  l->nh = ai_headers(l->backend, l->asked, hdrs, AI_LIST_HEADERS_MAX);
 }
 hdrs[l->nh] = NULL;
 if (errbuf && errsz) errbuf[0] = '\0';
 l->get = wpe_http_get_start(l->asked, l->path, (const char *const *)hdrs, deadline, most, ai_listing_got, l,
                             errbuf, errsz);
 for (i = 0; i < l->nh; i++) free(hdrs[i]);
 return l->get != NULL;
}

wpe_ai_listing *wpe_ai_list_models_start(int backend, const char *endpoint, wpe_ai_models_fn done, void *ud,
                                         char *errbuf, size_t errsz)
{
 struct wpe_ai_listing *l = calloc(1, sizeof *l);
 int probe = endpoint != NULL;
 if (!l) { if (errbuf) (void)wpe_fmt_shown(errbuf, errsz, "out of memory"); return NULL; }
 if (!probe && ai_key_refusal(backend, e_ai_endpoint, errbuf, errsz)) { free(l); return NULL; }
 l->backend = backend;
 l->done = done;
 l->ud = ud;
 l->probe = probe;
 l->first = AI_LISTING_NO_FIRST;
 l->path = ai_listing_path(backend, probe);
 l->asked = ai_strdup(probe ? endpoint : e_ai_endpoint ? e_ai_endpoint : "");
 if (!l->path || !l->asked) {
  if (errbuf) (void)wpe_fmt_shown(errbuf, errsz, "out of memory");
  ai_listing_free(l);
  return NULL;
 }
 if (!ai_listing_ask(l, errbuf, errsz)) {
  ai_listing_trace(l->path, -1, 0, l->nh, errbuf, NULL);
  ai_listing_free(l);
  return NULL;
 }
 return l;
}

void wpe_ai_list_models_cancel(wpe_ai_listing *l)
{
 if (!l) return;
 wpe_http_get_cancel(l->get);
 ai_listing_free(l);
}

/* ===================== the model's own facts ============================== */
/* The deadline of the side questions asked of the server that nobody waits
   for (where the model sits, its version). */
#define AI_PROFILE_DEADLINE_MS WPE_AI_LIST_DEADLINE_MS
#define AI_CONTEXT_LENGTH_SUFFIX ".context_length"
#define AI_CAPABILITY_THINKING "thinking"
#define AI_NUM_CTX_PARAM "num_ctx"

struct wpe_ai_profile_get {
 wpe_http_get     *get;
 wpe_ai_profile_fn done;
 void             *ud;
 char             *model;
 int               openai;     /* 1: a server of the OpenAI shape, asked at /models then at /props */
 int               props;      /* 1: the /props question is the one in flight */
 int               llamacpp;   /* 1: the list (or /props) says this server is llama.cpp's */
 char             *endpoint;   /* the server this ask was started at, and the headers it was started with:  */
 char             *hdrs[AI_LIST_HEADERS_MAX + 1];   /* the second question goes to the same place, with the same key */
};

/**
 * ai_profile_ask_free - Let go of an ask of the server's profile.
 * @p: the ask; its model, its server and its headers go with it.
 */
static void ai_profile_ask_free(struct wpe_ai_profile_get *p)
{
 int i;
 for (i = 0; p->hdrs[i]; i++) free(p->hdrs[i]);
 free(p->endpoint);
 free(p->model);
 free(p);
}

/* The fields in which servers of the OpenAI shape say the window a model is served at.  llama-server
   (meta.n_ctx, the window of one slot; n_ctx_train is the model's own, not the server's), vLLM
   (max_model_len), LM Studio (loaded_context_length). */
#define AI_OPENAI_META "meta"
#define AI_LLAMACPP_OWNER "llamacpp"
#define AI_OPENAI_META_WINDOW "n_ctx"
#define AI_OPENAI_VLLM_WINDOW "max_model_len"
#define AI_OPENAI_LMSTUDIO_WINDOW "loaded_context_length"
/* llama-server's own question for the same figure, when its list carries no meta. */
#define AI_PROPS_PATH "/props"
#define AI_PROPS_SETTINGS "default_generation_settings"

/**
 * ai_window_from_json - The window a JSON number names, or 0 when it names none.
 * @val: the field's value.
 *
 * The editor counts tokens in an int, so a server that answers with a number
 * outside that range is read as a model whose window is unknown: taking its low
 * bits would size every request for a window nobody said (2^32+16384 reads as
 * 16384, and the model then cuts a prompt the editor composed for its real
 * window), and a negative number is no window either.
 * Return: the window in tokens, 0 for unknown.
 */
static int ai_window_from_json(struct json_object *val)
{
 long long window = json_object_get_int64(val);
 if (window < 0 || window > INT_MAX) return 0;
 return (int)window;
}

/* The least a server's own figure may be and still be taken for a window: below it the figure is a
   mistake of the server's list (a 1, a count of something else), and the task would be refused for it. */
#define AI_SERVER_WINDOW_MIN 1024
/* And the most: a figure above a billion tokens is a mistake too, and would overflow the sums made with it. */
#define AI_SERVER_WINDOW_MAX (1L << 30)

/**
 * ai_server_window_from_json - A window a server of the OpenAI shape says, or 0 for unknown.
 * @val: the value of its field.
 *
 * Only a whole number counts: digits, an integer or a float that has no fraction.  A boolean, a null,
 * a fraction, a word, a negative one and one under AI_SERVER_WINDOW_MIN say nothing.
 */
static int ai_server_window_from_json(struct json_object *val)
{
 enum json_type t = json_object_get_type(val);
 long long w = 0;
 if (t == json_type_int) {
  w = json_object_get_int64(val);
 } else if (t == json_type_double) {
  double d = json_object_get_double(val);
  if (d < 0 || d > AI_SERVER_WINDOW_MAX || d != (double)(long long)d) return 0;
  w = (long long)d;
 } else if (t == json_type_string) {
  const char *s = json_object_get_string(val), *e;
  if (!*s) return 0;
  for (e = s; *e; e++)
   if (*e < '0' || *e > '9') return 0;
  if (e - s > 10) return 0;
  w = strtoll(s, NULL, 10);
 } else {
  return 0;
 }
 if (w < AI_SERVER_WINDOW_MIN || w > AI_SERVER_WINDOW_MAX) return 0;
 return (int)w;
}

/**
 * ai_profile_context_length - The model's window out of an /api/show answer.
 * @body: the JSON.  Return: the context length in tokens, or 0.
 *
 * Ollama names the field after the architecture ("qwen3.context_length"), so
 * the field is found by its ending.  A number the editor cannot count is no
 * window (ai_window_from_json), so the model keeps the window the user or the
 * default gives.
 */
static int ai_profile_context_length(struct json_object *o)
{
 struct json_object *info;
 int found = 0;
 if (!json_object_object_get_ex(o, "model_info", &info) ||
     json_object_get_type(info) != json_type_object)
  return 0;
 json_object_object_foreach(info, key, val) {
  size_t kl = strlen(key), sl = strlen(AI_CONTEXT_LENGTH_SUFFIX);
  if (kl >= sl && !strcmp(key + kl - sl, AI_CONTEXT_LENGTH_SUFFIX))
   found = ai_window_from_json(val);
 }
 return found;
}

/**
 * ai_window_of_entry - The window one entry of a server's list of models says, or 0.
 * @entry: one element of `data`.
 *
 * The three shapes are told apart by the field each uses; an entry that names none says nothing.
 */
static int ai_window_of_entry(struct json_object *entry)
{
 struct json_object *meta, *val;
 int w = 0;
 if (json_object_get_type(entry) != json_type_object)
  return 0;
 if (json_object_object_get_ex(entry, AI_OPENAI_META, &meta) &&
     json_object_get_type(meta) == json_type_object &&
     json_object_object_get_ex(meta, AI_OPENAI_META_WINDOW, &val))
  w = ai_server_window_from_json(val);
 if (!w && json_object_object_get_ex(entry, AI_OPENAI_VLLM_WINDOW, &val))
  w = ai_server_window_from_json(val);
 if (!w && json_object_object_get_ex(entry, AI_OPENAI_LMSTUDIO_WINDOW, &val))
  w = ai_server_window_from_json(val);
 return w;
}

/**
 * ai_profile_window_from_list - The window the server's list of models gives @model.
 * @o: the answer of /models; @model: the model's name.
 * Return: tokens, or 0 when the list says none.
 *
 * The entry named @model; a server that serves one model and names it otherwise (an alias, a path) is
 * read through its only entry.
 */
static int ai_profile_window_from_list(struct json_object *o, const char *model)
{
 struct json_object *data, *entry, *id;
 size_t i, n;
 if (!json_object_object_get_ex(o, "data", &data) || json_object_get_type(data) != json_type_array)
  return 0;
 n = json_object_array_length(data);
 for (i = 0; i < n; i++) {
  entry = json_object_array_get_idx(data, i);
  if (json_object_get_type(entry) == json_type_object && json_object_object_get_ex(entry, "id", &id) &&
      json_object_get_type(id) == json_type_string && !strcmp(json_object_get_string(id), model))
   return ai_window_of_entry(entry);
 }
 return n == 1 ? ai_window_of_entry(json_object_array_get_idx(data, 0)) : 0;
}

/**
 * ai_profile_list_is_llamacpp - Does the server's list of models say it is llama.cpp's?
 * @o: the answer of /models.  Return: 1 when an entry is owned by llamacpp or carries llama.cpp's meta.
 *
 * Only such a server is asked /props, and only its own setting (-c) is named when a task cannot fit.
 */
static int ai_profile_list_is_llamacpp(struct json_object *o)
{
 struct json_object *data, *entry, *owner, *meta;
 size_t i, n;
 if (!json_object_object_get_ex(o, "data", &data) || json_object_get_type(data) != json_type_array)
  return 0;
 n = json_object_array_length(data);
 for (i = 0; i < n; i++) {
  entry = json_object_array_get_idx(data, i);
  if (json_object_get_type(entry) != json_type_object)
   continue;
  if (json_object_object_get_ex(entry, "owned_by", &owner) &&
      json_object_get_type(owner) == json_type_string && !strcmp(json_object_get_string(owner), AI_LLAMACPP_OWNER))
   return 1;
  if (json_object_object_get_ex(entry, AI_OPENAI_META, &meta) && json_object_get_type(meta) == json_type_object)
   return 1;
 }
 return 0;
}

/**
 * ai_list_maker - What a list of models of the OpenAI shape says the server is.
 * @body: the answer's text.  Return: "llama.cpp", "vLLM", "LM Studio", "Ollama", or "" when it says nothing.
 */
static const char *ai_list_maker(const char *body)
{
 struct json_object *o = json_tokener_parse(body ? body : ""), *data, *entry, *owner, *val;
 const char *maker = "";
 if (!o) return maker;
 if (ai_profile_list_is_llamacpp(o)) {
  json_object_put(o);
  return "llama.cpp";
 }
 if (json_object_object_get_ex(o, "data", &data) && json_object_get_type(data) == json_type_array &&
     json_object_array_length(data) > 0) {
  entry = json_object_array_get_idx(data, 0);
  if (json_object_get_type(entry) == json_type_object) {
   if (json_object_object_get_ex(entry, AI_OPENAI_VLLM_WINDOW, &val)) maker = "vLLM";
   else if (json_object_object_get_ex(entry, AI_OPENAI_LMSTUDIO_WINDOW, &val)) maker = "LM Studio";
   else if (json_object_object_get_ex(entry, "owned_by", &owner) &&
            json_object_get_type(owner) == json_type_string) {
    const char *by = json_object_get_string(owner);
    if (!strcmp(by, "vllm")) maker = "vLLM";
    else if (!strcmp(by, "library") || !strcmp(by, "ollama")) maker = "Ollama";
   }
  }
 }
 json_object_put(o);
 return maker;
}

/**
 * ai_profile_window_from_props - The window llama-server's /props gives.
 * @o: the answer; return tokens, or 0.
 */
static int ai_profile_window_from_props(struct json_object *o)
{
 struct json_object *settings, *val;
 if (!json_object_object_get_ex(o, AI_PROPS_SETTINGS, &settings) ||
     json_object_get_type(settings) != json_type_object ||
     !json_object_object_get_ex(settings, AI_OPENAI_META_WINDOW, &val))
  return 0;
 return ai_server_window_from_json(val);
}

/**
 * ai_profile_has_thinking - Whether /api/show lists the "thinking" capability.
 * @o: the JSON.  Return: 1 when the model can think, else 0.
 *
 * A server that says nothing about capabilities is read as a model that cannot
 * think, so the request never carries a field the server may refuse.
 */
static int ai_profile_has_thinking(struct json_object *o)
{
 struct json_object *caps;
 size_t i, n;
 if (!json_object_object_get_ex(o, "capabilities", &caps) ||
     json_object_get_type(caps) != json_type_array)
  return 0;
 n = json_object_array_length(caps);
 for (i = 0; i < n; i++) {
  struct json_object *c = json_object_array_get_idx(caps, i);
  if (json_object_get_type(c) == json_type_string &&
      !strcmp(json_object_get_string(c), AI_CAPABILITY_THINKING))
   return 1;
 }
 return 0;
}

/**
 * ai_profile_modelfile_ctx - The num_ctx the model's Modelfile sets, from /api/show.
 * @o: the JSON.  Return: tokens, or 0 when the Modelfile sets none.
 */
static int ai_profile_modelfile_ctx(struct json_object *o)
{
 struct json_object *params;
 const char *p;
 if (!json_object_object_get_ex(o, "parameters", &params))
  return 0;
 p = json_object_get_string(params);
 while (p && *p) {
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
  if (!strncmp(p, AI_NUM_CTX_PARAM, sizeof AI_NUM_CTX_PARAM - 1) &&
      (p[sizeof AI_NUM_CTX_PARAM - 1] == ' ' || p[sizeof AI_NUM_CTX_PARAM - 1] == '\t'))
   return wpe_ai_tokens_from_text(p + sizeof AI_NUM_CTX_PARAM, 0);
  while (*p && *p != '\n') p++;
 }
 return 0;
}

/**
 * ai_version_got - /api/version answered: record the server's version.
 * @got: the answer; @ud: unused.
 *
 * The version goes in the trace, so a report of a cut or a reload names the
 * server it happened on (older servers ignore the request fields sent for
 * the window).
 */
static void ai_version_got(const wpe_http_got *got, void *ud)
{
 struct json_object *o, *v;
 (void)ud;
 if (got->how != WPE_HTTP_GOT_DONE || got->status != 200)
  return;
 o = json_tokener_parse(got->body);
 if (!o)
  return;
 if (json_object_object_get_ex(o, "version", &v))
  wpe_ai_trace("ollama version=%s", json_object_get_string(v));
 json_object_put(o);
}

/**
 * ai_version_ask - Ask the server for its version, once the profile is known.
 */
static void ai_version_ask(void)
{
 char *hdrs[AI_LIST_HEADERS_MAX + 1], err[AI_LISTING_WHY_MAX];
 char *path = ai_make_path(e_ai_backend, "/api/version");
 int i, nh;
 if (!path) return;
 nh = ai_headers(e_ai_backend, e_ai_endpoint, hdrs, AI_LIST_HEADERS_MAX);
 hdrs[nh] = NULL;
 err[0] = '\0';
 wpe_http_get_start(e_ai_endpoint, path, (const char *const *)hdrs,
                    AI_PROFILE_DEADLINE_MS, 0, ai_version_got, NULL, err, sizeof err);
 for (i = 0; i < nh; i++) free(hdrs[i]);
 free(path);
}

/**
 * ai_profile_pin_unknown - The server gave no profile in time: size this model without it.
 * @endpoint: the server asked; @model: the model's name; @kind: AI_PROFILE_*.
 *
 * An Ollama model then keeps the window AIContextTokens or the default gives for the
 * rest of the session, and the server is not asked again: asking at every task
 * would size one task with the default and the next with the Modelfile's
 * num_ctx once a slow server caught up, and the server would reload the model
 * each time the window changed.  A server of the OpenAI shape is asked at each task.
 */
static void ai_profile_pin_unknown(const char *endpoint, const char *model, int kind)
{
 ai_profile_remember(endpoint, model, 0, 0, 0, kind);
}

static void ai_profile_got(const wpe_http_got *got, void *ud);

/**
 * ai_profile_openai_finish - The window of a server of the OpenAI shape is known, or is not: tell the owner.
 * @p: the pending ask, freed here; @window: tokens, 0 when no answer named one; @why: the reason when the
 * server did not answer.
 */
static void ai_profile_openai_finish(struct wpe_ai_profile_get *p, int window, const char *why)
{
 if (window > 0)
  wpe_ai_trace("profile model=%s window=%d effective=%d", p->model, window, window);
 else
  wpe_ai_trace("profile model=%s says no window%s%s", p->model, why[0] ? ": " : "", why);
 ai_profile_remember(p->endpoint, p->model, window, 0, 0,
                     p->llamacpp ? AI_PROFILE_LLAMACPP : AI_PROFILE_SERVER);
 p->get = NULL;
 p->done(window, why, p->ud);
 ai_profile_ask_free(p);
}

/**
 * ai_profile_openai_got - A server of the OpenAI shape answered /models or /props.
 * @got: the answer; @p: the pending ask.
 *
 * What the user gets: the window of llama.cpp, vLLM and LM Studio is known as Ollama's is, with no
 * setting, so the gauge, the fold and the refusal use it.  The list is read first; when it names no
 * window llama-server's /props is asked once.  A server that says nothing leaves the window as the
 * user's setting or the default gives it.
 */
static void ai_profile_openai_got(const wpe_http_got *got, struct wpe_ai_profile_get *p)
{
 struct json_object *o = NULL;
 int window = 0;
 char why[AI_LISTING_WHY_MAX] = "", err[AI_LISTING_WHY_MAX] = "";
 if (got->how == WPE_HTTP_GOT_DONE && got->status == 200)
  o = json_tokener_parse(got->body);
 if (o) {
  window = p->props ? ai_profile_window_from_props(o) : ai_profile_window_from_list(o, p->model);
  if (!p->props)
   p->llamacpp = ai_profile_list_is_llamacpp(o);
  else if (window > 0)
   p->llamacpp = 1;                                  /* only llama-server answers /props with a window */
  json_object_put(o);
 } else if (got->why && *got->why) {
  WPE_FMT_SHOWN(why, "%s", got->why);
 }
 if (window > 0 || p->props || !o || !p->llamacpp) {   /* /props is llama-server's own: no other provider is asked it */
  ai_profile_openai_finish(p, window, why);
  return;
 }
 p->props = 1;                                       /* the list named none: llama-server's /props, once,
                                                        to the server and with the key this ask began with */
 p->get = wpe_http_get_start(p->endpoint, AI_PROPS_PATH, (const char *const *)p->hdrs, WPE_AI_PROFILE_WAIT_MS, 0,
                             ai_profile_got, p, err, sizeof err);
 if (!p->get)
  ai_profile_openai_finish(p, 0, err);
}

/**
 * ai_profile_got - /api/show answered: remember the window, tell the owner.
 * @got: the answer; @ud: the pending ask.
 */
static void ai_profile_got(const wpe_http_got *got, void *ud)
{
 struct wpe_ai_profile_get *p = ud;
 struct json_object *o = NULL;
 int window = 0, num_ctx, think;
 char why[AI_LISTING_WHY_MAX];
 why[0] = '\0';
 if (p->openai) {
  ai_profile_openai_got(got, p);
  return;
 }
 if (got->how == WPE_HTTP_GOT_DONE && got->status == 200)
  o = json_tokener_parse(got->body);
 if (o) {
  window = ai_profile_context_length(o);
  num_ctx = ai_profile_modelfile_ctx(o);
  think = ai_profile_has_thinking(o);
  json_object_put(o);
  ai_profile_remember(p->endpoint, p->model, window, num_ctx, think, 0);
  wpe_ai_trace("profile model=%s window=%d modelfile_ctx=%d effective=%d think=%d",
               p->model, window, num_ctx, wpe_ai_window_tokens(), think);
  ai_version_ask();
 } else {
  if (got->why && *got->why)
   WPE_FMT_SHOWN(why, "%s", got->why);
  else
   WPE_FMT_SHOWN(why, "no answer");
  ai_profile_pin_unknown(p->endpoint, p->model, 0);
  wpe_ai_trace("profile model=%s unavailable: %s", p->model, why);
 }
 p->get = NULL;
 p->done(window, why, p->ud);
 ai_profile_ask_free(p);
}

wpe_ai_profile_get *wpe_ai_profile_start(wpe_ai_profile_fn done, void *ud)
{
 return wpe_ai_profile_start_for(e_ai_model, WPE_AI_PROFILE_WAIT_MS, done, ud);
}

wpe_ai_profile_get *wpe_ai_profile_start_for(const char *named, int wait_ms, wpe_ai_profile_fn done, void *ud)
{
 struct wpe_ai_profile_get *p;
 const char *model = named ? named : "";
 char *body, *path, err[AI_LISTING_WHY_MAX];
 struct json_object *b;
 int nh;
 const struct ai_profile_entry *known = ai_profile_find(model);
 if (known && (!known->openai ||
               (known->window > 0 && !wpe_http_endpoint_is_near(known->endpoint)))) {
  done(known->window, "", ud);            /* already asked about this model */
  return NULL;                            /* (a server near, of the OpenAI shape, is asked again at each task:
                                             it may have been started again with another size; one far away
                                             is asked once a session, and again while it has said nothing) */
 }
 if ((e_ai_backend != WPE_AI_OLLAMA && e_ai_backend != WPE_AI_OPENAI) || !*model) {
  done(0, "", ud);                        /* nothing to ask the server */
  return NULL;
 }
 path = ai_make_path(e_ai_backend, e_ai_backend == WPE_AI_OPENAI ? "/models" : "/api/show");
 p = path ? calloc(1, sizeof *p) : NULL;
 if (!p) { free(path); done(0, "out of memory", ud); return NULL; }
 p->done = done;
 p->ud = ud;
 p->model = ai_strdup(model);
 p->endpoint = ai_strdup(ai_profile_server());
 p->openai = e_ai_backend == WPE_AI_OPENAI;
 b = json_object_new_object();
 json_object_object_add(b, "model", json_object_new_string(model));
 body = ai_strdup(json_object_to_json_string_ext(b, JSON_C_TO_STRING_PLAIN));
 json_object_put(b);
 nh = ai_headers(e_ai_backend, p->endpoint, p->hdrs, AI_LIST_HEADERS_MAX);   /* kept: the second question uses them */
 p->hdrs[nh] = NULL;
 err[0] = '\0';
 if (p->openai) {
  p->get = wpe_http_request_start("GET", p->endpoint, path, NULL, (const char *const *)p->hdrs,
                                  wait_ms, 0, ai_profile_got, p, err, sizeof err);
 } else {
  p->get = wpe_http_request_start("POST", p->endpoint, path, body,
                                  (const char *const *)p->hdrs, wait_ms, 0,
                                  ai_profile_got, p, err, sizeof err);
 }
 free(path);
 free(body);
 if (!p->get) {
  ai_profile_pin_unknown(p->endpoint, model, p->openai ? AI_PROFILE_SERVER : AI_PROFILE_OLLAMA);
  wpe_ai_trace("profile model=%s unavailable: %s", model, err);
  done(0, err, ud);
  ai_profile_ask_free(p);
  return NULL;
 }
 return p;
}

void wpe_ai_profile_cancel(wpe_ai_profile_get *p)
{
 if (!p)
  return;
 wpe_http_get_cancel(p->get);
 ai_profile_ask_free(p);
}

/**
 * ai_ps_path - The path of the server's list of loaded models.
 * Return: the path (free it), or NULL out of memory.
 *
 * Ollama answers it with the models in memory and how much of each sits on
 * the GPU.  Where the model sits after a turn (wpe_ai_placement_check) and
 * what the server is doing during a long wait (ai_live_probe_ollama) ask the
 * same question, so the path, which follows an endpoint that ends in /v1,
 * is made here once.
 */
static char *ai_ps_path(void)
{
 return ai_make_path(e_ai_backend, "/api/ps");
}

/* The model whose placement was already read, so the server is asked once. */
static char *g_placement_model = NULL;

struct ai_placement_ask {
 wpe_ai_placement_fn done;
 void               *ud;
 char               *model;
};

/**
 * ai_placement_got - /api/ps answered: find the model, hand over its sizes.
 * @got: the answer; @ud: the ask.
 */
static void ai_placement_got(const wpe_http_got *got, void *ud)
{
 struct ai_placement_ask *a = ud;
 struct json_object *o = NULL, *arr, *it, *nm;
 int i, len;
 if (got->how == WPE_HTTP_GOT_DONE && got->status == 200)
  o = json_tokener_parse(got->body);
 if (o && json_object_object_get_ex(o, "models", &arr) &&
     json_object_get_type(arr) == json_type_array) {
  len = json_object_array_length(arr);
  for (i = 0; i < len; i++) {
   it = json_object_array_get_idx(arr, i);
   if (json_object_object_get_ex(it, "name", &nm) &&
       json_object_get_type(nm) == json_type_string &&
       !strcmp(json_object_get_string(nm), a->model)) {
    long size = wpe_ai_json_long(it, "size"), vram = wpe_ai_json_long(it, "size_vram");
    wpe_ai_trace("placement model=%s size=%ld size_vram=%ld", a->model, size, vram);
    if (size >= 0 && vram >= 0)
     a->done(size, vram, a->ud);
    break;
   }
  }
 }
 if (o)
  json_object_put(o);
 free(a->model);
 free(a);
}

void wpe_ai_placement_check(wpe_ai_placement_fn done, void *ud)
{
 const char *model = e_ai_model ? e_ai_model : "";
 struct ai_placement_ask *a;
 char *hdrs[AI_LIST_HEADERS_MAX + 1], err[AI_LISTING_WHY_MAX], *path;
 int i, nh;
 if (e_ai_backend != WPE_AI_OLLAMA || !*model ||
     (g_placement_model && !strcmp(g_placement_model, model)))
  return;
 path = ai_ps_path();
 a = path ? calloc(1, sizeof *a) : NULL;
 if (!a) {
  free(path);
  return;
 }
 a->done = done;
 a->ud = ud;
 a->model = ai_strdup(model);
 nh = ai_headers(e_ai_backend, e_ai_endpoint, hdrs, AI_LIST_HEADERS_MAX);
 hdrs[nh] = NULL;
 err[0] = '\0';
 if (wpe_http_get_start(e_ai_endpoint, path, (const char *const *)hdrs,
                        AI_PROFILE_DEADLINE_MS, 0, ai_placement_got, a,
                        err, sizeof err)) {
  free(g_placement_model);
  g_placement_model = ai_strdup(model);
 } else {
  free(a->model);
  free(a);
 }
 for (i = 0; i < nh; i++) free(hdrs[i]);
 free(path);
}

/* ----- what the server is doing during a long wait ----------------------- */

/* The most bytes of the server's list of loaded models that are read. */
#define AI_LIVE_PROBE_BODY_MAX 65536

struct wpe_ai_live_probe {
 wpe_http_get         *get;
 wpe_ai_live_probe_fn  done;
 void                 *ud;
 char                 *model;
};

/**
 * ai_live_answer_how - The reader's name for how a GET ended.
 * @got: the end of the GET.  Return: WPE_AI_LIVE_ANS_*.
 *
 * Only a connect the other end refused is REFUSED (the server is gone); a
 * connection that was accepted and then closed, a send that failed or a
 * handshake that did not finish is BROKEN, which says nothing of the server.
 */
static int ai_live_answer_how(const wpe_http_got *got)
{
 if (got->how == WPE_HTTP_GOT_DONE)
  return WPE_AI_LIVE_ANS_DONE;
 if (got->how == WPE_HTTP_GOT_TIMED_OUT)
  return WPE_AI_LIVE_ANS_TIMED_OUT;
 if (wpe_http_reason_is_refused(got->why))
  return WPE_AI_LIVE_ANS_REFUSED;
 return WPE_AI_LIVE_ANS_BROKEN;
}

/**
 * ai_live_probe_got - The server answered (or did not): hand over the verdict.
 * @got: the answer; @ud: the probe.
 *
 * The probe is freed here, after its owner heard the verdict: the owner drops
 * its pointer in the callback.
 */
static void ai_live_probe_got(const wpe_http_got *got, void *ud)
{
 struct wpe_ai_live_probe *p = ud;
 wpe_ai_live_verdict v;
 wpe_ai_live_answer_verdict(ai_live_answer_how(got), got->status,
                            got->body, p->model, &v);
 wpe_ai_trace("live probe model=%s verdict=%s pct=%d", p->model,
              wpe_ai_live_verdict_name(v.verdict), v.pct);
 p->get = NULL;
 p->done(&v, p->ud);
 free(p->model);
 free(p);
}

/**
 * ai_live_start_failed - What a probe that could not even start says.
 * @why: the reason the HTTP layer gave.
 * @out: the verdict.
 *
 * A connect the other end refused means nothing listens at the address:
 * GONE.  Any other reason (no descriptor, no room on the loop, a malformed
 * address) says nothing about the server and is UNKNOWN.
 */
static void ai_live_start_failed(const char *why, wpe_ai_live_verdict *out)
{
 wpe_ai_live_answer_verdict(wpe_http_reason_is_refused(why) ? WPE_AI_LIVE_ANS_REFUSED
                                                            : WPE_AI_LIVE_ANS_BROKEN,
                            0, "", "", out);
}

/**
 * ai_live_probe_ollama - Ask an Ollama server what it is doing with a model.
 * @endpoint, @path: the server the stalled request went to and the path of its
 * list of loaded models, both as they were when the request left (Options
 * may change the endpoint while the run waits, and the question is about the
 * server that holds the request); @model: the model it named; @done, @ud:
 * told the verdict from the loop; @now: the verdict of an ask that failed at
 * once.
 *
 * The user waiting on a silent server learns whether the model is loaded and
 * on the GPU, still loading, or pushed out by another model, without the
 * editor waiting for the answer: it is a GET on the editor's loop with its
 * own short deadline.
 * Return: the probe, or NULL with *now set when it failed at once.
 */
static struct wpe_ai_live_probe *ai_live_probe_ollama(const char *endpoint, const char *path,
                                                      const char *model,
                                                      wpe_ai_live_probe_fn done, void *ud,
                                                      wpe_ai_live_verdict *now)
{
 struct wpe_ai_live_probe *p;
 char *hdrs[AI_LIST_HEADERS_MAX + 1], err[AI_LISTING_WHY_MAX];
 int i, nh;
 p = calloc(1, sizeof *p);
 if (!p) {
  ai_live_start_failed("out of memory", now);
  return NULL;
 }
 p->done = done;
 p->ud = ud;
 p->model = ai_strdup(model ? model : "");
 nh = ai_headers(WPE_AI_OLLAMA, endpoint, hdrs, AI_LIST_HEADERS_MAX);
 hdrs[nh] = NULL;
 err[0] = '\0';
 p->get = wpe_http_get_start(endpoint, path, (const char *const *)hdrs,
                             WPE_AI_LIVE_PROBE_DEADLINE_MS, AI_LIVE_PROBE_BODY_MAX,
                             ai_live_probe_got, p, err, sizeof err);
 for (i = 0; i < nh; i++) free(hdrs[i]);
 if (!p->get) {
  ai_live_start_failed(err, now);
  free(p->model);
  free(p);
  return NULL;
 }
 return p;
}

void wpe_ai_live_probe_cancel(wpe_ai_live_probe *p)
{
 if (!p)
  return;
 wpe_http_get_cancel(p->get);
 free(p->model);
 free(p);
}

/* Case-insensitive substring test (strcasestr is not portable). */
static int ai_name_has(const char *hay, const char *needle)
{
 size_t nl = strlen(needle);
 if (!hay) return 0;
 for (; *hay; hay++)
  if (!strncasecmp(hay, needle, nl)) return 1;
 return 0;
}

/* Model-name fragments that mark a code-tuned model.  A code editor should
 * answer coding questions well, so auto-selection favours these over a general
 * chat model (which, if small, tends to ramble). */
static const char *ai_code_model_hints[] = {
 "qwen2.5-coder", "qwen3-coder", "deepseek-coder", "codestral", "codellama",
 "starcoder", "codegemma", "granite-code", "coder", "code", NULL
};

static int ai_is_code_model(const char *name)
{
 int h;
 for (h = 0; ai_code_model_hints[h]; h++)
  if (ai_name_has(name, ai_code_model_hints[h])) return 1;
 return 0;
}

/* A rough "how strong" score from the parameter size in an Ollama tag: the
 * number before a 'b'/'B' ("7b", "32b", "3.8b"), scaled by 10 so a decimal is
 * kept (3.8b -> 38, 32b -> 320).  0 when the tag carries no size.  A model the
 * user chose to install is trusted, so among equally-suitable models the larger
 * (stronger) one wins. */
static int ai_model_size(const char *name)
{
 int best = 0;
 const char *p;
 if (!name) return 0;
 for (p = name; *p; ) {
  if (*p >= '0' && *p <= '9') {
   double v = 0; double frac;
   const char *q = p;
   while (*q >= '0' && *q <= '9') { v = v * 10 + (*q - '0'); q++; }
   if (*q == '.') { q++; for (frac = 0.1; *q >= '0' && *q <= '9'; q++, frac *= 0.1) v += (*q - '0') * frac; }
   if (*q == 'b' || *q == 'B') { int s = (int)(v * 10 + 0.5); if (s > best) best = s; }
   p = (q > p) ? q : p + 1;
  } else p++;
 }
 return best;
}

/* Index of the model to auto-select: prefer a code-tuned model, and within the
 * same class prefer the larger (stronger) one; fall back to the first listed. */
static int ai_pick_model(char **names, int n)
{
 int i, best = -1, best_code = -1, best_size = -1;
 for (i = 0; i < n; i++) {
  int code = ai_is_code_model(names[i]);
  int size = ai_model_size(names[i]);
  if (best < 0 || code > best_code || (code == best_code && size > best_size)) {
   best = i; best_code = code; best_size = size;
  }
 }
 return best < 0 ? 0 : best;
}

int wpe_ai_model_missing(void)
{
 if (e_ai_backend == WPE_AI_CLAUDECLI) return 0;  /* CLI picks its own model */
 return !(e_ai_model && *e_ai_model);
}

int wpe_ai_take_model(char **names, int n, char *errbuf, size_t errsz)
{
 int pick;
 if (n <= 0) {
  /* Keep a transport error (e.g. "Ollama not reachable ...") if the listing
     gave one; only fill in the "nothing installed" case, with a copy-paste
     next step. */
  if (errbuf && errsz && !errbuf[0]) {
   if (e_ai_backend == WPE_AI_OLLAMA)
    snprintf(errbuf, errsz,
      "No Ollama models found.  Install a code model, e.g.:  ollama pull qwen2.5-coder");
   else
    snprintf(errbuf, errsz, "no models available");
  }
  return -1;
 }
 pick = ai_pick_model(names, n);                  /* prefer a code model, then larger */
 free(e_ai_model);
 e_ai_model = ai_strdup(names[pick]);
 return 0;
}

int wpe_ai_ensure_model_now(char *errbuf, size_t errsz)
{
 char *names[AI_LIST_NAMES_MAX];
 int n, i, rc;
 if (!wpe_ai_model_missing()) return 0;
 if (errbuf && errsz) errbuf[0] = '\0';
 n = wpe_ai_list_models_now(e_ai_backend, names, AI_LIST_NAMES_MAX);
 if (n == WPE_AI_LIST_ONLINE) return WPE_AI_LIST_ONLINE;
 rc = wpe_ai_take_model(names, n, errbuf, errsz);
 for (i = 0; i < n; i++) free(names[i]);
 return rc;
}

/* ===================== streaming chat session ============================ */

/* The most headers a backend request carries (ai_headers fills up to this). */
#define AI_STREAM_MAX_HEADERS 8
/* Room for the line that says why a request failed (host:port and reason). */
#define AI_STREAM_WHY_MAX     400
#define AI_MS_PER_S           1000L

struct wpe_ai_stream;
static int  ai_stream_open_http(struct wpe_ai_stream *st, const wpe_ai_req *req,
                                char *errbuf, size_t errsz);
static void ai_stream_drop_request(struct wpe_ai_stream *st);
static int  ai_stream_advance_open(struct wpe_ai_stream *st);
static int  ai_stream_overdue(const struct wpe_ai_stream *st);
static int  ai_stream_fail_overdue(struct wpe_ai_stream *st);
static void ai_stream_arm_deadline(struct wpe_ai_stream *st);
static void ai_stream_mark_sent(struct wpe_ai_stream *st);
static int  ai_stream_first_byte_came(const struct wpe_ai_stream *st);

/* Where the leading <think> block of a turn's content stands. */
enum { AI_TAG_START = 0,   /* the reply's start (or right after a block): an opening tag may come */
       AI_TAG_INSIDE,      /* in the thought, until the closing tag            */
       AI_TAG_PLAIN };     /* the answer: only a closing tag with no opening one is watched for */
/* The two tags, in the longer spelling; the short one (<think>) ends at the byte AI_TAG_SHORT_AT, where a
   '>' completes it.  Any letter case.  Models write both. */
#define AI_THINK_OPEN        "<thinking>"
#define AI_THINK_OPEN_SHORT  6
#define AI_THINK_CLOSE       "</thinking>"
#define AI_THINK_CLOSE_SHORT 7
#define AI_TAG_HELD_MAX      16    /* the bytes held while a tag may be forming */
#define AI_TAG_FIRST         '<'   /* the byte every think tag starts with */
/* How a byte moves a tag that is being matched. */
enum { AI_TAG_NO = 0, AI_TAG_MORE, AI_TAG_DONE };

struct wpe_ai_stream {
 int             backend;
 wpe_http_conn   conn;
 wpe_http_stream hs;
 int             done;
 int             eof;
 int             is_subproc;   /* claudecli: read a child pipe, not a socket   */
 int             holds_web;    /* claudecli: started with the web tools and the open network */
 WpeChild        child;        /* the claude CLI, on the children's owner      */
 int             out_fd;       /* child stdout (subprocess transport)          */
 int             had_error;    /* backend reported a failure, not a real reply */
 WpeHostInitAsk  init_ask;     /* claudecli: what the request asked, kept as it was when the engine started */
 const char     *init_tools[8]; /* claudecli: the tools it denied (AI_CLI_ASK_TOOLS_MAX) */
 int             init_judged;  /* claudecli: the engine's start-up record was judged as it came */
 size_t          init_seen;    /* claudecli: bytes of the stream already looked through for it  */
 wpe_ai_usage    usage;       /* tokens and stop reason the server reported    */
 char           *err_msg;     /* error text from an in-stream {"error":...} event
                                  (HTTP 200 + SSE error, as a failing bridge sends) */
 /* Ollama reasoning models (qwen3, deepseek-r1) stream their chain of thought
    in a separate "thinking" field and can finish a turn with "content" empty.
    We render content only, so accumulate thinking as a fallback and, if the
    turn produced no content at all, hand the thinking over as the reply -- so a
    "thought but did not answer" turn is never shown as blank. */
 char           *think;
 size_t          think_len, think_cap;
 WpeToolStream   calls;        /* the tool calls of the answer, by their pieces  */
 int             got_content;  /* the turn emitted at least one content delta   */
 int             think_used;   /* the thinking fallback was already handed over  */
 /* Some servers send the thought inside the content, in a leading <think>
    block.  The stream splits it from the answer here, where the thought
    fields are read, so a thought is one thing for every reader. */
 int             tag_state;    /* AI_TAG_*                                        */
 size_t          tag_len;      /* bytes of the open or close tag matched so far   */
 char           *tag_held;     /* those bytes as written, AI_TAG_HELD_MAX of room  */
 int             tag_drop_blanks;   /* a block just closed: blanks before the next one are no answer */
 int             had_block;    /* the reply opened with a think block: a closing tag later is text */
 /* The open runs on the editor's loop: until it is done the request waits
    here, and one deadline covers the connect, the handshake and the first
    byte of the answer. */
 int             opening;      /* the connect / TLS handshake is not done yet   */
 int             sending;      /* the request is going out, a wake-up at a time */
 long            reach_by;     /* wpe_http_now_ms() by which the connect is through */
 char           *req_path;     /* the request sent once the open is done        */
 char           *req_body;
 char           *req_hdrs[AI_STREAM_MAX_HEADERS + 1];   /* NULL-terminated */
 int             req_nh;
 long            deadline;     /* wpe_http_now_ms() by which a byte must come   */
 long            last_byte_ms; /* wpe_http_now_ms() when the last byte came     */
 long            sent_ms;      /* wpe_http_now_ms() when the request was sent, 0 = not yet */
 long            id;           /* which stream this is: a later stream never has an earlier one's */
 size_t          req_bytes;    /* the size of the request body, for the prompt estimate */
 char           *model;        /* the model the request named                    */
 char           *endpoint;     /* the server it went to, as it was then: Options may change the current one */
 char           *ps_path;      /* the path of that server's list of loaded models (Ollama), or NULL */
 char           *transport_err; /* why the open or the wait failed, or NULL     */
 int             abandoned;    /* the editor could not watch it: pump fails    */
 int             stalled;      /* AIStallLimit seconds without a byte ended it  */
 /* The test backend's late reply: held here until its timer fires, while the
    descriptor the editor watches is a pipe nobody writes to. */
 char           *mock_reply;
 int             mock_hold;    /* the pipe's write end, kept so it never reads EOF */
 int             mock_timer;   /* WPE_TIMER_NONE once the reply is handed over  */
};

/* Flatten the request into a single prompt for the `claude` CLI (one -p call).
 * claude -p takes one text blob, not a role-structured message array, so LABEL
 * each turn: without "User:"/"Assistant:" markers the model sees the prior turns
 * as one undifferentiated block and, asked about the conversation, claims to have
 * no context even though the history is present.  The labels make it read the
 * blob as the ongoing dialogue it is.  The system turn is emitted unlabelled as
 * the leading instructions. */
static const char *ai_role_label(const char *role)
{
 if (role && !strcmp(role, "assistant")) return "Assistant: ";
 if (role && !strcmp(role, "system"))    return "";
 return "User: ";
}

static char *ai_flatten_prompt(const wpe_ai_req *req)
{
 WpeFmtText t;
 int i;
 wpe_fmt_begin_heap(&t);
 for (i = 0; i < req->nmsgs; i++) {
  const char *c = req->msgs[i].content ? req->msgs[i].content : "";
  wpe_fmt_add(&t, "%s%s\n\n", ai_role_label(req->msgs[i].role), c);
 }
 return wpe_fmt_end_heap(&t, NULL);
}

/**
 * ai_cli_web_names - Add the CLI's two web tools to an argument list.
 * @argv: the argument vector being built; @a: the next free slot.
 *
 * Used where a --disallowedTools list is already open, so the names join it
 * rather than opening a second one the CLI would take instead of the first.
 * Return: the next free slot.
 */
static int ai_cli_web_names(char **argv, int a)
{
 argv[a++] = "WebSearch";
 argv[a++] = "WebFetch";
 return a;
}

/**
 * ai_cli_deny_web - Tell the CLI not to use its web tools.
 * @argv: the argument vector being built; @a: the next free slot.
 *
 * For the dial positions whose own flags carry no tool list of their own.
 * Return: the next free slot.
 */
static int ai_cli_deny_web(char **argv, int a)
{
 argv[a++] = "--disallowedTools";
 return ai_cli_web_names(argv, a);
}

/* How the command-line backend is named in the owner's and the writer's lines. */
#define AI_CLI_WHAT "the claude CLI"
#define AI_CLI_ENDS "Esc cancels the request"
/* Room for the CLI's argument vector.  The longest build today is 21 words
   (claude -p --output-format stream-json --verbose, the four of wpe_ai_cli_user_settings,
   --model m, --resume r, the three words of --allowedTools with the web on,
   and the six of the text-only deny list); the isolation flags still to come
   (the user's hooks off) bring two more, and the list ends with NULL.  The
   rest is margin. */
#define AI_CLI_WORDS_LONGEST 22
#define AI_CLI_ISOLATION_WORDS 2
/* The tools the text-only dial denies, by name: the one list the request's --disallowedTools and the gate of the
   engine's start-up record both read, so what the request refuses and what the gate refuses cannot differ. */
static const char *const AI_CLI_FILE_TOOLS[] = { "Write", "Edit", "MultiEdit", "NotebookEdit", "Bash", NULL };
#define AI_CLI_ASK_TOOLS_MAX 8            /* the five, the two web tools, and the NULL */
/* The one-shot request asks for the event stream, not the single object: the stream opens with the engine's
   start-up record, which tells what it really started with (see ai_claudecli_refused). */
#define AI_CLI_OUTPUT_STREAM "stream-json"
#define AI_CLI_VERBOSE_FLAG "--verbose"
#define AI_CLI_ARGV_MAX 40
_Static_assert(AI_CLI_ARGV_MAX > AI_CLI_WORDS_LONGEST + AI_CLI_ISOLATION_WORDS + 1,
               "the CLI's argument vector must hold the longest build, the isolation flags and the NULL");

/* The flag that names where the CLI reads its settings from, and the one source the editor lets it
   read: the user's own. */
#define AI_CLI_SETTINGS_FLAG "--setting-sources"
#define AI_CLI_SETTINGS_USER "user"
/* No MCP server but those named on the command line (none is), and no command or skill: options the
   CLI's own --help lists. */
#define AI_CLI_NO_MCP_FLAG "--strict-mcp-config"
#define AI_CLI_NO_COMMANDS_FLAG "--disable-slash-commands"

/**
 * wpe_ai_cli_user_settings - The words that keep a `claude` of ours from reading the folder's settings.
 * @argv: the command line being built; @a: where the next word goes.
 * Return: where the next word goes after them.
 *
 * What the user gets: the settings files that come with a folder (project and local) are written by
 * whoever made the folder, and an allow rule in one would let the CLI act without asking, so both
 * the chat's `claude -p` and the hosted engine read the user's own settings only.  A folder may
 * not say yes; its deny rules are not read either.  Of the user's own settings neither starts the
 * MCP servers nor the commands and skills: what they do is not asked in the editor.  The one place
 * that says it.
 */
int wpe_ai_cli_user_settings(char **argv, int a)
{
 argv[a++] = AI_CLI_SETTINGS_FLAG;
 argv[a++] = AI_CLI_SETTINGS_USER;
 argv[a++] = AI_CLI_NO_MCP_FLAG;
 argv[a++] = AI_CLI_NO_COMMANDS_FLAG;
 return a;
}

/**
 * ai_claudecli_argv - The command line of one `claude -p` request.
 * @argv: receives the words, NULL-terminated; room for AI_CLI_ARGV_MAX.
 *
 * Built before the start, so the child only executes it.
 */
static void ai_claudecli_argv(char **argv)
{
  int a = 0, web_on, k;
  argv[a++] = "claude";
  argv[a++] = "-p";
  argv[a++] = "--output-format";
  argv[a++] = AI_CLI_OUTPUT_STREAM;
  argv[a++] = AI_CLI_VERBOSE_FLAG;       /* stream-json with -p is refused without it */
  a = wpe_ai_cli_user_settings(argv, a);
  /* "default" (or empty) = let the Claude Code login pick; otherwise pass the
     chosen alias (sonnet/opus/haiku/...).  Never forward a non-Claude model
     (a stale Ollama/Groq id from another backend): `claude --model qwen...`
     fails, so fall back to the login default instead. */
  if (e_ai_model && *e_ai_model && strcmp(e_ai_model, "default") &&
      wpe_ai_model_is_claude(e_ai_model)) {
   argv[a++] = "--model"; argv[a++] = e_ai_model;
  }
  if (e_ai_resume_session && *e_ai_resume_session) {
   argv[a++] = "--resume"; argv[a++] = e_ai_resume_session;
  }
  /* The web tools follow the same switch as the editor's own: pre-approved
     while web access is on, denied while it is off.  `claude -p` cannot
     prompt, so a tool that is neither allowed nor denied is refused anyway --
     that is why Claude used to answer "give me permission to the web tool" --
     but the deny is passed explicitly so the switch reads the same whichever
     dial the backend runs at.  They only read the network and never touch the
     workspace, so they do not disturb the agent's tool protocol (the file and
     shell tools stay governed by the dial below).  Placed before the dial
     block; --allowedTools stops at the next --flag. */
  web_on = wpe_ai_web_state() == WPE_AI_WEB_ON;
  if (web_on) {
   argv[a++] = "--allowedTools"; argv[a++] = "WebSearch"; argv[a++] = "WebFetch";
  }
  /* The permission dial, pre-granted (claude -p cannot prompt).  Placed last:
     --disallowedTools is variadic and swallows following bare arguments. */
  if (e_ai_cli_mode == WPE_AI_CLI_AUTO) {
   argv[a++] = "--dangerously-skip-permissions";
   /* This dial tells the CLI to bypass its own permission checks, so a deny
      list is the most the editor can say here; it cannot promise the CLI will
      honour it.  A user who needs the web demonstrably shut must leave this
      dial, which the manual says beside the switch. */
   if (!web_on) a = ai_cli_deny_web(argv, a);
  } else if (e_ai_cli_mode == WPE_AI_CLI_EDITS) {
   argv[a++] = "--permission-mode"; argv[a++] = "acceptEdits";
   if (!web_on) a = ai_cli_deny_web(argv, a);
  } else {                            /* text-only: xwpe owns every edit */
   argv[a++] = "--disallowedTools";
   for (k = 0; AI_CLI_FILE_TOOLS[k]; k++)
    argv[a++] = (char *)AI_CLI_FILE_TOOLS[k];
   if (!web_on) a = ai_cli_web_names(argv, a);
  }
  argv[a] = NULL;
}

/** ai_claudecli_on_ended - The CLI's end: its answer is read to end of file. */
static void ai_claudecli_on_ended(WpeChild *c, int status, int how, void *data)
{
 (void)c; (void)data;
 wpe_ai_trace("claudecli ended how=%d status=%d", how, status);
}

/**
 * ai_claudecli_spawn - Start the CLI in a session of its own.
 * @st: the stream; @argv: its command line.
 *
 * Its own session, so it cannot paint on the editor's screen; its errors go
 * to /dev/null (its answer, an error included, is the JSON on stdout); it
 * dies with the editor.
 * Return: 0, or -1 when it could not be started.
 */
static int ai_claudecli_spawn(struct wpe_ai_stream *st, char **argv)
{
 WpeChildSpec spec;

 memset(&spec, 0, sizeof spec);
 spec.argv = argv;
 spec.io = WPE_CHILD_IO_PIPES;
 spec.group = WPE_CHILD_OWN_SESSION;
 spec.stderr_to_null = 1;
 spec.die_with_editor = 1;
 spec.side_pty_slave = WPE_CHILD_NO_FD;
 spec.tty_fd = WPE_CHILD_NO_FD;
 spec.what = AI_CLI_WHAT;
 /* The CLI's own WebFetch and WebSearch need the web while the switch is on: its network is then
    the open one, and the endpoint (its provider through the editor's proxy) otherwise. */
 st->holds_web = wpe_ai_web_state() == WPE_AI_WEB_ON;
 if (st->holds_web)
  return wpe_contain_start(&wpe_contain_cli_text_web, &spec, &st->child, ai_claudecli_on_ended, st);
 return wpe_contain_start(&wpe_contain_cli_text, &spec, &st->child, ai_claudecli_on_ended, st);
}

/**
 * ai_claudecli_hand_prompt - Give the CLI the whole prompt, then end of file.
 * @st: the stream, its CLI started; @prompt: the flattened request.
 *
 * The CLI reads its stdin to the end before it answers, so the prompt goes
 * through the editor's writer: what the pipe does not take now is written
 * as the CLI reads, the end of file follows the last byte, and the editor
 * takes keys meanwhile.  A long prompt therefore arrives whole however slowly
 * it is read, and a CLI that stops reading is named on the status row.
 * Return: 0, or -1 when the writer refused the prompt (the request then fails
 * with a line, never with a prompt cut short).
 */
static int ai_claudecli_hand_prompt(struct wpe_ai_stream *st, const char *prompt)
{
 int in = st->child.in_fd, r;

 st->child.in_fd = WPE_CHILD_NO_FD;   /* the loop closes it once written */
 r = wpe_fd_write(in, prompt, strlen(prompt), AI_CLI_WHAT, AI_CLI_ENDS);
 wpe_ai_trace("claudecli prompt bytes=%lu write=%d", (unsigned long)strlen(prompt), r);
 if (r == WPE_FD_WRITE_REFUSED) {
  wpe_fd_close(in);
  return -1;
 }
 wpe_fd_close_when_written(in);
 return 0;
}

static void ai_claudecli_ask(struct wpe_ai_stream *st);

/* Spawn `claude -p --output-format stream-json --verbose`, feeding the prompt on stdin and
 * reading its records (the start-up record, then the result) off the child's stdout.  Uses the user's own
 * Claude Code login -- no API key, no extra dependency. */
static int ai_claudecli_open(struct wpe_ai_stream *st, const wpe_ai_req *req)
{
 char *argv[AI_CLI_ARGV_MAX];
 char *prompt = ai_flatten_prompt(req);

 st->is_subproc = 1;                  /* freed as a CLI stream from here on */
 st->out_fd = WPE_CHILD_NO_FD;
 if (!prompt) return -1;
 ai_claudecli_argv(argv);
 ai_claudecli_ask(st);                /* what this request asks, measured with the words it was just given */
 if (ai_claudecli_spawn(st, argv) != 0) {
  free(prompt);
  return -1;
 }
 st->out_fd = st->child.out_fd;
 if (ai_claudecli_hand_prompt(st, prompt) != 0) {
  free(prompt);
  return -1;                          /* the stream's free ends the CLI */
 }
 free(prompt);
 wpe_http_stream_init(&st->hs);
 st->hs.header_done = 1;              /* no HTTP: treat all child output as body */
 st->hs.status = 200;
 ai_stream_mark_sent(st);
 return 0;
}

/**
 * ai_claudecli_events - Split the event stream of one `claude -p` request.
 * @body: the lines it wrote; @init: receives the start-up record (type system, subtype init), NULL when none came.
 *
 * What the user gets: the one-shot chat, edit and completion are judged by what the engine says it started with,
 * as the hosted agent is, and not by the answer alone.
 * Return: the last result record, for the caller to put, or NULL when no line is one.
 */
static struct json_object *ai_claudecli_events(const char *body, struct json_object **init)
{
 const char *line = body;
 struct json_object *result = NULL;

 *init = NULL;
 while (line && *line) {
  const char *nl = strchr(line, '\n');
  size_t len = nl ? (size_t)(nl - line) : strlen(line);
  char *copy = len > 1 && line[0] == '{' ? malloc(len + 1) : NULL;
  struct json_object *e = NULL, *type = NULL, *sub = NULL;

  if (copy) {
   memcpy(copy, line, len);
   copy[len] = '\0';
   e = json_tokener_parse(copy);
   free(copy);
  }
  if (e && json_object_object_get_ex(e, "type", &type) && json_object_is_type(type, json_type_string)) {
   if (!strcmp(json_object_get_string(type), "result")) {
    json_object_put(result);
    result = e;
    e = NULL;
   } else if (!*init && !strcmp(json_object_get_string(type), "system") &&
              json_object_object_get_ex(e, "subtype", &sub) && json_object_is_type(sub, json_type_string) &&
              !strcmp(json_object_get_string(sub), "init")) {
    *init = e;
    e = NULL;
   }
  }
  json_object_put(e);
  line = nl ? nl + 1 : NULL;
 }
 return result;
}

/**
 * ai_claudecli_ask - Keep what the one-shot request asked of the engine, as the gate reads it.
 * @st: the request's stream.  Called once, when the request is made, with the dial and the web switch it was
 * made under: the gate judges the engine against those, never against what the switch says when the record
 * comes or the reply ends.  The tools are the ones the request's own --disallowedTools names (AI_CLI_FILE_TOOLS
 * for the text-only dial, the web pair while the switch is off).
 */
static void ai_claudecli_ask(struct wpe_ai_stream *st)
{
 static const char *const web_tools[] = { "WebSearch", "WebFetch", NULL };
 int n = 0, k;

 st->init_ask.permission_mode = "default";
 if (e_ai_cli_mode == WPE_AI_CLI_AUTO)
  st->init_ask.permission_mode = "bypassPermissions";
 else if (e_ai_cli_mode == WPE_AI_CLI_EDITS)
  st->init_ask.permission_mode = "acceptEdits";
 if (e_ai_cli_mode != WPE_AI_CLI_AUTO && e_ai_cli_mode != WPE_AI_CLI_EDITS)
  for (k = 0; AI_CLI_FILE_TOOLS[k]; k++)
   st->init_tools[n++] = AI_CLI_FILE_TOOLS[k];
 if (wpe_ai_web_state() != WPE_AI_WEB_ON)
  for (k = 0; web_tools[k]; k++)
   st->init_tools[n++] = web_tools[k];
 st->init_tools[n] = NULL;
 st->init_ask.refused_tools = st->init_tools;
}
_Static_assert(sizeof(((struct wpe_ai_stream *)0)->init_tools) / sizeof(const char *) >= AI_CLI_ASK_TOOLS_MAX,
               "the kept list of tools must hold the five of the text-only dial, the two web tools and the NULL");

/**
 * ai_claudecli_refused - Does the engine's start-up record show something the request did not ask for?
 * @st: the request's stream, which kept what it asked; @init: the record, NULL when none came; @delta: receives
 * the sentence when it does.
 * The engine's own settings (a server, a hook, a plug-in) are told in the trace only: the one-shot has no pane
 * line to put them in.
 * Return: 1 when the answer must not be used.
 */
static int ai_claudecli_refused(const struct wpe_ai_stream *st, struct json_object *init, char **delta)
{
 char why[WPE_HOST_INIT_WHY_MAX];
 int verdict;

 if (!init)
  return 0;
 verdict = wpe_host_init_gate(init, &st->init_ask, why, sizeof why);
 if (verdict == WPE_HOST_INIT_NOTE)
  wpe_ai_trace("claudecli init note: %s", why);
 if (verdict != WPE_HOST_INIT_REFUSED)
  return 0;
 wpe_ai_trace("claudecli init refused: %s", why);
 *delta = ai_strdup(why);
 return 1;
}

/**
 * ai_claudecli_watch_init - Judge the engine's start-up record the moment its line is whole.
 * @st: the request's stream, its CLI started.
 *
 * What the user gets: an engine that started with a tool the editor refused, or in a looser permission mode,
 * is stopped at its first record, before it has done anything the user did not ask for: the stream is ended
 * here and the answer reads as refused (ai_parse_claudecli judges the same record).
 */
static void ai_claudecli_watch_init(struct wpe_ai_stream *st)
{
 const char *body = st->hs.body;
 char *none = NULL;

 while (!st->init_judged && body && st->init_seen < st->hs.body_len) {
  const char *line = body + st->init_seen, *nl = memchr(line, '\n', st->hs.body_len - st->init_seen);
  struct json_object *init = NULL, *result;
  char *copy;
  size_t len;

  if (!nl)
   return;                              /* the line is not whole yet */
  len = (size_t)(nl - line);
  st->init_seen += len + 1;
  copy = len > 1 && line[0] == '{' ? malloc(len + 1) : NULL;
  if (!copy)
   continue;
  memcpy(copy, line, len);
  copy[len] = '\0';
  result = ai_claudecli_events(copy, &init);
  json_object_put(result);
  free(copy);
  if (!init)
   continue;
  st->init_judged = 1;
  if (ai_claudecli_refused(st, init, &none)) {
   wpe_child_end_detached(&st->child, SIGKILL);   /* the prompt was sent: the engine and its group end now */
   st->eof = 1;
   wpe_http_stream_eof(&st->hs);
  }
  free(none);
  json_object_put(init);
 }
}

/* Parse what `claude -p --output-format stream-json` wrote: the reply is in the result's .result. */
static void ai_parse_claudecli(const struct wpe_ai_stream *st, const char *body, char **delta, int *had_error)
{
 struct json_object *o, *r, *ie, *init;
 *delta = NULL;
 if (had_error) *had_error = 0;
 o = ai_claudecli_events(body ? body : "", &init);
 if (ai_claudecli_refused(st, init, delta)) {
  if (had_error) *had_error = 1;
  json_object_put(init);
  json_object_put(o);
  return;
 }
 json_object_put(init);
 if (!o)                                   /* the single object an older request or a stand-in writes */
  o = json_tokener_parse(body ? body : "");
 /* No JSON at all means the CLI failed before producing a result envelope
    (crash, or a bare error line): a failure, never file content.  Its error
    output is not read: in the sandbox a command has no error stream of its
    own, and one shared with the answer could change the answer.  A version
    that does not know an option writes only there, so that reason is named
    when nothing came at all, and as one that shows by happening every time:
    how the CLI ended is not known here, and it can have been killed.  Half an
    answer, or a sentence of its own, has another reason. */
 if (!o && body && body[strspn(body, " \t\r\n")]) {
  *delta = ai_strdup("[claude-cli gave no answer]");
  if (had_error) *had_error = 1;
  return;
 }
 if (!o) {
  *delta = ai_strdup("[claude-cli produced no output; if it does so every time, its version may not know an "
                     "option the editor gives it]");
  if (had_error) *had_error = 1;
  return;
 }
 if (json_object_object_get_ex(o, "result", &r))
  *delta = ai_strdup(json_object_get_string(r));
 else if (json_object_object_get_ex(o, "error", &r)) {
  *delta = ai_strdup(json_object_get_string(r));
  if (had_error) *had_error = 1;
 } else {
  *delta = ai_strdup("[claude-cli: no result field]");
  if (had_error) *had_error = 1;
 }
 /* claude -p signals failure with is_error:true and puts the human-readable
    reason (e.g. "Not logged in - Please run /login") in .result.  That text is
    a diagnostic, not a reply -- flag it so callers that ACT on the reply (Edit,
    Plan, Agent) refuse it instead of writing it into the file. */
 if (json_object_object_get_ex(o, "is_error", &ie) && json_object_get_boolean(ie))
  if (had_error) *had_error = 1;
 if (json_object_object_get_ex(o, "session_id", &r)) {   /* for --resume */
  wpe_ai_resume_id_take(&e_ai_last_session_id, json_object_get_string(r));
 }
 json_object_put(o);
}

/* Mock: stage a canned HTTP response (NDJSON) in a temp file and read it back,
 * so the whole streaming path (framer + parser + fd-loop) is exercised with no
 * network and full determinism.  The reply text comes from $XWPE_AI_MOCK_REPLY
 * (default a short greeting), JSON-escaped via json-c so code payloads are safe. */
/* Successive mock replies: XWPE_AI_MOCK_REPLY may hold several turns separated
 * by the literal "@@TURN@@"; the Nth stream returns the Nth turn (last one
 * repeats).  Lets a test script a multi-step agent conversation deterministically. */
static int g_mock_turn = 0;

static char *ai_mock_segment(void)
{
 const char *full = getenv("XWPE_AI_MOCK_REPLY");
 const char *seg, *nx;
 const char *sep = "@@TURN@@";
 size_t seplen = 8, l;
 int idx = 0;
 if (!full) full = "Hello from the xwpe mock backend.";
 seg = full;
 for (;;) {
  nx = strstr(seg, sep);
  if (idx == g_mock_turn || !nx) {
   l = nx && idx == g_mock_turn ? (size_t)(nx - seg) : strlen(seg);
   break;
  }
  seg = nx + seplen;
  idx++;
 }
 g_mock_turn++;
 { char *r = malloc(l + 1); if (r) { memcpy(r, seg, l); r[l] = '\0'; } return r; }
}

/**
 * ai_mock_delay_ms - How late the test backend's reply comes.
 *
 * XWPE_AI_MOCK_DELAY_MS > 0 makes the reply arrive after a delay instead of
 * at once, so headless tests can see what a slow model shows the user: the
 * editor staying live, the waiting line, Esc.
 * Return: the delay in ms, 0 for an immediate reply.
 */
static int ai_mock_delay_ms(void)
{
 const char *dly = getenv("XWPE_AI_MOCK_DELAY_MS");
 int ms = dly ? atoi(dly) : 0;
 if (ms < 0) return 0;
 return ms;
}

/**
 * wpe_ai_mock_hold - Let a test hold the editor at a named point.
 * @point: where the editor is ("review", "approve", "write"), a string
 * literal: it is kept to hold each point once.
 *
 * With the test backend, and $XWPE_AI_MOCK_HOLD set to "<point>=<fifo>",
 * the editor stops once at that point until the test writes a byte into the
 * named fifo.  The trace says "mock hold <point>" first, so the test knows
 * the editor is stopped and types its keys then: they are queued, not read,
 * when the question that follows is drawn.  It is the hold that a question's
 * type-ahead rows stand on; no row waits for a time, and the real backends
 * never stop here.
 */
void wpe_ai_mock_hold(const char *point)
{
 static const char *done[3];                 /* the callers' literals */
 const char *spec = getenv("XWPE_AI_MOCK_HOLD");
 size_t plen = point ? strlen(point) : 0;
 int slot;

 if (e_ai_backend != WPE_AI_MOCK || !spec || !plen)
  return;
 if (strncmp(spec, point, plen) != 0 || spec[plen] != '=')
  return;
 for (slot = 0; slot < 3 && done[slot]; slot++) {
  if (!strcmp(done[slot], point))
   return;                                   /* held once already */
 }
 if (slot < 3)
  done[slot] = point;
 wpe_ai_trace("mock hold %s", point);
 (void) wpe_test_hold_on_fifo(spec + plen + 1, wpe_end_wake_fd(), wpe_end_requested);
}

/**
 * ai_mock_put - Write the test backend's text into a descriptor of its own making.
 * @fd: a file or a pipe; @text: what the editor will read from it.
 *
 * The one place the test backend writes, so the files and the pipes it makes
 * to look like a server stay a single site for the editor's one-owner check.
 * Return: 0 when written, -1 when not.
 */
static int ai_mock_put(int fd, const char *text)
{
 if (write(fd, text, strlen(text)) < 0)
  return -1;
 return 0;
}

/** The name of the test backend's reply file; unlinked as soon as it is open. */
#define AI_MOCK_REPLY_LEAF "xwpe_ai_mockXXXXXX"

/**
 * ai_mock_reply_file - The test backend's whole HTTP response in a file.
 * @resp: the response.
 *
 * A file the editor reads like a socket that has everything at once.
 * Return: the descriptor, positioned at the start, or -1.
 */
static int ai_mock_reply_file(const char *resp)
{
 char base[WPE_PATH_SIZE], tmpl[WPE_PATH_SIZE];
 int fd;
 if (wpe_tmp_base(base, sizeof base) < 0) return -1;
 if (wpe_path_join(tmpl, sizeof tmpl, base, AI_MOCK_REPLY_LEAF) != 0) return -1;
 fd = mkstemp(tmpl);
 if (fd < 0) return -1;
 unlink(tmpl);
 if (ai_mock_put(fd, resp) < 0) { close(fd); return -1; }
 lseek(fd, 0, SEEK_SET);
 return fd;
}

/**
 * ai_mock_deliver - The late reply's time has come: hand it to the stream.
 * @data: the stream.
 *
 * The reply's file takes the descriptor number the editor already watches,
 * the way a reconnect puts a new socket on the old number, so the watch
 * that saw nothing until now sees the whole reply at once.  If the file
 * cannot be made, the pipe's write end is closed instead and the reply
 * reads as a server that hung up.
 */
static void ai_mock_deliver(void *data)
{
 struct wpe_ai_stream *st = data;
 int fd = ai_mock_reply_file(st->mock_reply);
 st->mock_timer = WPE_TIMER_NONE;
 free(st->mock_reply);
 st->mock_reply = NULL;
 if (fd >= 0 && dup2(fd, st->conn.fd) < 0)
  wpe_ai_trace("mock reply could not be handed over");
 if (fd >= 0)
  close(fd);
 close(st->mock_hold);
 st->mock_hold = -1;
}

/**
 * ai_mock_open_late - Set up a test reply that comes after the delay.
 * @st: the stream; @resp: the response, taken over.
 *
 * The editor watches the read end of a pipe that nobody writes to until a
 * one-shot timer on its own loop hands the reply over.  No process and no
 * sleep is involved: the editor waits for it exactly as it waits for a
 * silent server.
 * Return: 0, or -1 when the pipe could not be made.
 */
static int ai_mock_open_late(struct wpe_ai_stream *st, char *resp)
{
 int p[2];
 if (pipe(p) < 0) { free(resp); return -1; }
 fcntl(p[0], F_SETFL, fcntl(p[0], F_GETFL, 0) | O_NONBLOCK);
 st->conn.fd = p[0];
 st->mock_hold = p[1];
 st->mock_reply = resp;
 st->mock_timer = wpe_timer_add(ai_mock_delay_ms(), 0, ai_mock_deliver, st);
 if (st->mock_timer <= WPE_TIMER_NONE)
  ai_mock_deliver(st);                       /* no room for a timer: reply now */
 return 0;
}

/**
 * ai_mock_open_silent - Set up a test reply that begins and then goes silent.
 * @st: the stream; @resp: the response, taken over; its last line, the counts,
 * is left out so the reply never completes.
 *
 * The first line of the reply is written into a pipe whose write end stays
 * open, so the editor reads a first byte and then waits, like a server that
 * died mid-answer or a model stuck between tokens.  The write end is closed
 * with the stream.
 * Return: 0, or -1 when the pipe could not be made.
 */
static int ai_mock_open_silent(struct wpe_ai_stream *st, char *resp)
{
 int p[2];
 char *usage_line = strrchr(resp, '\n');
 if (usage_line && usage_line > resp)
  *usage_line = '\0';
 usage_line = strrchr(resp, '\n');
 if (usage_line)
  usage_line[1] = '\0';
 if (pipe(p) < 0) { free(resp); return -1; }
 fcntl(p[0], F_SETFL, fcntl(p[0], F_GETFL, 0) | O_NONBLOCK);
 if (ai_mock_put(p[1], resp) < 0)
  wpe_ai_trace("mock reply could not be written");
 free(resp);
 st->conn.fd = p[0];
 st->mock_hold = p[1];
 return 0;
}

/**
 * ai_mock_forget - Drop a late test reply that never came.
 * @st: the stream being freed.
 */
static void ai_mock_forget(struct wpe_ai_stream *st)
{
 wpe_timer_del(st->mock_timer);
 st->mock_timer = WPE_TIMER_NONE;
 free(st->mock_reply);
 st->mock_reply = NULL;
 if (st->mock_hold >= 0)
  close(st->mock_hold);
 st->mock_hold = -1;
}

/**
 * ai_mock_turn_listed - Does the named variable list the stream being opened?
 * @name: XWPE_AI_MOCK_CUT or XWPE_AI_MOCK_STALL, a comma-separated list of
 * turn numbers counted from 1.
 *
 * Called after ai_mock_segment has counted this stream, so a test scripts "the
 * first reply stops at the output limit" without touching the reply text.
 * Return: 1 when this stream's number is in the list.
 */
static int ai_mock_turn_listed(const char *name)
{
 const char *p = getenv(name);
 while (p && *p) {
  char *end;
  long n = strtol(p, &end, 10);
  if (end == p)
   return 0;
  if (n == g_mock_turn)
   return 1;
  if (*end != ',')
   return 0;
  p = end + 1;
 }
 return 0;
}

/**
 * ai_mock_usage_text - The counts line the deterministic backend ends a reply with.
 * @req: the request; @reply_bytes: the scripted reply's size; @out: destination.
 *
 * Counts are derived from sizes (WPE_AI_BYTES_PER_TOKEN) so a test can predict
 * them, or fixed with XWPE_AI_MOCK_USAGE="<in>,<out>" to put the window gauge
 * where the test needs it.  A reply listed in XWPE_AI_MOCK_CUT ends with the
 * stop reason "length", as a model stopped by the output limit does.
 */
static void ai_mock_usage_text(const wpe_ai_req *req, size_t reply_bytes,
                               char *out, size_t n)
{
 const char *reason = ai_mock_turn_listed("XWPE_AI_MOCK_CUT") ? AI_REASON_CUT : "stop";
 long in = (long)((ai_req_bytes(req) + WPE_AI_BYTES_PER_TOKEN - 1) / WPE_AI_BYTES_PER_TOKEN);
 long gen = (long)((reply_bytes + WPE_AI_BYTES_PER_TOKEN - 1) / WPE_AI_BYTES_PER_TOKEN);
 const char *fixed = getenv("XWPE_AI_MOCK_USAGE");
 if (fixed && sscanf(fixed, "%ld,%ld", &in, &gen) != 2) {
  in = 0;
  gen = 0;
 }
 if (wpe_fmt_whole(out, n, "{\"done\":true,\"done_reason\":\"%s\",\"prompt_eval_count\":%ld,"
                   "\"eval_count\":%ld}", reason, in, gen) != WPE_FMT_OK)
  out[0] = '\0';                    /* never: the line is far shorter than its room */
}

static int ai_mock_open(struct wpe_ai_stream *st, const wpe_ai_req *req)
{
 char *reply = ai_mock_segment();
 struct json_object *o, *m;
 const char *body1;
 char *resp, usage[160];
 size_t need;
 int fd;

 if (!reply) return -1;
 ai_mock_usage_text(req, strlen(reply), usage, sizeof usage);
 o = json_object_new_object();
 m = json_object_new_object();
 json_object_object_add(m, "role", json_object_new_string("assistant"));
 json_object_object_add(m, "content", json_object_new_string(reply));
 free(reply);                                 /* json_object copied it */
 json_object_object_add(o, "message", m);
 json_object_object_add(o, "done", json_object_new_boolean(0));
 body1 = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);

 need = strlen(body1) + strlen(usage) + 128;
 resp = malloc(need);
 if (!resp) { json_object_put(o); return -1; }
 snprintf(resp, need,
          "HTTP/1.1 200 OK\r\nContent-Type: application/x-ndjson\r\n\r\n"
          "%s\n%s\n", body1, usage);
 json_object_put(o);

 memset(&st->conn, 0, sizeof st->conn);
 st->conn.is_tls = 0;
 strncpy(st->conn.host, "mock", sizeof st->conn.host - 1);
 wpe_http_stream_init(&st->hs);
 if (ai_mock_turn_listed("XWPE_AI_MOCK_STALL"))
  return ai_mock_open_silent(st, resp);
 if (ai_mock_delay_ms() > 0)
  return ai_mock_open_late(st, resp);
 fd = ai_mock_reply_file(resp);
 free(resp);
 if (fd < 0) return -1;
 st->conn.fd = fd;
 return 0;
}

/**
 * ai_trace_one_line - @text with its backslashes and line breaks escaped.
 *
 * Return: a malloc'd copy that fits on one trace line ("\\" and "\n"), so a
 * reader of the trace never takes a line of the text for an event.
 */
static char *ai_trace_one_line(const char *text)
{
 size_t n = strlen(text), cap = wpe_optval_encoded_size(n);
 char *out = malloc(cap);
 if (!out)
  return NULL;
 wpe_optval_encode(out, cap, text, n);
 return out;
}

/* How a tool's result opens in the conversation the model is sent. */
#define AI_MOCK_TOOL_RESULT_HEAD "TOOL RESULT:"

/**
 * ai_mock_count_tool_results - How many tool results the request carries.
 * @req: the request.
 *
 * A test reads this to see that a tool's result reached the model once, not
 * twice and not before the tool had finished.
 * Return: the number of user messages that open with a tool result.
 */
static int ai_mock_count_tool_results(const wpe_ai_req *req)
{
 int i, n = 0;
 for (i = 0; i < req->nmsgs; i++)
  if (req->msgs[i].role && !strcmp(req->msgs[i].role, "user") && req->msgs[i].content &&
      wpe_ai_tool_result_opens(req->msgs[i].content))
   n++;
 return n;
}

/* FNV-1a, to tell whether the messages a task composed at launch reached the
   model unchanged from one turn to the next. */
#define AI_MOCK_FNV_BASIS 2166136261u
#define AI_MOCK_FNV_PRIME 16777619u

/**
 * ai_mock_is_in_run_message - Is this message one the run added, not the launch?
 * @m: the message.
 * Return: 1 for the model's own reply, a tool's result or the folded ledger.
 */
static int ai_mock_is_in_run_message(const wpe_ai_msg *m)
{
 if (m->role && !strcmp(m->role, "assistant"))
  return 1;
 if (!m->content)
  return 0;
 if (wpe_ai_tool_result_opens(m->content))
  return 1;
 return !strncmp(m->content, WPE_AI_LEDGER_HEAD, sizeof WPE_AI_LEDGER_HEAD - 1);
}

/* How much of a question or of the ledger the test backend's trace holds. */
#define AI_MOCK_QUESTION_HEAD 60

/**
 * ai_mock_trace_question - Record the start of the newest question in the request.
 * @req: the request.
 *
 * `mock question=<head>`: the newest user message that is not a tool's
 * result or the ledger, so a test sees that a long investigation still
 * carries what it is answering.
 */
static void ai_mock_trace_question(const wpe_ai_req *req)
{
 char head[AI_MOCK_QUESTION_HEAD + 8], *line;
 int i;
 for (i = req->nmsgs - 1; i >= 0; i--) {
  if (!req->msgs[i].role || strcmp(req->msgs[i].role, "user") ||
      !req->msgs[i].content || ai_mock_is_in_run_message(&req->msgs[i]))
   continue;
  (void)WPE_FMT_SHOWN(head, "%.*s", AI_MOCK_QUESTION_HEAD, req->msgs[i].content);
  line = ai_trace_one_line(head);
  if (line)
   wpe_ai_trace("mock question=%s", line);
  free(line);
  return;
 }
 wpe_ai_trace("mock question=none");
}

/**
 * ai_mock_trace_ledger - Record the folded-history ledger the request carries.
 * @req: the request.  `mock ledger=<text>` on one line, nothing without a ledger.
 */
static void ai_mock_trace_ledger(const wpe_ai_req *req)
{
 char *line;
 int i;
 for (i = 0; i < req->nmsgs; i++) {
  if (!req->msgs[i].content ||
      strncmp(req->msgs[i].content, WPE_AI_LEDGER_HEAD, sizeof WPE_AI_LEDGER_HEAD - 1))
   continue;
  line = ai_trace_one_line(req->msgs[i].content);
  if (line)
   wpe_ai_trace("mock ledger=%s", line);
  free(line);
  return;
 }
}

/**
 * ai_mock_first_run_role - The role of the first message after the launch messages and the ledger.
 * @req: the request; @anchors: how many launch messages it opens with.
 *
 * A folded conversation must go on with a reply of the model, never with a
 * result whose call was folded away.
 * Return: the role, "none" when the request holds nothing after them.
 */
static const char *ai_mock_first_run_role(const wpe_ai_req *req, int anchors)
{
 int at = anchors;
 if (at < req->nmsgs && req->msgs[at].content &&
     !strncmp(req->msgs[at].content, WPE_AI_LEDGER_HEAD, sizeof WPE_AI_LEDGER_HEAD - 1))
  at++;
 if (at >= req->nmsgs || !req->msgs[at].role)
  return "none";
 return req->msgs[at].role;
}

/**
 * ai_mock_trace_body - Record how big the request is and what it opens with.
 * @req: the request.
 *
 * `mock body bytes= msgs= anchors= anchor_hash=`: a test reads that every
 * request stayed under the window budget, and that the messages composed at
 * launch (everything before the first reply, result or ledger) were the same
 * bytes in every turn.
 */
static void ai_mock_trace_body(const wpe_ai_req *req)
{
 unsigned h = AI_MOCK_FNV_BASIS;
 const char *p;
 int i, anchors = 0;
 for (i = 0; i < req->nmsgs && !ai_mock_is_in_run_message(&req->msgs[i]); i++, anchors++)
  for (p = req->msgs[i].content ? req->msgs[i].content : ""; *p; p++)
   h = (h ^ (unsigned char)*p) * AI_MOCK_FNV_PRIME;
 wpe_ai_trace("mock body bytes=%zu msgs=%d anchors=%d anchor_hash=%08x first_run_role=%s",
              ai_req_bytes(req), req->nmsgs, anchors, h, ai_mock_first_run_role(req, anchors));
 ai_mock_trace_question(req);
 ai_mock_trace_ledger(req);
}

/**
 * ai_mock_trace_request - Record what the deterministic backend was asked.
 * @req: the request.
 *
 * The last user message lands in the trace, whole and on one line, so a
 * test can see that a long question or task reached the backend in full and
 * not only the part the pane had room to show.  The number of tool results
 * the conversation carries follows on its own line.
 */
static void ai_mock_trace_request(const wpe_ai_req *req)
{
 int i;
 char *line;
 if (!req || !req->msgs)
  return;
 wpe_ai_trace("mock history tool-results=%d", ai_mock_count_tool_results(req));
 ai_mock_trace_body(req);
 wpe_ai_trace("mock options num_ctx=%d num_predict=%d temperature=%s keep_alive=%s",
              ai_window_of(req->model), ai_req_num_predict(req),
              ai_req_temperature(req), ai_keep_alive_text());
 for (i = req->nmsgs - 1; i >= 0; i--)
  if (req->msgs[i].role && !strcmp(req->msgs[i].role, "user") && req->msgs[i].content)
  {
   line = ai_trace_one_line(req->msgs[i].content);
   if (line)
    wpe_ai_trace("mock request bytes=%zu last=%s", strlen(req->msgs[i].content), line);
   free(line);
   return;
  }
}

/* The streams started so far: each takes the next number, so a later stream
 * is never taken for an earlier one even when it lands on the same address. */
static long g_stream_serial;

/**
 * ai_stream_note_request - Keep what the waiting words need to know of a request.
 * @st: the new stream; @req: its request.
 *
 * The model it named (which may differ from the configured one after a fall
 * back to a larger window), the size of what was sent (the prompt estimate
 * the user reads while the model reads it) and the stream's number.
 */
static void ai_stream_note_request(struct wpe_ai_stream *st, const wpe_ai_req *req)
{
 const char *model = (req->model && *req->model) ? req->model
                     : (e_ai_model ? e_ai_model : "");
 st->id = ++g_stream_serial;
 st->model = ai_strdup(model);
 st->req_bytes = ai_req_bytes(req);
 st->endpoint = ai_strdup(e_ai_endpoint ? e_ai_endpoint : "");
 if (st->backend == WPE_AI_OLLAMA)
  st->ps_path = ai_ps_path();
}

int wpe_ai_live_can_probe(const wpe_ai_stream *st)
{
 return st && st->backend == WPE_AI_OLLAMA && st->ps_path && st->endpoint;
}

/**
 * wpe_ai_live_probe_start - Ask the server this stream talks to what it is doing.
 * @st: the stalled stream; @done, @ud: told the verdict; @now: the verdict of
 * an ask that failed at once, or UNKNOWN for a backend that cannot be asked.
 *
 * The server, its path and the model are the stream's own, not the editor's
 * current settings.
 * Return: the probe, or NULL.
 */
wpe_ai_live_probe *wpe_ai_live_probe_start(const wpe_ai_stream *st, wpe_ai_live_probe_fn done,
                                           void *ud, wpe_ai_live_verdict *now)
{
 if (!wpe_ai_live_can_probe(st)) {
  now->verdict = WPE_AI_LIVE_UNKNOWN;
  now->pct = WPE_AI_LIVE_PCT_UNKNOWN;
  return NULL;
 }
 return ai_live_probe_ollama(st->endpoint, st->ps_path, st->model, done, ud, now);
}

wpe_ai_stream *wpe_ai_stream_start(const wpe_ai_req *req, char *errbuf, size_t errsz)
{
 struct wpe_ai_stream *st = calloc(1, sizeof *st);
 if (!st) { if (errbuf) snprintf(errbuf, errsz, "out of memory"); return NULL; }
 st->backend = e_ai_backend;
 st->conn.fd = -1;                  /* nothing is open yet: 0 is the keyboard's, and a request refused here closes what it has */
 st->out_fd = -1;
 st->mock_hold = -1;
 st->mock_timer = WPE_TIMER_NONE;
 ai_stream_note_request(st, req);

 if (st->backend == WPE_AI_MOCK) {
  if (ai_mock_open(st, req) != 0) {
   if (errbuf) snprintf(errbuf, errsz, "mock backend setup failed");
   free(st->model);
   free(st->endpoint);
   free(st->ps_path);
   free(st);
   return NULL;
  }
  ai_stream_arm_deadline(st);
  wpe_ai_trace("stream start backend=mock");
  ai_mock_trace_request(req);
  return st;
 }

 if (st->backend == WPE_AI_CLAUDECLI) {
  if (ai_claudecli_open(st, req) != 0) {
   if (errbuf && !wpe_contain_start_refusal(errbuf, errsz))
    snprintf(errbuf, errsz, "could not start the claude CLI");
   wpe_ai_stream_free(st);
   return NULL;
  }
  wpe_ai_trace("stream start backend=claudecli");
  return st;
 }

 if (ai_stream_open_http(st, req, errbuf, errsz) != 0) {
  ai_stream_drop_request(st);
  wpe_http_close(&st->conn);
  free(st->model);
  free(st->endpoint);
  free(st->ps_path);
  free(st);
  return NULL;
 }
 wpe_ai_trace("stream start backend=%s model=%s",
              wpe_ai_backend_name(st->backend), e_ai_model ? e_ai_model : "");
 return st;
}

int wpe_ai_stream_fd(wpe_ai_stream *st)
{ return st ? (st->is_subproc ? st->out_fd : st->conn.fd) : -1; }

int wpe_ai_stream_events(wpe_ai_stream *st)
{
 if (st && !st->is_subproc && (st->opening || st->sending))
  return wpe_http_open_events(&st->conn);
 return POLLIN;
}

/**
 * ai_stream_connect_overdue - Has the connect taken longer than a reachable
 * server ever needs?
 * @st: an HTTP stream; @now: wpe_http_now_ms().
 *
 * A remote host that drops the connect is named after
 * WPE_AI_REACH_DEADLINE_MS, as the reachability check before a request
 * always named it, instead of after the whole answer deadline.
 */
static int ai_stream_connect_overdue(const struct wpe_ai_stream *st, long now)
{
 if (!st->opening || st->conn.phase != WPE_HTTP_PHASE_CONNECT)
  return 0;
 return now >= st->reach_by;
}

/**
 * ai_stream_stalled - Has a reply that began gone too long without a byte?
 * @st: an HTTP stream whose first byte has come; @now: wpe_http_now_ms().
 *
 * Only AIStallLimit decides, and 0 (the default) never ends a reply: a
 * model that thinks for minutes between tokens is left alone.  A user who
 * set the key gets a request that cannot hang for ever on a server that died
 * mid-answer.
 * Return: 1 when the silence has lasted AIStallLimit seconds.
 */
static int ai_stream_stalled(const struct wpe_ai_stream *st, long now)
{
 if (e_ai_stall_limit <= 0 || st->done)
  return 0;
 return now - st->last_byte_ms >= (long)e_ai_stall_limit * AI_MS_PER_S;
}

/**
 * wpe_ai_stream_stalled - Did this stream end because AIStallLimit ran out?
 * @st: a stream, NULL allowed.
 *
 * The run's trace then says `reason=stall` instead of a transport failure,
 * so a user reading it sees the silence they bounded, not a broken network.
 * Return: 1 when the limit ended the stream.
 */
int wpe_ai_stream_stalled(const wpe_ai_stream *st)
{
 return st ? st->stalled : 0;
}

/**
 * wpe_ai_stream_phase - Where the request stands, for the words of a wait.
 * @st: a stream, NULL allowed.
 *
 * Connecting, sending, awaiting the first byte, streaming, or a command-line
 * child at work.  "The first byte came" is the test AIAnswerTimeout uses, so
 * the notice and the deadline agree about the phase.
 * Return: WPE_AI_LIVE_PHASE_*.
 */
int wpe_ai_stream_phase(const wpe_ai_stream *st)
{
 if (!st || st->done || st->eof)
  return WPE_AI_LIVE_PHASE_NONE;
 if (st->is_subproc)
  return WPE_AI_LIVE_PHASE_PROCESS;
 if (st->opening)
  return WPE_AI_LIVE_PHASE_CONNECTING;
 if (st->sending)
  return WPE_AI_LIVE_PHASE_SENDING;
 if (ai_stream_first_byte_came(st))
  return WPE_AI_LIVE_PHASE_STREAMING;
 return WPE_AI_LIVE_PHASE_AWAITING;
}

/**
 * wpe_ai_stream_silence_ms - How long the server has said nothing.
 * @st: a stream, NULL allowed; @now: wpe_http_now_ms().
 *
 * Counted from the moment the request finished going out until the first
 * byte, then from the last byte; 0 while connecting or sending.
 * Return: milliseconds.
 */
long wpe_ai_stream_silence_ms(const wpe_ai_stream *st, long now)
{
 int phase = wpe_ai_stream_phase(st);
 if (phase == WPE_AI_LIVE_PHASE_STREAMING)
  return now - st->last_byte_ms;
 if (phase == WPE_AI_LIVE_PHASE_AWAITING || phase == WPE_AI_LIVE_PHASE_PROCESS)
  return now - st->sent_ms;
 return 0;
}

const char *wpe_ai_stream_model(const wpe_ai_stream *st)
{
 return st && st->model ? st->model : "";
}

long wpe_ai_stream_request_bytes(const wpe_ai_stream *st)
{
 return st ? (long)st->req_bytes : 0;
}

long wpe_ai_stream_id(const wpe_ai_stream *st)
{
 return st ? st->id : 0;
}

int wpe_ai_stream_is_test(const wpe_ai_stream *st)
{
 return st && st->backend == WPE_AI_MOCK;
}

/**
 * wpe_ai_stream_child_alive - Is the command-line child of this stream still running?
 * @st: a stream, NULL allowed.
 *
 * The notice of a child that has said nothing says "process alive" only while
 * that is true; its end is the existing "claudecli ended" path.
 * Return: 1 while it runs.
 */
int wpe_ai_stream_child_alive(const wpe_ai_stream *st)
{
 int status = 0;
 return st && st->is_subproc && wpe_child_ended(&st->child, &status) == WPE_CHILD_RUNS;
}

/**
 * wpe_ai_stream_peer - host:port of the server a stream talks to.
 * @st: a stream; @buf, @n: where the name goes ("" for a stream with no server).
 */
void wpe_ai_stream_peer(const wpe_ai_stream *st, char *buf, size_t n)
{
 if (st && st->conn.port > 0)
  wpe_http_hostport(buf, n, st->conn.host, st->conn.port);
 else
  wpe_fmt_shown(buf, n, "%s", "");
}

/**
 * ai_stream_overdue - Must the request end now for lack of progress?
 * @st: an HTTP stream.
 *
 * The connect is bounded by the reachability deadline, a send by the time
 * the socket may go without taking a byte, and the wait before the first
 * byte of the answer by AIAnswerTimeout.  Once the answer streams, a slow
 * model may take its time between tokens and Esc is the user's say, unless
 * the user set AIStallLimit: then a reply that goes that long without a
 * byte ends too.  Command-line backends are never measured: their child's
 * silence is explained by its own exit, not by a clock.
 * Return: 1 when the request must end now.
 */
static int ai_stream_overdue(const struct wpe_ai_stream *st)
{
 long now;
 if (st->is_subproc || st->eof)
  return 0;
 now = wpe_http_now_ms();
 if (ai_stream_first_byte_came(st))
  return ai_stream_stalled(st, now);
 if (ai_stream_connect_overdue(st, now))
  return 1;
 if (st->sending && wpe_http_send_stalled(&st->conn, now))
  return 1;
 return now >= st->deadline;
}

int wpe_ai_stream_overdue(wpe_ai_stream *st)
{
 return st ? ai_stream_overdue(st) : 0;
}

const char *wpe_ai_stream_transport_error(wpe_ai_stream *st)
{
 return st ? st->transport_err : NULL;
}

/**
 * ai_stream_fail - Keep why the stream cannot go on, for the line the user reads.
 * @st: the stream; @why: the reason (host:port and what went wrong).
 *
 * Return: -1, the pump's transport-error value.
 */
static int ai_stream_fail(struct wpe_ai_stream *st, const char *why)
{
 free(st->transport_err);
 st->transport_err = ai_strdup(why);
 wpe_ai_trace("stream failed: %s", why);
 return -1;
}

/**
 * wpe_ai_stream_abandon - Give up a stream the editor cannot watch.
 * @st: the stream; @why: the line the user reads.
 *
 * Its reply would never be read and the waiting line would stand until Esc;
 * instead the next pump fails with @why, so the task ends through the same
 * path, and with the same kind of line, as a connection that broke.
 */
void wpe_ai_stream_abandon(wpe_ai_stream *st, const char *why)
{
 if (!st)
  return;
 st->abandoned = 1;
 ai_stream_fail(st, why);
}

/**
 * wpe_ai_stream_abandon_stalled - Give up a stream the stall policy ends.
 * @st: the stream; @why: the line the user reads.
 *
 * Ends like wpe_ai_stream_abandon, and the run reads as stalled (end reason
 * `stall`), so an unattended runner tells a policy that gave up on a silent
 * server from a broken connection.
 */
void wpe_ai_stream_abandon_stalled(wpe_ai_stream *st, const char *why)
{
 if (!st)
  return;
 st->stalled = 1;
 wpe_ai_stream_abandon(st, why);
}

/**
 * ai_stream_drop_request - Free the request a stream kept for after its open.
 * @st: the stream.
 */
static void ai_stream_drop_request(struct wpe_ai_stream *st)
{
 int i;
 for (i = 0; i < st->req_nh; i++) free(st->req_hdrs[i]);
 st->req_nh = 0;
 free(st->req_body); st->req_body = NULL;
 free(st->req_path); st->req_path = NULL;
}

/**
 * ai_stream_send_request - The connection stands: start sending its request.
 * @st: the stream.
 *
 * The request goes out from the stream's own wake-ups (ai_stream_advance_send),
 * so a server that reads it slowly, or stops reading, never holds the editor.
 * Return: 0, or -1 when the request could not be built or written.
 */
static int ai_stream_send_request(struct wpe_ai_stream *st)
{
 int rc = wpe_http_send_begin(&st->conn, "POST", st->req_path,
                              (const char *const *)st->req_hdrs, st->req_body);
 ai_stream_drop_request(st);
 st->opening = 0;
 if (rc < 0)
  return -1;
 st->sending = 1;
 if (wpe_http_send_step(&st->conn) == WPE_HTTP_SEND_FAILED)
  return -1;
 st->sending = (st->conn.out != NULL);
 if (!st->sending)
  ai_stream_mark_sent(st);
 return 0;
}

/**
 * ai_stream_advance_send - Write more of the request on a wake-up.
 * @st: a stream still sending.
 *
 * Return: 0 (still sending, or sent), -1 when the socket refused it.
 */
static int ai_stream_advance_send(struct wpe_ai_stream *st)
{
 int rc = wpe_http_send_step(&st->conn);
 if (rc == WPE_HTTP_SEND_FAILED)
  return ai_stream_fail(st, "request failed");
 if (rc == WPE_HTTP_SEND_DONE) {
  st->sending = 0;
  ai_stream_mark_sent(st);
 }
 return 0;
}

/**
 * ai_stream_arm_deadline - Start the clock for the server's first byte.
 * @st: a stream read from a socket or the test backend's pipe.
 *
 * The test backend's delayed reply counts against the same deadline as a
 * real server, so the deadline is exercised the way users meet it.
 */
static void ai_stream_arm_deadline(struct wpe_ai_stream *st)
{
 st->deadline = wpe_http_now_ms() + (long)e_ai_answer_timeout * AI_MS_PER_S;
 st->sent_ms = wpe_http_now_ms();
}

/**
 * ai_stream_mark_sent - The request is out: the silence is counted from now.
 * @st: the stream.
 *
 * The notice for a server that says nothing measures from the moment the
 * request finished going out, not from the connect: a slow connect is not a
 * model that is slow to answer.
 */
static void ai_stream_mark_sent(struct wpe_ai_stream *st)
{
 st->sent_ms = wpe_http_now_ms();
}

/**
 * ai_stream_first_byte_came - Has the server begun to answer?
 * @st: the stream.
 *
 * The one test of "the first byte came", shared by the deadline
 * (ai_stream_overdue) and the phase the user is told
 * (wpe_ai_stream_phase), so the two never disagree about where the request is.
 */
static int ai_stream_first_byte_came(const struct wpe_ai_stream *st)
{
 return st->hs.raw_len > 0;
}

/**
 * ai_stream_open_http - Start the connection of an HTTP backend's request.
 * @st: the new stream; @req: the request; @errbuf, @errsz: the reason.
 *
 * Only the connect is started here; the handshake and the request follow
 * from the editor's loop (wpe_ai_stream_pump), so a server that accepts and
 * then stalls never holds the editor.  A connect that fails at once (nothing
 * listens on a local port) is reported here, as before.
 *
 * Return: 0, or -1 with the reason in errbuf.
 */
static int ai_stream_open_http(struct wpe_ai_stream *st, const wpe_ai_req *req,
                               char *errbuf, size_t errsz)
{
 int rc;
 if (ai_key_refusal(st->backend, e_ai_endpoint, errbuf, errsz))
  return -1;
 st->req_path = ai_chat_path(st->backend);
 if (!st->req_path) {
  if (errbuf) (void)wpe_fmt_shown(errbuf, errsz, "out of memory");
  return -1;
 }
 st->req_nh = ai_headers(st->backend, e_ai_endpoint, st->req_hdrs, AI_STREAM_MAX_HEADERS);
 st->req_body = ai_build_body(st->backend, req);
 ai_stream_arm_deadline(st);
 st->reach_by = wpe_http_now_ms() + WPE_AI_REACH_DEADLINE_MS;
 wpe_http_stream_init(&st->hs);
 st->opening = 1;
 rc = wpe_http_open_begin(e_ai_endpoint, &st->conn, errbuf, errsz);
 if (rc == WPE_HTTP_OPEN_FAILED)
  return -1;
 if (rc == WPE_HTTP_OPEN_READY && ai_stream_send_request(st) != 0) {
  if (errbuf) snprintf(errbuf, errsz, "request failed");
  return -1;
 }
 return 0;
}

/**
 * ai_open_failed_before_connected - Did the open fail before the server answered?
 * @conn: the connection, read after the failed step.
 *
 * What the user gains: "start the local server" is said only when the
 * connection was never made.  A certificate or handshake problem ends the
 * step in the TLS phase even when the same step took the connect, and that
 * line keeps its own advice, since the server is running.
 * Return: 1 when the step failed while still connecting, else 0.
 */
static int ai_open_failed_before_connected(const wpe_http_conn *conn)
{
 return conn->phase == WPE_HTTP_PHASE_CONNECT;
}

/**
 * ai_stream_advance_open - Take the open one step further on a wake-up.
 * @st: a stream still opening.
 *
 * Return: 0 (still opening, or open and the request sent), -1 on failure
 * with the reason kept for the user.
 */
static int ai_stream_advance_open(struct wpe_ai_stream *st)
{
 char why[AI_STREAM_WHY_MAX];
 int rc;
 why[0] = '\0';
 rc = wpe_http_open_step(&st->conn, why, sizeof why);
 if (rc == WPE_HTTP_OPEN_FAILED && why[0] && ai_open_failed_before_connected(&st->conn))
  ai_unreachable_hint(st->backend, why, sizeof why);
 if (rc == WPE_HTTP_OPEN_FAILED)
  return ai_stream_fail(st, why[0] ? why : "connection failed");
 if (rc == WPE_HTTP_OPEN_READY && ai_stream_send_request(st) != 0)
  return ai_stream_fail(st, "request failed");
 return 0;
}

/**
 * ai_stream_take_bytes - Give the framer what the socket returned and note when.
 * @st: the stream; @buf, @n: the bytes just read.
 *
 * The time of the last byte is what AIStallLimit measures the silence from.
 * Return: the framer's answer, negative when it has no room.
 */
static int ai_stream_take_bytes(struct wpe_ai_stream *st, const char *buf, size_t n)
{
 st->last_byte_ms = wpe_http_now_ms();
 return wpe_http_stream_push(&st->hs, buf, n);
}

/**
 * ai_stall_text - The line that says a reply stopped coming, and which key bounds it.
 * @st: the stream; @why, @n: where the line goes.
 *
 * "no bytes from host:port for N s (AIStallLimit)": the line names the
 * key, so the user who reads it knows what to lengthen when a slow model
 * was still working.  The test backend has no port and is named alone.
 * Return: @why.
 */
static char *ai_stall_text(const struct wpe_ai_stream *st, char *why, size_t n)
{
 char at[AI_PEER_MAX];
 if (st->conn.port > 0) {
  wpe_ai_stream_peer(st, at, sizeof at);
  wpe_fmt_shown(why, n, "no bytes from %s for %d s%s", at,
                e_ai_stall_limit, AI_STALL_LIMIT_KEY);
 } else
  wpe_fmt_shown(why, n, "no bytes from %s for %d s%s", st->conn.host,
                e_ai_stall_limit, AI_STALL_LIMIT_KEY);
 return why;
}

/**
 * ai_stream_fail_overdue - End a request whose server sent nothing in time.
 * @st: the stream.
 *
 * The user reads "no answer from host:port within N s (AIAnswerTimeout)" in
 * place of a waiting line that would otherwise stand until Esc.  The line names
 * the key that sets the wait, the way the agent's tool-timeout line names
 * AIToolTimeout, so the message itself says how to lengthen it: a local model
 * that is still thinking is the common reason to want that.
 * Return: -1.
 */
static int ai_stream_fail_overdue(struct wpe_ai_stream *st)
{
 char why[AI_STREAM_WHY_MAX];
 long now = wpe_http_now_ms();
 if (st->hs.raw_len > 0) {
  ai_stall_text(st, why, sizeof why);
  st->stalled = 1;
  wpe_ai_trace("stream stalled: %s", why);
  return ai_stream_fail(st, why);
 }
 if (ai_stream_connect_overdue(st, now)) {
  wpe_http_describe_timeout(&st->conn, WPE_AI_REACH_DEADLINE_MS, why, sizeof why);
  ai_unreachable_hint(st->backend, why, sizeof why);
  return ai_stream_fail(st, why);
 }
 if (st->sending && wpe_http_send_stalled(&st->conn, now)) {
  wpe_http_describe_stall(&st->conn, why, sizeof why);
  return ai_stream_fail(st, why);
 }
 wpe_http_describe_timeout(&st->conn, e_ai_answer_timeout * (int)AI_MS_PER_S,
                           why, sizeof why);
 if (why[0])
  ai_append_shown(why, sizeof why, AI_ANSWER_TIMEOUT_KEY);
 return ai_stream_fail(st, why);
}
/* True once the completed stream carried a backend failure (e.g. the claude CLI
   not logged in) rather than a genuine reply.  Callers that ACT on the reply
   must check this before applying, so an error message is never written to a
   file or run as a tool call. */
int wpe_ai_stream_had_error(wpe_ai_stream *st)
{ return st ? st->had_error : 0; }
int wpe_ai_stream_http_status(wpe_ai_stream *st)
{ return st ? wpe_http_stream_status(&st->hs) : 0; }

/* If the finished stream carried an HTTP error (status >= 400), return a
 * malloc'd human message -- the JSON error.message the server sent (e.g. "The
 * model `x` does not exist or you do not have access to it"), or a generic
 * "server error (HTTP n)".  NULL when the response was OK, so the caller can tell
 * a real failure from a genuinely empty answer. */
static char *ai_stream_server_words(wpe_ai_stream *st)
{
 int status;
 struct json_object *o, *err, *msg;
 char buf[400];
 if (!st) return NULL;
 if (st->err_msg && *st->err_msg) return ai_strdup(st->err_msg);  /* in-stream error */
 status = wpe_http_stream_status(&st->hs);
 if (status < 400) return NULL;
 if (st->hs.body && st->hs.body_len > 0) {
  o = json_tokener_parse(st->hs.body);
  if (o) {
   if (json_object_object_get_ex(o, "error", &err) &&
       json_object_object_get_ex(err, "message", &msg)) {
    (void)WPE_FMT_SHOWN(buf, "%s", json_object_get_string(msg));
    json_object_put(o);
    return ai_strdup(buf);
   }
   json_object_put(o);
  }
 }
 (void)WPE_FMT_SHOWN(buf, "server error (HTTP %d)", status);
 return ai_strdup(buf);
}

/** wpe_ai_stream_error_message - The server's words for a failed request, and that no key was sent when so. */
char *wpe_ai_stream_error_message(wpe_ai_stream *st)
{
 char *words = ai_stream_server_words(st), *said, no_key[AI_NO_KEY_ROOM];
 if (!words) return words;
 ai_no_key_words(st->backend, wpe_http_stream_status(&st->hs), no_key, sizeof no_key);
 if (!no_key[0]) return words;
 said = wpe_fmt_dup("%s%s", words, no_key);
 if (!said) return words;
 free(words);
 return said;
}

/* If one streamed line is an error event -- {"error":{"message":...}} (OpenAI)
 * or {"error":"..."} (Ollama), which a server can send with HTTP 200 inside the
 * SSE/NDJSON body -- return a malloc'd message; NULL otherwise. */
static char *ai_line_error_message(int backend, const char *line)
{
 const char *p = line;
 struct json_object *o, *err, *msg;
 char *r = NULL;
 if (backend == WPE_AI_OPENAI || backend == WPE_AI_CLAUDE) {
  if (!strncmp(p, "data:", 5)) { p += 5; while (*p == ' ') p++; }
  if (!strncmp(p, "[DONE]", 6)) return NULL;
 }
 if (!*p) return NULL;
 o = json_tokener_parse(p);
 if (!o) return NULL;
 if (json_object_object_get_ex(o, "error", &err)) {
  if (json_object_get_type(err) == json_type_object &&
      json_object_object_get_ex(err, "message", &msg))
   r = ai_strdup(json_object_get_string(msg));
  else if (json_object_get_type(err) == json_type_string)
   r = ai_strdup(json_object_get_string(err));
 }
 json_object_put(o);
 return r;
}

/* The first HTTP status that is an error answer, not a reply to parse. */
#define AI_HTTP_ERROR_STATUS 400

/**
 * ai_stream_note_error_status - Mark a turn answered with an HTTP error as a failure.
 * @st: the stream whose headers are in.
 *
 * A 4xx or 5xx answer carries a diagnostic, not a reply: the caller must never
 * act on its body (run a tool, apply an edit parsed from an error page), so
 * the same flag the in-stream error events set is raised here, and
 * wpe_ai_stream_error_message gives the user the server's own words.
 */
static void ai_stream_note_error_status(struct wpe_ai_stream *st)
{
 if (wpe_http_stream_status(&st->hs) >= AI_HTTP_ERROR_STATUS) st->had_error = 1;
}

/**
 * ai_stream_error_event_received - Did the server end this turn with an error event?
 * @st: the stream after its latest bytes were parsed.
 *
 * A server can answer HTTP 200 and then say inside the stream that it failed:
 * one {"error":{"message":...}} event (OpenAI shape, what a failing bridge
 * such as Proton Lumo sends) or {"error":"..."} (Ollama), usually followed by
 * the connection closing with no end marker.  That event is the server's last
 * word on the turn, and its message is what the user needs to read; the
 * parser kept it in err_msg, so a kept message means the error was received
 * in full and the turn is over.
 * Return: 1 when an in-stream error event with a message has been parsed.
 */
static int ai_stream_error_event_received(const struct wpe_ai_stream *st)
{
 if (!st->err_msg) return 0;
 if (!st->err_msg[0]) return 0;
 return 1;
}

/**
 * ai_stream_turn_complete - Did the protocol end this turn?
 * @st: the stream after its latest bytes were parsed.
 *
 * A turn is finished when the backend said so (its end marker: [DONE], a final
 * finish_reason, "done":true, message_stop), when the HTTP framing closed the
 * body (Content-Length reached or the final chunk read), when an error
 * status has been answered in full, or when the server sent an error event
 * inside the stream.  The last case matters to the user because such a
 * server closes without an end marker: without it the turn read as a
 * hang-up, the pane said "transport error" under a waiting line that never
 * cleared, and the server's own message ("Internal server error") was lost.
 * A peer that merely hung up without saying anything has finished nothing:
 * the user is told of a transport error, not of a completed task.
 * Return: 1 when the turn is complete, 0 otherwise.
 */
static int ai_stream_turn_complete(const struct wpe_ai_stream *st)
{
 if (st->done) return 1;
 if (wpe_http_stream_framed(&st->hs)) return 1;
 if (st->usage.reason[0] && st->eof) return 1;    /* a reason, then the body ended */
 if (wpe_http_stream_status(&st->hs) >= AI_HTTP_ERROR_STATUS && st->eof) return 1;
 if (ai_stream_error_event_received(st)) return 1;
 return 0;
}

/**
 * ai_stream_hung_up_early - Did the connection end before the turn did?
 * @st: the stream after its latest bytes were parsed.
 *
 * True for a connection closed with no bytes, an answer that is not HTTP (no
 * status line), and a reply cut before its end marker or its framed end.  The
 * pump then fails the turn, so Chat, Edit, Complete and the agent all show
 * their transport-error line, stop, and apply nothing.  Not true for a
 * server that closed after an error event it sent in full: that turn ended
 * as a backend error, and the user reads the server's message instead.
 * Return: 1 when the peer hung up on an unfinished turn, 0 otherwise.
 */
static int ai_stream_hung_up_early(const struct wpe_ai_stream *st)
{
 return st->eof && !ai_stream_turn_complete(st);
}

/**
 * ai_stream_hand_over_thinking - Give a turn that only "thought" its thinking as the reply.
 * @st: the completed stream; @cb, @ud: the delta sink.
 *
 * A reasoning model can finish a turn with its content empty and all its
 * words in the thinking field; handing that text over once keeps the user
 * from reading a blank answer.
 */
static void ai_stream_hand_over_thinking(struct wpe_ai_stream *st,
                                         void (*cb)(const char *delta, void *ud), void *ud)
{
 if (st->got_content || st->think_used) return;
 if (wpe_toolwire_stream_any(&st->calls)) return;   /* a call is content: the thought stays a thought beside it */
 if (!st->think || !st->think_len) return;
 st->think_used = 1;                /* before the sink reads it: it asks the stream what this is */
 if (cb) cb(st->think, ud);
}

/**
 * ai_stream_keep_thought - Keep @n bytes of @text as the turn's thought.
 * @st: the stream; @text, @n: the bytes.
 */
static void ai_stream_keep_thought(struct wpe_ai_stream *st, const char *text, size_t n)
{
 size_t need = st->think_len + n + 1;
 if (!n) return;
 if (need > st->think_cap) {
  size_t nc = st->think_cap ? st->think_cap : 256;
  char *np;
  while (need > nc) nc *= 2;
  np = realloc(st->think, nc);
  if (!np) return;
  st->think = np; st->think_cap = nc;
 }
 memcpy(st->think + st->think_len, text, n);
 st->think_len += n;
 st->think[st->think_len] = '\0';
}

/**
 * ai_tag_is_blank - Is @c a blank, tab or line break?
 */
static int ai_tag_is_blank(char c)
{
 return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/** The answer's bytes one delta made, before they go to the sink. */
struct ai_tag_sink {
 char   *out;
 size_t  on;
};

/**
 * ai_tag_match - Does byte @c go on matching the tag @pat, at its @at'th byte?
 * @pat: the tag in its longer spelling; @short_at: the index where a '>' ends the shorter one.
 * Return: AI_TAG_NO, AI_TAG_MORE or AI_TAG_DONE; any letter case.
 */
static int ai_tag_match(const char *pat, size_t short_at, size_t at, char c)
{
 size_t plen = strlen(pat);
 if (at == short_at && c == '>') return AI_TAG_DONE;
 if (at < plen && tolower((unsigned char)c) == pat[at])
  return at + 1 == plen ? AI_TAG_DONE : AI_TAG_MORE;
 return AI_TAG_NO;
}

/**
 * ai_tag_hold - Keep byte @c, as written, while a tag may be forming.
 * @st: the stream.  Return: 1 when kept, 0 when there is no memory (the byte is then dropped from the tag).
 */
static int ai_tag_hold(struct wpe_ai_stream *st, char c)
{
 if (!st->tag_held) st->tag_held = malloc(AI_TAG_HELD_MAX);
 if (!st->tag_held || st->tag_len >= AI_TAG_HELD_MAX) return 0;
 st->tag_held[st->tag_len++] = c;
 return 1;
}

/**
 * ai_tag_release - What was held was not a tag: it is the answer, as it was written.
 * @st: the stream; @k: the answer's bytes.
 */
static void ai_tag_release(struct wpe_ai_stream *st, struct ai_tag_sink *k)
{
 size_t i;
 for (i = 0; i < st->tag_len; i++)
  k->out[k->on++] = st->tag_held[i];
 st->tag_len = 0;
 st->tag_state = AI_TAG_PLAIN;
 st->tag_drop_blanks = 0;
}

/**
 * ai_tag_start_step - One byte where a thought may open: the reply's start, or right after a block.
 * @st: the stream; @k: the answer's bytes; @c: the byte.
 *
 * Every block that opens the reply, one after another with blanks between, is a thought; a tag
 * anywhere later is text.
 */
static void ai_tag_start_step(struct wpe_ai_stream *st, struct ai_tag_sink *k, char c)
{
 int m;
 if (st->tag_len == 0 && ai_tag_is_blank(c)) {                /* blanks before a tag */
  if (!st->tag_drop_blanks) k->out[k->on++] = c;
  return;
 }
 m = ai_tag_match(AI_THINK_OPEN, AI_THINK_OPEN_SHORT, st->tag_len, c);
 if (m == AI_TAG_DONE) {
  st->tag_state = AI_TAG_INSIDE;
  st->had_block = 1;
  st->tag_len = 0;
  return;
 }
 if (m == AI_TAG_MORE && ai_tag_hold(st, c)) return;
 ai_tag_release(st, k);                                       /* it was no tag: the answer begins */
 k->out[k->on++] = c;
}

/**
 * ai_tag_inside_step - One byte of the thought: the closing tag may be forming.
 * @st: the stream; @c: the byte.
 */
static void ai_tag_inside_step(struct wpe_ai_stream *st, char c)
{
 int m = ai_tag_match(AI_THINK_CLOSE, AI_THINK_CLOSE_SHORT, st->tag_len, c);
 if (m == AI_TAG_DONE) {
  st->tag_state = AI_TAG_START;                               /* another block may follow */
  st->tag_drop_blanks = 1;
  st->tag_len = 0;
  return;
 }
 if (m == AI_TAG_MORE && ai_tag_hold(st, c)) return;
 if (st->tag_len) ai_stream_keep_thought(st, st->tag_held, st->tag_len);   /* what was held was the thought's own */
 st->tag_len = 0;
 if (c == AI_TAG_FIRST) { ai_tag_hold(st, c); return; }
 ai_stream_keep_thought(st, &c, 1);
}

/**
 * ai_tag_step - One byte of the content, by where the turn's content stands.
 * @st: the stream; @k: the answer's bytes; @c: the byte.
 *
 * Only blocks that open the reply are looked for here: once the answer begins every byte is the
 * answer's.  (A closing tag with no opening one is judged on the whole reply, wpe_reply_thought_end.)
 */
static void ai_tag_step(struct wpe_ai_stream *st, struct ai_tag_sink *k, char c)
{
 if (st->tag_state == AI_TAG_START) ai_tag_start_step(st, k, c);
 else if (st->tag_state == AI_TAG_INSIDE) ai_tag_inside_step(st, c);
 else k->out[k->on++] = c;
}

/**
 * ai_stream_give_content - Give the answer's bytes one delta made to the sink.
 * @st: the stream; @k: the bytes; @cb, @ud: the sink.
 *
 * Blanks alone are no answer: a turn of blanks and a thought is a turn of only a thought.
 */
static void ai_stream_give_content(struct wpe_ai_stream *st, struct ai_tag_sink *k,
                                   void (*cb)(const char *delta, void *ud), void *ud)
{
 size_t i;
 for (i = 0; i < k->on; i++)
  if (!ai_tag_is_blank(k->out[i])) st->got_content = 1;
 if (!k->on) return;
 if (cb) cb(k->out, ud);
}

/**
 * ai_stream_take_content - Split a content delta into the answer and the thought.
 * @st: the stream; @delta: the bytes; @cb, @ud: the answer's sink.
 *
 * A reply that opens with <think> ... </think> has that block as its
 * thought, kept where the thought fields are; a tag split over chunks is
 * held until it is known, and a block never closed is all thought.  The
 * answer's own tags, and a block anywhere but the start, stay text.
 */
static void ai_stream_take_content(struct wpe_ai_stream *st, const char *delta,
                                   void (*cb)(const char *delta, void *ud), void *ud)
{
 size_t dl = strlen(delta), i;
 struct ai_tag_sink k;
 k.on = 0;
 k.out = malloc(dl + 2 * AI_TAG_HELD_MAX + 1);     /* what was held may come out with this delta's bytes */
 if (!k.out) return;
 for (i = 0; i < dl; i++)
  ai_tag_step(st, &k, delta[i]);
 k.out[k.on] = '\0';
 ai_stream_give_content(st, &k, cb, ud);
 free(k.out);
}

/**
 * ai_stream_end_content - The turn is complete: settle what was held.
 * @st: the stream; @cb, @ud: the answer's sink.
 *
 * A start that never became a tag was the answer; a thought never closed
 * stays a thought.
 */
static void ai_stream_end_content(struct wpe_ai_stream *st,
                                  void (*cb)(const char *delta, void *ud), void *ud)
{
 if (st->tag_state == AI_TAG_INSIDE) {
  if (st->tag_len) ai_stream_keep_thought(st, st->tag_held, st->tag_len);
 } else if (st->tag_len) {                  /* the start of a tag that never came: it was the answer */
  struct ai_tag_sink k;
  k.on = 0;
  k.out = malloc(st->tag_len + 1);
  if (k.out) {
   memcpy(k.out, st->tag_held, st->tag_len);
   k.on = st->tag_len;
   k.out[k.on] = '\0';
   ai_stream_give_content(st, &k, cb, ud);
   free(k.out);
  }
 }
 st->tag_len = 0;
 st->tag_state = AI_TAG_PLAIN;
}

int wpe_ai_stream_had_block(const wpe_ai_stream *st)
{
 return st && st->had_block;
}

int wpe_ai_stream_thought_only(const wpe_ai_stream *st)
{
 return st && st->think_used && !st->got_content;
}

/**
 * ai_claudecli_pump - Read what the CLI has written, judge its start-up record as it comes, parse the end.
 * @st: the request's stream; @cb, @ud: where the reply goes; @done: set to 1 when the reply is whole.
 * Return: 0.
 */
static int ai_claudecli_pump(wpe_ai_stream *st, void (*cb)(const char *delta, void *ud), void *ud, int *done)
{
 char buf[4096];

 for (;;) {
  ssize_t r = read(st->out_fd, buf, sizeof buf);
  if (r > 0) {
   wpe_http_stream_push(&st->hs, buf, (size_t)r);
   ai_claudecli_watch_init(st);
   if (st->eof) break;                     /* the engine was ended at its start-up record */
  }
  else if (r == 0) { st->eof = 1; wpe_http_stream_eof(&st->hs); break; }
  else {
   if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
   st->eof = 1; wpe_http_stream_eof(&st->hs); break;
  }
 }
 if (st->eof && !st->done) {                 /* whole reply in; parse .result */
  char *delta = NULL;
  ai_parse_claudecli(st, st->hs.body ? st->hs.body : "", &delta, &st->had_error);
  if (delta) { if (*delta && cb) cb(delta, ud); free(delta); }
  st->done = 1;
 }
 *done = st->done;
 return 0;
}

int wpe_ai_stream_pump(wpe_ai_stream *st,
                       void (*cb)(const char *delta, void *ud), void *ud,
                       int *done)
{
 char buf[4096];
 char *line;
 size_t llen;
 int complete;

 if (st->abandoned)
  return -1;
 if (st->is_subproc)                          /* claudecli: read the child pipe */
  return ai_claudecli_pump(st, cb, ud, done);

 if (ai_stream_overdue(st))
  return ai_stream_fail_overdue(st);
 if (st->opening && ai_stream_advance_open(st) < 0)
  return -1;
 if (st->opening) {                           /* connect / handshake goes on */
  *done = 0;
  return 0;
 }
 if (st->sending && ai_stream_advance_send(st) < 0)
  return -1;
 if (st->sending) {                           /* the request is still going out */
  *done = 0;
  return 0;
 }
 for (;;) {
  ssize_t r = wpe_http_read(&st->conn, buf, sizeof buf);
  if (r > 0) { if (ai_stream_take_bytes(st, buf, (size_t)r) < 0) return -1; }
  else if (r == 0) break;                    /* nothing more available now   */
  else { st->eof = 1; wpe_http_stream_eof(&st->hs); break; }  /* EOF/error    */
 }
 while (wpe_http_stream_next_line(&st->hs, &line, &llen)) {
  char *delta = NULL, *think = NULL;
  int d = 0;
  ai_parse_line(st->backend, line, llen, &delta, &think, &d, &st->usage, &st->calls);
  if (!st->err_msg) {                          /* an in-stream error event (HTTP 200) */
   char *em = ai_line_error_message(st->backend, line);
   if (em) { st->err_msg = em; st->had_error = 1; }
  }
  if (delta) { if (*delta) ai_stream_take_content(st, delta, cb, ud); free(delta); }
  if (think) {                                /* stash chain-of-thought as a fallback */
   ai_stream_keep_thought(st, think, strlen(think));
   free(think);
  }
  if (d) st->done = 1;
 }
 ai_stream_note_error_status(st);
 if (ai_stream_hung_up_early(st)) {
  wpe_ai_trace("stream transport error: connection ended before the turn (status %d)",
               wpe_http_stream_status(&st->hs));
  return -1;
 }
 complete = ai_stream_turn_complete(st);
 if (complete) {
  ai_stream_end_content(st, cb, ud);
  ai_stream_hand_over_thinking(st, cb, ud);
 }
 *done = complete;
 return 0;
}

void wpe_ai_stream_native_call(const wpe_ai_stream *st, WpeNativeCall *out)
{
 memset(out, 0, sizeof *out);
 out->how = WPE_NATIVE_NO_CALL;
 if (st)
  wpe_toolwire_stream_result(&st->calls, out);
}

void wpe_ai_stream_usage(const wpe_ai_stream *st, wpe_ai_usage *u)
{
 memset(u, 0, sizeof *u);
 if (st)
  *u = st->usage;
}

/**
 * wpe_ai_usage_is_cut - Did the server stop the reply at the output limit?
 * @u: what the server said about the reply.
 *
 * The user benefits because half a file is never taken for a whole one:
 * every caller that would act on a reply asks this first.
 * Return: 1 for a cut reply, 0 for a finished one or when the server said nothing.
 */
int wpe_ai_usage_is_cut(const wpe_ai_usage *u)
{
 return u && wpe_ai_usage_end_class(u) == WPE_AI_END_CUT;
}

/**
 * wpe_ai_output_room_after_cut - The room to ask a cut reply again with.
 * @current: the room the cut reply had; 0 means AIMaxOutputTokens.
 *
 * Twice as much, never more than WPE_AI_OUTPUT_MAX, so a task that fits in a
 * larger answer is finished and one that does not is stopped instead of asked
 * again for ever.
 * Return: the new room in tokens, or 0 when @current already is the most.
 */
int wpe_ai_output_room_after_cut(int current)
{
 int room = current > 0 ? current : e_ai_max_output;
 int most = WPE_AI_OUTPUT_MAX, next;
 if (wpe_ai_window_known()) {           /* never more than the window gives an answer (ai_req_num_predict) */
  most = wpe_ai_answer_room(wpe_ai_window_tokens(), most);
  room = wpe_ai_answer_room(wpe_ai_window_tokens(), room);
 }
 if (room >= most)
  return 0;                             /* the room cannot grow: asking again would cut it again */
 next = room > most / 2 ? most : room * 2;
 return next;
}

/**
 * ai_stream_end_child - Let go of the stream's CLI without waiting for it.
 * @st: a stream, with or without a child.
 *
 * A stream freed before its end (Esc, the window closed, the task dropped)
 * must not keep the editor: a window closed mid-run used to stay painted for
 * the rest of the reply.  A CLI still running is ended on the children's
 * owner, SIGTERM then SIGKILL after the grace, with nobody called back, so
 * the free returns at once and no `claude -p` is left answering a request
 * nobody reads.  One that already ended needs nothing.  Its sandbox's run is let
 * go with it, so the editor's copy of the engine's notes goes when the CLI does.
 */
static void ai_stream_end_child(struct wpe_ai_stream *st)
{
 if (!st->is_subproc) return;
 if (st->child.pid > 0)
  wpe_contain_engine_let_go(st->child.pid);
 wpe_child_end_detached(&st->child, SIGTERM);
}

int wpe_ai_stream_holds_web(const wpe_ai_stream *st)
{
 return st && st->holds_web;
}

void wpe_ai_stream_free(wpe_ai_stream *st)
{
 if (!st) return;
 ai_stream_end_child(st);
 ai_mock_forget(st);
 if (st->is_subproc) {
  wpe_fd_close(st->out_fd);
 } else {
  wpe_http_close(&st->conn);
 }
 wpe_http_stream_free(&st->hs);
 ai_stream_drop_request(st);
 free(st->transport_err);
 free(st->think);
 free(st->tag_held);
 wpe_toolwire_stream_free(&st->calls);
 free(st->err_msg);
 free(st->model);
 free(st->endpoint);
 free(st->ps_path);
 free(st);
}

#endif /* WPE_AI */

/* Keep this a non-empty translation unit for ISO C when WPE_AI is off. */
typedef int wpe_ai_core_translation_unit;
