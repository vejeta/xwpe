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
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <signal.h>
#include <json-c/json.h>

#include "we_ai.h"
#include "we_ai_http.h"
#include "we_optval.h"   /* one line of a trace is an escaped value */
#include "we_child.h"    /* every command and CLI the assistant runs */
#include "we_contain.h"  /* ... started only through its profile */
#include "we_fdloop.h"   /* the mock's delay is a timer on the editor's loop */
#include "we_startplan.h"

static char *ai_strdup(const char *s);            /* defined below; used early */
static char *ai_read_first_line(const char *path); /* defined below; used early */
static long  ai_now_ms(void);                      /* defined below; used early */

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
int   e_ai_tool_timeout = WPE_AI_TOOL_TIMEOUT_DEFAULT;  /* seconds a tool command
                                          may run before the editor ends it         */
int   e_ai_project_scope = WPE_AI_PROJECT_AGENT;  /* where the project instructions
                                          are folded in: the modes that act, every
                                          mode, or nowhere                          */
int   e_ai_project_max = WPE_AI_PROJECT_MAX_DEFAULT;  /* bytes of the instructions
                                          file the prompt carries                   */
char *e_ai_cafile   = NULL;            /* extra CA/self-signed cert to trust (TLS),
                                          for a local HTTPS bridge; NULL => system
                                          CA store only                          */
char *e_ai_provider = NULL;            /* active provider profile name, or NULL   */
char *e_ai_key      = NULL;            /* OpenAI key typed in the dialog this
                                          session; overrides the key files/env so
                                          Alt-M works before the provider is saved */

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
 * Copies every value; a NULL model/cafile is stored as "". */
void wpe_ai_provider_set(const char *name, const char *endpoint,
                         const char *model, const char *cafile)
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
 free(p->endpoint); p->endpoint = ai_strdup(endpoint);
 free(p->model);    p->model    = ai_strdup(model  ? model  : "");
 free(p->cafile);   p->cafile   = ai_strdup(cafile ? cafile : "");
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
 * simply starts a fresh conversation.
 */
void wpe_ai_resume_id_take(char **slot, const char *s)
{
 free(*slot);
 *slot = NULL;
 if (s == NULL || *s == '\0')
  return;
 if (!wpe_ai_session_id_valid(s)) {
  wpe_ai_trace("resume id refused");
  return;
 }
 *slot = ai_strdup(s);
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
/* What the model reads when a command outlived its time limit. */
#define AI_CAPTURE_TIMEOUT_FMT "TOOL ERROR: timed out after %d s"
#define AI_CAPTURE_MS_PER_S 1000
/* How the command is named in the owner's lines ("... did not end"). */
#define AI_CAPTURE_WHAT "the tool command"
#define AI_CAPTURE_WHAT_HOOK "the edit hook"
#define AI_CAPTURE_WHAT_GIT  "the git command"
/* What the caller reads for a command that could not be started. */
#define AI_CAPTURE_NOT_STARTED "(could not run command)"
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
 int    ended;             /* the owner reported the shell's end                */
 int    status;            /* its status in a shell's terms, once ended         */
 int    timed_out;         /* the deadline passed before the command was done   */
 int    timeout_s;         /* the bound, for the result the model reads         */
 int    timer;             /* the deadline on the loop, or WPE_TIMER_NONE       */
 int    tail;              /* keep the LAST bytes (a ring), not the first       */
 size_t max;               /* the most bytes kept                               */
 size_t dropped;           /* tail mode: bytes pushed out of the ring           */
 int    wake_watched;      /* the bounded wait still watches the owner's wake   */
 wpe_ai_captured_fn done;  /* the continuation; NULL for the bounded wait       */
 void  *ud;
};

/** The bytes the last finished run of the tail mode pushed out of its ring (valid inside its done). */
static size_t ai_last_dropped;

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
 */
static void ai_capture_take_end(struct wpe_ai_capture *c, int wstatus, int how)
{
 c->ended = 1;
 if (how == WPE_CHILD_ENDED)
  c->status = ai_capture_exit_status(wstatus);
 else
  c->status = AI_CAPTURE_SIGNAL_BASE + SIGKILL;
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
 * ai_capture_read_ready - Take what the command has written so far.
 * @c: the run, its output open.
 *
 * Reads all the way to end of file even once the result is full, so a chatty
 * command finishes its work instead of blocking on a pipe nobody empties.
 * The descriptor never blocks: the owner made it non-blocking.
 */
static void ai_capture_read_ready(struct wpe_ai_capture *c)
{
 char buf[AI_CAPTURE_CHUNK];

 while (c->out_open) {
  ssize_t n = read(c->child.out_fd, buf, sizeof buf);
  if (n > 0) { ai_capture_store(c, buf, (size_t)n); continue; }
  if (n < 0 && errno == EINTR) continue;
  if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
  ai_capture_close_output(c);          /* end of file, or the pipe failed */
 }
}

/**
 * ai_capture_settled - Is there nothing more to wait for?
 * @c: the run.
 *
 * A command is done when its shell has ended and its output has reached end
 * of file.  Once the deadline has passed, the shell's end is enough: whatever
 * still holds the output is ended with the shell's group.
 */
static int ai_capture_settled(const struct wpe_ai_capture *c)
{
 if (!c->ended) return 0;
 if (c->timed_out) return 1;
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
 free(c->out);
 free(c);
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
 * ai_capture_take_result - Turn what was read into the result the model gets.
 * @c: the settled run; its output buffer is handed over.
 *
 * A command that ran out of time answers the timeout line; a cut result ends
 * with the cut note; an untouched one is returned as read.
 * Return: the malloc'd result, never NULL (a short note out of memory).
 */
static char *ai_capture_take_result(struct wpe_ai_capture *c)
{
 char *out = c->out;

 c->out = NULL;
 if (c->timed_out && !c->tail) {
  free(out);
  out = ai_capture_timeout_result(c->timeout_s);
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

static void ai_capture_progress(struct wpe_ai_capture *c);

/**
 * ai_capture_on_ended - The owner reports the shell's end.
 * @child: the shell; @wstatus: its wait status; @how: how it ended;
 * @data: the run.
 */
static void ai_capture_on_ended(WpeChild *child, int wstatus, int how, void *data)
{
 struct wpe_ai_capture *c = data;

 (void)child;
 ai_capture_take_end(c, wstatus, how);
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
 wpe_ai_contain_places_register();   /* the sandbox shows what the user granted, and never the state folder */
 if (wpe_contain_start(profile, &spec, &c->child, ai_capture_on_ended, c) != 0) return -1;
 c->leader = c->child.pid;
 c->out_open = 1;
 wpe_ai_trace("agent tool pid=%d", c->leader);
 return 0;
}

/* ---- a run whose result comes back on the loop: a tool step ---- */

/**
 * ai_capture_finish - Hand the settled run's result to its continuation.
 * @c: the run, freed here before the continuation runs (which may start the
 * next command).
 */
static void ai_capture_finish(struct wpe_ai_capture *c)
{
 wpe_ai_captured_fn done = c->done;
 void *ud = c->ud;
 int status = c->status, timed_out = c->timed_out;
 char *result;

 if (c->timer != WPE_TIMER_NONE) wpe_timer_del(c->timer);
 c->timer = WPE_TIMER_NONE;
 ai_capture_close_output(c);
 ai_last_dropped = c->dropped;
 result = ai_capture_take_result(c);
 ai_capture_free(c);
 wpe_ai_trace("agent tool done status=%d timed_out=%d", status, timed_out);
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
 * ai_capture_on_deadline - AIToolTimeout ran out with the command not done.
 * @data: the run.
 *
 * The command is ended; the step's result comes when the owner reports the
 * end, at most its grace and the kill grace later.
 */
static void ai_capture_on_deadline(void *data)
{
 struct wpe_ai_capture *c = data;

 c->timer = WPE_TIMER_NONE;
 c->timed_out = 1;
 wpe_ai_trace("agent tool deadline after %d s", c->timeout_s);
 ai_capture_end_command(c);
 ai_capture_progress(c);
}

/**
 * ai_capture_watch - Put the run's output and deadline on the editor's loop.
 * @c: a started run.
 * Return: 1, or 0 when the loop has no room for one of them.
 */
static int ai_capture_watch(struct wpe_ai_capture *c)
{
 long ms = (long)c->timeout_s * AI_CAPTURE_MS_PER_S;

 if (wpe_fd_add(c->child.out_fd, POLLIN, ai_capture_on_output, c) != 0) return 0;
 c->timer = wpe_timer_add(ms, 0, ai_capture_on_deadline, c);
 if (c->timer > WPE_TIMER_NONE) return 1;
 c->timer = WPE_TIMER_NONE;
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
 if (!c) return NULL;
 if (ai_capture_spawn(c, cmd, profile) != 0) {
  ai_capture_free(c);
  return NULL;
 }
 c->done = done;
 c->ud = ud;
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
 return ai_capture_start_with(ai_capture_new(timeout_s), cmd, done, ud, profile);
}

size_t wpe_ai_capture_dropped(void)
{
 return ai_last_dropped;
}

wpe_ai_capture *wpe_ai_capture_start_hooks(const char *cmd, int timeout_s, wpe_ai_captured_fn done, void *ud)
{
 return ai_capture_start_with(ai_capture_new_sized(timeout_s, WPE_AI_HOOK_SAID_MAX, 1), cmd, done, ud,
                              &wpe_contain_git_hooks);
}

wpe_ai_capture *wpe_ai_capture_start_tool(const char *cmd, int timeout_s, int with_git,
                                          wpe_ai_captured_fn done, void *ud)
{
 /* the web switch opens the network of the command, behind the blackholes */
 int web = wpe_ai_web_state() == WPE_AI_WEB_ON;

 if (with_git && web)
  return ai_capture_start(cmd, timeout_s, done, ud, &wpe_contain_tool_web_git);
 if (with_git)
  return ai_capture_start(cmd, timeout_s, done, ud, &wpe_contain_tool_git);
 if (web)
  return ai_capture_start(cmd, timeout_s, done, ud, &wpe_contain_tool_web);
 return ai_capture_start(cmd, timeout_s, done, ud, &wpe_contain_tool);
}

void wpe_ai_capture_cancel(wpe_ai_capture *c)
{
 if (!c) return;
 wpe_ai_trace("agent tool cancelled pid=%d", c->leader);
 ai_capture_let_go(c);
 ai_capture_free(c);
}

/* ---- a run whose caller needs the result before it returns ----
 * The edit hook, the checkpoint and the changeset review read the command's
 * answer inline (the review inside its own key loop), so they wait here, the
 * one bounded wait of this file: the output and the owner's wake pipe, until
 * the command is done or its time is up.  The end and its status still come
 * from the owner. */

/**
 * ai_capture_take_own_end - Has the owner's handler reaped this shell?
 * @c: the run.
 *
 * Read from its slot, so the answer comes even when the wake pipe's callback
 * is the one running (a wait started inside another child's report); the
 * owner then closes the slot as it does for any end, so what the shell left
 * running in its group is still decided, and its report never comes.
 * Return: 1 when the end is now known.
 */
static int ai_capture_take_own_end(struct wpe_ai_capture *c)
{
 int wstatus = 0;

 if (c->ended) return 1;
 if (c->child.pid <= 0) return 0;
 if (wpe_child_take_end(&c->child, &wstatus) != WPE_CHILD_ENDED) return 0;
 ai_capture_take_end(c, wstatus, WPE_CHILD_ENDED);
 return 1;
}

/**
 * ai_capture_serve_wake - The wake pipe turned readable during the wait.
 * @c: the run.
 *
 * Its own end is taken from the slot; any other child's end is reported to
 * its owner as the loop would, which empties the pipe.  When the pipe cannot
 * be served here (its callback is the one running), the wait stops watching
 * it and learns this shell's end from the output's end of file instead.
 */
static void ai_capture_serve_wake(struct wpe_ai_capture *c)
{
 int wake = wpe_child_wake_fd();

 if (ai_capture_take_own_end(c)) return;
 wpe_fd_dispatch(wake);
 if (c->ended) return;
 if (wpe_fd_readable_now(wake) == WPE_FD_READABLE) c->wake_watched = 0;
}

/**
 * ai_capture_poll_set - What the bounded wait watches now.
 * @c: the run; @pfd: room for two entries.
 * Return: the entries filled.
 */
static int ai_capture_poll_set(const struct wpe_ai_capture *c, struct pollfd *pfd)
{
 int n = 0;

 if (c->out_open) {
  pfd[n].fd = c->child.out_fd;
  pfd[n].events = POLLIN;
  pfd[n].revents = 0;
  n++;
 }
 if (c->wake_watched && !c->ended) {
  pfd[n].fd = wpe_child_wake_fd();
  pfd[n].events = POLLIN;
  pfd[n].revents = 0;
  n++;
 }
 return n;
}

/**
 * ai_capture_done_waiting - Is the bounded wait over?
 * @c: the run.
 *
 * Done with the output's end and the shell's end; and also with the output's
 * end alone once the wake pipe could not be watched, the shell's status then
 * taken from its slot if the handler has reaped it.
 */
static int ai_capture_done_waiting(struct wpe_ai_capture *c)
{
 if (c->out_open) return 0;
 if (ai_capture_take_own_end(c)) return 1;
 return !c->wake_watched;
}

/**
 * ai_capture_wait_settled - Wait, bounded, for the command to be done.
 * @c: a started run; @deadline_ms: when its time is up (ai_now_ms clock).
 *
 * A poll() with the time left, never a sleep and never a loop that spins.  A
 * run whose time ran out is marked timed out and left to its caller to let go.
 */
static void ai_capture_wait_settled(struct wpe_ai_capture *c, long deadline_ms)
{
 struct pollfd pfd[2];

 c->wake_watched = wpe_child_wake_fd() != WPE_CHILD_NO_FD;
 while (!ai_capture_done_waiting(c)) {
  long left = deadline_ms - ai_now_ms();
  int n, r;
  if (left <= 0) { c->timed_out = 1; return; }
  n = ai_capture_poll_set(c, pfd);
  r = poll(pfd, (nfds_t)n, (int)left);
  if (r < 0 && errno == EINTR) continue;
  if (r < 0) { c->timed_out = 1; return; }
  if (c->out_open && pfd[0].revents) ai_capture_read_ready(c);
  if (n > 0 && pfd[n - 1].fd == wpe_child_wake_fd() && pfd[n - 1].revents)
   ai_capture_serve_wake(c);
 }
}

/**
 * ai_capture_settle_late - The bounded wait ran out: end the command, not wait.
 * @c: the run.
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
}

/**
 * ai_capture_settle_unknown - The output ended and the shell's end could not
 * be learnt (the wake pipe was not served here): status unknown.
 * @c: the run.
 *
 * A shell whose output has ended is ending; should it run on, the owner's
 * ladder ends it after the grace, with nobody called back.
 */
static void ai_capture_settle_unknown(struct wpe_ai_capture *c)
{
 wpe_child_end_detached(&c->child, WPE_CHILD_NO_SIGNAL);
 c->status = AI_CAPTURE_NOEXEC;
}

/**
 * ai_capture_report - Hand the caller the status and whether the bound fired.
 */
static void ai_capture_report(int *status, int exited, int *timed_out, int fired)
{
 if (status) *status = exited;
 if (timed_out) *timed_out = fired;
}

/**
 * ai_run_capture - Run a command and wait for it on the loop, held as
 * @profile says.
 * @cmd: the command line; @timeout_s: the bound; @status, @timed_out: as
 * wpe_ai_run_capture_git_status (either may be NULL); @profile: the kind of
 * command it is.
 * Return: the malloc'd result (never NULL: a start that failed gives a note).
 */
static char *ai_run_capture(const char *cmd, int timeout_s, int *status,
                            int *timed_out, const WpeContainProfile *profile)
{
 struct wpe_ai_capture *c = ai_capture_new(timeout_s);
 char *out;

 if (!c || ai_capture_spawn(c, cmd, profile) != 0) {
  if (c) ai_capture_free(c);
  ai_capture_report(status, AI_CAPTURE_NOEXEC, timed_out, 0);
  return ai_strdup(AI_CAPTURE_NOT_STARTED);
 }
 ai_capture_wait_settled(c, ai_now_ms() + (long)timeout_s * AI_CAPTURE_MS_PER_S);
 if (c->timed_out)
  ai_capture_settle_late(c);
 else if (!c->ended)
  ai_capture_settle_unknown(c);
 ai_capture_close_output(c);
 ai_capture_report(status, c->status, timed_out, c->timed_out);
 out = ai_capture_take_result(c);
 ai_capture_free(c);
 return out;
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

char *wpe_ai_run_capture_git(const char *cmd)
{
 return wpe_ai_run_capture_git_status(cmd, NULL);
}

char *wpe_ai_run_capture_git_commit_status(const char *cmd, int *status, int signing)
{
 if (signing == WPE_CONTAIN_SIGN_SSH)
  return ai_run_capture(cmd, e_ai_tool_timeout, status, NULL, &wpe_contain_git_commit_ssh);
 if (signing == WPE_CONTAIN_SIGN_GPG)
  return ai_run_capture(cmd, e_ai_tool_timeout, status, NULL, &wpe_contain_git_commit_gpg);
 return ai_run_capture(cmd, e_ai_tool_timeout, status, NULL, &wpe_contain_git_commit);
}

char *wpe_ai_run_capture_hook_status(const char *cmd, int *status)
{
 return ai_run_capture(cmd, e_ai_tool_timeout, status, NULL, &wpe_contain_hook);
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

/**
 * ai_config_bake_defaults - Give the keys a value an empty config can run with.
 */
static void ai_config_bake_defaults(void)
{
 if (!e_ai_endpoint)
  e_ai_endpoint = ai_strdup("http://localhost:11434");
 if (!e_ai_model)
  e_ai_model = ai_strdup("");
}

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
 if ((e = getenv("XWPE_AI_PROJECT_INSTRUCTIONS"))) {
  e_ai_project_scope = wpe_ai_project_scope_from_name(e);
  ai_file_shadow(WPE_AI_CFG_PROJECT_SCOPE);
 }
 if ((e = getenv("XWPE_AI_PROJECT_INSTRUCTIONS_MAX"))) {
  e_ai_project_max = wpe_ai_project_max_from_text(e);
  ai_file_shadow(WPE_AI_CFG_PROJECT_MAX);
 }
}

int wpe_ai_tool_timeout_from_text(const char *text)
{
 int seconds = text ? atoi(text) : 0;
 if (seconds <= 0) return WPE_AI_TOOL_TIMEOUT_DEFAULT;
 return seconds;
}

/**
 * wpe_ai_answer_timeout_from_text - The seconds an XWPE_AI_TIMEOUT value names.
 * @text: the variable's value.
 *
 * A value that is not a positive number keeps the default, so a mistyped
 * variable never removes the bound and a request can never wait forever.
 * Return: the seconds a request waits for the server's first byte.
 */
int wpe_ai_answer_timeout_from_text(const char *text)
{
 int seconds = text ? atoi(text) : 0;
 if (seconds <= 0) return WPE_AI_ANSWER_TIMEOUT_DEFAULT;
 return seconds;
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

void wpe_ai_config_init(void)
{
 ai_config_bake_defaults();
 ai_file_remember_all();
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
 const char *path = getenv("XWPE_AI_TRACE");
 FILE *tf;
 va_list ap;
 if (!path || !*path)
  return;
 tf = fopen(path, "a");
 if (!tf)
  return;
 va_start(ap, fmt);
 vfprintf(tf, fmt, ap);
 va_end(ap);
 fputc('\n', tf);
 fclose(tf);
}

/* ===================== backend request/response shaping =================== */

static long ai_now_ms(void)
{
 struct timespec ts;
 clock_gettime(CLOCK_MONOTONIC, &ts);
 return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The path prefix carried by the configured endpoint URL (e.g. "/v1",
 * "/openai/v1", "/api/v1"), trailing slash removed; empty for a bare host.
 * Lets the OpenAI-compatible endpoint include the version segment the way Groq
 * (/openai/v1) and OpenRouter (/api/v1) do, instead of assuming /v1 at the root. */
static void ai_endpoint_prefix(char *out, size_t n)
{
 char host[256], path[512];
 int port = 0, https = 0;
 size_t len;
 out[0] = '\0';
 if (!e_ai_endpoint || !n) return;
 if (wpe_http_parse_url(e_ai_endpoint, host, sizeof host, &port, &https,
                        path, sizeof path) != 0)
  return;
 len = strlen(path);
 while (len && path[len - 1] == '/') path[--len] = '\0';   /* drop trailing '/' */
 if (len) snprintf(out, n, "%s", path);
}

/* Ollama serves its API at the host ROOT (/api/tags, /api/chat); a URL that
 * carries a path segment (/v1, /openai/v1, /api/v1) is an OpenAI-compatible base,
 * not an Ollama one.  When the endpoint is such an OpenAI-style URL (as it is
 * right after switching the dialog's Backend radio from an OpenAI provider to
 * Ollama, since the endpoint field is shared) return the Ollama default so the
 * list/chat go to the local server; otherwise NULL to keep the current endpoint
 * (a bare host -- local or a remote Ollama -- is left as-is). */
const char *wpe_ai_ollama_endpoint_fixup(const char *url)
{
 char host[256], path[512];
 int port = 0, https = 0;
 size_t l;
 if (!url || !*url) return "http://localhost:11434";
 if (wpe_http_parse_url(url, host, sizeof host, &port, &https, path, sizeof path) != 0)
  return "http://localhost:11434";
 l = strlen(path);
 while (l && path[l - 1] == '/') path[--l] = '\0';
 return l ? "http://localhost:11434" : NULL;
}

/* The key file's name in the configuration folder, without a provider. */
#define AI_KEY_FILE_BASE "openai-api-key"

/* The most a key line may be: the reader (ai_read_first_line) takes 1023 bytes
   of a line, so a longer key would be read back cut. */
#define AI_KEY_LINE_MAX 1024

/**
 * ai_key_leaf - The name of a provider's key file.
 * @provider: the profile, or NULL or "" for the generic file; @out/@n: receive it.
 * Return: 0, or -1 when it does not fit.
 */
static int ai_key_leaf(const char *provider, char *out, size_t n)
{
 if (provider && *provider) {
  if (wpe_fmt_whole(out, n, "%s-%s", AI_KEY_FILE_BASE, provider) != WPE_FMT_OK)
   return -1;
  return 0;
 }
 if (wpe_fmt_whole(out, n, "%s", AI_KEY_FILE_BASE) != WPE_FMT_OK)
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

/**
 * wpe_ai_write_openai_key - Keep the OpenAI key typed in the settings dialog.
 * @provider: the profile (NULL or "" for the generic file); @key: the key;
 * @o: receives why it was not kept.
 * Return: 0 when the file holds the key, -1 when not.
 *
 * What the user gets: the key is in <config folder>/openai-api-key[-<provider>],
 * a new file readable by you alone from its first byte.  A link at that name,
 * or a file of another user, is never written through (the key would land in
 * whatever file the link names), and the dialog says so.
 */
int wpe_ai_write_openai_key(const char *provider, const char *key, WpeWriteOutcome *o)
{
 char leaf[WPE_NAME_SIZE], text[AI_KEY_LINE_MAX];
 memset(o, 0, sizeof *o);
 o->status = WPE_WRITE_FAILED;
 o->err = EINVAL;
 if (!key || ai_key_leaf(provider, leaf, sizeof leaf) != 0) return -1;
 if (WPE_FMT_WHOLE(text, "%s\n", key) != WPE_FMT_OK) return -1;
 return wpe_write_own_bytes(WPE_OWN_CONFIG, NULL, leaf, text, strlen(text), o);
}

/* Read the stored OpenAI key for a provider from its file (NULL/"" => the generic
 * file), for showing in the settings dialog so the user can see a key is set.
 * Does NOT consult the environment (that is a runtime override, not the stored
 * key).  Returns a malloc'd string or NULL. */
char *wpe_ai_read_openai_key_file(const char *provider)
{
 char leaf[WPE_NAME_SIZE], path[WPE_PATH_SIZE];
 if (ai_key_leaf(provider, leaf, sizeof leaf) != 0) return NULL;
 if (ai_config_file(leaf, path, sizeof path) != 0) return NULL;
 return ai_read_first_line(path);
}

/* Build the request path for a backend, honouring the endpoint's path prefix.
 * OpenAI-compatible and Claude take their path relative to that prefix (a bare
 * host defaults to /v1); Ollama's paths are absolute from the host root. */
static void ai_make_path(int backend, const char *suffix, char *out, size_t n)
{
 char pfx[512];
 ai_endpoint_prefix(pfx, sizeof pfx);
 if (backend == WPE_AI_OPENAI || backend == WPE_AI_CLAUDE)
  snprintf(out, n, "%s%s", pfx[0] ? pfx : "/v1", suffix);
 else
  snprintf(out, n, "%s%s", pfx, suffix);          /* ollama: prefix normally "" */
}

/* The chat/completion request path for a backend (into out). */
static void ai_chat_path(int backend, char *out, size_t n)
{
 switch (backend) {
  case WPE_AI_OPENAI: ai_make_path(backend, "/chat/completions", out, n); break;
  case WPE_AI_CLAUDE: ai_make_path(backend, "/messages", out, n);         break;
  default:            ai_make_path(backend, "/api/chat", out, n);         break;
 }
}

#define AI_KEY_FILE_WHAT "key file"

/**
 * ai_read_first_line - The first line of a key file, trimmed.
 * @path: the file the user named.
 *
 * A name that holds a pipe or a terminal gives no key and never waits for
 * one: the file is judged before a byte is read and is refused when it is
 * not a regular file or is over a megabyte.
 * Return: the line (free it), or NULL when the file cannot be read or is
 * blank.
 */
static char *ai_read_first_line(const char *path)
{
 WpeReadAsk ask = WPE_READ_ASK_CONFIG(AI_KEY_FILE_WHAT);
 WpeReadOutcome o;
 FILE *fp = wpe_read_stream_open(path, &ask, &o);
 char line[1024], *r = NULL;
 if (!fp) return NULL;
 if (fgets(line, sizeof line, fp)) {
  size_t l = strlen(line);
  while (l && (line[l-1] == '\n' || line[l-1] == '\r' ||
               line[l-1] == ' '  || line[l-1] == '\t')) line[--l] = '\0';
  if (l) r = ai_strdup(line);
 }
 fclose(fp);
 return r;
}

/* Resolve an API key by the expectable convention: the standard env var first
 * (e.g. ANTHROPIC_API_KEY), then <ENV>_FILE, then the XDG config file
 * $XDG_CONFIG_HOME/xwpe/<file_base> (default ~/.config/xwpe/<file_base>).
 * Returns malloc'd key or NULL. */
static char *ai_get_api_key(const char *env_name, const char *file_base)
{
 const char *e = getenv(env_name);
 char fenv[80], path[WPE_PATH_SIZE];
 if (e && *e) return ai_strdup(e);
 snprintf(fenv, sizeof fenv, "%s_FILE", env_name);
 e = getenv(fenv);
 if (e && *e) { char *k = ai_read_first_line(e); if (k) return k; }
 if (ai_config_file(file_base, path, sizeof path) != 0) return NULL;
 return ai_read_first_line(path);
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
 char b[600];
 char *w = ai_get_api_key("ANTHROPIC_WORKSPACE_ID", "anthropic-workspace-id");
 if (w && !ai_header_value_safe(w)) {
  wpe_ai_trace("workspace id ignored: it holds a control character");
  free(w);
  return n;
 }
 if (w && n < max) {
  snprintf(b, sizeof b, "anthropic-workspace-id: %s", w);
  hdrs[n++] = ai_strdup(b);
 }
 free(w);
 return n;
}

/* Fill hdrs[] (NULL-terminated) with malloc'd "Key: Value" strings; count. */
static int ai_headers(int backend, char *hdrs[], int max)
{
 int n = 0;
 char *k;
 char b[600];
 if (n < max) hdrs[n++] = ai_strdup("Content-Type: application/json");
 if (backend == WPE_AI_OPENAI) {
  /* A key typed in the dialog this session wins (so Alt-M works before the
     provider is saved); then a provider profile's own key file
     (openai-api-key-<name>) so Groq/Proton/... can each carry a distinct key;
     then the generic OPENAI_API_KEY / openai-api-key. */
  k = NULL;
  if (e_ai_key && *e_ai_key) k = ai_strdup(e_ai_key);
  if (!k && e_ai_provider && *e_ai_provider) {
   char base[160];
   snprintf(base, sizeof base, "openai-api-key-%s", e_ai_provider);
   k = ai_get_api_key("OPENAI_API_KEY", base);
  }
  if (!k) k = ai_get_api_key("OPENAI_API_KEY", "openai-api-key");
  if (k && n < max) {
   snprintf(b, sizeof b, "Authorization: Bearer %s", k);
   hdrs[n++] = ai_strdup(b);
  }
  free(k);
 } else if (backend == WPE_AI_CLAUDE) {
  k = ai_get_api_key("ANTHROPIC_API_KEY", "anthropic-api-key");
  if (k && n < max) {
   snprintf(b, sizeof b, "x-api-key: %s", k);
   hdrs[n++] = ai_strdup(b);
  }
  free(k);
  if (n < max) hdrs[n++] = ai_strdup("anthropic-version: 2023-06-01");
  n = ai_add_workspace_header(hdrs, n, max);
 }
 hdrs[n] = NULL;
 return n;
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
  struct json_object *sys = NULL;
  json_object_object_add(root, "max_tokens", json_object_new_int(4096));
  for (i = 0; i < req->nmsgs; i++) {
   if (!strcmp(req->msgs[i].role, "system")) {
    if (!sys) sys = json_object_new_string(req->msgs[i].content);
    continue;
   }
   {
    struct json_object *m = json_object_new_object();
    json_object_object_add(m, "role", json_object_new_string(req->msgs[i].role));
    json_object_object_add(m, "content", json_object_new_string(req->msgs[i].content));
    json_object_array_add(arr, m);
   }
  }
  if (sys) json_object_object_add(root, "system", sys);
  json_object_object_add(root, "messages", arr);
 } else {
  for (i = 0; i < req->nmsgs; i++) {
   struct json_object *m = json_object_new_object();
   json_object_object_add(m, "role", json_object_new_string(req->msgs[i].role));
   json_object_object_add(m, "content", json_object_new_string(req->msgs[i].content));
   json_object_array_add(arr, m);
  }
  json_object_object_add(root, "messages", arr);
 }
 out = ai_strdup(json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN));
 json_object_put(root);
 return out;
}

/* Parse one streamed body line.  On assistant text, *delta = malloc'd copy
 * (caller frees).  Sets *done when the stream signals completion. */
static void ai_parse_line(int backend, const char *line, size_t len,
                          char **delta, char **think, int *done)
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
  if (json_object_object_get_ex(o, "done", &tmp) && json_object_get_boolean(tmp))
   *done = 1;
 } else if (backend == WPE_AI_OPENAI) {
  struct json_object *ch;
  if (json_object_object_get_ex(o, "choices", &ch) &&
      json_object_array_length(ch) > 0) {
   struct json_object *c0 = json_object_array_get_idx(ch, 0), *d, *cont, *fin, *rsn;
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
    if (think && json_object_object_get_ex(d, "reasoning", &rsn)) {
     const char *s = json_object_get_string(rsn);
     if (s && *s) *think = ai_strdup(s);
    }
   }
   if (json_object_object_get_ex(c0, "finish_reason", &fin) &&
       json_object_get_type(fin) != json_type_null)
    *done = 1;
  }
 } else if (backend == WPE_AI_CLAUDE) {
  struct json_object *ty;
  if (json_object_object_get_ex(o, "type", &ty)) {
   const char *t = json_object_get_string(ty);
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

/* The first HTTP status that is a refusal rather than an answer. */
#define AI_HTTP_STATUS_ERROR_MIN 400

/* What a fetched page is handed over with: room for "(HTTP nnn)\n". */
#define AI_WEB_STATUS_ROOM 32

struct wpe_ai_fetch {
 wpe_http_get    *get;
 size_t           maxbytes;
 wpe_ai_page_fn   done;
 void            *ud;
};

/**
 * ai_web_page_text - The page as the model reads it.
 * @got: the answer; @maxbytes: the most of the body to keep (0: all).
 *
 * A >= 400 status comes as content prefixed with its code, so the model can
 * react to it rather than seeing a bare failure.
 * Return: malloc'd text, or NULL out of memory.
 */
static char *ai_web_page_text(const wpe_http_got *got, size_t maxbytes)
{
 size_t n = got->body_len;
 char *out;
 if (maxbytes && n > maxbytes) n = maxbytes;
 if (got->status >= AI_HTTP_STATUS_ERROR_MIN) {
  out = malloc(n + AI_WEB_STATUS_ROOM);
  if (out) snprintf(out, n + AI_WEB_STATUS_ROOM, "(HTTP %d)\n%.*s", got->status, (int)n, got->body);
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
  page = ai_web_page_text(got, f->maxbytes);
 else if (got->how == WPE_HTTP_GOT_TIMED_OUT)
  why = "timed out";
 f->get = NULL;
 f->done(page, why, f->ud);
 free(f);
}

wpe_ai_fetch *wpe_ai_web_fetch_start(const char *url, size_t maxbytes,
                                     wpe_ai_page_fn done, void *ud,
                                     char *errbuf, size_t errsz)
{
 struct wpe_ai_fetch *f;
 char host[256], path[1024];
 int port = 0, https = 0;
 if (errbuf && errsz) errbuf[0] = '\0';
 if (!url || !*url) { if (errbuf) snprintf(errbuf, errsz, "empty URL"); return NULL; }
 if (wpe_http_parse_url(url, host, sizeof host, &port, &https, path, sizeof path)) {
  if (errbuf) snprintf(errbuf, errsz, "malformed URL (use http:// or https://)");
  return NULL;
 }
 f = calloc(1, sizeof *f);
 if (!f) { if (errbuf) snprintf(errbuf, errsz, "out of memory"); return NULL; }
 f->maxbytes = maxbytes;
 f->done = done;
 f->ud = ud;
 f->get = wpe_http_get_start(url, path, NULL, WPE_AI_WEB_DEADLINE_MS, maxbytes,
                             ai_web_fetched, f, errbuf, errsz);
 if (!f->get) { free(f); return NULL; }
 return f;
}

void wpe_ai_web_fetch_cancel(wpe_ai_fetch *f)
{
 if (!f) return;
 wpe_http_get_cancel(f->get);
 free(f);
}

/* ===================== reachability / models ============================= */

/* What is added to a refused connection to an OpenAI-compatible endpoint. */
#define AI_BRIDGE_HINT \
 " -- start the local server/bridge that serves this endpoint, " \
 "or set it in Options > AI > Endpoint (Alt-U)"

/* The words that tell the user which key lengthens the wait. */
#define AI_ANSWER_TIMEOUT_KEY " (AIAnswerTimeout)"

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
 * What the user gains: the line names the step that fixes it -- start
 * Ollama, or start the local server or bridge behind an OpenAI-compatible
 * endpoint (a Lumo bridge, vLLM, LM Studio, a Groq proxy...) -- the same
 * words whether the refusal came at once or the connect ran out of time.
 */
static void ai_unreachable_hint(int backend, char *errbuf, size_t errsz)
{
 if (!errbuf || !errsz) return;
 if (backend == WPE_AI_OLLAMA) {
  (void) wpe_fmt_shown(errbuf, errsz,
           "Ollama not reachable at %s - is it running? (try `ollama serve`)",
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
   snprintf(out, sz, "%s", json_object_get_string(msg));
   found = 1;
  } else if (json_object_get_type(err) == json_type_string) {
   snprintf(out, sz, "%s", json_object_get_string(err));
   found = 1;
  }
 } else if (json_object_object_get_ex(o, "message", &msg)) {
  snprintf(out, sz, "%s", json_object_get_string(msg));
  found = 1;
 }
 json_object_put(o);
 return found;
}

/*
 * ai_endpoint_hostport - "host:port" of the configured endpoint.
 * @out: destination; @sz: its size.
 */
static void ai_endpoint_hostport(char *out, size_t sz)
{
 char host[256], path[512];
 int port = 0, https = 0;
 if (wpe_http_parse_url(e_ai_endpoint ? e_ai_endpoint : "", host, sizeof host,
                        &port, &https, path, sizeof path) != 0) {
  snprintf(out, sz, "%s", e_ai_endpoint ? e_ai_endpoint : "?");
  return;
 }
 snprintf(out, sz, "%s:%d", host, port);
}

/*
 * ai_listing_http_error - Say why the server refused the model listing.
 * @status: the HTTP status; @body: the reply; @phrase: the status line's words;
 * @errbuf, @errsz: destination.
 *
 * A refused listing read "no models found", which sent the user looking for
 * models instead of fixing the key: the line now reads "HTTP 401 from
 * host:port: <the server's reason>".
 */
static void ai_listing_http_error(int status, const char *body, const char *phrase,
                                  char *errbuf, size_t errsz)
{
 char where[300], reason[300];
 if (!errbuf || !errsz) return;
 ai_endpoint_hostport(where, sizeof where);
 if (!ai_json_error_reason(body, reason, sizeof reason)) {
  if (phrase && *phrase)
   snprintf(reason, sizeof reason, "%s", phrase);
  else
   snprintf(reason, sizeof reason, "no reason given");
 }
 snprintf(errbuf, errsz, "HTTP %d from %s: %s", status, where, reason);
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

/* The most names one listing hands over. */
#define AI_LIST_NAMES_MAX WPE_AI_MODELS_MAX
/* The most headers a listing request carries. */
#define AI_LIST_HEADERS_MAX 8
/* Room for the reason a listing gave no names. */
#define AI_LISTING_WHY_MAX 400

struct wpe_ai_listing {
 wpe_http_get   *get;
 int             backend;
 char            path[600];
 int             nh;
 wpe_ai_models_fn done;
 void           *ud;
};

/**
 * ai_listing_names - Read the model names out of a listing's JSON body.
 * @backend: whose shape the body has; @body: the JSON; @names, @max: the list
 * to fill; @errbuf, @errsz: the reason when the body is not a listing.
 *
 * Return: how many names were read, or -1.
 */
static int ai_listing_names(int backend, const char *body, char **names, int max,
                            char *errbuf, size_t errsz)
{
 struct json_object *o, *arr, *it, *nm;
 const char *key = "models", *field = "name";      /* ollama /api/tags */
 int i, cnt = 0, len;
 o = json_tokener_parse(body);
 if (!o) { if (errbuf) snprintf(errbuf, errsz, "unexpected model-list reply"); return -1; }
 if (backend == WPE_AI_OPENAI) { key = "data"; field = "id"; }
 if (json_object_object_get_ex(o, key, &arr)) {
  len = json_object_array_length(arr);
  for (i = 0; i < len && cnt < max; i++) {
   it = json_object_array_get_idx(arr, i);
   if (json_object_object_get_ex(it, field, &nm))
    names[cnt++] = ai_strdup(json_object_get_string(nm));
  }
 }
 json_object_put(o);
 return cnt;
}

/**
 * ai_listing_answer - Turn the listing's GET into names, or the reason none came.
 * @l: the listing; @got: how the GET ended; @names: room for
 * AI_LIST_NAMES_MAX; @why, @whysz: the reason when there are none.
 *
 * Return: the number of names, or -1.
 */
static int ai_listing_answer(const struct wpe_ai_listing *l, const wpe_http_got *got,
                             char **names, char *why, size_t whysz)
{
 if (got->how != WPE_HTTP_GOT_DONE) {
  snprintf(why, whysz, "%s", got->why);
  return -1;
 }
 if (got->status >= AI_HTTP_STATUS_ERROR_MIN) {
  ai_listing_http_error(got->status, got->body, got->phrase, why, whysz);
  return -1;
 }
 return ai_listing_names(l->backend, got->body, names, AI_LIST_NAMES_MAX, why, whysz);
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

/**
 * ai_listing_got - The listing's GET ended: hand the names to the owner.
 * @got: how it ended; @ud: the listing.
 */
static void ai_listing_got(const wpe_http_got *got, void *ud)
{
 struct wpe_ai_listing *l = ud;
 char *names[AI_LIST_NAMES_MAX];
 char why[AI_LISTING_WHY_MAX];
 int n, i, rc = 0;
 why[0] = '\0';
 n = ai_listing_answer(l, got, names, why, sizeof why);
 if (got->how != WPE_HTTP_GOT_DONE)
  rc = -1;
 ai_listing_trace(l->path, rc, got->status, l->nh, why,
                  got->how == WPE_HTTP_GOT_DONE ? got->body : NULL);
 l->get = NULL;
 l->done(n, names, why, l->ud);
 for (i = 0; i < n; i++)
  free(names[i]);
 free(l);
}

wpe_ai_listing *wpe_ai_list_models_start(int backend, wpe_ai_models_fn done, void *ud,
                                         char *errbuf, size_t errsz)
{
 struct wpe_ai_listing *l = calloc(1, sizeof *l);
 char *hdrs[AI_LIST_HEADERS_MAX + 1];
 int i;
 if (!l) { if (errbuf) snprintf(errbuf, errsz, "out of memory"); return NULL; }
 l->backend = backend;
 l->done = done;
 l->ud = ud;
 if (backend == WPE_AI_OPENAI)
  ai_make_path(backend, "/models", l->path, sizeof l->path);
 else
  ai_make_path(backend, "/api/tags", l->path, sizeof l->path);
 l->nh = ai_headers(backend, hdrs, AI_LIST_HEADERS_MAX);
 hdrs[l->nh] = NULL;
 if (errbuf && errsz) errbuf[0] = '\0';
 l->get = wpe_http_get_start(e_ai_endpoint, l->path, (const char *const *)hdrs,
                             WPE_AI_LIST_DEADLINE_MS, 0, ai_listing_got, l,
                             errbuf, errsz);
 for (i = 0; i < l->nh; i++) free(hdrs[i]);
 if (!l->get) {
  ai_listing_trace(l->path, -1, 0, l->nh, errbuf, NULL);
  free(l);
  return NULL;
 }
 return l;
}

void wpe_ai_list_models_cancel(wpe_ai_listing *l)
{
 if (!l) return;
 wpe_http_get_cancel(l->get);
 free(l);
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

struct wpe_ai_stream {
 int             backend;
 wpe_http_conn   conn;
 wpe_http_stream hs;
 int             done;
 int             eof;
 int             is_subproc;   /* claudecli: read a child pipe, not a socket   */
 WpeChild        child;        /* the claude CLI, on the children's owner      */
 int             out_fd;       /* child stdout (subprocess transport)          */
 int             had_error;    /* backend reported a failure, not a real reply */
 char           *err_msg;      /* error text from an in-stream {"error":...} event
                                  (HTTP 200 + SSE error, as a failing bridge sends) */
 /* Ollama reasoning models (qwen3, deepseek-r1) stream their chain of thought
    in a separate "thinking" field and can finish a turn with "content" empty.
    We render content only, so accumulate thinking as a fallback and, if the
    turn produced no content at all, hand the thinking over as the reply -- so a
    "thought but did not answer" turn is never shown as blank. */
 char           *think;
 size_t          think_len, think_cap;
 int             got_content;  /* the turn emitted at least one content delta   */
 int             think_used;   /* the thinking fallback was already handed over  */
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
 char           *transport_err; /* why the open or the wait failed, or NULL     */
 int             abandoned;    /* the editor could not watch it: pump fails    */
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
/* Room for the CLI's argument vector.  The longest build today is 17 words
   (claude -p --output-format json, --model m, --resume r, the three words of
   --allowedTools with the web on, and the six of the text-only deny list);
   the isolation flags a later pass adds to the CLI's line (a project-only
   setting source, no MCP, no slash commands) bring six more, and the list
   ends with NULL.  The rest is margin. */
#define AI_CLI_WORDS_LONGEST 17
#define AI_CLI_ISOLATION_WORDS 6
#define AI_CLI_ARGV_MAX 40
_Static_assert(AI_CLI_ARGV_MAX > AI_CLI_WORDS_LONGEST + AI_CLI_ISOLATION_WORDS + 1,
               "the CLI's argument vector must hold the longest build, the isolation flags and the NULL");

/**
 * ai_claudecli_argv - The command line of one `claude -p` request.
 * @argv: receives the words, NULL-terminated; room for AI_CLI_ARGV_MAX.
 *
 * Built before the start, so the child only executes it.
 */
static void ai_claudecli_argv(char **argv)
{
  int a = 0, web_on;
  argv[a++] = "claude";
  argv[a++] = "-p";
  argv[a++] = "--output-format";
  argv[a++] = "json";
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
   argv[a++] = "Write"; argv[a++] = "Edit"; argv[a++] = "MultiEdit";
   argv[a++] = "NotebookEdit"; argv[a++] = "Bash";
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

/* Spawn `claude -p --output-format json`, feeding the prompt on stdin and
 * reading the single JSON result off the child's stdout.  Uses the user's own
 * Claude Code login -- no API key, no extra dependency. */
static int ai_claudecli_open(struct wpe_ai_stream *st, const wpe_ai_req *req)
{
 char *argv[AI_CLI_ARGV_MAX];
 char *prompt = ai_flatten_prompt(req);

 st->is_subproc = 1;                  /* freed as a CLI stream from here on */
 st->out_fd = WPE_CHILD_NO_FD;
 if (!prompt) return -1;
 ai_claudecli_argv(argv);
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
 return 0;
}

/* Parse the `claude -p --output-format json` object: the reply is in .result. */
static void ai_parse_claudecli(const char *body, char **delta, int *had_error)
{
 struct json_object *o, *r, *ie;
 *delta = NULL;
 if (had_error) *had_error = 0;
 o = json_tokener_parse(body ? body : "");
 /* No JSON at all means the CLI failed before producing a result envelope
    (crash, or a bare error line): a failure, never file content. */
 if (!o) {
  *delta = ai_strdup("[claude-cli produced no output]");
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
 * ai_mock_hold_wait - Wait for the test's writer on the hold's fifo, unless
 * the editor is asked to end.
 * @fd: the fifo, opened for reading without blocking.
 *
 * A held editor still ends on SIGTERM or SIGHUP: the wait watches the
 * end-request pipe beside the fifo, so the signal wakes it at once and the fd
 * loop then saves and ends.  A signal that interrupts the poll (a resize) is
 * no end and the wait goes on.  The writer's open and close is what releases
 * the hold; nothing here waits for a time.
 */
static void ai_mock_hold_wait(int fd)
{
 struct pollfd p[2];
 nfds_t n = 1;
 int rc;

 p[0].fd = fd;
 p[0].events = POLLIN;
 if (wpe_end_wake_fd() >= 0) {
  p[1].fd = wpe_end_wake_fd();
  p[1].events = POLLIN;
  n = 2;
 }
 do {
  if (wpe_end_requested())
   return;
  rc = poll(p, n, -1);
 } while (rc < 0 && errno == EINTR);
}

/**
 * wpe_ai_mock_hold - Let a test hold the editor at a named point.
 * @point: where the editor is ("review", "approve", "write"), a string
 * literal: it is kept to hold each point once.
 *
 * With the test backend, and $XWPE_AI_MOCK_HOLD set to "<point>=<fifo>",
 * the editor stops once at that point until the test opens the named fifo
 * for writing.  The trace says "mock hold <point>" first, so the test knows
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
 int fd, slot;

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
 fd = open(spec + plen + 1, O_RDONLY | O_NONBLOCK);
 if (fd < 0)
  return;
 ai_mock_hold_wait(fd);
 close(fd);
}

/**
 * ai_mock_reply_file - The test backend's whole HTTP response in a file.
 * @resp: the response.
 *
 * A file the editor reads like a socket that has everything at once.
 * Return: the descriptor, positioned at the start, or -1.
 */
static int ai_mock_reply_file(const char *resp)
{
 char tmpl[] = "/tmp/xwpe_ai_mockXXXXXX";
 int fd = mkstemp(tmpl);
 if (fd < 0) return -1;
 unlink(tmpl);
 if (write(fd, resp, strlen(resp)) < 0) { close(fd); return -1; }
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

static int ai_mock_open(struct wpe_ai_stream *st)
{
 char *reply = ai_mock_segment();
 struct json_object *o, *m;
 const char *body1;
 char *resp;
 size_t need;
 int fd;

 if (!reply) return -1;
 o = json_object_new_object();
 m = json_object_new_object();
 json_object_object_add(m, "role", json_object_new_string("assistant"));
 json_object_object_add(m, "content", json_object_new_string(reply));
 free(reply);                                 /* json_object copied it */
 json_object_object_add(o, "message", m);
 json_object_object_add(o, "done", json_object_new_boolean(0));
 body1 = json_object_to_json_string_ext(o, JSON_C_TO_STRING_PLAIN);

 need = strlen(body1) + 128;
 resp = malloc(need);
 if (!resp) { json_object_put(o); return -1; }
 snprintf(resp, need,
          "HTTP/1.1 200 OK\r\nContent-Type: application/x-ndjson\r\n\r\n"
          "%s\n{\"done\":true}\n", body1);
 json_object_put(o);

 memset(&st->conn, 0, sizeof st->conn);
 st->conn.is_tls = 0;
 strncpy(st->conn.host, "mock", sizeof st->conn.host - 1);
 wpe_http_stream_init(&st->hs);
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
      !strncmp(req->msgs[i].content, AI_MOCK_TOOL_RESULT_HEAD, sizeof AI_MOCK_TOOL_RESULT_HEAD - 1))
   n++;
 return n;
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

wpe_ai_stream *wpe_ai_stream_start(const wpe_ai_req *req, char *errbuf, size_t errsz)
{
 struct wpe_ai_stream *st = calloc(1, sizeof *st);
 if (!st) { if (errbuf) snprintf(errbuf, errsz, "out of memory"); return NULL; }
 st->backend = e_ai_backend;
 st->mock_hold = -1;
 st->mock_timer = WPE_TIMER_NONE;

 if (st->backend == WPE_AI_MOCK) {
  if (ai_mock_open(st) != 0) {
   if (errbuf) snprintf(errbuf, errsz, "mock backend setup failed");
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
   if (errbuf) snprintf(errbuf, errsz, "could not start the claude CLI");
   wpe_ai_stream_free(st);
   return NULL;
  }
  wpe_ai_trace("stream start backend=claudecli");
  return st;
 }

 if (ai_stream_open_http(st, req, errbuf, errsz) != 0) {
  ai_stream_drop_request(st);
  wpe_http_close(&st->conn);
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
 * ai_stream_overdue - Must the request end now for lack of progress?
 * @st: an HTTP stream.
 *
 * The connect is bounded by the reachability deadline, a send by the time
 * the socket may go without taking a byte, and the wait before the first
 * byte of the answer by AIAnswerTimeout.  Once the answer streams, a slow
 * model may take its time between tokens, and Esc is the user's say.
 * Return: 1 when the request must end now.
 */
static int ai_stream_overdue(const struct wpe_ai_stream *st)
{
 long now;
 if (st->is_subproc || st->eof || st->hs.raw_len > 0)
  return 0;
 now = wpe_http_now_ms();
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
 if (rc == WPE_HTTP_SEND_DONE)
  st->sending = 0;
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
 char path[600];
 int rc;
 st->req_nh = ai_headers(st->backend, st->req_hdrs, AI_STREAM_MAX_HEADERS);
 st->req_body = ai_build_body(st->backend, req);
 ai_chat_path(st->backend, path, sizeof path);
 st->req_path = ai_strdup(path);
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
 * ai_stream_advance_open - Take the open one step further on a wake-up.
 * @st: a stream still opening.
 *
 * Return: 0 (still opening, or open and the request sent), -1 on failure
 * with the reason kept for the user.
 */
static int ai_stream_advance_open(struct wpe_ai_stream *st)
{
 char why[AI_STREAM_WHY_MAX];
 int rc, connecting = (st->conn.phase == WPE_HTTP_PHASE_CONNECT);
 why[0] = '\0';
 rc = wpe_http_open_step(&st->conn, why, sizeof why);
 if (rc == WPE_HTTP_OPEN_FAILED && connecting && why[0])
  ai_unreachable_hint(st->backend, why, sizeof why);
 if (rc == WPE_HTTP_OPEN_FAILED)
  return ai_stream_fail(st, why[0] ? why : "connection failed");
 if (rc == WPE_HTTP_OPEN_READY && ai_stream_send_request(st) != 0)
  return ai_stream_fail(st, "request failed");
 return 0;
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
char *wpe_ai_stream_error_message(wpe_ai_stream *st)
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
    snprintf(buf, sizeof buf, "%s", json_object_get_string(msg));
    json_object_put(o);
    return ai_strdup(buf);
   }
   json_object_put(o);
  }
 }
 snprintf(buf, sizeof buf, "server error (HTTP %d)", status);
 return ai_strdup(buf);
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
 if (!st->think || !st->think_len) return;
 if (cb) cb(st->think, ud);
 st->think_used = 1;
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
 if (st->is_subproc) {                        /* claudecli: read the child pipe */
  for (;;) {
   ssize_t r = read(st->out_fd, buf, sizeof buf);
   if (r > 0) { wpe_http_stream_push(&st->hs, buf, (size_t)r); }
   else if (r == 0) { st->eof = 1; wpe_http_stream_eof(&st->hs); break; }
   else {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
    st->eof = 1; wpe_http_stream_eof(&st->hs); break;
   }
  }
  if (st->eof && !st->done) {                 /* whole reply in; parse .result */
   char *delta = NULL;
   ai_parse_claudecli(st->hs.body ? st->hs.body : "", &delta, &st->had_error);
   if (delta) { if (*delta && cb) cb(delta, ud); free(delta); }
   st->done = 1;
  }
  *done = st->done;
  return 0;
 }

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
  if (r > 0) { if (wpe_http_stream_push(&st->hs, buf, (size_t)r) < 0) return -1; }
  else if (r == 0) break;                    /* nothing more available now   */
  else { st->eof = 1; wpe_http_stream_eof(&st->hs); break; }  /* EOF/error    */
 }
 while (wpe_http_stream_next_line(&st->hs, &line, &llen)) {
  char *delta = NULL, *think = NULL;
  int d = 0;
  ai_parse_line(st->backend, line, llen, &delta, &think, &d);
  if (!st->err_msg) {                          /* an in-stream error event (HTTP 200) */
   char *em = ai_line_error_message(st->backend, line);
   if (em) { st->err_msg = em; st->had_error = 1; }
  }
  if (delta) { if (*delta) { st->got_content = 1; if (cb) cb(delta, ud); } free(delta); }
  if (think) {                                /* stash chain-of-thought as a fallback */
   size_t tl = strlen(think);
   if (tl) {
    size_t need = st->think_len + tl + 1;
    if (need > st->think_cap) {
     size_t nc = st->think_cap ? st->think_cap : 256;
     char *np;
     while (need > nc) nc *= 2;
     np = realloc(st->think, nc);
     if (np) { st->think = np; st->think_cap = nc; }
    }
    if (st->think_cap >= need) { memcpy(st->think + st->think_len, think, tl + 1); st->think_len += tl; }
   }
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
 if (complete) ai_stream_hand_over_thinking(st, cb, ud);
 *done = complete;
 return 0;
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
 * nobody reads.  One that already ended needs nothing.
 */
static void ai_stream_end_child(struct wpe_ai_stream *st)
{
 if (!st->is_subproc) return;
 wpe_child_end_detached(&st->child, SIGTERM);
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
 free(st->err_msg);
 free(st);
}

#endif /* WPE_AI */

/* Keep this a non-empty translation unit for ISO C when WPE_AI is off. */
typedef int wpe_ai_core_translation_unit;
