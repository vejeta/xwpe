/* we_ai_ui.c - AI assistant UI: the docked chat pane, the prompt input, and the
 * asynchronous token streaming driven off the editor's fd-loop.  The inline
 * diff/preview (Edit mode) and the agent approval prompt live here too.
 * Compiled only under --enable-ai (WPE_AI). */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef WPE_AI

#include "messages.h"
#include "edit.h"
#include "we_rowread.h"
#include "WeExpArr.h"
#include "progr.h"
#include "we_fdloop.h"
#include "we_buffer.h"
#include "we_lineend.h"
#include "we_ai.h"
#include "we_ai_path.h"
#include "we_ai_ckfolder.h"
#include "we_ai_box.h"
#include "we_fit.h"
#include "we_read.h"
#include "we_ai_host.h"
#include "we_ai_wait.h"
#include "we_ai_opgen.h"
#include "we_startcmd.h"
#include "we_ai_step.h"
#include "we_ai_budget.h"
#include "we_ai_loop.h"
#include "we_ai_toolcall.h"
#include "we_ai_taint.h"
#include "we_ai_toolread.h"
#include "we_contain.h"
#include "we_waitline.h"
#include "we_pmsg.h"
#include "we_layout.h"
#include "we_page.h"       /* the rows a page step moves */
#include "we_platform.h"   /* WPE_STAT_MTIM: a file's times under every system */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <poll.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>
#include <limits.h>

#define AI_CTX_MAX   16000     /* cap the current-file context we send        */
/* The bytes one request may hold, in the input row, the composer and the
   prompt field alike: room for a pasted function or a log excerpt.  A buffer
   that holds a request is AI_PROMPT_BUF, the limit plus its terminator. */
#define AI_PROMPT_MAX 32768
/* Room for a server named as "host:port", brackets included. */
#define AI_UI_PEER_MAX 300
#define AI_PROMPT_BUF (AI_PROMPT_MAX + 1)

/* A UTF-8 continuation byte is 10xxxxxx: it adds to the character before it
   and takes no column of its own. */
#define AI_UTF8_CONT_MASK 0xC0
#define AI_UTF8_CONT_BITS 0x80

/**
 * ai_utf8_continues - Is byte @c the continuation of a multibyte character?
 *
 * The pane counts columns and the input row steps the caret by this, so an
 * accented or CJK character wraps, moves and deletes as one character and
 * never leaves half of itself behind.
 */
static int ai_utf8_continues(char c)
{
 return ((unsigned char)c & AI_UTF8_CONT_MASK) == AI_UTF8_CONT_BITS;
}

/* ----- one active chat at a time (MVP) ----------------------------------- */
struct ai_async_op;                 /* the background task a chat turn runs as */
typedef struct {
 wpe_ai_stream *st;
 FENSTER       *ref;           /* anchor window (gives us cn = ref->ed)        */
 struct ai_async_op *op;       /* the task that makes this turn "busy": Esc
                                  cancels it, a second question queues behind
                                  it, the heartbeat spins its waiting line     */
 char          *pending;       /* incomplete trailing line being streamed      */
 size_t         plen, pcap;
 char          *full;          /* whole reply so far (for the session log)     */
 size_t         flen, fcap;
 int            fd;
 int            active;
 int            started;       /* a fresh reply line has been opened under "AI:" */
 int            turns;         /* read-only tool turns taken before answering    */
 int            decided;       /* what this turn's reply is (enum ai_reply_kind) */
 int            hide_tool;     /* a TOOL line begun after a preamble is being
                                  hidden: show its dim status, not the raw line   */
 int            fell_back;     /* this chat already retried with the fallback model */
 size_t         shown;         /* bytes of `full` already painted (decided==1)   */
 int            web_declined;  /* the user answered the web notice with "not now":
                                  this question does not ask again              */
 char          *sources;       /* the URLs this question's web tools read, for
                                  the "sources:" line that ends the answer     */
 size_t         srclen, srccap;
} ai_chat_session;

#define AI_CHAT_MAX_TOOL_TURNS 6   /* cap chat's read-only investigation loop */
#define AI_REPLY_PREFIX "AI: "     /* speaker label kept on the reply's first line */
/* The waiting line of a chat turn.  The shared heartbeat appends the spinner
   glyph, the seconds and "(Esc cancels)" to it while nothing has been painted
   in its place yet; the text itself stays what the tests look for. */
#define AI_CHAT_WAIT_LABEL AI_REPLY_PREFIX "(gathering the answer...)"
/* The chat's own word for a peer that hung up without saying anything. */
#define AI_CHAT_TRANSPORT_LINE "[AI: transport error]"
#define AI_OP_FAILURE_LINE_MAX 480      /* a task's failure line: label, host:port, reason */
#define AI_LISTING_LINE_MAX    400      /* the model listing's waiting line or its reason   */
/* What the session keeps after a reply an error cut short: the partial text,
   then this note with the server's reason. */
#define AI_CHAT_CUT_NOTE_FMT   "\n[the answer was cut by an error: %s]"
/* The line that names a saved model the backend cannot use. */
#define AI_DROPPED_MODEL_FMT     "[AI] model %s is not %s's; using %s"
#define AI_DROPPED_MODEL_DEFAULT "the backend's default"
/* Build & fix with no makefile and no syntax check for the file's type.  The
   line states both facts; the compiler table may well list the language (it
   does for Python), so it does not send the user to Options > Compiler. */
#define AI_FIX_BUILD_NONE_FMT \
  "[fix-build] no build command for %s: no makefile here, and only C and C++ have a syntax check"
#define AI_LISTING_BOX_ROWS    3        /* the waiting box: frame, one line, frame          */
#define AI_LISTING_BOX_FRAME   2        /* the waiting box's left and right frame columns   */

/* What the painter has made of this turn's reply so far. */
enum ai_reply_kind {
 AI_REPLY_UNDECIDED = 0,  /* too few bytes to tell yet                        */
 AI_REPLY_ANSWER,         /* an answer: stream it                             */
 AI_REPLY_TOOL            /* a TOOL investigation: shown as a dim status, the
                             raw protocol line is NOT echoed as "AI:"         */
};
/* The room the dim status line that stands in for a tool line gets; the
   marker itself belongs to we_ai_toolcall.c. */
#define AI_TOOL_STATUS_MAX 640
/* The session-log line a tool's output is fed back under. */
#define AI_TOOL_RESULT_HEAD WPE_AI_TOOL_RESULT_HEAD
/* First sizes of the reply buffers; each doubles when it fills. */
#define AI_FULL_FIRST    512
#define AI_PENDING_FIRST 256
/* Room for a one-line note that quotes the server's error text. */
#define AI_CHAT_NOTE_MAX 440

static ai_chat_session *g_ai_chat = NULL;

/* The line every entry point writes when the assistant is switched off: the
   box that turns it on lives in Options > AI. */
#define AI_OFF_LINE "AI assistant is off - enable it in Options > AI " \
                    "(the \"Enable AI assistant\" box), then press Alt-A again."

/* ----- who wrote each pane line ----------------------------------------------
 * The pane tells who wrote a line by its colour, from the colour scheme, with
 * the prefix ("You:", "AI:", "[agent]", ">> ") as the second cue.  The code
 * that writes a line names its role, and the role is kept per line here, so
 * the painter never guesses from the text and the colours survive every
 * repaint under every backend.  The assistant's own text paints in the editor
 * text colour and needs no entry of its own. */
enum ai_role {
 AI_ROLE_ASSISTANT = 0,  /* "AI: ..." and the reply: the editor text entry   */
 AI_ROLE_USER,           /* "You: ..." and its continuation rows             */
 AI_ROLE_MACHINERY,      /* "[agent] ...", "[AI edit] ...", "[AI] ...", headers */
 AI_ROLE_ATTENTION,      /* ">> ...": a key is awaited                        */
 AI_ROLE_ERROR           /* "AI: error: ...", transport and backend errors   */
};

/* One byte per pane row: the writer's role in the low bits and, above them,
 * whether the row CONTINUES the previous row's logical line.  The transcript
 * is the list of logical lines; the buffer rows are its rendering at the
 * pane's current width, so a row split off by the wrapper is marked here and
 * can be joined back when the width changes (see ai_pane_reflow). */
#define AI_ROW_ROLE_MASK  0x0F
#define AI_ROW_CONTINUES  0x10
#define AI_ROW_QUESTION   0x20   /* the first row of an approval question */
static unsigned char *g_ai_roles = NULL;   /* one role per pane line          */
static int g_ai_roles_n = 0;               /* lines the table covers          */
static int g_ai_roles_cap = 0;
/* The width the transcript rows were last laid out at; the paint re-wraps
 * them when the pane's width differs (a build opened Messages beside the
 * pane, a resize, Messages closed again). */
#define AI_ROWS_WIDTH_UNKNOWN 0
static int g_ai_rows_width = AI_ROWS_WIDTH_UNKNOWN;
/* The stream line was left at the old width because a task was rewriting it
 * in place; it is re-wrapped at the first paint after the task ends. */
static int g_ai_rows_live_stale = 0;
/* A row longer than the width was written whole (a final status on the
 * stream row, a header): the next paint with no task running wraps it. */
static int g_ai_rows_unwrapped = 0;

/**
 * ai_roles_reserve - Make room for `n` roles.  Return: 1 on success.
 */
static int ai_roles_reserve(int n)
{
 unsigned char *grown;
 int cap = g_ai_roles_cap ? g_ai_roles_cap : 64;
 if (n <= g_ai_roles_cap) return 1;
 while (cap < n) cap *= 2;
 grown = realloc(g_ai_roles, (size_t)cap);
 if (!grown) return 0;
 g_ai_roles = grown;
 g_ai_roles_cap = cap;
 return 1;
}

/**
 * ai_roles_sync - Make the table as long as the pane buffer.
 * @b: the pane buffer.
 *
 * Lines the table does not know (rows added at the end: the input row, a
 * fresh buffer's first line) count as the assistant's; rows removed at the
 * end drop their role.  Every writer calls this after it changed the buffer,
 * so the table and the buffer never disagree for long.
 */
static void ai_roles_sync(BUFFER *b)
{
 int n = b->mxlines;
 if (n < 0) n = 0;
 if (!ai_roles_reserve(n)) return;
 while (g_ai_roles_n < n)
  g_ai_roles[g_ai_roles_n++] = AI_ROLE_ASSISTANT;
 g_ai_roles_n = n;
}

/**
 * ai_roles_insert - `n` lines were inserted at `at`: record who wrote them.
 * @b: the pane buffer, already holding the new lines.
 * @at: the index of the first new line.
 * @n: how many.
 * @role: the writer.
 */
static void ai_roles_insert(BUFFER *b, int at, int n, int role)
{
 int before = b->mxlines - n, i;
 if (before < 0) before = 0;
 if (!ai_roles_reserve(b->mxlines)) return;
 while (g_ai_roles_n < before)
  g_ai_roles[g_ai_roles_n++] = AI_ROLE_ASSISTANT;
 g_ai_roles_n = before;
 if (at < 0) at = 0;
 if (at > g_ai_roles_n) at = g_ai_roles_n;
 memmove(g_ai_roles + at + n, g_ai_roles + at, (size_t)(g_ai_roles_n - at));
 for (i = 0; i < n; i++)
  g_ai_roles[at + i] = (unsigned char)role;
 g_ai_roles_n += n;
}

/**
 * ai_roles_remove - `n` lines were removed at `at`: their roles go with them.
 * @b: the pane buffer, already without the lines.
 * @at: the index of the first removed line.
 * @n: how many.
 *
 * A buffer emptied by the removal keeps the one empty row the owner leaves,
 * which the table covers as the assistant's, like every row it did not see.
 */
static void ai_roles_remove(BUFFER *b, int at, int n)
{
 if (at >= 0 && at < g_ai_roles_n) {
  if (n > g_ai_roles_n - at) n = g_ai_roles_n - at;
  if (g_ai_roles_n - at - n > 0)
   memmove(g_ai_roles + at, g_ai_roles + at + n, (size_t)(g_ai_roles_n - at - n));
  g_ai_roles_n -= n;
 }
 ai_roles_sync(b);
}

/**
 * ai_roles_set - Change who wrote line `y` (a line rewritten in place).
 */
static void ai_roles_set(BUFFER *b, int y, int role)
{
 ai_roles_sync(b);
 if (y >= 0 && y < g_ai_roles_n)
  g_ai_roles[y] = (unsigned char)((g_ai_roles[y] & ~AI_ROW_ROLE_MASK) | role);
}

/**
 * ai_row_continues - Does row `y` continue the previous row's logical line?
 *
 * A row the wrapper split off a long line says so here, so a narrowed or
 * widened pane can join the line back and wrap it again, and a copy of the
 * rows yields the one line the model wrote.
 */
static int ai_row_continues(int y)
{
 if (y <= 0 || y >= g_ai_roles_n) return 0;
 return (g_ai_roles[y] & AI_ROW_CONTINUES) != 0;
}

/**
 * ai_pane_row_continues_below - Row `y` goes on in the row under it.
 * @b: the pane buffer.
 * @y: the row that was cut by the wrapper.
 *
 * The row loses its line-end marker, the way the editor stores its own
 * soft-wrapped long lines, so the block copy and the OS clipboard join it
 * with the next row instead of handing the user two lines for one.
 */
static void ai_pane_row_continues_below(BUFFER *b, int y)
{
 int len = wpe_row_len(b, y);

 if (!wpe_row_stored(b, y)) return;
 b->bf[y].s[len] = '\0';
 b->bf[y].nrc = len;
}

/**
 * ai_pane_mark_continuation - Row `y` continues the row above it.
 * @b: the pane buffer.
 * @y: the row the wrapper split off.
 *
 * Both halves of the record are set together: the flag the reflow reads and
 * the missing line-end marker the copy path reads, so the two never disagree.
 */
static void ai_pane_mark_continuation(BUFFER *b, int y)
{
 ai_roles_sync(b);
 if (y <= 0 || y >= g_ai_roles_n) return;
 g_ai_roles[y] |= AI_ROW_CONTINUES;
 ai_pane_row_continues_below(b, y - 1);
}

/**
 * ai_roles_set_appended - Lines were appended from index `from` on: record
 * their writer.
 */
static void ai_roles_set_appended(BUFFER *b, int from, int role)
{
 int y;
 ai_roles_sync(b);
 for (y = from; y < g_ai_roles_n; y++)
  g_ai_roles[y] = (unsigned char)role;
}

/**
 * ai_roles_forget - The pane is gone: so is every role.
 */
static void ai_roles_forget(void)
{
 g_ai_roles_n = 0;
 g_ai_rows_width = AI_ROWS_WIDTH_UNKNOWN;
 g_ai_rows_live_stale = 0;
 g_ai_rows_unwrapped = 0;
}

static int ai_pane_text_cols(const char *text);

/**
 * ai_pane_note_unwrapped - A row was written whole, without the wrapper.
 * @text: the row's text.
 *
 * The stream row's final texts (a tool status, "reply ready", an error) and
 * the lines written straight into the transcript do not pass the wrapper.
 * When such a row is wider than the pane it is noted here, so the next paint
 * with no task rewriting the row wraps it like every other line, and the
 * user reads it whole.  The row is measured in the columns the painter draws
 * (ai_pane_text_cols), never in its bytes: a row of tabs is a few bytes and
 * runs past the pane's edge, and a row of letters above ASCII is many bytes
 * and fits it.
 */
static void ai_pane_note_unwrapped(const char *text)
{
 if (ai_pane_text_cols(text) > g_ai_rows_width)
  g_ai_rows_unwrapped = 1;
}

/**
 * ai_role_of - Who wrote line `y`; the assistant when unknown.
 */
static int ai_role_of(int y)
{
 if (y < 0 || y >= g_ai_roles_n) return AI_ROLE_ASSISTANT;
 return g_ai_roles[y] & AI_ROW_ROLE_MASK;
}

/**
 * ai_is_pane - Is this window the AI pane?
 */
static int ai_is_pane(const FENSTER *f)
{
 return f && e_window_pane(f) == WPE_PANE_ASSISTANT;
}

/**
 * ai_role_attr - The scheme colour a role paints in.
 * @wf: the pane (its colour scheme).
 * @role: the writer.
 * @base: the editor text colour, for the assistant.
 *
 * The scheme entries are the user's to change in Options > Colors or in
 * xwperc; a monochrome scheme holds attribute bits in the same slots.
 */
static int ai_role_attr(const FENSTER *wf, int role, int base)
{
 if (role == AI_ROLE_USER) return wf->fb->aiu.fb;
 if (role == AI_ROLE_MACHINERY) return wf->fb->aim.fb;
 if (role == AI_ROLE_ATTENTION) return wf->fb->aia.fb;
 if (role == AI_ROLE_ERROR) return wf->fb->aie.fb;
 return base;
}

/**
 * wpe_ai_pane_line_attr - The colour the row painter paints line `y` in.
 * @f: the window being painted.
 * @y: the buffer line.
 * @base: the editor text colour.
 *
 * Called from the shared row painter for every window, so the pane's roles
 * show on the terminal, X11 and Wayland alike and on every repaint (a menu
 * closing, a window switch, a resize); other windows get `base` back.
 */
int wpe_ai_pane_line_attr(FENSTER *f, int y, int base)
{
 if (!ai_is_pane(f)) return base;
 return ai_role_attr(f, ai_role_of(y), base);
}

/* Chat "focus mode": the pane keeps a live "> " input row as its LAST line, and
 * the streamed reply is inserted ABOVE that row, so the conversation reads down
 * the window with a fixed input at the bottom (like a modern chat).  The input
 * row is an ordinary buffer line, so every backend paints it for free.  While
 * focus mode is on, the whole-line and streaming pane writers target the line
 * ABOVE the input row instead of the last line. */
static int  g_ai_chat_focus = 0;
static char g_ai_input[AI_PROMPT_BUF];  /* may hold '\n' -- a multi-line prompt   */
static int  g_ai_input_len = 0;
static int  g_ai_input_rows = 0;        /* pane lines the input region occupies    */
static int  g_ai_input_pos = 0;         /* caret byte offset within g_ai_input     */
static int  g_ai_scroll_lock = 0;       /* user scrolled up: hold the view there   */
static FENSTER *g_ai_chat_pane = NULL;  /* the armed chat pane (NULL = no chat)     */
static int  g_ai_home_edt = -1;         /* window to refocus when the chat closes   */
/* The input region's prefix: "> " on its first row, blanks of the same width
   under it, so a multi-line prompt aligns under its first line. */
#define AI_INPUT_PROMPT     "> "
#define AI_INPUT_INDENT     "  "
#define AI_INPUT_PREFIX_LEN 2

/**
 * ai_stream_y - The pane row the reply streams into.
 * @wf: the pane.
 *
 * The last row normally, or the row just above the input region when the
 * chat owns the bottom rows: the reply grows above the "> " row, never
 * over it.
 */
static int ai_stream_y(FENSTER *wf)
{
 int y = e_window_text(wf)->mxlines - 1;
 if (g_ai_chat_focus) y -= g_ai_input_rows;
 if (y < 0) y = 0;
 return y;
}

/**
 * ai_chat_buf_reserve - Make @buf hold @need bytes, doubling from @first.
 * @cap: the buffer's present size, updated.
 *
 * Return: 1 when the room is there, 0 when memory ran out and the buffer is
 * as it was.  The reply text and the stream line both grow through here, so
 * a long answer never stops short of the pane for want of room.
 */
static int ai_chat_buf_reserve(char **buf, size_t *cap, size_t need, size_t first)
{
 size_t nc = *cap;
 char *nb;
 if (need <= nc)
  return 1;
 if (nc == 0)
  nc = first;
 while (need > nc)
  nc *= 2;
 nb = realloc(*buf, nc);
 if (!nb)
  return 0;
 *buf = nb;
 *cap = nc;
 return 1;
}

/**
 * ai_chat_set_pending - Seed the stream line with @seed.
 * @s: the chat starting a turn.
 *
 * The reply keeps its "AI: " speaker label on its first line while tokens
 * append after it, instead of the label sitting alone on a line above the
 * answer.
 */
static void ai_chat_set_pending(ai_chat_session *s, const char *seed)
{
 size_t n = strlen(seed);
 if (!ai_chat_buf_reserve(&s->pending, &s->pcap, n + 1, AI_PENDING_FIRST))
  return;
 memcpy(s->pending, seed, n + 1);
 s->plen = n;
}

/* read-only tool helpers (defined in the Agent section) + the turn starter */
static char *ai_tool_run_read(FENSTER *f, const char *tool, const char *arg);
static void ai_taint_note_file(const char *path);
static char *ai_tool_error_alloc(const char *reason);
/* A tool's command runs on the loop like a web tool's page: the step answers
   AI_STEP_WAITS and the task named by ai_page_owner goes on when it is done. */
static int   ai_page_owner(struct ai_async_op *op,
                           void (*done)(struct ai_async_op *op, char *result,
                                        const char *tool, const char *arg),
                           const char *tool, const char *arg);
static char *ai_page_no_memory(void);
static void  ai_page_forget(void);
/* What the model reads when the editor had no memory to keep its request. */
#define AI_PAGE_NO_MEMORY "out of memory: the tool was not run, send the line again"
static enum ai_tool_step ai_tool_command_start(const char *cmd, int report_timeout,
                                               int with_git, char **text);

/* A command the model marks as git work starts with this word; the marker is
   what the tool's single argument carries of the flag, and it is removed
   before the user is asked about the command. */
#define AI_TOOL_GIT_MARK "[git] "

/**
 * ai_tool_git_flag - Is the command marked as git work? Removes the mark.
 * @arg: the command as the model wrote it; moved past the mark.
 * Return: 1 when it was marked: its sandbox then lets git write its own data
 * (a commit, a branch, a fetch) while hooks and config stay read-only.
 */
static int ai_tool_git_flag(const char **arg)
{
 size_t n = strlen(AI_TOOL_GIT_MARK);

 if (strncmp(*arg, AI_TOOL_GIT_MARK, n) != 0)
  return 0;
 *arg += n;
 return 1;
}
static void  ai_page_set_note(char *note);
static int   ai_scope_read_gate(FENSTER *f, const char *tool, const char *arg, char **refusal);
static char *ai_scope_skipped_note(const char *tool, const char *arg);
static void  ai_chat_command_done(struct ai_async_op *op, char *result,
                                  const char *tool, const char *arg);
static void  ai_chat_next_turn(ai_chat_session *s);
static enum ai_tool_step ai_chat_tool_result(ai_chat_session *s, const char *reply,
                                             char **text);
/* The chat's web tools and its refusals live with the agent's web tools,
   which they call; the sources line ends an answer that used them. */
static enum ai_tool_step ai_chat_run_web_tool(ai_chat_session *s, const char *tool,
                                              const char *arg, char **text);
static char *ai_chat_refuse_tool(FENSTER *f, const char *tool, const char *lead,
                                 const char *why);
static void  ai_chat_stream_put_down(ai_chat_session *s);
static void  ai_chat_go_on_with_tool_result(ai_chat_session *s, char *tr);
static int   ai_conv_end_if_stop_asked(struct ai_async_op *op);
static void ai_chat_show_sources(ai_chat_session *s);
static FENSTER *ai_pane_win(FENSTER *f);
static void  ai_tr_line(FENSTER *wf, const char *str, int role);
static void  ai_pane_paint(FENSTER *wf);
static void  ai_pane_set_line(FENSTER *wf, int y, const char *text);

static int ai_pane_width(FENSTER *wf);          /* defined below */
static void ai_pane_reflow(FENSTER *wf);        /* defined below */
static void ai_pane_note_question_head(FENSTER *wf, int head);   /* defined below */
/* Columns the pane wraps reply text to, at most: a readable prose measure even
 * when the pane is much wider (long unbroken lines of prose are hard to read --
 * editors and chat UIs cap the measure rather than fill the whole width). */
#define AI_PANE_MAX_COLS 80

/* The chat turn as a background task (defined with the task machinery below,
   which its functions need the shape of): registration, the waiting line the
   heartbeat spins, the end of a turn, and the queue a second request joins. */
static void ai_chat_op_begin(ai_chat_session *s);
static void ai_chat_turn_over(ai_chat_session *s);
static void ai_placement_ask(FENSTER *f);
static void ai_chat_wait_begin(ai_chat_session *s);
static void ai_chat_wait_end(ai_chat_session *s);
static void ai_enqueue(FENSTER *f, void (*launch)(FENSTER *, const char *),
                       const char *goal);

/* How a task is started: the window it belongs to and the user's goal.  The
 * queue, and a task that had to wait for its check, start it again this way. */
typedef void (*ai_launch_fn)(FENSTER *f, const char *goal);

/* How a task words what stops it before it starts. */
typedef struct {
 const char *unavailable;   /* before "the server is not there"   */
 const char *lead;          /* before "no model"                  */
 const char *none;          /* "no model" when nothing says why   */
} ai_ready_words;

static const ai_ready_words ai_ready_words_task = { "", "", "no model set" };
static const ai_ready_words ai_ready_words_chat =
 { "[AI unavailable] ", "[AI] ", "no model set (set AIModel)" };

/* The check before a task: is the server there, has the session a model
   (below)?  What it says about a task that wants to start: */
#define AI_READY_NEVER (-1)   /* it cannot start: the reason is in the pane     */
#define AI_READY_LATER   0    /* the check waits on the loop; the task starts then */
#define AI_READY_NOW     1    /* go on                                          */
static int ai_task_ready(FENSTER *f, ai_launch_fn launch, const char *goal,
                         const ai_ready_words *words);

/* What the screen's owner calls the pane's repaint in its trace, and the
   repaint it runs once a box that kept it waiting has closed (below). */
#define AI_PANE_PAINT_WHAT "the assistant's pane"
static void ai_pane_paint_replay(void *data);
static void ai_pane_draw(FENSTER *wf);

/**
 * ai_pane_show - Repaint the pane after its lines or roles changed.
 * @wf: the pane.
 *
 * The buffer writer painted the new line before its role was recorded; this
 * paints it again in the role's colour, so the user never sees a line change
 * colour on the next keystroke.  While a box owns the screen nothing is
 * drawn: the pane is drawn when the box closes, so a line written during a
 * question never covers it.  The owner decides (wpe_paint_show).
 */
static void ai_pane_show(FENSTER *wf)
{
 (void)wf;
 wpe_paint_show(ai_pane_paint_replay, NULL, AI_PANE_PAINT_WHAT);
}

/**
 * ai_pane_row_is_free - Is row @y the pane's untouched opening row?
 * @b: the pane buffer; @y: the row.
 *
 * A fresh window's buffer holds one empty line.  The first line the pane
 * writes takes it, so the pane never opens with a blank row above its first
 * line; every later line is appended as before.
 */
static int ai_pane_row_is_free(BUFFER *b, int y)
{
 return b->mxlines == 1 && y == 0 && wpe_row_len(b, 0) == 0;
}

/**
 * ai_pane_take_first_row - Let the first line written take the pane's one
 * empty row instead of landing below it.
 * @wf: the pane.
 *
 * A fresh window's buffer holds one empty line, and every writer appended
 * AFTER it, so the pane opened with a blank row above its first line: the
 * header in a chat, the "[AI edit] working" line in an edit.  In a pane that
 * shares the bottom strip with Messages and has ten rows, that row is a tenth
 * of what the user can read.  When the buffer still holds exactly that one
 * empty line, the line is written onto it instead of after it, so the pane's
 * first row is the first line written into it.
 */
static int ai_pane_take_first_row(FENSTER *wf, const char *line, int role)
{
 BUFFER *b = e_window_text(wf);
 if (!ai_pane_row_is_free(b, 0))
  return 0;
 ai_pane_set_line(wf, 0, line);
 ai_roles_set(b, 0, role);
 return 1;
}

/**
 * ai_pane_next_row - The row the next line written to the pane starts on.
 * @wf: the pane.
 *
 * The pane's one empty opening row when it still is the only row, else the
 * first row after the transcript (above the input region in the chat).
 */
static int ai_pane_next_row(FENSTER *wf)
{
 BUFFER *b = e_window_text(wf);
 int end = b->mxlines;
 if (ai_pane_row_is_free(b, 0)) return 0;
 if (g_ai_chat_focus) end -= g_ai_input_rows;
 if (end < 0) end = 0;
 return end;
}

/**
 * ai_pane_put1 - Append ONE ready line (no wrapping) to the pane as `role`.
 * @f: the window the pane belongs to.
 * @line: the text.
 * @role: who wrote it (enum ai_role).
 * @surface: raise the pane as well.
 *
 * Into the transcript above the input row in chat-focus, otherwise to the end
 * of the docked pane; either way the line is recorded with its writer so it
 * paints in that writer's colour from the first paint on.  The pane's one
 * empty opening row is taken by the first line instead of staying blank above
 * it.
 */
static void ai_pane_put1(FENSTER *f, const char *line, int role, int surface)
{
 FENSTER *wf;
 int before, head;

 wf = ai_pane_win(f);
 if (!wf) return;
 head = ai_pane_next_row(wf);           /* where this line's first row will be */

 if (g_ai_chat_focus) {                 /* keep the "> " input row at the bottom */
  if (!ai_pane_take_first_row(wf, line, role))
   ai_tr_line(wf, line, role);
  ai_pane_note_question_head(wf, head);
  ai_pane_paint(wf);
  return;
 }
 /* Ensure the AI pane is created AND docked at the bottom (beside Messages)
    before appending -- the same placement as the chat pane.  Without this the
    Edit/Plan/Agent output opened as a full window over the file being edited. */
 if (!ai_pane_take_first_row(wf, line, role)) {
  before = e_window_text(wf)->mxlines;
  e_view_append_line(wf, (char *)line, surface != 0);
  ai_roles_set_appended(e_window_text(wf), before, role);
 }
 ai_pane_note_question_head(wf, head);
 ai_pane_show(wf);
}

/**
 * ai_pane_last_transcript_row - The row the last transcript write landed on.
 * @wf: the pane.
 *
 * The last row above the input region in chat-focus, the last row of the
 * buffer otherwise: where ai_pane_put1 has just written.
 */
static int ai_pane_last_transcript_row(FENSTER *wf)
{
 int y = e_window_text(wf)->mxlines - 1;
 if (g_ai_chat_focus) y -= g_ai_input_rows;
 if (y < 0) y = 0;
 return y;
}

/* Set by the approval just before it writes its question: the next row the
   pane writes is the question's head. */
static int g_ai_question_head_next = 0;

/**
 * ai_pane_note_question_head - Record the row the approval question starts on.
 * @wf: the pane, with the line just written; @head: the first row that line
 * was written on (ai_pane_next_row, taken before the write).
 *
 * The approval asks for this before it writes its question; the line written
 * after that is marked on its FIRST row, by the owner of the rows, so the
 * question's start is known by where it was written, whatever the number of
 * rows the line took, and never found again by reading the text (a command
 * can contain any text).  A re-wrap keeps the mark because the first row of
 * a line stays where it is.
 */
static void ai_pane_note_question_head(FENSTER *wf, int head)
{
 int y = head;
 (void) wf;
 if (!g_ai_question_head_next) return;
 g_ai_question_head_next = 0;
 ai_roles_sync(e_window_text(wf));
 if (y >= 0 && y < g_ai_roles_n) g_ai_roles[y] |= AI_ROW_QUESTION;
}

/**
 * ai_pane_put_continuation - Append the rest of a wrapped line as `role`.
 * @f: the window the pane belongs to.
 * @seg: the next row of the line.
 * @role: who wrote it (enum ai_role).
 *
 * The row is recorded as continuing the row above it, so a width change can
 * join the line back together and a copy of the rows yields one line.
 */
static void ai_pane_put_continuation(FENSTER *f, const char *seg, int role)
{
 FENSTER *wf;
 ai_pane_put1(f, seg, role, 0);
 wf = ai_pane_win(f);
 if (!wf) return;
 ai_pane_mark_continuation(e_window_text(wf), ai_pane_last_transcript_row(wf));
}

/* The largest row the wrapper hands the pane: the width is capped well below
   this, the cap only bounds the copy. */
#define AI_WRAP_SEG_MAX 1200

/**
 * ai_pane_row_bytes - The bytes one row of the pane's buffer may hold.
 * @wf: the pane, or NULL when none is open.
 *
 * The buffer cuts a longer row itself, with no mark that the pieces belong
 * together, so the pane wrapper keeps every row under this size and is the
 * only thing that splits a line: the rows it counts are the rows kept.
 */
static int ai_pane_row_bytes(FENSTER *wf)
{
 if (!wf) return AI_PANE_MAX_COLS * E_UTF8_MAX_BYTES;
 return e_window_text(wf)->mx.x - 1;
}

/* The tab width the pane is drawn with when no editor settings are loaded yet. */
#define AI_PANE_TAB_DEFAULT 8
/* The cells the editor's painter gives a control byte: a `^` and its letter. */
#define AI_PANE_CONTROL_COLS 2

/** ai_pane_tab_width - The tab width the editor draws the pane's rows with (the Tabstops option). */
static int ai_pane_tab_width(void)
{
 if (!WpeEditor) return AI_PANE_TAB_DEFAULT;
 return WpeEditor->tabn;
}

/**
 * ai_pane_glyph_cols - The bytes of the glyph at @s and the columns the pane draws it in.
 * @s: the glyph's first byte; @col: the column it starts at on its row; @cols: receives the columns.
 *
 * What the user gets: a reason or a request that carries a tab or a control byte is wrapped where it
 * is drawn, so no word of it is pushed past the pane's edge and lost.  The editor's painter (e_pr_line)
 * draws a tab up to the next tab stop and a control byte as `^` and a letter; any other glyph takes
 * the columns e_utf8_glyph_at gives it.
 * Return: the glyph's bytes.
 */
static int ai_pane_glyph_cols(const char *s, int col, int *cols)
{
 int codepoint, tabn;
 unsigned char c = (unsigned char)*s;
 if (c == '\t') {
  tabn = ai_pane_tab_width();
  *cols = tabn - col % tabn;
  return 1;
 }
 if (c < ' ') {
  *cols = AI_PANE_CONTROL_COLS;
  return 1;
 }
 return e_utf8_glyph_at((const unsigned char *)s, E_UTF8_MAX_BYTES, &codepoint, cols);
}

/**
 * ai_pane_unit_cols - The bytes of the letter at @s with the marks typed after
 * it, and the columns the pane draws them in.
 * @s: the first byte; @avail: the bytes that may be read; @col: the column it
 * starts at; @cols: receives the columns.
 *
 * What the user gets: a row is never cut between a letter and its accent, as
 * Left, Right and Backspace never step between them, so no row begins with
 * an accent that lost its letter.  The columns are those the painter draws
 * (the letter and each mark in a cell of its own), so the rows counted are
 * the rows shown.  A tab or a control byte is a unit of its own.
 * Return: the bytes of the unit.
 */
static int ai_pane_unit_cols(const char *s, int avail, int col, int *cols)
{
 EUtf8Cluster cluster;
 WpeShownUnit shown;
 int at, step, step_cols;

 if ((unsigned char)*s < ' ' || avail < 1)
  return ai_pane_glyph_cols(s, col, cols);
 if ((unsigned char)*s < WPE_SHOWN_DEL && (avail < 2 || (unsigned char)s[1] < 0x80)) {
  *cols = 1;                             /* a plain ASCII letter: no mark can follow it */
  return 1;
 }
 shown = wpe_shown_unit((const unsigned char *)s, avail);
 if (shown.kind == WPE_SHOWN_ESCAPE) {      /* a byte that is no character: its \xnn */
  *cols = shown.cells;
  return shown.bytes;
 }
 (void)e_utf8_cluster_at((const unsigned char *)s, avail, &cluster);
 *cols = 0;
 for (at = 0; at < cluster.bytes; at += step) {
  step = ai_pane_glyph_cols(s + at, col + *cols, &step_cols);
  *cols += step_cols;
 }
 return cluster.bytes;
}

/**
 * ai_pane_text_cols - The columns a pane row takes when it is drawn.
 * @text: the row's text.
 *
 * What the user gets: a row is judged as wide as the pane draws it, so a row
 * of tabs (each drawn to its next stop) or of control bytes (each drawn as
 * two characters) is wrapped instead of running past the pane's edge, and a
 * row of letters above ASCII is not wrapped for bytes nobody sees.  It is the
 * whole-row form of the measure the wrapper walks a row with
 * (ai_pane_glyph_cols), so what one counts the other draws.
 * Return: the columns.
 */
static int ai_pane_text_cols(const char *text)
{
 int col = 0, cols, bytes;

 while (*text)
 {
  bytes = ai_pane_unit_cols(text, INT_MAX, col, &cols);
  col += cols;
  text += bytes;
 }
 return(col);
}

/**
 * ai_wrap_cut_n - Where the next row of `p` ends when wrapped at `width`
 * columns, reading no more than `avail` bytes of it.
 * @p: the text still to be placed.
 * @avail: the bytes of `p` that are the text: the input's lines are cut out
 * of one buffer, so a line ends at its own break and not at the buffer's end.
 * @width: the columns a row may use.
 * @max_bytes: the bytes a row of the pane's buffer may hold.
 * @cut: out, bytes of `p` that make the next row.
 *
 * Return: 0 when all of `p` fits on one row (`cut` is then its length), else
 * 1 and `cut` is the row: up to and including the last space that fits (the
 * space stays on the row, so the rows joined again read exactly as written),
 * or a hard cut at the width inside a word longer than the row.  Columns
 * are counted as the screen draws them: a character takes the columns the
 * screen gives it (a wide one takes two), never fewer, so a row never runs
 * past the pane and the rows counted are the rows shown.  Every row of the
 * pane goes through here, the first write and every re-wrap, so a line
 * always breaks the same way at a given width.  A row never holds more
 * bytes than the buffer keeps in one row (ai_pane_row_bytes), so the
 * buffer never splits a row again and the rows counted are the rows kept.
 */
static int ai_wrap_cut_n(const char *p, int avail, int width, int max_bytes,
                         int *cut)
{
 int col = 0, i = 0, lastspace = -1;
 while (i < avail && p[i]) {                    /* consume up to `width` columns */
  int cols;
  int n = ai_pane_unit_cols(p + i, avail - i, col, &cols);
  if (col + cols > width || i + n > max_bytes) break;
  if (p[i] == ' ') lastspace = i;
  col += cols;
  i += n;
 }
 if (i >= avail || !p[i]) { *cut = i; return 0; }   /* the rest fits */
 if (i == 0) i = ai_pane_unit_cols(p, avail, 0, &col);   /* a letter wider than the row */
 if (p[i] == ' ') { *cut = i + 1; return 1; }   /* the break space hangs past the margin */
 if (lastspace > 0) { *cut = lastspace + 1; return 1; }   /* break after a space */
 *cut = i;                                      /* a hard cut inside a long word */
 return 1;
}

/**
 * ai_wrap_cut - ai_wrap_cut_n over the whole NUL-terminated text @p.
 */
static int ai_wrap_cut(const char *p, int width, int max_bytes, int *cut)
{
 return ai_wrap_cut_n(p, INT_MAX, width, max_bytes, cut);
}

/* A task or a question longer than the room its pane line has is written with
   wpe_fmt_shown: the line ends in the owner's "..." where a character ends, so
   the user sees that it was cut while the request itself still carries the
   whole text. */

/**
 * ai_pane - Append `line` to the pane as `role`, word-wrapped to the pane's
 * current width.
 * @f: the window the pane belongs to.
 * @line: the text.
 * @role: who wrote it (enum ai_role); every row of a wrapped line keeps it.
 * @surface: raise the pane as well.
 *
 * A long answer or summary reads DOWN the window instead of running off to the
 * right -- the same width the streamed chat reply wraps to, applied to every
 * pane message.  Display-only wrapping of our own transcript window; it never
 * touches a source file.  The rows after the first are recorded as the
 * line's continuations, so the line survives a later change of width whole.
 */
static void ai_pane(FENSTER *f, const char *line, int role, int surface)
{
 FENSTER *wf = ai_pane_win(f);
 int width = AI_PANE_MAX_COLS;
 const char *p = line;
 int first = 1;

 if (wf) {
  ai_pane_reflow(wf);          /* the rows above at the width this line gets */
  width = ai_pane_width(wf);
 }
 if (!line || !*line) { ai_pane_put1(f, "", role, surface); return; }
 while (*p) {
  int cut;
  char seg[AI_WRAP_SEG_MAX];
  if (!ai_wrap_cut(p, width, ai_pane_row_bytes(wf), &cut)) {
   if (first) ai_pane_put1(f, p, role, surface);
   else       ai_pane_put_continuation(f, p, role);
   break;
  }
  if (cut >= (int)sizeof seg) cut = (int)sizeof seg - 1;
  memcpy(seg, p, (size_t)cut); seg[cut] = '\0';
  if (first) ai_pane_put1(f, seg, role, surface);
  else       ai_pane_put_continuation(f, seg, role);
  p += cut;
  first = 0;
 }
}

/* Lines that ASK the user to act (approve a step, the first-use notice, "type a
   follow-up") carry this marker as the second cue beside their colour, so a
   prompt never blends into the agent's ordinary output. */
#define AI_ATTN_MARK    ">> "

/* Room of one attention line, its marker included.  A question longer than
   this is never put to the user: the approval refuses it first. */
#define AI_PANE_ATTN_MAX 1300

/**
 * ai_pane_attn - Add an attention line (marked, in the attention colour).
 * @f: the window the pane belongs to.
 * @text: the request, without the marker.
 */
static void ai_pane_attn(FENSTER *f, const char *text)
{
 char buf[AI_PANE_ATTN_MAX];
 snprintf(buf, sizeof buf, "%s%s", AI_ATTN_MARK, text);
 ai_pane(f, buf, AI_ROLE_ATTENTION, 1);
}

/**
 * ai_pane_ask_settle - The question is on the screen: drop what was typed
 * before it and say so in the pane.
 * @f: the window the pane belongs to; @ask: the question.
 *
 * What the user gets: a key or pasted text typed before the question was
 * shown is not its answer, and one pane line says it was ignored; nothing is
 * said when nothing was typed.  It is said once per question, however often
 * a box paints again.
 */
static void ai_pane_ask_settle(FENSTER *f, WpeAsk *ask)
{
 if (wpe_paint_ask_shown(ask))
  return;
 wpe_paint_ask_settle(ask);
 if (wpe_paint_ask_dropped(ask) > 0)
  ai_pane(f, WPE_AI_IGNORED_KEYS_LINE, AI_ROLE_MACHINERY, 0);
 if (wpe_paint_ask_pasted(ask))
  ai_pane(f, WPE_AI_IGNORED_PASTE_LINE, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_pane_multiline - Append a possibly multi-line string as `role`, one pane
 * line per '\n', so a multi-line answer or summary is shown in full instead
 * of only its first line.
 */
static void ai_pane_multiline(FENSTER *f, const char *text, int role, int surface)
{
 const char *p = text;
 if (!p) return;
 while (*p) {
  const char *nl = strchr(p, '\n');
  size_t l = nl ? (size_t)(nl - p) : strlen(p);
  char buf[1024];
  if (l >= sizeof buf) l = sizeof buf - 1;
  memcpy(buf, p, l); buf[l] = '\0';
  ai_pane(f, buf, role, surface);
  if (!nl) break;
  p = nl + 1;
 }
}

/**
 * wpe_ai_pane_error - Tell the user in the pane that something failed.
 * @f: any window of the editor; @line: one sentence naming what failed and why.
 *
 * A failure the pane reports is one the user can act on: it is painted in the
 * error colour, the pane is raised so the line is seen at once, and no dialog
 * or mode change stands between it and the work in progress.  The layers
 * outside this file report through it, so a file that was not written reads
 * the same way as a backend that did not answer.
 */
void wpe_ai_pane_error(FENSTER *f, const char *line)
{
 ai_pane(f, line, AI_ROLE_ERROR, 1);
}

/**
 * ai_rows_text - Rows @y0 to @y1 of a buffer as text, one line break after
 * each line, malloc'd.
 * @b: the buffer; @y0, @y1: the first and last row (an empty range gives "").
 *
 * The one way the assistant reads the window's text: the line-ending owner
 * writes it, so a line the editor folded over several rows reaches the model
 * as one line and the lines come back the way the file has them.
 * Return: the text, or NULL when memory ran out.
 */
static char *ai_rows_text(BUFFER *b, int y0, int y1)
{
 char *t = NULL;

 e_eol_text(b, y0, 0, y1 + 1, 0, E_EOL_LF, 0, &t);
 return t;
}

/**
 * ai_cut_context - Cut a text after the first line break at or past
 * AI_CTX_MAX bytes, so the model gets whole lines and a bounded block.
 * @t: the text, cut in place.
 */
static void ai_cut_context(char *t)
{
 size_t n = strlen(t);
 char *nl;

 if (n <= AI_CTX_MAX)
  return;
 nl = memchr(t + AI_CTX_MAX, '\n', n - AI_CTX_MAX);
 if (nl)
  nl[1] = '\0';
}

/* Join the current file's lines into a single (bounded) text block. */
static char *ai_current_file_text(FENSTER *f)
{
 char *t = ai_rows_text(e_window_text(f), 0, e_window_text(f)->mxlines - 1);

 if (t)
  ai_cut_context(t);
 return t;
}

/* ai_block_range - the marked block as a whole-line range [*y0..*y1], or 0 if
   there is no active selection.  Edit works line-granular (it diffs and splices
   whole lines), so a partial-line mark is widened to the lines it touches; a
   block that ends at column 0 does not pull in that trailing line. */
static int ai_block_range(FENSTER *f, int *y0, int *y1)
{
 SCHIRM *s = e_window_screen(f);
 int a = s->mark_begin.y, b = s->mark_end.y;
 if (b < a || (a == b && s->mark_end.x <= s->mark_begin.x))
  return 0;                                  /* empty / inverted -> no selection */
 if (s->mark_end.x == 0 && b > a) b--;       /* mark at col 0 excludes that line */
 if (b < a) b = a;
 if (a < 0) a = 0;
 if (b > e_window_text(f)->mxlines - 1) b = e_window_text(f)->mxlines - 1;
 *y0 = a; *y1 = b;
 return 1;
}

/* ai_lines_text - lines [y0..y1] of the file joined with '\n', malloc'd.  Used to
   send only the selected region to the model for a scoped Edit. */
static char *ai_lines_text(FENSTER *f, int y0, int y1)
{
 return ai_rows_text(e_window_text(f), y0, y1);
}

/**
 * ai_row_breaks_after - Does a line break follow row @y in the text a window
 * makes?  A row the editor folded from a longer line has none.
 * @b: the buffer; @y: the row.
 */
static int ai_row_breaks_after(BUFFER *b, int y)
{
 return wpe_row_stored(b, y) && wpe_row_len(b, y) <= b->mx.x &&
   wpe_row_ends_line(b, y);
}

/**
 * ai_join_splice - Put a head, a reply's lines and a tail in one text.
 * @head: the text before; @join: 1 to end the head with a line break first;
 * @snippet, @sl: the reply's lines (@sl bytes, no final break); @tail: the
 * text after.
 *
 * Return: the text, or NULL when memory ran out.
 */
static char *ai_join_splice(const char *head, int join, const char *snippet, size_t sl,
                            const char *tail)
{
 size_t hl = strlen(head), tl = strlen(tail), len = 0;
 char *t = malloc(hl + (size_t)join + sl + 1 + tl + 1);

 if (!t) return NULL;
 memcpy(t, head, hl);
 len = hl;
 if (join) t[len++] = '\n';
 memcpy(t + len, snippet, sl);
 len += sl;
 t[len++] = '\n';
 memcpy(t + len, tail, tl);
 len += tl;
 t[len] = '\0';
 return t;
}

/* ai_splice_lines - the whole file with lines [y0..y1] replaced by `snippet`, so
   a selection edit reuses the proven whole-file diff+apply path while confining
   the change to the selected region.  A trailing '\n' on `snippet` is dropped so
   the join does not introduce a blank line.  The rows outside the region are
   the window's text as it stands, a carriage return kept as text included, so
   the lines the edit does not touch come back unchanged. */
static char *ai_splice_lines(FENSTER *f, int y0, int y1, const char *snippet)
{
 BUFFER *b = e_window_text(f);
 size_t sl = strlen(snippet);
 char *head, *tail, *t;
 int join = (y0 > 0 && y0 <= b->mxlines && !ai_row_breaks_after(b, y0 - 1));

 while (sl > 0 && snippet[sl - 1] == '\n') sl--;   /* one join newline, not two */
 head = ai_rows_text(b, 0, y0 - 1);
 tail = ai_rows_text(b, y1 + 1, b->mxlines - 1);
 t = (head && tail) ? ai_join_splice(head, join, snippet, sl, tail) : NULL;
 free(head);
 free(tail);
 return t;
}

/**
 * ai_full_file_text - The whole current file joined with '\n', never capped.
 * @f: the file window.
 *
 * The text a reply is diffed against and the buffer is rebuilt from.  It has
 * to be the complete file, not the capped copy that goes to the model: diffing
 * against a truncated copy showed the file's tail as a deletion and accepting
 * the edit wrote a shortened file to disk.  Return: malloc'd text, or NULL.
 */
static char *ai_full_file_text(FENSTER *f)
{
 return ai_lines_text(f, 0, e_window_text(f)->mxlines - 1);
}

/* ai_line_bytes - what line y costs in the context sent to the model: the
   line and its '\n'. */
static size_t ai_line_bytes(BUFFER *b, int y)
{
 int ll = wpe_row_len(b, y);
 if (ll < 0) ll = 0;
 return (size_t)ll + 1;
}

/**
 * ai_file_fits_cap - Whether the whole file can be sent to the model.
 * @f: the file window.
 *
 * Return: 1 when the file is within AI_CTX_MAX and an Edit may send it whole,
 * 0 when only a window of it can go.
 */
static int ai_file_fits_cap(FENSTER *f)
{
 BUFFER *b = e_window_text(f);
 size_t used = 0;
 int y;
 for (y = 0; y < b->mxlines; y++) {
  used += ai_line_bytes(b, y);
  if (used > AI_CTX_MAX) return 0;
 }
 return 1;
}

/**
 * ai_context_window - Pick the lines around the cursor that fit the cap.
 * @f: the file window.
 * @y0: receives the first line of the window (0-based).
 * @y1: receives the last line of the window (inclusive).
 *
 * On a file larger than the context cap an Edit sends only a window of whole
 * lines: it starts at the cursor line and grows one line downwards, then one
 * upwards, while the next line still fits, so the user's cursor sits in the
 * middle of what the model sees and the reply is spliced over exactly these
 * lines.  A single line longer than the cap is still sent on its own; the
 * window is never empty.
 */
static void ai_context_window(FENSTER *f, int *y0, int *y1)
{
 BUFFER *b = e_window_text(f);
 int last = b->mxlines - 1;
 int cur = b->b.y;
 int lo, hi, grew;
 size_t used;
 if (cur < 0) cur = 0;
 if (cur > last) cur = last;
 lo = hi = cur;
 used = ai_line_bytes(b, cur);
 do {
  grew = 0;
  if (hi < last && used + ai_line_bytes(b, hi + 1) <= AI_CTX_MAX) {
   hi++;
   used += ai_line_bytes(b, hi);
   grew = 1;
  }
  if (lo > 0 && used + ai_line_bytes(b, lo - 1) <= AI_CTX_MAX) {
   lo--;
   used += ai_line_bytes(b, lo);
   grew = 1;
  }
 } while (grew);
 *y0 = lo;
 *y1 = hi;
}

/* What an Edit sends to the model and splices the reply over. */
enum ai_edit_scope {
 AI_SCOPE_FILE,     /* the whole file: it fits the cap, the reply is the whole file */
 AI_SCOPE_BLOCK,    /* the marked block: the reply replaces those lines            */
 AI_SCOPE_WINDOW    /* a window around the cursor: the file is over the cap        */
};

/**
 * ai_edit_scope_pick - Decide how much of the file an Edit sends.
 * @f: the file window.
 * @y0: receives the first line for BLOCK and WINDOW, -1 for FILE.
 * @y1: receives the last line for BLOCK and WINDOW, -1 for FILE.
 *
 * A marked block wins.  Otherwise a file within the cap goes whole, and a
 * larger one goes as a window around the cursor so that it is edited the way
 * a block is: the reply replaces the window and every line outside it stays
 * untouched, instead of the file being rebuilt from a truncated copy.
 */
static enum ai_edit_scope ai_edit_scope_pick(FENSTER *f, int *y0, int *y1)
{
 if (ai_block_range(f, y0, y1)) return AI_SCOPE_BLOCK;
 if (ai_file_fits_cap(f)) {
  *y0 = -1;
  *y1 = -1;
  return AI_SCOPE_FILE;
 }
 ai_context_window(f, y0, y1);
 return AI_SCOPE_WINDOW;
}

/* ai_edit_scope_header - the line that introduces the text in the prompt, so
   the model knows whether it sees the file, a marked region or a window and,
   for a window, where in the file that window sits. */
static void ai_edit_scope_header(enum ai_edit_scope scope, int y0, int y1,
                                 int nlines, char *hdr, size_t size)
{
 if (scope == AI_SCOPE_BLOCK)
  snprintf(hdr, size, "--- selected region ---");
 else if (scope == AI_SCOPE_WINDOW)
  snprintf(hdr, size, "--- lines %d-%d of %d ---", y0 + 1, y1 + 1, nlines);
 else
  snprintf(hdr, size, "--- file ---");
}

/* ai_edit_spin_label - the pane label while the model works, naming the scope
   so the user knows a selection or a window edit is in flight. */
static const char *ai_edit_spin_label(enum ai_edit_scope scope)
{
 if (scope == AI_SCOPE_BLOCK)  return "[AI edit] working (selection)";
 if (scope == AI_SCOPE_WINDOW) return "[AI edit] working (window)";
 return "[AI edit] working";
}

/**
 * ai_edit_announce_window - Tell the user which lines of a large file went out.
 * @f: the file window.
 * @y0: first line sent (0-based).
 * @y1: last line sent (inclusive).
 *
 * The pane line "[AI edit] lines 431-770 of 1200 sent" is the user's only hint
 * that the model did not see the whole file, so the instruction may need to be
 * repeated with the cursor elsewhere for the rest of it.
 */
static void ai_edit_announce_window(FENSTER *f, int y0, int y1)
{
 char line[120];
 snprintf(line, sizeof line, "[AI edit] lines %d-%d of %d sent",
          y0 + 1, y1 + 1, e_window_text(f)->mxlines);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_chat_finish - Free a chat session and its stream.
 * @s: the session, or NULL.
 *
 * The stream's descriptor leaves the fd loop first, so a late byte from the
 * server can never reach a freed session.
 */
static void ai_chat_finish(ai_chat_session *s)
{
 if (!s) return;
 wpe_ai_trace("chat finish begin fd=%d", s->fd);
 if (s->fd >= 0) wpe_fd_del(s->fd);
 wpe_ai_stream_free(s->st);
 free(s->pending);
 free(s->full);
 free(s->sources);
 if (g_ai_chat == s) g_ai_chat = NULL;
 free(s);
 wpe_ai_trace("chat finish end");
}

/**
 * ai_pane_win - The "AI" output pane, opened and docked when it is missing.
 * @f: the window the request came from.
 *
 * Every writer paints straight into the pane's buffer, so a reply streams
 * token by token instead of appearing a whole line at a time.  Return: the
 * pane, or NULL when a window could not be opened.
 */
static FENSTER *ai_pane_win(FENSTER *f)
{
 return e_window_pane_open(f->ed, WPE_PANE_ASSISTANT);
}

/**
 * ai_pane_existing - Find the AI pane only if it is already open.
 * @cn: the desktop.  Return: the pane window, or NULL when none is open.
 *
 * ai_pane_win opens the pane when it is missing, which pushes a window onto the
 * desktop stack.  Callers that run while the stack is being changed underneath
 * them (a window close in progress) must only ever paint into a pane that
 * already exists, so they look it up with this and leave creation alone.
 */
static FENSTER *ai_pane_existing(ECNT *cn)
{
 int i;
 for (i = cn->mxedt; i > 0; i--)
  if (e_window_pane(cn->f[i]) == WPE_PANE_ASSISTANT)
   return cn->f[i];
 return NULL;
}

/* While a background op runs, the caret belongs in the USER'S window, not the
 * pane -- so they keep typing in their code while the AI streams/spins. */
static FENSTER *g_ai_bg_win = NULL;

/**
 * ai_top_window - The window on top of the desktop: the one the keys go to.
 * @f: any window of the same desktop.
 */
static FENSTER *ai_top_window(const FENSTER *f)
{
 return f->ed->f[f->ed->mxedt];
}

/**
 * ai_pane_view_rows - Rows of the pane that show buffer lines.
 * @wf: the pane.
 *
 * The frame takes the rest.  The input row is pinned by this count, so it
 * sits on the last visible row whatever height the pane has.
 */
static int ai_pane_view_rows(FENSTER *wf)
{
 return wf->e.y - wf->a.y - 1;
}

/**
 * ai_pane_page_rows - Lines PgUp and PgDn browse at a time.
 * @wf: the pane.
 *
 * The same step as a file window's (we_page.h): the transcript keeps the row
 * at the edge on screen, so the reader does not lose the thread between one
 * page and the next, while the turn runs and after it has ended.
 */
static int ai_pane_page_rows(FENSTER *wf)
{
 return wpe_page_rows(ai_pane_view_rows(wf));
}

/**
 * ai_pane_bottom_offset - The view offset that puts the last line on the last row.
 * @wf: the pane.
 *
 * Zero while the transcript is shorter than the pane.  At this offset the
 * input row and the newest reply line are both on screen.
 */
static int ai_pane_bottom_offset(FENSTER *wf)
{
 int bottom = e_window_text(wf)->mxlines - ai_pane_view_rows(wf);
 if (bottom < 0)
  return 0;
 return bottom;
}

static int ai_in_eol(int p);                     /* defined below */

/* The cells the input keeps free at the end of a row: the break space a
   wrapped row hangs past its last word, and the cell the caret stands in
   after the last character. */
#define AI_INPUT_SPARE_CELLS 2

/* Room in a rendered input row beyond the prompt text: the prefix, the
   terminator and a margin. */
#define AI_INPUT_ROW_PAD     8

/* One row of the input region: the bytes of the input it shows. */
typedef struct {
 int start;           /* the first byte of the input on the row */
 int len;             /* the bytes on the row */
 int eol;             /* the end of the '\n' line the row belongs to */
 int begun;           /* the walk has made its first row */
} AiInputRow;

/**
 * ai_input_text_cols - The columns of typed text one input row holds.
 * @wf: the pane.
 *
 * What the user gets: a long prompt is broken into the pane's own rows at
 * the width the reply is wrapped at, less the prompt and the cells the
 * caret and a break space need, so the caret is always on the screen and
 * the pane never scrolls sideways to follow it.
 * Return: the columns.
 */
static int ai_input_text_cols(FENSTER *wf)
{
 return ai_pane_width(wf) - AI_INPUT_PREFIX_LEN - AI_INPUT_SPARE_CELLS;
}

/**
 * ai_input_rows_next - Step a walk of the input's rows to the next row.
 * @wf: the pane; @r: the walk, zeroed to begin.
 *
 * A line of the prompt that is wider than a row goes on in the rows under
 * it, cut by the wrapper that cuts the transcript (ai_wrap_cut_n), so the
 * input breaks at the words the reply does; each '\n' the user typed starts
 * a new row.
 * Return: 1 with the row in @r, 0 when the input has no more rows.
 */
static int ai_input_rows_next(FENSTER *wf, AiInputRow *r)
{
 int end, cut;

 if (!r->begun) {
  r->begun = 1;
  r->start = 0;
  r->eol = ai_in_eol(0);
 } else {
  end = r->start + r->len;
  if (end < r->eol) {
   r->start = end;
  } else if (end < g_ai_input_len) {
   r->start = end + 1;
   r->eol = ai_in_eol(r->start);
  } else {
   return 0;
  }
 }
 ai_wrap_cut_n(g_ai_input + r->start, r->eol - r->start,
               ai_input_text_cols(wf),
               ai_pane_row_bytes(wf) - AI_INPUT_ROW_PAD, &cut);
 r->len = cut;
 return 1;
}

/**
 * ai_input_row_count - The rows the input text needs at the pane's width.
 * @wf: the pane.
 */
static int ai_input_row_count(FENSTER *wf)
{
 AiInputRow r = {0};
 int rows = 0;

 while (ai_input_rows_next(wf, &r))
  rows++;
 return rows;
}

/* The row the caret is on and the rows shown above and below it. */
typedef struct {
 AiInputRow prev, cur, next;
 int has_prev, has_next;
} AiInputAround;

/**
 * ai_input_around - The row the caret is on, and its neighbours.
 * @wf: the pane; @a: receives them.
 *
 * What Up, Down, Home and End of the prompt go by: the rows as the pane
 * shows them, a prompt line wider than the pane being several.
 */
static void ai_input_around(FENSTER *wf, AiInputAround *a)
{
 AiInputRow r = {0}, last = {0};
 int have_last = 0, found = 0;

 memset(a, 0, sizeof *a);
 while (ai_input_rows_next(wf, &r)) {
  int end = r.start + r.len;

  if (found) {
   a->next = r;
   a->has_next = 1;
   return;
  }
  if (g_ai_input_pos < end || (g_ai_input_pos == end && end == r.eol)) {
   a->cur = r;
   found = 1;
   a->prev = last;
   a->has_prev = have_last;
  }
  last = r;
  have_last = 1;
 }
 if (!found) {                                  /* a caret past the text: the last row */
  a->cur = last;
  a->has_prev = 0;
 }
}

/**
 * ai_input_caret_row - The input row the caret is on.
 * @wf: the pane.
 * @row: out, the row's number within the input region.
 * @start: out, the first byte of the input on that row.
 *
 * A caret at the end of a row that goes on in the next one stands at the
 * start of that next row, where the next character typed will appear.
 */
static void ai_input_caret_row(FENSTER *wf, int *row, int *start)
{
 AiInputRow r = {0};
 int idx = -1;

 *row = 0;
 *start = 0;
 while (ai_input_rows_next(wf, &r)) {
  int end = r.start + r.len;
  idx++;
  *row = idx;
  *start = r.start;
  if (g_ai_input_pos < end)
   return;
  if (g_ai_input_pos == end && end == r.eol)
   return;
 }
}

/**
 * ai_input_caret - Where the pane caret goes while the user types.
 * @wf: the pane.
 * @cy: out, the buffer row within the input region.
 * @cx: out, the byte offset in that row, past the "> " prefix.
 *
 * The caret x is a BYTE offset into the rendered line: e_cursor walks the
 * line bytes and converts a multi-byte glyph to its single display column
 * itself (e_utf8_visual_step).  So every byte on the current line counts
 * here, NOT one per glyph: a glyph count would drop the caret onto the
 * trailing byte of an accented character (the cursor "sticks" on the
 * e-acute).
 */
static void ai_input_caret(FENSTER *wf, int *cy, int *cx)
{
 int rows = g_ai_input_rows;
 int row_idx, row_start;
 if (rows <= 0)
  rows = 1;
 ai_input_caret_row(wf, &row_idx, &row_start);
 *cy = e_window_text(wf)->mxlines - rows + row_idx;
 *cx = AI_INPUT_PREFIX_LEN + g_ai_input_pos - row_start;
}

/**
 * ai_pane_keeps_browsed_view - Is the transcript held where the user scrolled it?
 *
 * True from a PgUp, arrow or wheel step away from the bottom until a key
 * snaps the view back (or the user scrolls down to the input row again).
 * The hold does not depend on which window is focused: the user who paged
 * two pages up and then clicked into the file keeps reading the same lines
 * while the reply lands below them.
 */
static int ai_pane_keeps_browsed_view(void)
{
 return g_ai_scroll_lock != 0;
}

/**
 * ai_pane_release_browsed_view - Let the pane follow its newest line again.
 *
 * What a question that needs an answer does first, as a typed key does: the
 * user who paged up to read has the view brought back to the bottom, so the
 * question is on the screen and not above or below the page being read.
 */
static void ai_pane_release_browsed_view(void)
{
 g_ai_scroll_lock = 0;
}

/**
 * ai_pane_hold_browsed_view - Leave the view offset alone and park the caret.
 * @wf: the pane.
 * @pane_focused: the pane is the focused window.
 *
 * The caret rests on the top visible line, so neither a focused window's own
 * scroll-to-caret (e_cursor) nor a later switch back to the pane drags the
 * view to the bottom: the lines the user was reading stay on screen while
 * new transcript lines are added below them.
 */
static void ai_pane_hold_browsed_view(FENSTER *wf, int pane_focused)
{
 e_buffer_cursor_set(e_window_text(wf), e_window_screen(wf)->c.y, 0);
 if (pane_focused)
  e_cursor(wf, 0);
}

/**
 * ai_pane_is_focused - Does the caret belong to the pane right now?
 * @wf: the pane.
 *
 * Only while the pane is the focused window and no background task holds
 * the caret in the user's own window.
 */
static int ai_pane_is_focused(FENSTER *wf)
{
 return ai_top_window(wf) == wf && !g_ai_bg_win;
}

/**
 * ai_pane_caret_to_input - Put the caret where the user is typing.
 * @wf: the pane, focused with the chat armed.
 */
static void ai_pane_caret_to_input(FENSTER *wf)
{
 int cy, cx;
 ai_input_caret(wf, &cy, &cx);
 e_buffer_cursor_set(e_window_text(wf), cy, cx);
}

/**
 * ai_pane_caret_to_end - Put the caret after the last line written.
 * @wf: the pane, focused with no chat armed.
 *
 * The pane is then an ordinary output window and the caret rests where the
 * next line would go, as it does in Messages.  A row that fills the width
 * keeps its break space one column past the margin; the caret stops at the
 * margin instead, because a caret past the view makes the window scroll
 * sideways and hides the start of every row, a refusal's first words
 * among them.
 */
static void ai_pane_caret_to_end(FENSTER *wf)
{
 int y = e_window_text(wf)->mxlines - 1;
 if (y >= 0 && wpe_row_stored(e_window_text(wf), y)) {
  int x = wpe_row_len(e_window_text(wf), y);
  if (x > ai_pane_width(wf)) x = ai_pane_width(wf);
  e_buffer_cursor_set(e_window_text(wf), y, x);
 } else
  e_buffer_cursor_set(e_window_text(wf), y, 0);
}

/**
 * ai_pane_pin_input_row - Scroll so the input row is the last row on screen.
 * @wf: the pane with the chat armed.
 *
 * Focused or not, the pane shows the input row and the newest reply line
 * above it; a line added while the user works in the file shows at once.
 */
static void ai_pane_pin_input_row(FENSTER *wf)
{
 e_window_screen(wf)->c.y = ai_pane_bottom_offset(wf);
}

/**
 * ai_pane_pull_up_past_end - Bring a view that shows empty rows back up.
 * @wf: the pane, docked and following its newest line.
 *
 * The scroll that follows the newest line only moves down.  When the pane
 * gets wider its rows get fewer, and a view left where it was shows the
 * last lines and then empty rows, the earlier lines (a question waiting for
 * y among them) above the top.  The view is set so the newest line sits
 * where the scroll puts it, with the same empty rows under it.
 */
static void ai_pane_pull_up_past_end(FENSTER *wf)
{
 SCHIRM *s = e_window_screen(wf);
 int view = ai_pane_view_rows(wf);
 int top = e_window_text(wf)->mxlines - view + e_messages_bottom_margin(view);
 if (top < 0) top = 0;
 if (s->c.y > top) s->c.y = top;
}

/**
 * ai_pane_place_view - Put the caret and the view where the user expects them.
 * @wf: the pane.
 * @pane_focused: the pane is the focused window.
 *
 * The browsed view holds where the user scrolled it; otherwise the input row
 * (or the last line) is pinned to the bottom, so a new line always shows.
 * Shared by the pane's own paint and the repaint after a width change, so
 * the view is placed the same way whichever repainted the pane.
 */
static void ai_pane_place_view(FENSTER *wf, int pane_focused)
{
 /* Every row of the pane, the prompt included, fits the pane's width, so the
    pane never shows a sideways view of itself: a view left over from a
    caret that once stood past the edge would show only the tails of rows. */
 e_window_screen(wf)->c.x = 0;
 if (ai_pane_keeps_browsed_view()) {
  /* Browsing the transcript, focused or not: the caret rests on a history
     line and the view follows it.  Do NOT move the caret back to the input or
     re-pin the view -- a focused window always scrolls to keep its caret
     visible (e_cursor), so touching either here is exactly what would undo
     the browse. */
  ai_pane_hold_browsed_view(wf, pane_focused);
  return;
 }
 if (pane_focused && g_ai_chat_focus)
  ai_pane_caret_to_input(wf);
 else if (pane_focused)
  ai_pane_caret_to_end(wf);
 if (g_ai_chat_focus)
  ai_pane_pin_input_row(wf);
 else {
  e_messages_scroll_to_bottom(wf);
  ai_pane_pull_up_past_end(wf);
 }
}

/**
 * ai_caret_window - The window whose caret is shown after a pane repaint.
 * @act: the window on top.
 *
 * While a background task runs the caret stays in the user's own window, so
 * they keep typing in their code while the reply streams or the spinner
 * turns; otherwise it is the focused window's.
 */
static FENSTER *ai_caret_window(FENSTER *act)
{
 if (g_ai_bg_win)
  return g_ai_bg_win;
 return act;
}

/**
 * ai_pane_paint_replay - Draw the pane that a box kept from being drawn.
 * @data: unused.
 *
 * The owner runs this once the box is closed.  The pane may have been
 * closed meanwhile; then there is nothing to draw.
 */
static void ai_pane_paint_replay(void *data)
{
 FENSTER *wf;

 (void)data;
 if (!WpeEditor)
  return;
 wf = ai_pane_existing(WpeEditor);
 if (wf)
  ai_pane_draw(wf);
}

/**
 * ai_pane_draw - Draw the pane and keep the caret in view.
 * @wf: the pane.
 *
 * The drawing itself, run by the screen's owner when it is the pane's turn.
 * The pane is an ordinary window, so the caret belongs to whichever window
 * is FOCUSED: it sits in the chat input row only while the pane itself is
 * focused; when the user has switched to their file (or a background task
 * runs), the pane repaints in the background and the caret stays in the
 * user's window.
 */
static void ai_pane_draw(FENSTER *wf)
{
 FENSTER *caret = ai_caret_window(ai_top_window(wf));
 int pane_focused = ai_pane_is_focused(wf);

 ai_pane_reflow(wf);                 /* the rows at the pane's present width */
 ai_pane_place_view(wf, pane_focused);
 e_window_show_written(wf);          /* never over a zoomed window in front */
 e_cursor(caret, 0);
 e_refresh();
}

/**
 * ai_pane_paint - Repaint the pane and keep the caret in view.
 * @wf: the pane (unused: the owner draws the pane that exists).
 *
 * What the user sees: while a box owns the screen a streaming token or the
 * working spinner never draws over it; the buffer already holds the new
 * text and the pane is drawn when the box closes.  The decision is the
 * owner's (wpe_paint_show), not a test made here.
 */
static void ai_pane_paint(FENSTER *wf)
{
 (void)wf;
 wpe_paint_show(ai_pane_paint_replay, NULL, AI_PANE_PAINT_WHAT);
}

/**
 * ai_pane_trace_view - Say, under the trace, where the pane's view is.
 * @top: the transcript row on the view's first line (0 is the top).
 * @bottom: the view offset that pins the input.
 *
 * One line after each change of the view, written after the paint was asked
 * (the bytes of a paint that ran now are flushed by then), so a test that
 * pages back waits for this line and reads the page, instead of taking two
 * equal pages for the top.  Nothing is written when no trace is open.
 */
static void ai_pane_trace_view(int top, int bottom)
{
 wpe_ui_trace("pane view top=%d bottom=%d", top, bottom);
}

/**
 * ai_pane_scroll - Browse the transcript by @delta lines.
 * @wf: the pane.
 *
 * The view holds until the next input key: that key repaints and snaps back
 * to the input (ai_pane_paint pins the bottom), so PgUp/PgDn, the arrows and
 * the mouse wheel browse, then typing returns to the prompt.  Every way of
 * browsing comes through here, so they all lock the view the same way.
 */
static void ai_pane_scroll(FENSTER *wf, int delta)
{
 BUFFER *b = e_window_text(wf);
 SCHIRM *s = e_window_screen(wf);
 int bottom = ai_pane_bottom_offset(wf);          /* view offset that pins the input */

 /* A focused window always re-pins its view to keep the caret visible
    (e_cursor), so moving the view offset alone is undone at once.  Scroll the
    transcript one/page line at a time AND park the caret on the top visible
    line, so e_cursor is already satisfied and leaves the offset where we put it
    -- the pager feel a chat wants.  Reaching the bottom pin leaves browse mode
    and snaps back to the prompt. */
 s->c.y += delta;
 if (s->c.y < 0) s->c.y = 0;
 if (s->c.y >= bottom) {
  g_ai_scroll_lock = 0;
  ai_pane_paint(wf);
  ai_pane_trace_view(s->c.y, bottom);
  return;
 }
 g_ai_scroll_lock = 1;
 e_buffer_cursor_set(b, s->c.y, 0);
 ai_pane_paint(wf);
 ai_pane_trace_view(s->c.y, bottom);
}

/**
 * ai_pane_rows_nomem - The pane could not get the memory for its rows.
 * @b: the pane buffer.
 *
 * The transcript and the prompt stay as they were and the status row says
 * the assistant's rows were refused, as it does for any other change the
 * editor cannot make for want of memory; the user keeps the editor and
 * their files.  Return: E_BUFFER_NOMEM, for the caller to stop on.
 */
static int ai_pane_rows_nomem(BUFFER *b)
{
 wpe_buffer_say_nomem(b, "the assistant's row");
 return(E_BUFFER_NOMEM);
}

/**
 * ai_pane_trace_rows - Note in the trace how many rows and roles the pane has.
 * @b: the pane buffer.
 *
 * One line after every change of the row count, so a test can see that the
 * roles table is as long as the buffer at each step, not only at the end.
 */
static void ai_pane_trace_rows(BUFFER *b)
{
 wpe_buffer_trace("pane rows=%d roles=%d", b->mxlines, g_ai_roles_n);
}

/**
 * ai_pane_rows_insert - Open `n` empty rows at `y` of the pane, written by `role`.
 * @b: the pane buffer.
 * @y: where the first new row goes; past the end means the end.
 * @n: how many rows.
 * @role: who writes them (enum ai_role).
 *
 * The one way the pane gains rows: the buffer's owner makes them in one step
 * and the table of who wrote each row grows in the same function, so a row
 * never reaches the screen without its colour.  The user's block marks and the
 * cursor follow the rows they were on.  When memory is short nothing is
 * added and the status row says so.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM when no row was added: the caller
 * must not write into rows it did not get.
 */
static int ai_pane_rows_insert(BUFFER *b, int y, int n, int role)
{
 STRING *lines;
 int i, r;
 if (n <= 0) return(E_BUFFER_OK);
 if (y < 0) y = 0;
 if (y > b->mxlines) y = b->mxlines;
 lines = malloc((size_t)n * sizeof(STRING));
 if (!lines)
  return(ai_pane_rows_nomem(b));
 for (i = 0; i < n; i++)
  if (e_buffer_line_new(b, &lines[i]) != E_BUFFER_OK) {
   e_buffer_lines_free(lines, i);
   return(ai_pane_rows_nomem(b));
  }
 r = e_buffer_splice(b, y, 0, lines, n, NULL, 0, E_BUFFER_STEP_NEW);
 if (r != E_BUFFER_OK) {
  e_buffer_lines_free(lines, n);
  return(ai_pane_rows_nomem(b));
 }
 free(lines);
 ai_roles_insert(b, y, n, role);
 ai_pane_trace_rows(b);
 return(E_BUFFER_OK);
}

/**
 * ai_pane_rows_drop - Take `n` rows from `y` out of the pane.
 * @b: the pane buffer.
 * @y: the first row to go.
 * @n: how many; fewer when the buffer ends sooner.
 *
 * The one way the pane loses rows: the table of who wrote each row loses the
 * same ones in the same function, and a block the user marked on or under the
 * rows moves up onto text that still exists instead of pointing past the
 * end.  A pane left without any row keeps one empty row.  When memory is
 * short nothing is taken and the status row says so.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM when the rows are all still there.
 */
static int ai_pane_rows_drop(BUFFER *b, int y, int n)
{
 if (y < 0 || y >= b->mxlines || n <= 0) return(E_BUFFER_OK);
 if (n > b->mxlines - y) n = b->mxlines - y;
 if (e_buffer_delete_lines(b, y, n, E_BUFFER_STEP_NEW) != E_BUFFER_OK)
  return(ai_pane_rows_nomem(b));
 ai_roles_remove(b, y, n);
 ai_pane_trace_rows(b);
 return(E_BUFFER_OK);
}

/**
 * ai_pane_set_row_bytes - Overwrite pane row `y` with the first `n` bytes of
 * `text`, as a whole line (no new row added).
 * @b: the pane buffer, holding row `y`.
 *
 * The row ends with a line break, as every finished row of the pane does; a
 * wrapped line's rows lose theirs afterwards (ai_pane_mark_continuation).
 */
static void ai_pane_set_row_bytes(BUFFER *b, int y, const char *text, size_t n)
{
 if (e_buffer_set_line_ended(b, y, text, (int)n, WPE_WR) == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the assistant's row");
}

/**
 * ai_pane_set_line - Overwrite pane row @y with @text in place.
 * @wf: the pane.
 *
 * No row is added: the stream line, the input rows and a status that
 * replaces the waiting line all change under the user's eyes without the
 * transcript moving.
 */
static void ai_pane_set_line(FENSTER *wf, int y, const char *text)
{
 BUFFER *b = e_window_text(wf);
 if (y < 0) y = 0;
 if (y >= b->mxlines) y = b->mxlines - 1;
 ai_pane_set_row_bytes(b, y, text, strlen(text));
}

/**
 * ai_pane_set_last - Replace the text of the stream line in place.
 * @wf: the pane.
 *
 * A partial line grows token by token as the model streams, the "live
 * typing" a real chat has, instead of a whole line appearing at once.
 */
static void ai_pane_set_last(FENSTER *wf, const char *text)
{
 ai_pane_set_line(wf, ai_stream_y(wf), text);
 ai_pane_note_unwrapped(text);
 ai_pane_paint(wf);
}

/**
 * ai_pane_set_last_role - Change who owns the stream line.
 * @wf: the pane.
 * @role: the writer (enum ai_role).
 *
 * A waiting line that becomes an error, a spinner label that the chat's
 * "AI:" line takes over: the colour follows the line's new owner at once.
 */
static void ai_pane_set_last_role(FENSTER *wf, int role)
{
 ai_roles_set(e_window_text(wf), ai_stream_y(wf), role);
}

/**
 * ai_pane_set_last_as - Replace the stream line's text and its owner together.
 */
static void ai_pane_set_last_as(FENSTER *wf, const char *text, int role)
{
 ai_pane_set_line(wf, ai_stream_y(wf), text);
 ai_pane_set_last_role(wf, role);
 ai_pane_note_unwrapped(text);
 ai_pane_paint(wf);
}

/**
 * ai_input_drop_last_row - Take the pane's last row out of the input region.
 * @b: the pane buffer, whose last row belongs to the input region.
 *
 * The region counts the row as gone only when the pane lost it.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM with the row still there.
 */
static int ai_input_drop_last_row(BUFFER *b)
{
 if (ai_pane_rows_drop(b, b->mxlines - 1, 1) != E_BUFFER_OK)
  return(E_BUFFER_NOMEM);
 g_ai_input_rows--;
 return(E_BUFFER_OK);
}

/**
 * ai_input_fit_rows - Give the input region exactly @want rows.
 * @b: the pane buffer.
 *
 * The region grows and shrinks at the end of the pane as line breaks are
 * typed and deleted, never below its one "> " row, and the rows are recorded
 * as plain text so they never take a transcript colour.  The region counts
 * only the rows the pane really gave it: when memory runs out it stops at
 * the rows it has, and the status row says so.
 * Return: E_BUFFER_OK when the region has @want rows, else E_BUFFER_NOMEM.
 */
static int ai_input_fit_rows(BUFFER *b, int want)
{
 int r = E_BUFFER_OK;

 while (r == E_BUFFER_OK && g_ai_input_rows < want) {
  r = ai_pane_rows_insert(b, b->mxlines, 1, AI_ROLE_ASSISTANT);
  if (r == E_BUFFER_OK)
   g_ai_input_rows++;
 }
 while (r == E_BUFFER_OK && g_ai_input_rows > want && g_ai_input_rows > 1)
  r = ai_input_drop_last_row(b);
 ai_roles_sync(b);
 return(r);
}

/**
 * ai_input_put_row - Paint one line of the input text as pane row @y.
 * @wf: the pane.
 * @first: the line is the first of the input.
 * @text: the start of the line; @len: its bytes.
 *
 * The first line shows the "> " prompt, the ones under it are indented by
 * the same width, so a multi-line prompt reads as one block.
 */
static void ai_input_put_row(FENSTER *wf, int y, int first,
                             const char *text, int len)
{
 size_t cap = (size_t)len + AI_INPUT_ROW_PAD;
 char *row = malloc(cap);
 const char *prefix;
 if (!row)
  return;
 if (first)
  prefix = AI_INPUT_PROMPT;
 else
  prefix = AI_INPUT_INDENT;
 snprintf(row, cap, "%s%.*s", prefix, len, text);
 if (!wpe_row_is(e_window_text(wf), y, row))     /* a long prompt is not rewritten row by row at each key */
  ai_pane_set_line(wf, y, row);
 free(row);
}

/**
 * ai_input_layout - Lay the input text out in the pane's last rows.
 * @wf: the pane.
 *
 * The region is the pane's last g_ai_input_rows rows: one for each '\n'
 * line of the text, and more under a line that is wider than the pane, so a
 * long prompt reads in full and the transcript above it stays where it is.
 * An empty input still has its "> " row.  Nothing is painted.
 */
static void ai_input_layout(FENSTER *wf)
{
 BUFFER *b = e_window_text(wf);
 int want = ai_input_row_count(wf);
 AiInputRow r = {0};
 int i = 0;

 if (ai_input_fit_rows(b, want) != E_BUFFER_OK)
  return;                     /* the status row says the rows were refused */
 while (ai_input_rows_next(wf, &r)) {
  ai_input_put_row(wf, b->mxlines - want + i, r.start == 0,
                   g_ai_input + r.start, r.len);
  i++;
 }
}

/**
 * ai_input_render - Redraw the input region from the input text.
 * @wf: the pane.
 *
 * Every change to the input ends here, so what the user sees is always the
 * text that Enter would send.
 */
static void ai_input_render(FENSTER *wf)
{
 ai_input_layout(wf);
 ai_pane_paint(wf);
}

/**
 * ai_pane_commit - Finish the stream line and open an empty one after it.
 * @wf: the pane.
 *
 * The new line goes BEFORE the input region when the chat owns the bottom
 * rows, so the reply keeps reading down towards the "> " row.
 * Return: E_BUFFER_OK, or E_BUFFER_NOMEM when memory is short: the finished
 * line is still the stream line, and writing the next one now would replace
 * it, so the caller leaves the next text where it is.
 */
static int ai_pane_commit(FENSTER *wf)
{
 BUFFER *b = e_window_text(wf);
 int at;
 /* The pane's own opening row: a task that writes its first line through the
    stream line (a spinner, an edit's status) takes that row rather than
    opening a second one under it, so the pane does not start with a blank. */
 if (ai_pane_row_is_free(b, 0))
  return(E_BUFFER_OK);
 if (g_ai_chat_focus && b->mxlines > g_ai_input_rows)
  at = b->mxlines - g_ai_input_rows;
 else
  at = b->mxlines;
 return(ai_pane_rows_insert(b, at, 1, AI_ROLE_ASSISTANT));   /* the stream line is the reply's */
}

/**
 * ai_pane_append_lines - Add the lines of `text` at the end of the pane.
 * @b: the pane buffer.
 * @text: lines separated by '\n'; the empty ones are left out.
 * @role: who wrote them (enum ai_role).
 *
 * A note the assistant writes outside a chat (a task dropped with its
 * window) lands under the transcript as its own rows, each in its writer's
 * colour from the first paint, and is wrapped to the pane's width when the
 * pane next paints.  When memory runs out the lines already added stay, the
 * rest are left out and the status row says so.
 */
static void ai_pane_append_lines(BUFFER *b, const char *text, int role)
{
 const char *p = text;
 while (*p) {
  const char *nl = strchr(p, '\n');
  int len;
  if (nl)
   len = (int)(nl - p);
  else
   len = (int)strlen(p);
  if (len > 0) {
   int at = b->mxlines;
   if (ai_pane_rows_insert(b, at, 1, role) != E_BUFFER_OK)
    return;
   ai_pane_set_row_bytes(b, at, p, (size_t)len);
  }
  if (!nl)
   break;
  p = nl + 1;
 }
}

/**
 * ai_tr_line - Append one finished transcript line as `role`.
 * @wf: the pane.
 * @str: the text.
 * @role: who wrote it (enum ai_role).
 *
 * The input region (if any) stays at the very bottom: the line goes just
 * above it.
 */
static void ai_tr_line(FENSTER *wf, const char *str, int role)
{
 BUFFER *b = e_window_text(wf);
 int at;
 ai_pane_note_unwrapped(str);
 if (!g_ai_chat_focus) {
  ai_pane_append_lines(b, str, role);
  return;
 }
 at = b->mxlines - g_ai_input_rows;      /* first input-region line */
 if (at < 0) at = 0;
 if (ai_pane_rows_insert(b, at, 1, role) != E_BUFFER_OK)
  return;                                /* no row: the line is left out, not written over another */
 ai_pane_set_line(wf, at, str);
}

#define AI_PANE_MIN_COLS 16
/**
 * ai_pane_width - Columns the pane wraps reply text to.
 * @wf: the pane.
 *
 * Inside its two borders, never wider than the line buffer, capped at the
 * readable prose measure AI_PANE_MAX_COLS, and never absurdly small.  Chat
 * streaming, every pane message and the re-wrap after a width change share
 * this, so a line always breaks the same way.
 */
static int ai_pane_width(FENSTER *wf)
{
 int w = wf->e.x - wf->a.x - 2;
 if (w > e_window_text(wf)->mx.x - 1) w = e_window_text(wf)->mx.x - 1;
 if (w > AI_PANE_MAX_COLS) w = AI_PANE_MAX_COLS;
 if (w < AI_PANE_MIN_COLS) w = AI_PANE_MIN_COLS;
 return w;
}

/**
 * ai_pending_ends_whole - Does the stream line end on a whole character?
 * @s: the chat.
 *
 * The reply arrives byte by byte, so the line can stop inside a multi-byte
 * character; the line is wrapped only once that character is complete, or
 * its parts would be counted as columns of their own.
 * Return: 1 when the last character is whole.
 */
static int ai_pending_ends_whole(const ai_chat_session *s)
{
 size_t at = s->plen;
 int tail = 0;
 unsigned char lead;
 while (at > 0 && tail < E_UTF8_MAX_BYTES - 1 && ai_utf8_continues(s->pending[at - 1])) {
  at--;
  tail++;
 }
 if (at == 0) return 1;                  /* only stray continuation bytes */
 lead = (unsigned char)s->pending[at - 1];
 if (!e_utf8_is_lead(lead)) return 1;    /* a plain byte, then its stray continuations */
 return e_utf8_charlen(lead) <= tail + 1;   /* a lead alone (tail 0) is a cut character */
}

/**
 * ai_stream_wrap - Break the stream line at the pane width.
 * @s: the chat; @wf: the pane.
 *
 * The same wrapper as the re-wrap after a width change (ai_wrap_cut) says
 * where the row ends: when the line no longer fits it is emitted up to its
 * last space (a hard break when the run has none) and the rest carries over
 * to a fresh row, so a long reply reads DOWN the window instead of
 * scrolling off to the right, and a streamed row is the row a re-wrap
 * would make.  Continuation rows carry no "AI:" prefix, as in a real chat.
 */
static void ai_stream_wrap(ai_chat_session *s, FENSTER *wf)
{
 int brk, rem;
 if (!ai_pending_ends_whole(s)) return;
 if (!ai_wrap_cut(s->pending, ai_pane_width(wf), ai_pane_row_bytes(wf), &brk)) return;
 { char saved = s->pending[brk];         /* emit pending[0..brk) as one line */
   int r;
   s->pending[brk] = '\0';
   ai_pane_set_last(wf, s->pending);
   r = ai_pane_commit(wf);
   s->pending[brk] = saved;
   if (r != E_BUFFER_OK)
    return;                              /* no fresh row: the text stays pending, none is lost */
 }
 /* The fresh row goes on with the same line: recorded so a later change of
    width joins the reply back and wraps it again whole. */
 ai_pane_mark_continuation(e_window_text(wf), ai_stream_y(wf));
 rem = (int)s->plen - brk;
 if (rem < 0) rem = 0;
 memmove(s->pending, s->pending + brk, (size_t)rem);
 s->pending[rem] = '\0';
 s->plen = rem;
}

/* ----- the transcript follows the pane's width ------------------------------
 * The rows were wrapped at the width of the moment they were written.  When
 * Messages opens beside the pane (a build, a changeset review), the terminal
 * is resized or Messages closes again, the pane's width changes and every
 * earlier row would be cut at the new border or leave the new room unused.
 * The functions below join each wrapped line back together from its
 * continuation rows and wrap it again at the present width, before the pane
 * is painted, so the user reads the whole transcript at any width. */

/**
 * ai_pane_transcript_rows - Rows that hold the transcript (not the input).
 * @wf: the pane.
 */
static int ai_pane_transcript_rows(FENSTER *wf)
{
 int n = e_window_text(wf)->mxlines;
 if (g_ai_chat_focus) n -= g_ai_input_rows;
 if (n < 0) n = 0;
 return n;
}

/**
 * ai_pane_line_start - The first row of the logical line row `y` belongs to.
 */
static int ai_pane_line_start(int y)
{
 while (y > 0 && ai_row_continues(y)) y--;
 return y;
}

/**
 * ai_pane_stream_line_is_live - May a task still rewrite the stream row in place?
 *
 * The spinner, the waiting line and the tool status are written whole onto
 * the stream row by writers that do not wrap.  While one of them may still
 * come, the stream row's line is left as it is: a split row would be half
 * overwritten by the next tick.  It is re-wrapped at the first paint after
 * the task ends (see g_ai_rows_live_stale).
 */
static int ai_pane_stream_line_is_live(void)
{
 if (wpe_ai_busy()) return 1;
 if (g_ai_chat && g_ai_chat->active) return 1;
 return 0;
}

/**
 * ai_pane_logical_line_at - Which logical line row `y` belongs to (0-based).
 *
 * Counted so the line the user was reading can be found again after the
 * rows under it have changed.
 */
static int ai_pane_logical_line_at(int y)
{
 int r, n = 0;
 for (r = 1; r <= y && r < g_ai_roles_n; r++)
  if (!ai_row_continues(r)) n++;
 return n;
}

/**
 * ai_pane_row_of_logical_line - The first row of logical line `n`.
 * @b: the pane buffer.
 *
 * The last line's first row when the transcript is shorter than that.
 */
static int ai_pane_row_of_logical_line(BUFFER *b, int n)
{
 int r, seen = -1, start = 0;
 for (r = 0; r < b->mxlines; r++) {
  if (r > 0 && ai_row_continues(r)) continue;
  seen++;
  start = r;
  if (seen == n) return r;
 }
 return start;
}

/**
 * ai_pane_join_line - The logical line that starts at row `y0`, as one string.
 * @b: the pane buffer.
 * @y0: the first row of the line.
 * @limit: rows beyond this are not part of the transcript being laid out.
 * @rows: out, the rows the line spans.
 *
 * The rows are concatenated as they are: the wrapper left the break space on
 * the row it cut after, and a hard cut inside a word left none, so the join
 * reads exactly as the line was written.  Return: malloc'd text, or NULL.
 */
static char *ai_pane_join_line(BUFFER *b, int y0, int limit, int *rows)
{
 size_t total = 0;
 int y;
 char *t;
 for (y = y0; y < limit; y++) {
  int l;
  if (y > y0 && !ai_row_continues(y)) break;
  l = wpe_row_stored(b, y) ? wpe_row_len(b, y) : 0;
  if (l > 0) total += (size_t)l;
 }
 *rows = y - y0;
 t = malloc(total + 1);
 if (!t) return NULL;
 total = 0;
 for (y = y0; y < y0 + *rows; y++) {
  int l = wpe_row_stored(b, y) ? wpe_row_len(b, y) : 0;
  total += (size_t) wpe_row_copy(b, y, 0, t + total, l);
 }
 t[total] = '\0';
 return t;
}

/**
 * ai_wrap_rows - How many rows `text` takes when wrapped at `width` columns
 * and `max_bytes` bytes.
 */
static int ai_wrap_rows(const char *text, int width, int max_bytes)
{
 const char *p = text;
 int n = 0, cut;
 if (!*p) return 1;
 while (*p) {
  n++;
  if (!ai_wrap_cut(p, width, max_bytes, &cut)) break;
  p += cut;
 }
 return n;
}

/**
 * ai_pane_rewrap_line - Lay the logical line at row `y0` out again at `width`.
 * @wf: the pane.
 * @y0: the first row of the line.
 * @limit: the end of the rows being laid out.
 * @width: the columns a row may use.
 *
 * The line keeps its writer's role on every row; rows are added or dropped
 * at its end as the new width needs.  Return: the rows the line now spans.
 */
static int ai_pane_rewrap_line(FENSTER *wf, int y0, int limit, int width)
{
 BUFFER *b = e_window_text(wf);
 int old_rows, new_rows, role, y;
 const char *p;
 char *text = ai_pane_join_line(b, y0, limit, &old_rows);
 if (!text) return old_rows;
 role = ai_role_of(y0);
 new_rows = ai_wrap_rows(text, width, ai_pane_row_bytes(wf));
 if (old_rows < new_rows &&
     ai_pane_rows_insert(b, y0 + old_rows, new_rows - old_rows, role) != E_BUFFER_OK) {
  free(text);                      /* the line stays laid out as it was */
  return old_rows;
 }
 if (old_rows > new_rows &&
     ai_pane_rows_drop(b, y0 + new_rows, old_rows - new_rows) != E_BUFFER_OK) {
  free(text);
  return old_rows;
 }
 p = text;
 for (y = y0; y < y0 + new_rows; y++) {
  int cut;
  int more = ai_wrap_cut(p, width, ai_pane_row_bytes(wf), &cut);
  ai_pane_set_row_bytes(b, y, p, (size_t)cut);
  ai_roles_set(b, y, role);
  if (y > y0) ai_pane_mark_continuation(b, y);
  p += cut;
  if (!more) break;
 }
 free(text);
 return new_rows;
}

/**
 * ai_pane_view_after_reflow - Put the view back where the user was reading.
 * @wf: the pane.
 * @held: the user had scrolled the transcript (the view is held).
 * @top_line: the logical line that was at the top of the held view.
 * @rows_changed: the row count differs from before the re-wrap.
 *
 * A held view shows the same logical line at its top as before, now over
 * its new rows; otherwise the input row (or the last line) is pinned to the
 * bottom as every paint does.  A block mark made on rows that no longer
 * exist as marked is dropped rather than left on other text.
 */
static void ai_pane_view_after_reflow(FENSTER *wf, int held, int top_line,
                                      int rows_changed)
{
 BUFFER *b = e_window_text(wf);
 SCHIRM *s = e_window_screen(wf);
 if (rows_changed) {
  e_buffer_mark_set(b, E_BUFFER_MARK_BEGIN, 0, 0);
  e_buffer_mark_set(b, E_BUFFER_MARK_END, 0, 0);
 }
 s->c.x = 0;                 /* every row fits the width: no sideways scroll */
 if (held) {
  s->c.y = ai_pane_row_of_logical_line(b, top_line);
 } else {
  e_buffer_cursor_set(b, b->mxlines - 1, 0);
 }
 ai_pane_place_view(wf, ai_pane_is_focused(wf));
}

/**
 * ai_pane_reflow_is_owed - Is a pass owed at the present width?
 * @live: a task may still rewrite the stream row.
 *
 * Yes when a line was left at an old width because a task was rewriting
 * it, or a row was written whole and wider than the pane, and no task is
 * rewriting the stream row now.
 */
static int ai_pane_reflow_is_owed(int live)
{
 if (live) return 0;
 return g_ai_rows_live_stale || g_ai_rows_unwrapped;
}

/**
 * ai_pane_reflow - Lay the transcript out again when the pane's width changed.
 * @wf: the pane.
 *
 * Nothing to do while the rows are already at the pane's width.  Otherwise
 * every logical line above the input region is joined from its rows and
 * wrapped again at the present width: a narrowed pane shows every word of
 * every line over more rows, a widened pane uses its room.  The stream
 * row's line is skipped while a task may still rewrite it and caught up at
 * the first paint after that.  Runs before every paint of the pane, so the
 * user never sees a clipped transcript.
 */
static void ai_pane_reflow(FENSTER *wf)
{
 BUFFER *b = e_window_text(wf);
 int width = ai_pane_width(wf);
 int live = ai_pane_stream_line_is_live();
 int held = ai_pane_keeps_browsed_view();
 int top_line = 0, limit, y, rows_before;

 if (width == g_ai_rows_width && !ai_pane_reflow_is_owed(live))
  return;
 wpe_ai_trace("pane reflow: width %d -> %d, %d rows, live %d, held %d",
              g_ai_rows_width, width, b->mxlines, live, held);
 ai_roles_sync(b);
 rows_before = b->mxlines;
 limit = ai_pane_transcript_rows(wf);
 if (live && limit > 0)
  limit = ai_pane_line_start(limit - 1);        /* leave the stream line alone */
 if (held)
  top_line = ai_pane_logical_line_at(e_window_screen(wf)->c.y);
 for (y = 0; y < limit; ) {
  int before = b->mxlines;
  int rows = ai_pane_rewrap_line(wf, y, limit, width);
  limit += b->mxlines - before;
  y += rows;
 }
 g_ai_rows_width = width;
 g_ai_rows_live_stale = live;
 g_ai_rows_unwrapped = 0;
 if (g_ai_chat_focus)
  ai_input_layout(wf);                          /* the prompt at the new width too */
 ai_pane_view_after_reflow(wf, held, top_line, b->mxlines != rows_before);
}

/**
 * wpe_ai_pane_before_paint - The window painter is about to paint `f`.
 * @f: the window being painted.
 *
 * Called from the shared painter for every window, so the pane's rows are
 * laid out at its present width on every repaint under the terminal, X11 and
 * Wayland alike -- after a build opened Messages beside it, a resize, or a
 * window the pane shared the strip with closed; any other window is left
 * alone.
 */
void wpe_ai_pane_before_paint(FENSTER *f)
{
 if (!ai_is_pane(f)) return;
 ai_pane_reflow(f);
}

/* ----- saving the transcript ---------------------------------------------
 * The pane is read-only and backs no file, so the editor's own save refuses
 * it.  F2, File > Save and File > Save As write the transcript instead: its
 * logical lines as the pane shows them, one per line, unwrapped.  The first
 * save asks a name in the editor's Save As dialog under its own title, and
 * the pane keeps that name until it is closed. */
#define AI_TRANSCRIPT_DIALOG_TITLE "Save transcript"
#define AI_TRANSCRIPT_SAY_MAX      WPE_WRITE_SENTENCE_MAX

/* The file the transcript was last saved to (absolute), NULL before the first save. */
static char *g_ai_transcript_path = NULL;
/* How the last write of the transcript ended, as the write owner reported it
 * (we_write.c): written, or failed with a reason, and any special bit the
 * file kept or lost.  Only read after a write has been made. */
static WpeWriteOutcome g_ai_transcript_outcome;

/**
 * ai_transcript_forget - The pane closed: its next transcript asks a name again.
 *
 * A new pane starts a new conversation; F2 there must not overwrite the file
 * the previous one was saved to without asking.
 */
static void ai_transcript_forget(void)
{
 free(g_ai_transcript_path);
 g_ai_transcript_path = NULL;
}

/**
 * ai_transcript_absolute - @name as an absolute path, malloc'd.
 *
 * The Save As dialog answers with a name relative to the directory it was
 * showing; the pane keeps the absolute path, so a later F2 writes to the same
 * file whatever directory the editor is in by then.
 */
static char *ai_transcript_absolute(const char *name)
{
 char cwd[WPE_PATH_SIZE];            /* the directory the dialog was in */
 size_t n;
 char *p;
 if (name[0] == DIRC || !getcwd(cwd, sizeof cwd))
  return strdup(name);
 n = strlen(cwd) + strlen(name) + 2;
 p = malloc(n);
 if (p)
  snprintf(p, n, "%s/%s", cwd, name);
 return p;
}

/**
 * ai_transcript_put_lines - Write the transcript's logical lines to @fp.
 * @wf: the pane.
 *
 * Each logical line is joined back from the rows the wrapper cut it into, so
 * the file reads at any width as the conversation was written; the input
 * rows under the transcript are not part of it.
 * Return: 0, or -1 when a write failed (errno says why).
 */
static int ai_transcript_put_lines(FENSTER *wf, FILE *fp)
{
 BUFFER *b = e_window_text(wf);
 int limit, y = 0;
 ai_roles_sync(b);
 limit = ai_pane_transcript_rows(wf);
 while (y < limit) {
  int rows = 1;
  char *line = ai_pane_join_line(b, y, limit, &rows);
  if (!line)
   return -1;
  if (fputs(line, fp) == EOF || fputc('\n', fp) == EOF) {
   free(line);
   return -1;
  }
  free(line);
  if (rows < 1)
   rows = 1;
  y += rows;
 }
 return 0;
}

/**
 * ai_transcript_mark_cut - Record that the transcript stopped before its end.
 * @o: the outcome of a stream that closed without an error of its own;
 * @err: why the lines stopped.
 *
 * The lines could not all be built (no memory) though every byte given to
 * the file reached it, so the stream reports nothing wrong.  The file is
 * shorter than the conversation, which the user must be told: the outcome
 * becomes a failed write, and the file may be cut short.
 */
static void ai_transcript_mark_cut(WpeWriteOutcome *o, int err)
{
 o->status = WPE_WRITE_FAILED;
 o->err = err;
 o->restore_err = ENOENT;
 o->bak_path[0] = '\0';
}

/**
 * ai_transcript_write - Write the pane's transcript to @path.
 * @wf: the pane; @path: the file.
 *
 * The file is written by the write owner (we_write.c), as the editor writes
 * any file the user names: a link at the name is followed, a setgid or sticky
 * bit the old file had is taken off, and the outcome says what happened.  It
 * is left in g_ai_transcript_outcome for wpe_ai_pane_report_save.  The pane
 * itself is left as it is: read-only, never marked modified.
 * Return: 0 when the file holds the transcript, else -1.
 */
static int ai_transcript_write(FENSTER *wf, const char *path)
{
 WpeWriteOutcome *o = &g_ai_transcript_outcome;
 FILE *fp = wpe_write_stream_open(path, o);
 int put_err = 0;

 if (fp) {
  if (ai_transcript_put_lines(wf, fp))
   put_err = errno ? errno : EIO;
  if (wpe_write_stream_close(fp, o) == 0 && put_err)
   ai_transcript_mark_cut(o, put_err);
 }
 wpe_ai_trace("transcript save path=%s err=%d", path,
              o->status == WPE_WRITE_WRITTEN ? 0 : o->err);
 return o->status == WPE_WRITE_WRITTEN ? 0 : -1;
}

/**
 * ai_transcript_base_name - The file name the status row shows for @path.
 */
static const char *ai_transcript_base_name(const char *path)
{
 const char *slash = strrchr(path, DIRC);
 if (slash)
  return slash + 1;
 return path;
}

/**
 * ai_transcript_sentence - The words for how the last transcript save ended.
 * @say, @n: the room; @name: the file name the status row shows.
 *
 * A failure names the file and the system's reason.  A save that worked says
 * "saved <name>", unless the write owner has something true to add (a
 * special bit the file keeps because it could not be taken off), and then it
 * says the owner's sentence instead.
 */
static void ai_transcript_sentence(char *say, size_t n, const char *name)
{
 const WpeWriteOutcome *o = &g_ai_transcript_outcome;

 if (o->status != WPE_WRITE_WRITTEN) {
  snprintf(say, n, "could not save %s: %s", name, strerror(o->err));
  return;
 }
 if (wpe_write_sentence(say, n, o, WPE_WRITE_THEN_NOTHING_MORE) == 0)
  snprintf(say, n, "saved %s", name);
}

/**
 * wpe_ai_pane_report_save - Say on the status row how the last save went.
 * @f: any window of the desktop (the bar takes its colours).
 *
 * "saved <name>" tells the user the transcript is on disk and where; a
 * failure names the file and the reason, and a special bit the file keeps
 * is named, so nothing fails or surprises in silence.
 */
void wpe_ai_pane_report_save(FENSTER *f)
{
 char say[AI_TRANSCRIPT_SAY_MAX];
 if (!g_ai_transcript_path)
  return;
 ai_transcript_sentence(say, sizeof say, ai_transcript_base_name(g_ai_transcript_path));
 e_status_say(f, say);
}

/**
 * wpe_ai_pane_write_transcript - Save the transcript under the name the user chose.
 * @wf: the pane; @name: the name typed in the Save As dialog.
 *
 * Called by the Save As dialog when it is confirmed for the pane.  The name
 * is kept, so the next F2 saves there without asking.  The caller reports
 * the outcome with wpe_ai_pane_report_save once its dialog is gone.
 * Return: 0 on success, -1 when the file could not be written.
 */
int wpe_ai_pane_write_transcript(FENSTER *wf, const char *name)
{
 char *path = ai_transcript_absolute(name);
 if (!path)
  return -1;
 ai_transcript_forget();
 g_ai_transcript_path = path;
 return ai_transcript_write(wf, path);
}

/**
 * wpe_ai_is_pane - Is window @f the AI pane?
 *
 * The file commands ask this before they treat a window as a file: the pane
 * saves its transcript instead of refusing the key.
 */
int wpe_ai_is_pane(FENSTER *f)
{
 return ai_is_pane(f);
}

/**
 * wpe_ai_pane_save_as - File > Save As on the pane: ask a name, then save.
 * @f: the pane.
 *
 * Opens the editor's Save As dialog under the title "Save transcript"; the
 * dialog writes the transcript when the user confirms a name, and Esc
 * leaves everything as it was.  Return: what the dialog's creation returned.
 */
int wpe_ai_pane_save_as(FENSTER *f)
{
 return WpeSaveAsManagerTitled(f, AI_TRANSCRIPT_DIALOG_TITLE);
}

/**
 * wpe_ai_pane_save - F2 or File > Save on the pane.
 * @f: the pane.
 *
 * The first time it asks a name, as Save As does; once the transcript has a
 * name, it is written there again without a question, and the status row
 * says so.  Return: 0.
 */
int wpe_ai_pane_save(FENSTER *f)
{
 if (!g_ai_transcript_path)
  return wpe_ai_pane_save_as(f);
 ai_transcript_write(f, g_ai_transcript_path);
 wpe_ai_pane_report_save(f);
 return 0;
}

/* A "working" indicator for a task waiting on the model: a rotating -\|/ plus
 * the seconds elapsed, redrawn in place on one pane line so a slow local
 * model looks alive instead of frozen.  The task's heartbeat (ai_op_tick)
 * calls ai_spin_cb about 8 times a second. */
/* Room for the words the waiting line adds: the phase, the prompt estimate,
 * the usual time and what the server reported. */
#define AI_SPIN_WORDS_MAX WPE_AI_LIVE_LINE_MAX

typedef struct {
 FENSTER *f;
 const char *label;
 int i;
 int open;        /* the pane's stream line is this task's waiting line */
 long out_tok;    /* tokens of the answer so far (estimated from its bytes), 0 = none yet */
 long ctx_tok;    /* tokens the window held after the last turn, 0 = not known yet        */
 int  win_tok;    /* the window the run is sized for, 0 = not shown                        */
 char words[AI_SPIN_WORDS_MAX]; /* what the wait is doing, after "(Esc cancels)": "" = nothing */
} ai_spin;

/* Room for the gauge after the seconds: "  out 1.2k tok  ctx 21k/32k". */
#define AI_SPIN_GAUGE_MAX 64
/* One thousand tokens, for the short forms in the gauge. */
#define AI_TOKENS_K 1000L

/**
 * ai_tokens_k - A token count in thousands with one decimal: 1234 -> "1.2k".
 * @tokens: the count; @buf: destination; @n: its size.
 */
static void ai_tokens_k(long tokens, char *buf, size_t n)
{
 wpe_fmt_shown(buf, n, "%ld.%ldk", tokens / AI_TOKENS_K,
               (tokens % AI_TOKENS_K) / (AI_TOKENS_K / 10));
}

/**
 * ai_spin_gauge - The waiting line's gauge: the answer so far and how full the window is.
 * @sp: the spinner; @buf: destination; @n: its size.
 *
 * The user waiting on a slow local model sees it is producing tokens and how
 * close the conversation is to the window before the server has to cut it.
 * Empty until there is something to say.
 */
static void ai_spin_gauge(const ai_spin *sp, char *buf, size_t n)
{
 char part[AI_SPIN_GAUGE_MAX], win[16], used[16];
 char out_part[AI_SPIN_GAUGE_MAX], ctx_part[AI_SPIN_GAUGE_MAX];
 out_part[0] = '\0';
 ctx_part[0] = '\0';
 if (sp->out_tok > 0) {
  ai_tokens_k(sp->out_tok, part, sizeof part);
  WPE_FMT_SHOWN(out_part, "  out %s tok", part);
 }
 if (sp->ctx_tok > 0 && sp->win_tok > 0) {
  wpe_ai_tokens_short(sp->win_tok, win, sizeof win);
  WPE_FMT_SHOWN(used, "%ldk", (sp->ctx_tok + AI_TOKENS_K / 2) / AI_TOKENS_K);
  WPE_FMT_SHOWN(ctx_part, "  ctx %s/%s", used, win);
 }
 wpe_fmt_shown(buf, n, "%s%s", out_part, ctx_part);
}

/**
 * ai_spin_cb - Turn the spinner one frame, if its waiting line is still open.
 * @ud: the task's ai_spin; @elapsed_s: seconds since the task began.
 *
 * Only an open spinner paints: once ai_spin_end (or a reply that took the
 * line over) has cleared `open`, the row belongs to something else, so a
 * heartbeat between two turns cannot repaint a finished spinner over the
 * pane's last line.  The check lives here so no caller has to make it.
 */
static void ai_spin_cb(void *ud, int elapsed_s)
{
 ai_spin *sp = ud;
 FENSTER *wf;
 static const char frames[] = "-\\|/";
 char line[160 + AI_SPIN_WORDS_MAX], gauge[AI_SPIN_GAUGE_MAX * 2], words[AI_SPIN_WORDS_MAX + 2];
 if (!sp->open) return;
 wf = ai_pane_win(sp->f);
 if (!wf) return;
 ai_spin_gauge(sp, gauge, sizeof gauge);
 if (sp->words[0])
  WPE_FMT_SHOWN(words, "  %s", sp->words);
 else
  WPE_FMT_SHOWN(words, "%s", "");
 snprintf(line, sizeof line, "%s %c  %ds%s  (Esc cancels)%s",
          sp->label, frames[sp->i & 3], elapsed_s, gauge, words);
 sp->i++;
 ai_pane_set_last(wf, line);
}

/* Open a fresh pane line and return a spinner bound to `label`, for the
 * task's heartbeat to turn.  The line is the task's until
 * ai_spin_end takes it out, or the chat's painter writes the answer over it. */
static ai_spin ai_spin_begin(FENSTER *f, const char *label)
{
 ai_spin sp;
 FENSTER *wf = ai_pane_win(f);
 sp.f = f; sp.label = label; sp.i = 0; sp.open = 0;
 sp.out_tok = 0; sp.ctx_tok = 0; sp.win_tok = 0;
 WPE_FMT_SHOWN(sp.words, "%s", "");
 if (wf && ai_pane_commit(wf) == E_BUFFER_OK) {
  ai_pane_set_last_as(wf, label, AI_ROLE_MACHINERY);
  sp.open = 1;
 }
 return sp;
}

/**
 * ai_tool_result_nonempty - Make an empty tool result explicit.
 * @result: a malloc'd tool output (or NULL, no text).
 * Return: a malloc'd result; NULL only when memory ran out for the note.
 *
 * A blank or whitespace-only result (grep found nothing, an empty directory, a
 * command that printed nothing) reads to the model like a broken tool, so it may
 * stall or repeat.  Turn it into an explicit note so it learns "nothing matched"
 * and tries elsewhere.  Frees the input.
 */
static char *ai_tool_result_nonempty(char *result)
{
 const char *p = result;
 while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
 if (p && *p) return result;
 free(result);
 return strdup("(no output -- nothing matched; try a different path or pattern)");
}

/**
 * ai_tool_name_is - Is the @len bytes at @name exactly the tool @word?
 * The status line words a few tools in plain English and leaves the rest
 * under their own name.
 */
static int ai_tool_name_is(const char *name, size_t len, const char *word)
{
 return strlen(word) == len && !strncmp(name, word, len);
}

/* The most a status line holds before its mark: the pane shows one row of it
   and clips what is past its width, so a long path or pattern ends in "..."
   where a wide terminal still shows it, not in a clipped name. */
#define AI_TOOL_STATUS_SHOWN_MAX 120

/**
 * ai_tool_status_say - Write "  . <verb> <arg>" as the chat's status line.
 * @out/@n: the status and its room; @verb/@verb_len, @arg/@arg_len: the words.
 *
 * An argument that does not fit ends in "..." where a character ends, so the
 * user reads that the path or pattern goes on instead of a name that stops
 * where the row does.
 */
static void ai_tool_status_say(char *out, size_t n, const char *verb, size_t verb_len,
                               const char *arg, size_t arg_len)
{
 if (n > AI_TOOL_STATUS_SHOWN_MAX) n = AI_TOOL_STATUS_SHOWN_MAX;
 (void)wpe_fmt_shown(out, n, "  . %.*s %.*s", (int)verb_len, verb, (int)arg_len, arg);
}

/**
 * ai_tool_status - Word a "TOOL <name> <arg>" protocol line as a status.
 * @line: the protocol line, not necessarily NUL-terminated at @len.
 * @out: the status, "  . reading <arg>"; @n: its room.
 *
 * The raw protocol is never shown as the assistant's answer, whether the
 * tool call leads the reply or follows a preamble.
 */
static void ai_tool_status(const char *line, size_t len, char *out, size_t n)
{
 const char *tool, *arg;
 size_t tool_len, arg_len;
 wpe_tool_line_peek(line, len, &tool, &tool_len, &arg, &arg_len);
 if (ai_tool_name_is(tool, tool_len, "read_file"))
  ai_tool_status_say(out, n, "reading", strlen("reading"), arg, arg_len);
 else if (ai_tool_name_is(tool, tool_len, "grep"))
  ai_tool_status_say(out, n, "searching for", strlen("searching for"), arg, arg_len);
 else if (ai_tool_name_is(tool, tool_len, "list_dir"))
  ai_tool_status_say(out, n, "listing", strlen("listing"), arg, arg_len);
 else
  ai_tool_status_say(out, n, tool, tool_len, arg, arg_len);
}

/**
 * ai_chat_keep_full - Add @delta to the whole reply kept for the session log.
 * @s: the chat; @dl: the delta's length.
 *
 * The conversation resumes later with the complete answer, not just the
 * part that was painted.  When memory runs out the delta is left out.
 */
static void ai_chat_keep_full(ai_chat_session *s, const char *delta, size_t dl)
{
 if (!ai_chat_buf_reserve(&s->full, &s->fcap, s->flen + dl + 1, AI_FULL_FIRST))
  return;
 memcpy(s->full + s->flen, delta, dl);
 s->flen += dl;
 s->full[s->flen] = '\0';
}

/**
 * ai_chat_pending_text - The stream line's text so far, "" before any.
 */
static const char *ai_chat_pending_text(const ai_chat_session *s)
{
 if (s->pending)
  return s->pending;
 return "";
}

/**
 * ai_chat_pending_reset - Start the stream line afresh, empty.
 */
static void ai_chat_pending_reset(ai_chat_session *s)
{
 s->plen = 0;
 if (s->pending)
  s->pending[0] = '\0';
}

/**
 * ai_chat_pending_append - Add byte @c to the stream line.
 *
 * Return: 0 when memory ran out and the byte was not added.
 */
static int ai_chat_pending_append(ai_chat_session *s, char c)
{
 if (!ai_chat_buf_reserve(&s->pending, &s->pcap, s->plen + 2, AI_PENDING_FIRST))
  return 0;
 s->pending[s->plen++] = c;
 s->pending[s->plen] = '\0';
 return 1;
}

/**
 * ai_chat_show_tool_status - Put a tool call's dim status on the stream line.
 * @wf: the pane.
 * @line: the "TOOL <name> <arg>" protocol line; @len: its bytes.
 *
 * The user reads "  . reading <path>" where the raw protocol would have
 * looked like a broken reply.
 */
static void ai_chat_show_tool_status(FENSTER *wf, const char *line, size_t len)
{
 char status[AI_TOOL_STATUS_MAX];
 ai_tool_status(line, len, status, sizeof status);
 ai_pane_set_last_as(wf, status, AI_ROLE_MACHINERY);
}

/**
 * ai_chat_show_leading_tool - The reply opens with a tool call: show its status.
 * @s: the chat.
 * @nl: the end of the first line, or NULL while it is still arriving.
 *
 * The status replaces the waiting line, and the turn is marked a tool
 * investigation so nothing of the protocol is echoed as "AI:".
 */
static void ai_chat_show_leading_tool(ai_chat_session *s, const char *nl)
{
 FENSTER *wf = ai_pane_win(s->ref);
 size_t fl = s->flen;
 if (nl)
  fl = (size_t)(nl - s->full);
 ai_chat_wait_end(s);                               /* the status owns the line */
 if (wf)
  ai_chat_show_tool_status(wf, s->full, fl);
 s->decided = AI_REPLY_TOOL;
}

/**
 * ai_chat_decide_first_line - Tell an answer from a tool call by the first line.
 * @s: the chat, its reply so far undecided.
 *
 * A "TOOL ..." line is the model asking to INVESTIGATE (read a file, grep,
 * ...), not its answer; anything else is the answer and streams.  Return: 1
 * once decided, 0 while there are too few bytes to tell "TOOL " from text.
 */
static int ai_chat_decide_first_line(ai_chat_session *s)
{
 const char *nl = memchr(s->full, '\n', s->flen);
 if (s->flen < WPE_TOOL_MARKER_LEN && !nl)
  return 0;                                         /* wait: could be "TOOL " */
 if (wpe_tool_line_at(s->full)) {
  ai_chat_show_leading_tool(s, nl);
  return 1;
 }
 s->decided = AI_REPLY_ANSWER;                      /* an answer -- stream it */
 ai_chat_wait_end(s);                               /* the reply owns the line */
 return 1;
}

/**
 * ai_chat_reply_streams - May the painter put the reply's bytes on the pane?
 * @s: the chat.
 *
 * Return: 0 while the first line is undecided and while a tool investigation
 * is being hidden; 1 for an answer.
 */
static int ai_chat_reply_streams(ai_chat_session *s)
{
 if (s->decided == AI_REPLY_UNDECIDED && s->full && !ai_chat_decide_first_line(s))
  return 0;
 return s->decided != AI_REPLY_TOOL;
}

/**
 * ai_chat_open_reply_line - Open the reply's line under the "AI:" header, once.
 */
static void ai_chat_open_reply_line(ai_chat_session *s, FENSTER *wf)
{
 if (s->started)
  return;
 if (ai_pane_commit(wf) != E_BUFFER_OK)
  return;                       /* tried again with the next byte of the reply */
 s->started = 1;
}

/**
 * ai_chat_end_hidden_tool_line - The hidden TOOL line ended at byte @i of the reply.
 *
 * Its dim status stands on the stream line and nothing after it is echoed:
 * the turn is a tool investigation from here on.
 */
static void ai_chat_end_hidden_tool_line(ai_chat_session *s, FENSTER *wf, size_t i)
{
 ai_chat_show_tool_status(wf, s->pending, s->plen);
 s->decided = AI_REPLY_TOOL;
 ai_chat_pending_reset(s);
 s->shown = i + 1;
}

/**
 * ai_chat_commit_stream_line - A line of the answer is complete.
 *
 * It is painted whole and a fresh line opens under it for what follows.
 */
static void ai_chat_commit_stream_line(ai_chat_session *s, FENSTER *wf)
{
 ai_pane_set_last(wf, ai_chat_pending_text(s));
 if (ai_pane_commit(wf) != E_BUFFER_OK)
  return;                       /* no fresh row: the line stays pending, none is lost */
 ai_chat_pending_reset(s);
}

/**
 * ai_chat_paint_char - Add byte @c of the answer to the stream line.
 *
 * A line that begins "TOOL " after a reasoning preamble is hidden the way a
 * leading one is; an answer line wraps at the pane width.  Return: 0 when
 * memory ran out and painting must stop.
 */
static int ai_chat_paint_char(ai_chat_session *s, FENSTER *wf, char c)
{
 if (!ai_chat_pending_append(s, c))
  return 0;
 if (!s->hide_tool && s->plen == WPE_TOOL_MARKER_LEN &&
     wpe_tool_line_at(s->pending))
  s->hide_tool = 1;                        /* this fresh line is a tool call */
 if (!s->hide_tool)
  ai_stream_wrap(s, wf);                   /* soft-wrap at the pane width */
 return 1;
}

/**
 * ai_chat_show_partial_line - Paint the line that is still arriving.
 *
 * The answer's live partial line grows token by token; a tool line still
 * arriving shows as its dim status.
 */
static void ai_chat_show_partial_line(ai_chat_session *s, FENSTER *wf)
{
 if (s->hide_tool) {
  ai_chat_show_tool_status(wf, s->pending, s->plen);
  return;
 }
 ai_pane_set_last(wf, ai_chat_pending_text(s));
}

/**
 * ai_delta_cb - Stream a delta of the reply into the pane.
 * @delta: the bytes just arrived; @ud: the chat.
 *
 * Tokens appear as they arrive, a new line opens at each '\n', and the whole
 * reply is kept for the session log.  Everything of the reply not yet shown
 * is painted, which covers the bytes held while the first line was being
 * decided.
 */
static void ai_delta_cb(const char *delta, void *ud)
{
 ai_chat_session *s = ud;
 FENSTER *wf;
 size_t i;

 ai_chat_keep_full(s, delta, strlen(delta));
 if (!ai_chat_reply_streams(s))
  return;
 wf = ai_pane_win(s->ref);
 if (!wf)
  return;
 ai_chat_open_reply_line(s, wf);
 for (i = s->shown; i < s->flen; i++) {
  char c = s->full[i];
  if (c == '\r')
   continue;
  if (c == '\n' && s->hide_tool) {
   ai_chat_end_hidden_tool_line(s, wf, i);
   return;
  }
  if (c == '\n') {
   ai_chat_commit_stream_line(s, wf);
   continue;
  }
  if (!ai_chat_paint_char(s, wf, c))
   return;
 }
 s->shown = s->flen;                                   /* painted up to here */
 ai_chat_show_partial_line(s, wf);
}

/**
 * ai_chat_paint_held - Paint a reply the painter was still holding when the turn ended.
 * @s: the chat whose stream has just completed.
 *
 * The painter holds the first bytes of a reply until five bytes or a newline
 * tell an answer from a "TOOL ..." line.  A whole reply shorter than that
 * ("ok", "Yes", "42") never reached the decision, and the finish path freed
 * the bytes unpainted: the pane stayed on "(gathering the answer...)" after
 * the turn was over.  Once the stream has ended nothing more can arrive, so
 * what is held is the answer and is painted as such.
 */
static void ai_chat_paint_held(ai_chat_session *s)
{
 if (s->decided != AI_REPLY_UNDECIDED || !s->full || !s->flen) return;
 s->decided = AI_REPLY_ANSWER;
 ai_delta_cb("", s);
}

/**
 * ai_chat_waiting_line_stands - Is the pane's stream line still the waiting line?
 * @s: the chat whose turn is ending.
 *
 * Until the painter decides what the reply is, the line under the user's
 * question is the waiting line and nothing else; once a reply or a tool
 * status has been painted there, that content is the user's and stays.
 * Return: 1 while the waiting line is all that is on the stream line.
 */
static int ai_chat_waiting_line_stands(const ai_chat_session *s)
{
 return s->decided == AI_REPLY_UNDECIDED;
}

/**
 * ai_chat_report_transport_error - Tell the user the peer hung up.
 * @s: the chat whose connection died.
 *
 * A server that closes without a byte, or answers something that is not
 * HTTP, ends the turn with "[AI: transport error]" in place of the waiting
 * line, so "(gathering the answer...)" is never left standing over an answer
 * that cannot come.  A reply that had started to paint is kept and the
 * transport line follows it.
 */
static void ai_chat_report_transport_error(ai_chat_session *s)
{
 FENSTER *wf = ai_pane_win(s->ref);
 const char *line = wpe_ai_stream_transport_error(s->st);
 /* A connection that never opened, or a server silent past the deadline,
    says host:port and why instead of the bare transport line. */
 if (!line)
  line = AI_CHAT_TRANSPORT_LINE;
 if (wf && ai_chat_waiting_line_stands(s)) {
  ai_pane_set_last_as(wf, line, AI_ROLE_ERROR);
  return;
 }
 ai_pane(s->ref, line, AI_ROLE_ERROR, 0);
}

/**
 * ai_chat_end_on_transport_error - End the turn whose connection failed.
 * @s: the chat.
 *
 * The failure line replaces the waiting line while the turn still owns it;
 * once the turn is over the pane is painted again, so a line naming
 * host:port and a long reason is wrapped and read whole, not cut at the
 * pane's border.
 */
static void ai_chat_end_on_transport_error(ai_chat_session *s)
{
 FENSTER *wf = ai_pane_win(s->ref);
 ai_chat_report_transport_error(s);
 wpe_ai_trace("chat transport error");
 ai_chat_turn_over(s);
 if (wf)
  ai_pane_paint(wf);
}

/**
 * ai_stream_watch - Let the editor's loop wake for what the stream waits on.
 * @fd: the stream's descriptor; @st: the stream; @cb, @data: its callback.
 *
 * While the connection opens the stream waits to write (the connect, a TLS
 * handshake record), afterwards to read.  Registered again after every pump,
 * the loop wakes for the right event and never spins on a writable socket,
 * so the editor keeps taking keys while a slow server is reached.
 *
 * When every stream slot is taken the reply would never be read and the
 * waiting line would stand until Esc.  The bottom row says why, the stream
 * is given up, and @cb runs once at once: its pump fails, and the task ends
 * with "could not watch the reply: too many open streams" in the pane, the
 * way a broken connection ends it.  The task may be freed by then, so the
 * caller does not touch it after -1.
 * Return: 0, or -1 when the task has been ended.
 */
static int ai_stream_watch(int fd, wpe_ai_stream *st, wpe_fd_callback cb, void *data)
{
 char why[AI_OP_FAILURE_LINE_MAX];

 if (e_fd_watch(fd, wpe_ai_stream_events(st), cb, data, "the AI reply") == 0)
  return 0;
 wpe_fd_refusal("the reply", fd, why, sizeof why);
 wpe_ai_stream_abandon(st, why);
 cb(fd, data);
 return -1;
}

/**
 * ai_op_failure_line - The pane line for a task whose stream failed.
 * @st: the failed stream; @prefix: the task's label ("[AI edit]");
 * @line: destination; @sz: its size.
 *
 * The user reads host:port and the reason when the connection never opened
 * or the server stayed silent past the deadline, and the plain transport
 * line when the peer hung up mid-answer.
 */
static void ai_op_failure_line(wpe_ai_stream *st, const char *prefix,
                               char *line, size_t sz)
{
 const char *why = wpe_ai_stream_transport_error(st);
 if (why)
  snprintf(line, sz, "%s %s", prefix, why);
 else
  snprintf(line, sz, "%s transport error", prefix);
}

/**
 * ai_chat_record_tool_result - Give the tool's output to the model as the next turn's input.
 * @tr: the tool's output, or NULL when none could be made.
 *
 * The model reads what it asked for and answers from it, the way a person
 * would after looking the file up.  With no output to give (memory ran out)
 * the turn goes on without a new line, and the chat does not stop.
 */
static void ai_chat_record_tool_result(const char *tr)
{
 char *m = ai_step_turn_text(AI_TOOL_RESULT_HEAD, tr);
 if (!m)
  return;
 wpe_ai_session_append(WPE_AI_TURN_USER, m);
 free(m);
}

/**
 * ai_chat_restart_turn - Close this turn's stream and start the next one.
 * @s: the chat.
 *
 * The editor never blocks: the next turn (an answer, another tool call, the
 * retry on the fallback model) streams in the background like the first.
 */
static void ai_chat_restart_turn(ai_chat_session *s)
{
 wpe_fd_del(s->fd);
 wpe_ai_stream_free(s->st);
 s->st = NULL;
 ai_chat_next_turn(s);
}

/**
 * ai_chat_take_tool_turn - Act on a reply that asks to look at the repository.
 * @s: the chat, its reply complete.
 *
 * The reply joins the session log either way.  A tool call within the turn
 * budget runs read-only and its result feeds the next turn; from here on the
 * chat acts on the repository and the next prompt carries the project
 * instructions under the default scope.  The outcome of the tool step
 * decides, never the text: a reply with no tool line is the answer, a tool
 * that waits for the loop puts the stream down until its page or command is
 * done, and a tool that answered at once feeds the next turn now.
 * Return: 1 when a tool turn is now streaming or waiting, 0 when the reply
 * was the answer.
 */
static int ai_chat_take_tool_turn(ai_chat_session *s)
{
 char *tr;
 enum ai_tool_step step;
 if (s->turns < AI_CHAT_MAX_TOOL_TURNS)
  step = ai_chat_tool_result(s, s->full, &tr);
 else
  step = ai_step_no_tool(&tr);          /* the turn budget is spent: the reply is the answer */
 wpe_ai_session_append(WPE_AI_TURN_ASSISTANT, s->full);
 if (step == AI_STEP_NO_TOOL) {
  ai_page_forget();
  return 0;
 }
 wpe_ai_session_mark_tool_turn();
 if (step == AI_STEP_WAITS) {
  ai_chat_stream_put_down(s);           /* the page comes from the loop */
  return 1;
 }
 ai_page_forget();                      /* the step answered: no task waits */
 ai_chat_go_on_with_tool_result(s, tr);
 return 1;
}

/**
 * ai_chat_stream_put_down - The finished turn's stream is done with: close it.
 * @s: the chat, waiting for a tool's page.
 *
 * Nothing is read from it again, and its descriptor must not wake the loop
 * while the page is read.
 */
static void ai_chat_stream_put_down(ai_chat_session *s)
{
 wpe_fd_del(s->fd);
 wpe_ai_stream_free(s->st);
 s->st = NULL;
 s->fd = -1;
}

/**
 * ai_chat_go_on_with_tool_result - Feed a tool's result to the next chat turn.
 * @s: the chat; @tr: the result, taken over (NULL when none could be made).
 *
 * The one place a chat's tool step, at once or from the loop, goes on to the model.  A step the user
 * stopped (Esc in the box of the wait it was in) ends the chat's turn as Esc on a running chat does,
 * and no further request goes out.
 */
static void ai_chat_go_on_with_tool_result(ai_chat_session *s, char *tr)
{
 tr = ai_tool_result_nonempty(tr);      /* an empty result becomes an explicit note */
 ai_chat_record_tool_result(tr);
 free(tr);
 if (ai_conv_end_if_stop_asked(s->op))
  return;
 s->turns++;
 ai_chat_restart_turn(s);
}

/**
 * ai_chat_fallback_wanted - Should this failed turn be retried on the fallback model?
 * @emsg: the server's error, NULL for a plain empty answer.
 *
 * Once per chat, for a real failure, when a fallback model is set and is not
 * the model that failed: a primary that is down or too slow does not
 * dead-end the chat.
 */
static int ai_chat_fallback_wanted(const ai_chat_session *s, const char *emsg)
{
 if (!emsg || s->fell_back)
  return 0;
 if (!e_ai_model_fallback || !*e_ai_model_fallback)
  return 0;
 if (e_ai_model && !strcmp(e_ai_model, e_ai_model_fallback))
  return 0;
 return 1;
}

/**
 * ai_chat_announce_fallback - Say on the stream line that the turn is retried.
 * @wf: the pane, or NULL when it is gone.
 *
 * The user learns which model failed and why before the retry streams.
 */
static void ai_chat_announce_fallback(FENSTER *wf, const char *emsg)
{
 char line[AI_CHAT_NOTE_MAX];
 snprintf(line, sizeof line,
          AI_REPLY_PREFIX "primary model failed (%s) - retrying with %s",
          emsg, e_ai_model_fallback);
 if (wf)
  ai_pane_set_last_as(wf, line, AI_ROLE_MACHINERY);
}

/**
 * ai_chat_show_empty_reply - Nothing streamed: say why on the stream line.
 * @wf: the pane.
 * @emsg: the server's error, NULL when the answer was simply empty.
 *
 * A request the server refused (a model the key cannot access) shows its
 * error, where "(no answer)" told the user nothing.
 */
static void ai_chat_show_empty_reply(FENSTER *wf, const char *emsg)
{
 char line[AI_CHAT_NOTE_MAX];
 if (!emsg) {
  ai_pane_set_last(wf, AI_REPLY_PREFIX "(no answer)");
  return;
 }
 snprintf(line, sizeof line, AI_REPLY_PREFIX "error: %s", emsg);
 ai_pane_set_last_as(wf, line, AI_ROLE_ERROR);
}

/**
 * ai_chat_end_empty_reply - End a turn that produced no text.
 * @s: the chat.
 *
 * Return: 1 when the turn goes on, retried on the fallback model; 0 when it
 * ends with the error or the placeholder on the stream line.
 */
static int ai_chat_end_empty_reply(ai_chat_session *s)
{
 FENSTER *wf = ai_pane_win(s->ref);
 char *emsg = wpe_ai_stream_error_message(s->st);
 if (ai_chat_fallback_wanted(s, emsg)) {
  ai_chat_announce_fallback(wf, emsg);
  free(emsg);
  s->fell_back = 1;
  ai_chat_restart_turn(s);
  return 1;
 }
 if (wf)
  ai_chat_show_empty_reply(wf, emsg);
 free(emsg);
 return 0;
}

/**
 * ai_chat_save_cut_reply - Keep a reply an error cut short, marked as cut.
 * @s: the chat; @emsg: the server's error.
 *
 * The next turn and a resumed session read the partial text with the note
 * that an error ended it, never as an answer the model finished.
 */
static void ai_chat_save_cut_reply(ai_chat_session *s, const char *emsg)
{
 size_t n = s->flen + strlen(emsg) + sizeof AI_CHAT_CUT_NOTE_FMT;
 char *kept = malloc(n);
 if (!kept)
  return;
 snprintf(kept, n, "%s" AI_CHAT_CUT_NOTE_FMT, s->full, emsg);
 wpe_ai_session_append(WPE_AI_TURN_ASSISTANT, kept);
 free(kept);
}

/**
 * ai_chat_end_cut_reply - End a turn whose stream sent text and then an error.
 * @s: the chat, its stream complete.
 *
 * The text already shown stays; the error follows it on its own line in the
 * error colour, so the user sees the answer was cut instead of reading it as
 * complete.  The session keeps the partial text with the error note.
 * Return: 1 when the turn ended this way, 0 when the stream carried no error.
 */
static int ai_chat_end_cut_reply(ai_chat_session *s)
{
 char line[AI_CHAT_NOTE_MAX];
 char *emsg;
 if (!wpe_ai_stream_had_error(s->st))
  return 0;
 emsg = wpe_ai_stream_error_message(s->st);
 if (!emsg)
  return 0;
 snprintf(line, sizeof line, AI_REPLY_PREFIX "error: %s", emsg);
 ai_pane(s->ref, line, AI_ROLE_ERROR, 0);
 ai_chat_save_cut_reply(s, emsg);
 free(emsg);
 wpe_ai_session_save(s->ref);
 wpe_ai_trace("chat cut by an error");
 ai_chat_turn_over(s);
 return 1;
}

static void ai_live_learn_turn(const wpe_ai_stream *st, const wpe_ai_usage *u);   /* with the wait's glue, below */

/**
 * ai_chat_note_turn - Trace what the server said about a chat turn, and check
 * where the model sits.
 * @s: the chat whose stream just completed.
 *
 * `chat turn tokens_in= tokens_out= reason=` lets a test or a user see how big
 * the conversation sent was; -1 when the server gave no figure.
 */
static void ai_chat_note_turn(ai_chat_session *s)
{
 wpe_ai_usage u;
 long in = -1, out = -1;
 const char *reason = "unknown";
 wpe_ai_stream_usage(s->st, &u);
 ai_live_learn_turn(s->st, &u);
 if (u.have) {
  in = u.in;
  out = u.out;
 }
 if (u.reason[0])
  reason = u.reason;
 wpe_ai_trace("chat turn tokens_in=%ld tokens_out=%ld ctx=%d reason=%s",
              in, out, wpe_ai_window_tokens(), reason);
 ai_placement_ask(s->ref);
}

/**
 * ai_chat_reply_done - The stream has ended: close the turn or take the next.
 * @s: the chat.
 *
 * The trailing partial line is already on screen (painted live), except a
 * reply too short for the painter to have decided on, painted here.  The
 * session is saved once the turn really ends, so the talk resumes complete.
 */
static void ai_chat_reply_done(ai_chat_session *s)
{
 int has_text;
 ai_chat_paint_held(s);
 has_text = (s->full != NULL && s->flen > 0);
 if (has_text && ai_chat_end_cut_reply(s))
  return;
 if (has_text && ai_chat_take_tool_turn(s))
  return;
 if (!has_text && ai_chat_end_empty_reply(s))
  return;
 ai_chat_show_sources(s);
 wpe_ai_session_save(s->ref);
 wpe_ai_trace("chat done");
 ai_chat_turn_over(s);
}

/**
 * ai_fd_cb - The stream has bytes: drain them into the pane.
 * @fd: the stream's descriptor; @data: the chat.
 *
 * Called from the editor's fd loop, so the reply arrives while the user
 * keeps editing; a peer that hangs up ends the turn with a word about it.
 */
static void ai_fd_cb(int fd, void *data)
{
 ai_chat_session *s = data;
 int done = 0;
 (void)fd;
 if (!s || !s->active) return;
 if (wpe_ai_stream_pump(s->st, ai_delta_cb, s, &done) < 0) {
  ai_chat_end_on_transport_error(s);
  return;
 }
 if (done) {
  ai_chat_note_turn(s);
  ai_chat_reply_done(s);
  return;
 }
 ai_stream_watch(s->fd, s->st, ai_fd_cb, s);
}

/* Tell the model which backend and model are actually serving THIS turn, so an
 * identity question ("which model are you?") is answered from the truth of the
 * moment rather than from an earlier turn in the shared conversation -- after
 * the user switches backends mid-chat, the history still holds the previous
 * backend's self-description, and without this line the new backend just parrots
 * it.  Rebuilt every turn, so it always names the backend now in use. */
static void ai_identity_text(char *buf, size_t n)
{
 const char *be = wpe_ai_backend_name(e_ai_backend);
 const char *tail =
   ". If you are asked which model, backend, or maker you are, answer from "
   "this line and ignore any earlier turn in the conversation that names a "
   "different model or maker -- earlier turns may come from another backend.";
 if (e_ai_model && *e_ai_model && strcmp(e_ai_model, "default"))
  snprintf(buf, n, "You are served by the \"%s\" backend, model \"%s\"%s",
           be, e_ai_model, tail);
 else
  snprintf(buf, n, "You are served by the \"%s\" backend%s", be, tail);
}

/**
 * ai_engine_in_use - Does the assistant, as configured, start an engine of its
 * own (the claude CLI, or the hosted engine) besides running commands?
 *
 * The engines are held by the environment and the limits only until their
 * profiles come, so the header says "contained (partial)" for them while the
 * commands themselves are held.
 * Return: WPE_CONTAIN_IN_USE_ENGINE for the claude CLI backend or the hosted claude,
 * WPE_CONTAIN_IN_USE_COMMAND for the user's own hosted command, 0 otherwise.
 */
static int ai_engine_in_use(void)
{
#ifdef WPE_AI_AGENT_HOST
 if (e_ai_agent_engine == WPE_AI_ENGINE_CLAUDE_HOST && wpe_host_profile_now() == &wpe_contain_host_command)
  return WPE_CONTAIN_IN_USE_COMMAND;
#endif
 if (e_ai_backend == WPE_AI_CLAUDECLI || e_ai_agent_engine == WPE_AI_ENGINE_CLAUDE_HOST)
  return WPE_CONTAIN_IN_USE_ENGINE;
 return WPE_CONTAIN_IN_USE_NONE;
}

/* The header word that says the commands are not held (wpe_contain_word). */
#define AI_CONTAIN_WORD_NONE "UNCONTAINED"

/* Room for the part of the header that says how many folders are open for reading. */
#define AI_STATUS_READS_MAX 40
/* Room for the containment notice: the report line and the words after it. */
#define AI_CONTAIN_NOTICE_MAX 700

/* Room for the header's window field: " | ctx: 32k". */
#define AI_STATUS_CTX_MAX 24

/**
 * ai_status_ctx_text - The header's window field, or nothing.
 * @buf: destination; @n: its size.
 *
 * The user sees at a glance how large a conversation the model is sized for
 * (" | ctx: 32k") without opening Options.  A backend whose window the editor
 * does not set (the hosted engines) shows no field.
 */
static void ai_status_ctx_text(char *buf, size_t n)
{
 char win[16];
 buf[0] = '\0';
 if (!wpe_ai_window_known())
  return;
 wpe_ai_tokens_short(wpe_ai_window_tokens(), win, sizeof win);
 wpe_fmt_shown(buf, n, " | ctx: %s", win);
}

/**
 * ai_status_text - One-line "who am I talking to" indicator for the pane header:
 * the active backend, model and permission policy, and how many folders the
 * user opened for reading in this session (none: nothing is added), and, last,
 * how far the commands it runs are contained (UNCONTAINED while this system
 * holds neither their files nor their network).
 * @buf: destination; @n: its size.
 *
 * Shown at the top of a fresh AI pane so the working setup is visible without
 * opening Options (the bottom bar is a fixed 80-column layout with no room for a
 * variable model name).
 */
static void ai_status_text(char *buf, size_t n)
{
 const char *be = wpe_ai_backend_name(e_ai_backend);
 const char *pol = wpe_ai_policy_name(e_ai_policy);
 const char *model = (e_ai_model && *e_ai_model) ? e_ai_model : "(default)";
 const char *word = wpe_contain_word(ai_engine_in_use());
 char reads[AI_STATUS_READS_MAX], ctx[AI_STATUS_CTX_MAX];
 int grants = wpe_ai_scope_grant_count();
 reads[0] = '\0';
 ai_status_ctx_text(ctx, sizeof ctx);
 if (grants > 0)
  snprintf(reads, sizeof reads, " | reads: %d folder%s", grants, grants == 1 ? "" : "s");
 if (wpe_ai_web_state() == WPE_AI_WEB_ON) {
  snprintf(buf, n, "[AI: %s | model: %s%s | policy: %s | %s%s | %s]", be, model, ctx, pol,
           wpe_contain_web_word(), reads, word);
  return;
 }
 snprintf(buf, n, "[AI: %s | model: %s%s | policy: %s%s | %s]", be, model, ctx, pol, reads, word);
}

static void ai_contain_flash_once(FENSTER *f);

/* What the pane says once about a value of AIContainLookups that is no known word: the word as it was read. */
#define AI_LOOKUPS_WORD_MAX 80
#define AI_LOOKUPS_UNREAD_FMT "[AI] AIContainLookups \"%s\" is not on or off: read as off (names are not looked up in commands)."

/**
 * ai_contain_dns_once - Say once per session, when the web switch is on and
 * the system lists no IPv4 name server the sandbox can forward to, that
 * names do not resolve inside commands.
 * @f: the window whose pane shows it.
 *
 * Without this a command's curl fails with a bare resolver error and the user
 * cannot tell why the open network does not work by name.  Nothing is said
 * when names resolve, and nothing when the user turned lookups off.
 */
static void ai_contain_dns_once(FENSTER *f)
{
 static int said;
 char line[AI_CONTAIN_NOTICE_MAX], word[AI_LOOKUPS_WORD_MAX];

 (void)wpe_contain_lookups();       /* reads the file's value and the variable: a word that is no known one is kept */
 if (wpe_contain_lookups_unread(word, sizeof word)) {
  WPE_FMT_SHOWN(line, AI_LOOKUPS_UNREAD_FMT, word);
  ai_pane(f, line, AI_ROLE_ERROR, 1);
 }
 if (said || wpe_ai_web_state() != WPE_AI_WEB_ON || !wpe_contain_dns_line(line, sizeof line))
  return;
 said = 1;
 ai_pane(f, line, AI_ROLE_ERROR, 1);
 wpe_ai_trace("agent containment dns none: %s", line);
}

/**
 * ai_egress_profile - How the engine in use is held, for what its network reaches.
 * Return: the profile of the hosted engine or of the claude CLI backend, or NULL when the
 * assistant starts no engine.
 */
static const WpeContainProfile *ai_egress_profile(void)
{
#ifdef WPE_AI_AGENT_HOST
 if (e_ai_agent_engine == WPE_AI_ENGINE_CLAUDE_HOST)
  return wpe_host_profile_now();
#endif
 if (e_ai_backend == WPE_AI_CLAUDECLI)
  return &wpe_contain_cli_text;
 return NULL;
}

/**
 * ai_contain_egress_once - Say, when it changes, what the engine's hosts are not.
 * @f: the window whose pane shows it.
 *
 * A hosted command of the user's own reaches only the hosts he names (AIEgressHosts): with none
 * named it has no network, and the pane says so before the first turn rather than leaving a
 * connection error to explain it.  An entry of the list that was dropped (a wildcard, a port,
 * a private address) is named with its reason.  The same words are not said twice.
 */
static void ai_contain_egress_once(FENSTER *f)
{
 static char said[AI_CONTAIN_NOTICE_MAX];
 char note[AI_CONTAIN_NOTICE_MAX], line[AI_CONTAIN_NOTICE_MAX];

 if (!wpe_contain_egress_note(ai_egress_profile(), note, sizeof note) || strcmp(note, said) == 0)
  return;
 (void) WPE_FMT_SHOWN(said, "%s", note);
 (void) WPE_FMT_SHOWN(line, "[AI] %s", note);
 ai_pane(f, line, AI_ROLE_ERROR, 1);
 wpe_ai_trace("agent containment egress note: %s", note);
}

/**
 * ai_contain_hosted_once - Say once per session that a hosted program is not sandboxed here.
 * @f: the window whose pane shows it.
 *
 * A hosted program (the claude CLI, the hosted engine, AIHostCommand) always starts: where this system
 * cannot sandbox it, it runs as it would in a terminal.  The pane says so before its first turn, and on
 * Linux names what to install; it is not said again at the next start.
 */
static void ai_contain_hosted_once(FENSTER *f)
{
 char line[AI_CONTAIN_NOTICE_MAX];

 if (!wpe_contain_hosted_note_once(ai_egress_profile(), line, sizeof line))
  return;
 ai_pane(f, line, AI_ROLE_ERROR, 1);
 wpe_ai_trace("agent containment hosted note said");
}

/**
 * ai_contain_home_once - Say once per session what stays hidden when the user listed the home to read.
 * @f: the window whose pane shows it.
 *
 * The home is shown read-only; the pane names the credential places that are not in it, so the user
 * reads what the model cannot see before it asks for a file that is not there.
 */
static void ai_contain_home_once(FENSTER *f)
{
 char line[AI_CONTAIN_NOTICE_MAX];

 if (!wpe_contain_home_note_once(ai_engine_in_use(), line, sizeof line))
  return;
 ai_pane(f, line, AI_ROLE_MACHINERY, 1);
 wpe_ai_trace("agent containment home note said");
}

/**
 * ai_contain_credential_once - Say once per session that a place where credentials are kept is shown
 * because the user listed it.
 * @f: the window whose pane shows it.
 *
 * A place such as ~/.ssh stays shown when the user names it in AIContainRead; the pane says it in one
 * line, so the user reads what the model can now see before it asks for it.
 */
static void ai_contain_credential_once(FENSTER *f)
{
 char line[AI_CONTAIN_NOTICE_MAX];

 if (!wpe_contain_credential_note_once(ai_engine_in_use(), line, sizeof line))
  return;
 ai_pane(f, line, AI_ROLE_MACHINERY, 1);
 wpe_ai_trace("agent containment credential note said");
}

/**
 * ai_contain_link_once - Say once per session which folders a PATH link led to that the command was
 * not shown.
 * @f: the window whose pane shows it.
 *
 * A program on the PATH that is a link out of its own install tree is not found inside the sandbox;
 * the pane names the folder and the key to list it under, so the user reads why a tool is missing
 * and the one line that brings it back.
 */
static void ai_contain_link_once(FENSTER *f)
{
 char line[AI_CONTAIN_NOTICE_MAX];

 if (!wpe_contain_link_note_once(line, sizeof line))
  return;
 ai_pane(f, line, AI_ROLE_MACHINERY, 1);
 wpe_ai_trace("agent containment link note said");
}

/**
 * ai_contain_notice_once - Tell the user, once per session, what the
 * assistant's commands can still reach.
 * @f: the window whose pane shows it.
 *
 * Said in the error colour before the first command or engine of the
 * session, because a user who sets the dial to auto should read, right
 * there, that the commands still run with their files and network.  The
 * line is the containment report of this system; it is the same words the
 * manual uses.
 */
static void ai_contain_notice_once(FENSTER *f)
{
 char line[AI_CONTAIN_NOTICE_MAX];

 ai_contain_flash_once(f);
 ai_contain_dns_once(f);
 ai_contain_egress_once(f);
 ai_contain_hosted_once(f);
 ai_contain_home_once(f);
 ai_contain_credential_once(f);
 ai_contain_link_once(f);
 if (!wpe_contain_notice_once(line, sizeof line, ai_engine_in_use()))
  return;
 ai_pane(f, line, AI_ROLE_ERROR, 1);
 wpe_ai_trace("agent containment notice said");
}

/**
 * ai_contain_flash_once - Say on the bar, at the first command of a session,
 * what the commands are held in: "contained: namespaces, net off".
 * @f: the window whose bar shows it.
 *
 * What the user gains: the moment the assistant first runs something, the
 * bar says its commands run in a sandbox and what its network is, so a
 * dial set to auto is read as the sandboxed thing it is.  Nothing is said
 * where the commands are not held (the notice in the pane says that), the
 * bar says "not sandboxed" for a hosted command that runs bare, and nothing
 * is said again in the same session.
 */
static void ai_contain_flash_once(FENSTER *f)
{
 static int said;
 char line[AI_CONTAIN_NOTICE_MAX];

 if (said || !wpe_contain_flash_line(line, sizeof line, wpe_ai_web_state() == WPE_AI_WEB_ON, ai_engine_in_use()))
  return;
 said = 1;
 wpe_ai_flash(f, line);
 wpe_ai_trace("agent containment flash=%s", line);
}

/* ----- the pane header follows the configuration ---------------------------
 * The header is a transcript line, so it cannot be repainted when Options > AI
 * is closed with Ok, Alt-A y cycles the dial or the provider switches.  What
 * the last header said is remembered instead, and the next time the chat is
 * armed or a turn starts, a header is written only if the values changed. */
#define AI_HEADER_MAX 200
static char g_ai_header_shown[AI_HEADER_MAX];   /* "" = no header shown yet     */
static int  g_ai_hints_shown = 0;               /* the two hint lines were shown */

/**
 * ai_header_role - The colour of the pane header.
 *
 * The header is plain machinery text while the commands are held; when the
 * word it ends with is UNCONTAINED (the system holds nothing, or the mode is
 * Off) it is written in the error colour, so the user sees at a glance that
 * the assistant's commands can reach their files and network.
 * Return: AI_ROLE_ERROR or AI_ROLE_MACHINERY.
 */
static int ai_header_role(void)
{
 if (strcmp(wpe_contain_word(ai_engine_in_use()), AI_CONTAIN_WORD_NONE) == 0)
  return AI_ROLE_ERROR;
 return AI_ROLE_MACHINERY;
}

/**
 * ai_header_text_shown - Build the header line and remember it as shown.
 * @buf: destination; @n: its size.
 *
 * Every place that writes the header into the pane builds it here, so the
 * chat knows the backend, model and dial the user last read and does not
 * repeat a header that is still true.
 */
static void ai_header_text_shown(char *buf, size_t n)
{
 ai_status_text(buf, n);
 strncpy(g_ai_header_shown, buf, sizeof g_ai_header_shown - 1);
 g_ai_header_shown[sizeof g_ai_header_shown - 1] = '\0';
}

/**
 * ai_chat_header_due - Does the pane need a header with the current values?
 *
 * True before any header was shown, and whenever the backend, the model or
 * the permission dial differ from the values the last header showed, so the
 * user reads the setup that will serve the next turn, not an earlier one.
 * Return: 1 when a header must be written.
 */
static int ai_chat_header_due(void)
{
 char now[AI_HEADER_MAX];
 ai_status_text(now, sizeof now);
 return strcmp(now, g_ai_header_shown) != 0;
}

/**
 * ai_announce_dropped_model - Say once that the saved model was set aside.
 * @wf: the pane window.
 *
 * A model saved for another backend (an Ollama name left in the file after
 * switching to Claude) cannot be sent, and dropping it with no word left the
 * user wondering why their model was not used: one line names it, the
 * backend, and what is used instead.
 */
static void ai_announce_dropped_model(FENSTER *wf)
{
 char line[AI_CHAT_NOTE_MAX];
 char *dropped = wpe_ai_take_dropped_model();
 if (!dropped)
  return;
 if (e_ai_model && *e_ai_model)
  snprintf(line, sizeof line, AI_DROPPED_MODEL_FMT, dropped,
           wpe_ai_backend_name(e_ai_backend), e_ai_model);
 else
  snprintf(line, sizeof line, AI_DROPPED_MODEL_FMT, dropped,
           wpe_ai_backend_name(e_ai_backend), AI_DROPPED_MODEL_DEFAULT);
 ai_pane(wf, line, AI_ROLE_MACHINERY, 0);
 free(dropped);
}

/** The command that lists the runs nobody answered. */
#define AI_RUNS_COMMAND "/runs"
/** The room a spoken age or size needs. */
#define AI_RUNS_WORD_MAX 32
#define AI_RUNS_HOUR_S   3600L
#define AI_RUNS_DAY_S    86400L
#define AI_RUNS_KB       1024LL
#define AI_RUNS_MB       (1024LL * 1024LL)

/** ai_runs_age_words - How long ago, in the largest whole unit ("3 days", "5 hours", "less than an hour"). */
static void ai_runs_age_words(long seconds, char *out, size_t n)
{
 long days = seconds / AI_RUNS_DAY_S, hours = seconds / AI_RUNS_HOUR_S;
 const char *day_s = days == 1 ? "" : "s", *hour_s = hours == 1 ? "" : "s";

 if (days > 0) wpe_fmt_shown(out, n, "%ld day%s", days, day_s);
 else if (hours > 0) wpe_fmt_shown(out, n, "%ld hour%s", hours, hour_s);
 else wpe_fmt_shown(out, n, "less than an hour");
}

/** ai_runs_size_words - A size in the largest whole unit ("2 MB", "10 KB", "300 bytes"). */
static void ai_runs_size_words(long long bytes, char *out, size_t n)
{
 if (bytes >= AI_RUNS_MB) wpe_fmt_shown(out, n, "%lld MB", bytes / AI_RUNS_MB);
 else if (bytes >= AI_RUNS_KB) wpe_fmt_shown(out, n, "%lld KB", bytes / AI_RUNS_KB);
 else wpe_fmt_shown(out, n, "%lld bytes", bytes);
}

/**
 * ai_announce_unreviewed_runs - Say once that an earlier editor left changes nobody reviewed.
 * @wf: the pane window.
 *
 * What the user gets: how many earlier runs left copies of files whose review was never answered, how old
 * the oldest is, how much space they take and the command that shows them.  Nothing is removed by a clock:
 * only what the user answers goes.
 */
static void ai_announce_unreviewed_runs(FENSTER *wf)
{
 char line[AI_CHAT_NOTE_MAX], age[AI_RUNS_WORD_MAX], size[AI_RUNS_WORD_MAX];
 WpeCkfSummary s;
 const char *plural, *whose, *more_than_one;

 if (!wpe_ckf_summary_take(&s)) return;
 if (s.count > 0) {
  plural = s.count == 1 ? "" : "s";
  whose = s.count == 1 ? "its" : "their";
  ai_runs_age_words((long)(time(NULL) - s.oldest), age, sizeof age);
  ai_runs_size_words(s.bytes, size, sizeof size);
  if (WPE_FMT_SHOWN(line, "[AI] %d earlier run%s changed files and %s review was never answered. The oldest is "
                          "%s old and the copies take %s. Type /runs to look at them and keep or drop each; "
                          "nothing is removed by itself.",
                    s.count, plural, whose, age, size) == WPE_FMT_OK)
   ai_pane(wf, line, AI_ROLE_MACHINERY, 0);
 }
 if (s.unjudged == 0) return;
 more_than_one = s.unjudged == 1 ? "" : " (the first)";
 plural = s.unjudged == 1 ? "" : "s";
 whose = s.unjudged == 1 ? "it is" : "they are";
 if (s.no_id) {
  if (WPE_FMT_SHOWN(line, "[AI] %d folder%s from earlier runs that this machine cannot judge, left as %s: %s%s. "
                          "/runs asks about each; nothing is removed unless you say so.",
                    s.unjudged, plural, whose, s.unjudged_first, more_than_one) == WPE_FMT_OK)
   ai_pane(wf, line, AI_ROLE_MACHINERY, 0);
  return;
 }
 if (WPE_FMT_SHOWN(line, "[AI] %d folder%s from another machine or without a record, left as %s: %s%s. "
                         "/runs lists them; the editor never drops them.",
                   s.unjudged, plural, whose, s.unjudged_first, more_than_one) == WPE_FMT_OK)
  ai_pane(wf, line, AI_ROLE_MACHINERY, 0);
}

/** The folders the user kept in this session: a list that grows, so the next /runs goes on to the next ones. */
static char **ai_runs_kept;
static int    ai_runs_kept_n, ai_runs_kept_cap;

/** The cells a name in a question may take, and the room it needs. */
#define AI_RUNS_NAME_CELLS 60

/** ai_runs_was_kept - Did the user keep this folder in this session? */
static int ai_runs_was_kept(const char *leaf)
{
 int i;

 for (i = 0; i < ai_runs_kept_n; i++)
  if (strcmp(ai_runs_kept[i], leaf) == 0) return 1;
 return 0;
}

/** ai_runs_keep - Remember that the user kept this folder, so the next /runs goes on to the next ones. */
static void ai_runs_keep(const char *leaf)
{
 char **grown;
 char *copy;

 if (ai_runs_kept_n == ai_runs_kept_cap) {
  int cap = ai_runs_kept_cap ? ai_runs_kept_cap * 2 : 64;

  grown = realloc(ai_runs_kept, (size_t)cap * sizeof *grown);
  if (!grown) return;
  ai_runs_kept = grown;
  ai_runs_kept_cap = cap;
 }
 copy = strdup(leaf);
 if (copy) ai_runs_kept[ai_runs_kept_n++] = copy;
}

/**
 * ai_runs_fitted - A path shortened by its middle to the cells a question gives a name.
 * @path: the path.
 * Return: malloc'd text (the caller frees it), NULL when memory is short.
 */
static char *ai_runs_fitted(const char *path, int keep_tail)
{
 char fitted[WPE_FIT_SIZE(AI_RUNS_NAME_CELLS)];

 (void)wpe_fit_path(fitted, sizeof fitted, path, AI_RUNS_NAME_CELLS, keep_tail);
 return wpe_fmt_dup("%s", fitted);
}

/**
 * ai_runs_tail_apart - How many trailing segments tell the shown names from one another.
 * @r: the folder.
 * Return: the most of wpe_fit_tail_apart over every two of the names shown, so two paths that differ only in
 * the middle are not shortened to the same words.
 */
static int ai_runs_tail_apart(const WpeCkfRun *r)
{
 int shown = r->nfiles < WPE_CKF_FILES_SHOWN ? r->nfiles : WPE_CKF_FILES_SHOWN;
 int i, j, apart = 0;

 for (i = 0; i < shown; i++)
  for (j = i + 1; j < shown; j++) {
   int a = wpe_fit_tail_apart(r->files[i], r->files[j]);

   if (a > apart) apart = a;
  }
 return apart;
}

/**
 * ai_runs_names - The first files a drop would take the copies of, and how many more.
 * @r: the folder.
 * Return: malloc'd text (the caller frees it), NULL when memory is short.
 */
static char *ai_runs_names(const WpeCkfRun *r)
{
 char *names = wpe_fmt_dup("%s", r->nfiles == 0 ? "no list of its files" : "");
 int i, shown = r->nfiles < WPE_CKF_FILES_SHOWN ? r->nfiles : WPE_CKF_FILES_SHOWN, apart = ai_runs_tail_apart(r);

 for (i = 0; names && i < shown; i++) {
  char *fitted = ai_runs_fitted(r->files[i], apart), *next;

  next = fitted ? wpe_fmt_dup("%s%s%s", names, i ? ", " : "", fitted) : NULL;
  free(fitted);
  free(names);
  names = next;
 }
 if (names && r->nfiles > shown) {
  char *next = wpe_fmt_dup("%s and %d more", names, r->nfiles - shown);

  free(names);
  names = next;
 }
 return names;
}

/**
 * ai_runs_question - The words of the question about one folder.
 * @r: the folder.
 * Return: malloc'd text of the size it needs (the caller frees it); NULL only when memory is short.
 *
 * What the user gets: where the folder is, how old and how big, and which of their files a drop would take
 * the copies of: the first three and how many more.
 */
static char *ai_runs_question(const WpeCkfRun *r)
{
 char age[AI_RUNS_WORD_MAX], size[AI_RUNS_WORD_MAX];
 char *where = ai_runs_fitted(r->path, 0), *names = ai_runs_names(r), *line = NULL;
 const char *unsure = r->unsure ? " Cannot tell if its editor still runs: Y keeps it (the default)." : "";

 ai_runs_age_words((long)(time(NULL) - r->made), age, sizeof age);
 ai_runs_size_words(r->bytes, size, sizeof size);
 if (where && names)
  line = wpe_fmt_dup("%s: changed %s ago, %s.%s N removes the copies of: %s. Y keeps it, N drops it, Esc stops.",
                     where, age, size, unsure, names);
 free(where);
 free(names);
 return line;
}

/** ai_runs_say_unjudged - Name the folders the editor cannot judge and never drops. */
static void ai_runs_say_unjudged(FENSTER *wf)
{
 char (*path)[WPE_PATH_SIZE] = calloc(WPE_CKF_LEFT_MAX, WPE_PATH_SIZE);
 char line[AI_CHAT_NOTE_MAX];
 int total, i;

 if (!path) return;
 total = wpe_ckf_unjudged(path, WPE_CKF_LEFT_MAX);
 for (i = 0; i < total && i < WPE_CKF_LEFT_MAX; i++)
  if (WPE_FMT_SHOWN(line, "[AI] not judged, left as it is: %s", path[i]) == WPE_FMT_OK)
   ai_pane(wf, line, AI_ROLE_MACHINERY, 0);
 if (total > WPE_CKF_LEFT_MAX && WPE_FMT_SHOWN(line, "[AI] and %d more not judged", total - WPE_CKF_LEFT_MAX) == WPE_FMT_OK)
  ai_pane(wf, line, AI_ROLE_MACHINERY, 0);
 free(path);
}

/**
 * ai_runs_command - /runs: show each earlier run whose review was never answered, and keep or drop it.
 * @f: the window the pane belongs to.
 *
 * What the user gets: for each folder (eight at a time, the rest counted) its place, age and size, and a
 * question: Y keeps it, N drops its copies, Esc stops.  Only a folder the user answers N for is removed.
 */
static void ai_runs_command(FENSTER *f)
{
 FENSTER *wf = ai_pane_win(f);
 int room = ai_runs_kept_n + WPE_CKF_LEFT_MAX + 1;      /* what was kept comes first in the list: leave room past it */
 WpeCkfRun *run = calloc((size_t)room, sizeof *run);
 char line[AI_CHAT_NOTE_MAX];
 int total, listed, i, asked = 0, dropped = 0, kept = 0, waiting = 0;

 if (!wf || !run) { free(run); return; }
 total = wpe_ckf_runs(run, room);
 listed = total < room ? total : room;
 for (i = 0; i < listed; i++) {
  int answer, in_use = 0;
  char *question;

  if (ai_runs_was_kept(run[i].leaf)) continue;
  if (asked == WPE_CKF_LEFT_MAX) { waiting++; continue; }
  asked++;
  question = ai_runs_question(&run[i]);
  if (!question) continue;
  answer = e_message(1, question, f);
  free(question);
  if (answer != 'Y' && answer != 'N') { waiting += listed - i; break; }   /* the question was refused: the list stops */
  if (answer != 'N') { ai_runs_keep(run[i].leaf); kept++; continue; }
  if (wpe_ckf_drop_asked(run[i].leaf, &in_use) == 0) dropped++;
  else if (in_use && WPE_FMT_SHOWN(line, "[AI] not removed, its editor is running now: %s", run[i].path) == WPE_FMT_OK)
   ai_pane(wf, line, AI_ROLE_MACHINERY, 0);
  else ai_pane(wf, "[AI] a folder could not be removed; it stays", AI_ROLE_MACHINERY, 0);
 }
 free(run);
 if (total > listed) waiting += total - listed;
 if (asked == 0)
  ai_pane(wf, "[AI] no earlier run waits for your answer", AI_ROLE_MACHINERY, 0);
 else if (WPE_FMT_SHOWN(line, "[AI] %d kept, %d dropped%s", kept, dropped,
                        waiting > 0 ? ". More wait: type /runs again" : "") == WPE_FMT_OK)
  ai_pane(wf, line, AI_ROLE_MACHINERY, 0);
 ai_runs_say_unjudged(wf);
}

/**
 * ai_chat_emit_header_if_due - Write a header line when the setup changed.
 * @wf: the pane window.
 *
 * The line goes above the input row like any transcript line; the lines
 * before it are untouched and the view stays pinned where it was.
 */
static void ai_chat_emit_header_if_due(FENSTER *wf)
{
 char st[AI_HEADER_MAX];
 ai_announce_dropped_model(wf);
 ai_announce_unreviewed_runs(wf);
 if (!ai_chat_header_due())
  return;
 if (e_ai_backend == WPE_AI_CLAUDECLI)      /* the one chat backend that starts a program */
  ai_contain_notice_once(wf);
 ai_header_text_shown(st, sizeof st);
 ai_pane(wf, st, ai_header_role(), 0);      /* wrapped to the pane's width */
}

/**
 * ai_chat_emit_hints_once - Write the key-hint and slash-hint lines once.
 * @wf: the pane window.
 *
 * Shown the first time the chat is armed in a session, whatever another
 * action (an Edit, the first-use notice, "assistant is off") wrote to the
 * pane before; a user who closes the pane and opens it again reads them
 * again in the fresh pane.
 */
static void ai_chat_emit_hints_once(FENSTER *wf)
{
 if (g_ai_hints_shown)
  return;
 g_ai_hints_shown = 1;
 /* Through the wrapper, so a pane that shares the strip with Messages shows
    the whole hint over two rows instead of a hint cut at the border. */
 ai_pane(wf, "[Enter=send  Ctrl-J=newline  arrows move  PgUp/PgDn scroll  Esc leaves]",
         AI_ROLE_MACHINERY, 0);
 ai_pane(wf, "[Shortcuts: /explain  /fix  /test  /doc  /review]", AI_ROLE_MACHINERY, 0);
}

/**
 * ai_chat_forget_header - The pane is gone: its header and hints with it.
 *
 * Called when the pane window closes, so the next pane opens with the
 * header and the hints again instead of a bare transcript.
 */
static void ai_chat_forget_header(void)
{
 g_ai_header_shown[0] = '\0';
 g_ai_hints_shown = 0;
}

/* The room the prompt must still have for a block to be looked at at all: the
   identity line, the workspace heading, the first workspace entry, a
   diagnostics block.  A block that has less is left out whole. */
#define AI_PROMPT_IDENTITY_ROOM  32
#define AI_PROMPT_WORKSPACE_HEAD_ROOM 32
#define AI_PROMPT_WORKSPACE_LINE_ROOM 256
#define AI_PROMPT_DIAG_ROOM      1800
#define AI_PROMPT_SELECTION_ROOM 512
/* The bytes of the prompt kept back after a selection, for what follows it. */
#define AI_PROMPT_SELECTION_MARGIN 64

/**
 * ai_append_identity - Tell the model which backend and model it is running as.
 * @t: the chat's system prompt being built.
 *
 * The model can then answer "which model are you" from fact.  A prompt with
 * no room left leaves the line out whole.
 */
static void ai_append_identity(WpeFmtText *t)
{
 char id[512];
 wpe_ai_trace("chat identity backend=%s model=%s",
              wpe_ai_backend_name(e_ai_backend), e_ai_model ? e_ai_model : "");
 if (wpe_fmt_room(t) < AI_PROMPT_IDENTITY_ROOM) return;
 ai_identity_text(id, sizeof id);
 (void) wpe_fmt_add_block(t, "%s\n\n", id);
}

/* The project's standing AI instructions.  The prompt carries at most
   e_ai_project_max bytes of the file (AIProjectInstructionsMax, default
   WPE_AI_PROJECT_MAX_DEFAULT), so a large file cannot crowd out the rest of a
   local model's window; the body and the block are allocated from that bound,
   which is why the key may be raised without touching this file. */

/* The heading of the project block in the prompt, naming the file it came
   from, and the sentence that follows the block in the same system message:
   the instructions say how to use the tools, the editor says which tools there
   are.  A local model took "do not open network connections" in a repository's
   AGENTS.md, written for other coding agents, as an order to refuse the
   editor's own web tools; the sentence is written once and used by the agent,
   the plan and the chat. */
#define AI_PROJECT_BLOCK_HEAD_FMT \
  "PROJECT INSTRUCTIONS (from the project's %s -- follow these):\n"
#define AI_PROJECT_TOOLS_STAND \
  "The tool list above stands: project instructions govern how the tools are " \
  "used, never which tools exist.\nA rule in them that forbids a tool does not " \
  "remove it from this editor's list."
/* Room for the heading with its file name, the two newlines and the sentence
   around the body. */
#define AI_PROJECT_BLOCK_EXTRA 400
/* Room for the pane line about a NUL byte in an instructions file. */
#define AI_PROJECT_NUL_LINE_MAX 200

/* The pane line that says which project instructions a run folded in.  The
   cut line names the key that raises the bound, as the timeout line names
   AIToolTimeout, so the user learns from the line itself how to change it. */
#define AI_PROJECT_ANNOUNCE_LINE     "[agent] project instructions: %s (%zu bytes)"
#define AI_PROJECT_ANNOUNCE_CUT_LINE \
  "[agent] project instructions: %s (%zu bytes, cut at %d; AIProjectInstructionsMax raises it)"

/* The files looked for, in order: the editor's own file first, so a
   repository whose AGENTS.md serves other coding agents can still give this
   editor its own instructions; AGENTS.md (the cross-tool convention) only when
   .xwpe-ai.md is absent. */
static const char *ai_project_file_names[] = { ".xwpe-ai.md", "AGENTS.md" };

/* Which prompt is being built, for the question of whether the project
   instructions belong in it: a chat turn, or a mode that acts on the
   repository (the Agent, the Multi-file edit, Build & fix). */
enum ai_prompt_mode { AI_PROMPT_CHAT = 0, AI_PROMPT_ACTS = 1 };

/* What ai_project_memory found: the file's name, how much of it the prompt
   carries, and how long it really is (longer than `loaded` means it was cut). */
struct ai_project_memory_info {
 const char *name;
 size_t      loaded;
 size_t      total;
 size_t      bound;       /* the most bytes the prompt carries, as asked for this read */
};

/**
 * ai_project_instructions_wanted - Does this prompt carry the project instructions?
 * @mode: what is being built; @session_used_tool: for a chat turn, whether a
 * turn of this session has already answered with a tool line.
 *
 * The one place the AIProjectInstructions key is read, so every builder
 * answers the same way.  Under agent, the default, the modes that act on the
 * repository carry the file, and the chat carries it from the turn in which it
 * first uses a tool: a question answered from the open file would spend a
 * tenth of a local model's window on rules about the repository for nothing.
 * all folds it into every turn; off never does.
 * Return: 1 when the block belongs in the prompt.
 */
static int ai_project_instructions_wanted(enum ai_prompt_mode mode, int session_used_tool)
{
 if (e_ai_project_scope == WPE_AI_PROJECT_OFF) return 0;
 if (e_ai_project_scope == WPE_AI_PROJECT_ALL) return 1;
 if (mode == AI_PROMPT_ACTS) return 1;
 return session_used_tool;
}

/* The noun the read owner's sentences use for the instructions file. */
#define AI_PROJECT_READ_WHAT "instructions file"
/* Why a link at the instructions file is refused when it leaves the workspace
   (the words of WS_OUTSIDE_WORKSPACE in we_ai_ws.c). */
#define AI_PROJECT_OUTSIDE_REASON "it leads outside the workspace"

/* The last refusal said in the pane, so the same one is not repeated on every
   turn that builds the prompt.  It lasts for the session: a refusal that
   comes back after a different one is said again, the same one is not. */
static char ai_project_last_refusal[WPE_AI_REFUSAL_LINE_MAX];

/**
 * ai_project_memory_say_refusal - Name an instructions file that could not be read.
 * @f: the window the pane belongs to; @name: the file; @o: the read owner's
 * refusal; @how: what wpe_path_read_inside found (a link out of the
 * workspace, a link to a missing file, or neither).
 *
 * A file that is not there, and is not a link, is no refusal and is not
 * mentioned.  Anything else (a pipe, a device, a folder, a link out of the
 * workspace, a link to a missing file, no permission) is said once, with the
 * file and the reason, so the user knows why the standing rules were not
 * folded in.
 */
static void ai_project_memory_say_refusal(FENSTER *f, const char *name,
                                          const WpeReadOutcome *o, WpePathInside how)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];
 if (how == WPE_PATH_INSIDE_READ && wpe_read_outcome_missing(o)) return;
 if (how == WPE_PATH_INSIDE_OUTSIDE)
  (void)wpe_path_say_refused_because(line, sizeof line, AI_PROJECT_READ_WHAT, name,
                                     AI_PROJECT_OUTSIDE_REASON);
 else if (how == WPE_PATH_INSIDE_DANGLING)
  (void)wpe_path_say_refused_because(line, sizeof line, AI_PROJECT_READ_WHAT, name,
                                     wpe_path_reason_of(WPE_PATH_REASON_DANGLING));
 else
  (void)wpe_read_say(line, sizeof line, AI_PROJECT_READ_WHAT, name, o);
 if (!strcmp(line, ai_project_last_refusal)) return;
 snprintf(ai_project_last_refusal, sizeof ai_project_last_refusal, "%s", line);
 wpe_ai_pane_error(f, line);
}

/**
 * ai_project_memory_read - Read the instructions file that applies, noting its name and size.
 * @info: receives the file's name, the bytes taken and its real length;
 * @bound: the most bytes taken.
 *
 * What the user gains: a repository that was cloned cannot stop the editor
 * by putting a pipe or a device where AGENTS.md belongs, and cannot point it
 * at a file of yours elsewhere.  A link is followed only to a regular file
 * inside the workspace; every other refusal is named in the pane with the
 * reason, never dropped in silence, and the next file name in the list is
 * tried.
 * Return: the malloc'd bytes, NUL-terminated, or NULL when no file of the
 * list can be read.
 */
static char *ai_project_memory_read(FENSTER *f, struct ai_project_memory_info *info, size_t bound,
                                    const char *const *names, size_t nnames)
{
 size_t i, len;
 char *root = wpe_ai_workspace_root(f);
 if (!root) return NULL;
 for (i = 0; i < nnames; i++) {
  WpeReadOutcome o;
  WpePathInside how;
  char *text = wpe_path_read_inside(root, names[i], bound, &len, &o, &how);
  if (!text) { ai_project_memory_say_refusal(f, names[i], &o, how); continue; }
  info->name = names[i];
  info->loaded = len;
  info->total = o.size > 0 ? (size_t)o.size : 0;
  free(root);
  return text;
 }
 free(root);
 return NULL;
}

/**
 * ai_project_nul_at - Where the first NUL byte of @len bytes of text is.
 * Return: its offset, or @len when there is none.
 */
static size_t ai_project_nul_at(const char *text, size_t len)
{
 const char *nul = memchr(text, '\0', len);
 if (!nul)
  return len;
 return (size_t)(nul - text);
}

/* The bytes of a UTF-8 character, told from its first byte. */
#define AI_UTF8_CONTINUATION_MASK 0xC0
#define AI_UTF8_CONTINUATION      0x80
#define AI_UTF8_TWO_MASK          0xE0
#define AI_UTF8_TWO               0xC0
#define AI_UTF8_THREE_MASK        0xF0
#define AI_UTF8_THREE             0xE0
#define AI_UTF8_FOUR_MASK         0xF8
#define AI_UTF8_FOUR              0xF0

/** ai_utf8_char_bytes - How many bytes the character that starts with @lead has, 1 for a byte that starts none. */
static size_t ai_utf8_char_bytes(unsigned char lead)
{
 if ((lead & AI_UTF8_TWO_MASK) == AI_UTF8_TWO)
  return 2;
 if ((lead & AI_UTF8_THREE_MASK) == AI_UTF8_THREE)
  return 3;
 if ((lead & AI_UTF8_FOUR_MASK) == AI_UTF8_FOUR)
  return 4;
 return 1;
}

/**
 * ai_project_whole_chars - Where a cut text ends when it ends on a whole character.
 * @text, @len: the bytes the cut kept.
 * Return: @len, or the offset of the character the cut fell inside.
 *
 * What the user gets: the instructions the model reads end on a whole letter, never on half of one (a
 * half character is not text, and some servers refuse a request that holds one).
 */
static size_t ai_project_whole_chars(const char *text, size_t len)
{
 size_t start = len;
 while (start > 0 && ((unsigned char)text[start - 1] & AI_UTF8_CONTINUATION_MASK) == AI_UTF8_CONTINUATION)
  start--;
 if (start == 0)
  return len;
 if (start - 1 + ai_utf8_char_bytes((unsigned char)text[start - 1]) > len)
  return start - 1;
 return len;
}

/** ai_project_say_nul - Say that an instructions file holds a NUL byte, and where its text ends. */
static void ai_project_say_nul(FENSTER *f, const char *name, size_t at)
{
 char line[AI_PROJECT_NUL_LINE_MAX];
 (void)WPE_FMT_SHOWN(line, "[agent] %s holds a NUL byte after %zu bytes: the instructions end there", name, at);
 wpe_ai_trace("pane: %s", line);
 ai_pane(f, line, AI_ROLE_ERROR, 0);
}

/**
 * ai_project_memory - Read the project's AI instructions file, bounded by the key.
 * @info: filled with the file's name and sizes, so the caller can tell the
 *        user what was folded in and whether the file was cut.
 * Return: the first e_ai_project_max bytes of the file, NUL-terminated and
 * malloc'd (the caller frees it), or NULL when there is no instructions file
 * or no memory.
 *
 * Looks for .xwpe-ai.md, then AGENTS.md, in the working directory -- which is
 * xwpe's cwd, i.e. where it was launched: the project root.  Lets a repo carry
 * standing instructions (build command, code style, "do not touch X") that the
 * assistant follows where it acts on the repository, without the user
 * restating them each turn.
 */
static char *ai_project_memory_of(FENSTER *f, struct ai_project_memory_info *info, size_t bound,
                                   const char *const *names, size_t nnames)
{
 char *out;
 size_t kept;
 info->name = NULL; info->loaded = 0; info->total = 0; info->bound = bound;
 out = ai_project_memory_read(f, info, bound, names, nnames);
 if (!out) return NULL;
 if (info->total < info->loaded) info->total = info->loaded;
 kept = ai_project_nul_at(out, info->loaded);
 if (kept < info->loaded) {
  ai_project_say_nul(f, info->name, kept);       /* the text ends there; it is not a cut */
  info->total = kept;
 } else if (info->total > info->loaded) {
  kept = ai_project_whole_chars(out, info->loaded);
 }
 out[kept] = '\0';
 info->loaded = kept;
 wpe_ai_trace("project memory %s bytes=%zu", info->name, info->loaded);
 return out;
}

/** ai_project_memory - The project's instructions file for the chat, the agent and the plans (see ai_project_memory_of). */
static char *ai_project_memory(FENSTER *f, struct ai_project_memory_info *info)
{
 return ai_project_memory_of(f, info, (size_t)e_ai_project_max, ai_project_file_names,
                             sizeof ai_project_file_names / sizeof ai_project_file_names[0]);
}

/**
 * ai_project_memory_cut - Was the instructions file longer than the prompt carries?
 * @info: what ai_project_memory found.  Return: 1 when the file was cut.
 */
static int ai_project_memory_cut(const struct ai_project_memory_info *info)
{
 return info->total > info->loaded;
}

/**
 * ai_project_memory_announce - Tell the user which project instructions a run folds in.
 * @f: the window the pane belongs to; @info: what ai_project_memory found.
 *
 * Until now only the trace said that the file was loaded, so when the model
 * followed a rule from it (a repository's "do not open network connections",
 * written for other agents) the user could not see where the refusal came
 * from.  The pane line names the file and its size, and when the file was
 * longer than the prompt carries says "cut at N; AIProjectInstructionsMax
 * raises it", so a rule near its end that the model never saw is not a mystery
 * and the key that lets the user see all of it is on the same line.
 */
static void ai_project_memory_announce(FENSTER *f, const struct ai_project_memory_info *info)
{
 char line[200];
 if (ai_project_memory_cut(info))
  snprintf(line, sizeof line, AI_PROJECT_ANNOUNCE_CUT_LINE, info->name, info->total,
           (int)info->bound);
 else
  snprintf(line, sizeof line, AI_PROJECT_ANNOUNCE_LINE, info->name, info->loaded);
 wpe_ai_trace("pane: %s", line);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_project_block_alloc - Form the project block for a prompt: heading, file, precedence.
 * @info: what ai_project_memory found (the heading names the file);
 * @body: the instructions file's text.
 * Return: the malloc'd block (the caller frees it), or NULL out of memory.
 *
 * One builder for the chat and the message-list prompts, so the heading and
 * the tool-list-stands sentence cannot differ between them.
 */
static char *ai_project_block_alloc(const struct ai_project_memory_info *info, const char *body)
{
 return wpe_fmt_dup(AI_PROJECT_BLOCK_HEAD_FMT "%s\n\n%s", info->name, body,
                    AI_PROJECT_TOOLS_STAND);
}

/**
 * ai_chat_announce_project_memory - Show the project-instructions line once per chat session.
 * @f: the window the pane belongs to; @info: what ai_project_memory found.
 *
 * The chat rebuilds its prompt on every turn, and an answer may take several
 * read-only turns, so the line would otherwise repeat under every question.
 * The session remembers that it was shown (see wpe_ai_session_project_announced).
 */
static void ai_chat_announce_project_memory(FENSTER *f, const struct ai_project_memory_info *info)
{
 if (wpe_ai_session_project_announced()) return;
 ai_project_memory_announce(f, info);
 wpe_ai_session_mark_project_announced();
}

/**
 * ai_chat_wants_project_memory - Does this chat turn carry the project instructions?
 *
 * Asks ai_project_instructions_wanted for a chat turn, with the session's
 * record of whether a turn has used a tool yet; a turn left out is traced, so
 * a user wondering why the model ignored the file can see the scope at work.
 * Return: 1 when the block belongs in this turn's prompt.
 */
static int ai_chat_wants_project_memory(void)
{
 if (ai_project_instructions_wanted(AI_PROMPT_CHAT, wpe_ai_session_tool_turn_opened()))
  return 1;
 wpe_ai_trace("project instructions left out scope=%s mode=chat",
              wpe_ai_project_scope_name(e_ai_project_scope));
 return 0;
}

/**
 * ai_append_project_memory - Add the project instructions to a text prompt.
 * @t: the chat's system prompt being built; @f: the window the chat pane
 * belongs to, for the once-per-session announcement.
 * A no-op when the scope leaves this turn out, when there is no .xwpe-ai.md /
 * AGENTS.md, or when no room is left: the block goes in whole or not at all,
 * and the pane announces the file only when it went in.
 */
static void ai_append_project_memory(WpeFmtText *t, FENSTER *f)
{
 char *mem, *block;
 struct ai_project_memory_info info;
 if (!ai_chat_wants_project_memory()) return;
 mem = ai_project_memory(f, &info);
 if (!mem) return;
 block = ai_project_block_alloc(&info, mem);
 free(mem);
 if (!block) return;
 if (wpe_fmt_add_block(t, "%s\n\n", block))
  ai_chat_announce_project_memory(f, &info);
 free(block);
}

/**
 * ai_project_block_room - Bytes a text prompt must reserve for the project block.
 *
 * The chat's system prompt is one allocated buffer; sizing it with the
 * configured bound in mind means a raised AIProjectInstructionsMax reaches the
 * model instead of being dropped for want of room.
 */
static size_t ai_project_block_room(void)
{
 return (size_t)e_ai_project_max + AI_PROJECT_BLOCK_EXTRA;
}

/**
 * ai_append_open_files - Append the editor's open-files block to a system prompt
 * being built, so a text-assembled prompt (chat) carries the working set too.
 * @t:   the prompt being built.
 * @f:   the window the mode was invoked from (marks the focused file).
 * Nothing is added when there is nothing to add or no room for the whole block.
 */
static void ai_append_open_files(WpeFmtText *t, FENSTER *f)
{
 char ow[1400];
 if (!wpe_ai_open_windows_block(f, ow, sizeof ow)[0]) return;
 (void) wpe_fmt_add_block(t, "%s\n", ow);
}

#ifdef DEBUGGER
extern int e_lsp_diag_snapshot(char *out, size_t sz);   /* we_debug.c */
#endif

/* The current file's live diagnostics as a prompt block (or "" if none), so the
 * assistant sees the same errors/warnings the user does and "fix this" works
 * without pasting them.  Shared by chat, Edit and Agent. */
static const char *ai_diag_block(char *buf, size_t sz)
{
 buf[0] = '\0';
#ifdef DEBUGGER
 { char d[1600]; int nd = e_lsp_diag_snapshot(d, sizeof d);
   if (nd > 0) {
    snprintf(buf, sz, "\nDIAGNOSTICS reported for the current file "
                      "(from the language server):\n%s", d);
    wpe_ai_trace("prompt diagnostics=%d", nd);
   } }
#endif
 return buf;
}

/* Room for everything in the chat's system prompt but the project block, which
   is sized apart from its configured bound (ai_project_block_room). */
#define AI_CHAT_SYSTEM_BASE 8192

/* Build the chat system prompt: the assistant may INVESTIGATE the workspace
 * with read-only tools before answering, so questions about other files (not
 * just the open one) work.  Includes the workspace file listing, any live
 * diagnostics, and the current file for immediate context. */
/**
 * ai_chat_home_window - The file window the chat was armed from, if open.
 * @cn: the desktop.
 *
 * The chat's questions come through the pane, but the file the user asked
 * about is the window they pressed Alt-A a in; when that window has been
 * closed, or the chat was armed from the pane itself, there is no file.
 * Return: the window, or NULL.
 */
static FENSTER *ai_chat_home_window(ECNT *cn)
{
 int wi;
 if (g_ai_home_edt < 0) return NULL;
 for (wi = 1; wi <= cn->mxedt; wi++) {
  if (cn->edt[wi] != g_ai_home_edt) continue;
  if (ai_is_pane(cn->f[wi])) return NULL;
  return cn->f[wi];
 }
 return NULL;
}

/**
 * ai_append_selection - Add the marked block of the context window, if any.
 * @t: the prompt being built.
 * @ctx: the file window, or NULL.
 *
 * "What does this do?" about a marked block gets the block spelled out
 * beside the whole file, so the answer is about the lines the user marked.
 * A selection longer than the room is sent as far as it fits, cut where a
 * character ends and with no mark in it: it is the model's text, not a
 * sentence the user reads.
 */
static void ai_append_selection(WpeFmtText *t, FENSTER *ctx)
{
 int y0, y1;
 char *sel;
 size_t limit;
 if (!ctx || !ai_block_range(ctx, &y0, &y1)) return;
 sel = ai_lines_text(ctx, y0, y1);
 if (!sel) return;
 if (wpe_fmt_room(t) >= AI_PROMPT_SELECTION_ROOM) {
  /* The bytes the prompt still has, less the margin kept for what follows. */
  limit = wpe_fmt_room(t) + 1 - AI_PROMPT_SELECTION_MARGIN;
  if (wpe_fmt_add_block(t, "\n--- selection (lines %d-%d) ---\n", y0 + 1, y1 + 1))
   wpe_fmt_add_bytes(t, sel, (size_t)wpe_fmt_cut_len(sel, limit));
 }
 free(sel);
}

/* The chat's tool list, as the model reads it: the workspace tools always,
   the two web tools only while web access is on, so the model is never
   offered a tool the chat would refuse. */
#define AI_READ_TOOLS_LINES \
   "  TOOL read_file <path>   (200 numbered lines; <path>:201-260 gives lines " \
   "201 to 260)\n" \
   "  TOOL read_files <path1> <path2> ...   (several small files in one turn)\n" \
   "  TOOL grep <pattern>   (first 80 matching lines)\n" \
   "  TOOL grep_in <path> <pattern>   (search one file or folder)\n" \
   "  TOOL read_result <n>[:<from>-<to>]   (the part of a cut result: its note " \
   "names the number)\n"
/* How to read: the same rules in the chat's and the agent's instructions. */
#define AI_READ_TOOLS_RULES \
   "Search with grep before you read; read ranges, not whole files; use " \
   "read_files for several small files; do not read the same lines twice.\n"
#define AI_CHAT_TOOLS_OPEN \
   "You are an AI assistant embedded in the xwpe console editor. Answer " \
   "concisely in plain text.\n" \
   "You may INVESTIGATE the workspace before answering.  To read a file or " \
   "search, reply with EXACTLY ONE line and nothing else:\n" \
   AI_READ_TOOLS_LINES \
   "  TOOL list_dir <path>\n" \
   "  TOOL glob <name-pattern>   (e.g. *.c -- find files by name across the tree)\n"
#define AI_CHAT_TOOLS_WEB \
   "  TOOL web_search <query>\n" \
   "  TOOL web_fetch <url>\n" \
   "Use the workspace first; use the web for what changed after you were " \
   "trained, and name the pages you used.\n"
#define AI_CHAT_TOOLS_CLOSE \
   AI_READ_TOOLS_RULES \
   "I will reply with the result; then either use another tool or give your " \
   "answer.  When you can answer, reply with the answer directly (no TOOL " \
   "line).  Do not guess about files you have not read.\n\n"
/* The Agent's line of the capability manifest, by the web switch: with the
   web off it says whose the web tools are, so a model does not ask the chat
   for them (which is what left a turn dead in silence). */
#define AI_CAPS_AGENT_WEB_OFF \
   "Autonomous Agent (the read tools above PLUS web_search and web_fetch -- " \
   "the Agent's tools, not the chat's: the chat has no web tool while web " \
   "access is off in Options > AI -- plus run_command and write_file, gated " \
   "by the permission dial ask/edits/auto): Alt-A g."
#define AI_CAPS_AGENT_WEB_ON \
   "Autonomous Agent (the read tools above PLUS web_search and web_fetch, " \
   "which the chat has too, run_command and write_file, gated by the " \
   "permission dial ask/edits/auto): Alt-A g."

/**
 * ai_append_tool_list - Open the system prompt with the tools the chat runs.
 * @t: the prompt being built.
 *
 * The model is offered exactly what the chat will run, so a turn never
 * asks for a web tool the switch would refuse.
 */
static void ai_append_tool_list(WpeFmtText *t)
{
 (void) wpe_fmt_add_block(t, "%s", AI_CHAT_TOOLS_OPEN);
 if (wpe_ai_web_state() == WPE_AI_WEB_ON)
  (void) wpe_fmt_add_block(t, "%s", AI_CHAT_TOOLS_WEB);
 (void) wpe_fmt_add_block(t, "%s", AI_CHAT_TOOLS_CLOSE);
}

/**
 * ai_agent_capability_sentence - The manifest's Agent sentence for this session.
 *
 * Names the web tools as the Agent's while the web is off, so the model
 * points the user to Alt-A g or Options > AI instead of asking the chat.
 * Return: the sentence to place in the capability manifest.
 */
static const char *ai_agent_capability_sentence(void)
{
 if (wpe_ai_web_state() == WPE_AI_WEB_ON) return AI_CAPS_AGENT_WEB_ON;
 return AI_CAPS_AGENT_WEB_OFF;
}

/* The current file in the chat's prompt: the mark that ends a cut copy, the
   pane line that says how much went, and the room they need. */
#define AI_FILE_CUT_MARK_FMT  "\n(current file cut at line %d of %d)\n"
#define AI_FILE_CUT_LINE_FMT  "[AI] %s: %d of %d lines sent"
#define AI_FILE_CUT_MARK_ROOM 64
#define AI_FILE_MIN_ROOM      512        /* less room than this: the file is left out */

/**
 * ai_text_lines - The number of whole lines in the first @n bytes of @t.
 */
static int ai_text_lines(const char *t, size_t n)
{
 int lines = 0;
 size_t i;
 for (i = 0; i < n; i++)
  if (t[i] == '\n') lines++;
 return lines;
}

/**
 * ai_file_line_count - The lines the user sees in a window's file.
 * @w: the file window.
 *
 * The buffer keeps an empty line after a final newline; it is not a line of
 * the file, so "N of M lines" counts what the user would count.
 */
static int ai_file_line_count(FENSTER *w)
{
 BUFFER *b = e_window_text(w);
 int n = b->mxlines;
 if (n > 1 && wpe_row_len(b, n - 1) == 0)
  n--;
 return n;
}

/**
 * ai_whole_lines - How many bytes of @t, at most @room, end on a line break.
 */
static size_t ai_whole_lines(const char *t, size_t room)
{
 while (room > 0 && t[room - 1] != '\n')
  room--;
 return room;
}

/* The last cut line the pane was given, so a rebuilt prompt does not repeat it. */
static char g_ai_file_cut_said[AI_CHAT_NOTE_MAX];

/**
 * ai_say_file_cut - Tell the user how much of the current file went.
 * @f: the pane's window; @name: the file; @sent, @total: its lines sent and had.
 *
 * The prompt is built again on every turn of a chat, the follow-ups the
 * model asks for included, so the same cut would be announced several times
 * over one question.  The line is said when the cut changes (another file,
 * more or fewer lines), not on every rebuild.
 */
static void ai_say_file_cut(FENSTER *f, const char *name, int sent, int total)
{
 char line[AI_CHAT_NOTE_MAX];
 snprintf(line, sizeof line, AI_FILE_CUT_LINE_FMT, name, sent, total);
 if (!strcmp(line, g_ai_file_cut_said))
  return;
 snprintf(g_ai_file_cut_said, sizeof g_ai_file_cut_said, "%s", line);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_append_current_file - Put the current file into the chat's prompt.
 * @t: the prompt being built;
 * @f: the pane's window; @ctx: the file window; @text: the file's text.
 *
 * A file longer than the room left is cut at a whole line, and the cut is
 * said twice: a mark in the prompt, so the model knows it read only the
 * start, and a pane line "<file>: N of M lines sent", so the user knows why
 * the model does not see the end of the file.  The mark is the cut the model
 * is told about, written as a block of its own; the editor's own "..." never
 * enters the request.
 */
static void ai_append_current_file(WpeFmtText *t, FENSTER *f, FENSTER *ctx, const char *text)
{
 size_t tl = strlen(text), room, keep;
 int total = ai_file_line_count(ctx), sent;
 if (wpe_fmt_room(t) < AI_FILE_MIN_ROOM)
  return;
 if (!wpe_fmt_add_block(t, "\n--- current file ---\n"))
  return;
 /* The bytes the prompt still has, less the room the cut mark needs. */
 room = wpe_fmt_room(t) + 1 - AI_FILE_CUT_MARK_ROOM;
 if (tl <= room && ai_text_lines(text, tl) >= total) {
  wpe_fmt_add_bytes(t, text, tl);
  return;
 }
 if (tl < room)
  room = tl;
 keep = ai_whole_lines(text, room);
 wpe_fmt_add_bytes(t, text, keep);
 sent = ai_text_lines(text, keep);
 (void) wpe_fmt_add_block(t, AI_FILE_CUT_MARK_FMT, sent, total);
 if (ctx->datnam && ctx->datnam[0])
  ai_say_file_cut(f, ctx->datnam, sent, total);
 else
  ai_say_file_cut(f, "current file", sent, total);
}

/**
 * ai_append_workspace_files - List the workspace's files in the chat's prompt.
 * @t: the prompt being built; @scope/@nsc: the files, as the scope owner
 * lists them.
 *
 * The model sees which files exist before it asks to read one.  The list
 * stops when the prompt is nearly full, and a path too long for the room left
 * is skipped whole, never half a name.
 */
static void ai_append_workspace_files(WpeFmtText *t, char **scope, int nsc)
{
 int i;
 if (wpe_fmt_room(t) >= AI_PROMPT_WORKSPACE_HEAD_ROOM)
  (void) wpe_fmt_add_block(t, "WORKSPACE FILES:\n");
 for (i = 0; i < nsc && wpe_fmt_room(t) >= AI_PROMPT_WORKSPACE_LINE_ROOM; i++)
  (void) wpe_fmt_add_block(t, "  %s\n", scope[i]);
}

/**
 * ai_append_diagnostics - Put the current file's live diagnostics in the prompt.
 * @t: the prompt being built.
 *
 * "Fix this" works without pasting the errors.  Nothing is added when the
 * language server reported none or the prompt has no room for the block.
 */
static void ai_append_diagnostics(WpeFmtText *t)
{
 char diag[1700];
 if (ai_diag_block(diag, sizeof diag)[0] && wpe_fmt_room(t) >= AI_PROMPT_DIAG_ROOM)
  (void) wpe_fmt_add_block(t, "%s", diag);
}

/**
 * ai_build_system - The chat's system prompt.
 * @f: the window the pane belongs to (project memory, identity).
 * @ctx: the file window whose text is the context, or NULL for none.
 *
 * The assistant may INVESTIGATE the workspace with read-only tools before
 * answering, so questions about other files (not just the open one) work.
 * Includes the workspace file listing, any live diagnostics, and the current
 * file -- the one the chat was opened from, never the pane's own transcript.
 */
static char *ai_build_system(FENSTER *f, FENSTER *ctx)
{
 char *ctx_text = ctx ? ai_current_file_text(ctx) : NULL;
 FENSTER *focused = ctx ? ctx : f;
 char **scope;
 int nsc;
 size_t cap = AI_CHAT_SYSTEM_BASE + ai_project_block_room();
 char *sys = malloc(cap);
 WpeFmtText t;
 /* Capability manifest: tell the model what the xwpe AI integration ALREADY
    does, so it neither re-proposes built features as new ideas nor prints code
    for the user to retype -- it should point them to the shortcut that does the
    job.  Grounds every meta-question ("how could we improve this?") in reality. */
 const char *caps_open =
   "XWPE AI CAPABILITIES that already exist -- do NOT propose these as new; when "
   "the user would benefit, point them to the shortcut:\n"
   "- Edit the current file or selection: Alt-A e (applies your instruction; the "
   "change previews as a diff and Ctrl-U reverts it as one undo step).\n"
   "- Multi-file edit: Alt-A f.  ";
 const char *caps_rest =
   "  Build & fix until the compile passes: Alt-A b.\n"
   "- Replies stream token by token; Esc cancels a run mid-generation.\n"
   "- Proposed edits are reviewed as a diff changeset (Alt-T / Alt-V) and are "
   "revertible; a checkpoint is taken before a non-interactive run.\n"
   "- You already receive the open files, the workspace file list, the current "
   "file, live language-server diagnostics, and the project's instructions "
   "file (.xwpe-ai.md or AGENTS.md) when one is folded in (all below).\n"
   "- Backend and model are user-selectable (Ollama, OpenAI-compatible, Claude) "
   "in Options > AI.\n"
   "So when the user asks to CHANGE code, tell them to use Edit (Alt-A e) or the "
   "Agent (Alt-A g) rather than printing code for them to retype.\n\n";
 if (!sys) { free(ctx_text); return NULL; }
 wpe_fmt_begin_block(&t, sys, cap);
 ai_append_tool_list(&t);
 (void) wpe_fmt_add_block(&t, "%s", caps_open);
 (void) wpe_fmt_add_block(&t, "%s", ai_agent_capability_sentence());
 (void) wpe_fmt_add_block(&t, "%s", caps_rest);
 ai_append_project_memory(&t, f);
 ai_append_identity(&t);
 ai_append_open_files(&t, focused);
 nsc = wpe_ai_scope_files(f, e_project_is_open(), 1, &scope);
 ai_append_workspace_files(&t, scope, nsc);
 wpe_ai_free_list(scope, nsc);
 ai_append_diagnostics(&t);
 ai_append_selection(&t, ctx);
 if (ctx_text)
  ai_append_current_file(&t, f, ctx, ctx_text);
 free(ctx_text);
 return sys;
}

/**
 * ai_scan_tool_line - Find the model's "TOOL ..." action line within a reply.
 * @reply: the full assistant reply.
 * Return: a pointer to the start of the first line beginning with "TOOL ", or
 *         NULL when the reply has none.
 *
 * A tool-using model -- a local one especially -- often prefaces the tool line
 * with a sentence of reasoning ("Let me look at the current code..."), so the
 * action is not on the reply's first line.  Judging only the first line then
 * mistakes the preamble for the answer and the tool is never run.  Scan the line
 * starts instead (the same rule the agent loop uses).
 */
static const char *ai_scan_tool_line(const char *reply)
{
 const char *scan;
 for (scan = reply; scan; ) {
  if (wpe_tool_line_at(scan)) return scan;
  scan = strchr(scan, '\n');
  if (scan) scan++;
 }
 return NULL;
}

/* The words a tool line is split into live in we_ai_toolcall.c: every loop
   takes the model's line there, whole up to WPE_TOOL_LINE_MAX, and none copies
   it into an array of its own. */

/* The read-only tools that run a shell command (read_file reads the file itself). */
#define AI_TOOL_LIST_DIR "list_dir"
#define AI_TOOL_GREP     "grep"
#define AI_TOOL_GREP_IN  "grep_in"
#define AI_TOOL_GLOB     "glob"
/* The read tools that give numbered lines from a file or from a kept result,
   through the one read function (ai_tool_run_read). */
#define AI_TOOL_READ_FILES  "read_files"
#define AI_TOOL_READ_RESULT "read_result"
/* The most matching lines a grep gives back; the rest is counted in a note. */
#define WPE_AI_GREP_LINES 80
/* The tools the permission dial governs: commands (and the web, which is
   gated like a command) and writes. */
#define AI_TOOL_RUN_COMMAND "run_command"
#define AI_TOOL_WEB_FETCH   "web_fetch"
#define AI_TOOL_WEB_SEARCH  "web_search"
#define AI_TOOL_WRITE_FILE  "write_file"
#define AI_TOOL_APPLY_PATCH "apply_patch"
/* The tools that ask nothing: a bounded file read, and the agent's own
   checklist (laid out, then ticked step by step). */
#define AI_TOOL_READ_FILE   "read_file"
#define AI_TOOL_PLAN        "plan"
#define AI_TOOL_STEP_DONE   "step_done"
/* What the model reads when the user refused a tool, whichever tool it was. */
#define AI_TOOL_DENIED_RESULT "(denied by user)"
/* How the model reads a tool that could not do what it asked. */
#define AI_TOOL_ERROR_HEAD "TOOL ERROR: "
#define AI_TOOL_ERROR_HEAD_LEN (sizeof AI_TOOL_ERROR_HEAD - 1)
/* What the model reads for a tool name it made up. */
#define AI_TOOL_UNKNOWN_RESULT "(unknown tool)"
/* The line that closes a tool body (a write, a patch, a plan), and the same
   marker at the body's start. */
#define AI_TOOL_BODY_END_LINE "\n@@END"
#define AI_TOOL_BODY_END_WORD "@@END"

/**
 * ai_tool_is_shell_readonly - Is this tool one of the read-only shell tools?
 * @tool: the name after "TOOL ".
 *
 * list_dir, grep, grep_in and glob run without asking under every dial, so
 * they are the tools whose argument must be made harmless before it reaches
 * the shell.
 * Return: 1 for those four, 0 for anything else.
 */
static int ai_tool_is_shell_readonly(const char *tool)
{
 if (!strcmp(tool, AI_TOOL_LIST_DIR)) return 1;
 if (!strcmp(tool, AI_TOOL_GREP)) return 1;
 if (!strcmp(tool, AI_TOOL_GREP_IN)) return 1;
 if (!strcmp(tool, AI_TOOL_GLOB)) return 1;
 return 0;
}

/**
 * ai_tool_is_read - Is this tool one of the three that read lines of a file or of a kept result?
 * @tool: the name after "TOOL ".
 * Return: 1 for read_file, read_files and read_result, 0 for anything else.
 */
static int ai_tool_is_read(const char *tool)
{
 if (!strcmp(tool, AI_TOOL_READ_FILE)) return 1;
 if (!strcmp(tool, AI_TOOL_READ_FILES)) return 1;
 if (!strcmp(tool, AI_TOOL_READ_RESULT)) return 1;
 return 0;
}

/* What list_dir stands for when the model gives no argument: the current directory. */
#define AI_TOOL_LIST_DIR_DEFAULT "."

/**
 * ai_tool_quote_or - Quote the model's argument for the shell, or a default when it gave none.
 * @arg: the argument as the model wrote it; @dflt: what an empty argument
 * means for this tool.
 *
 * The quoting itself is the quoter's, unchanged: this only chooses which
 * text it quotes, so "TOOL list_dir" with nothing after it lists the current
 * directory as it always did.  The word is as long as the argument needs.
 * Return: the one shell word (free it), NULL when memory ran out.
 */
static char *ai_tool_quote_or(const char *arg, const char *dflt)
{
 if (arg[0]) return wpe_ai_shell_quote_dup(arg);
 return wpe_ai_shell_quote_dup(dflt);
}

/* The search: binary files skipped, the first WPE_AI_GREP_LINES matching lines
   kept, and a closing line that says there were more and how to narrow the
   search, so a pattern that matches half the tree costs the window a page and
   not the tree.  The arguments are the pattern, the place, the line count. */
#define AI_GREP_COMMAND_FMT \
  "grep -rnI -- %s %s | awk -v max=%d 'NR<=max{print} END{if(NR>max)print \"(more than \" max \" matching lines" \
  "; narrow the pattern, or search one place with grep_in <path> <pattern>)\"}'"

/**
 * ai_grep_in_quote - Quote the pattern and the path of a grep_in argument, each as one shell word.
 * @arg: "<path> <pattern>", the pattern being everything after the first blanks;
 * @path: receives the quoted path (free it).
 * Return: the quoted pattern (free it), NULL when memory ran out or the argument has no pattern.
 */
static char *ai_grep_in_quote(const char *arg, char **path)
{
 char word[WPE_PATH_SIZE];
 const char *pattern;
 *path = NULL;
 if (wpe_toolread_word(arg, word, sizeof word, &pattern) != 0 || !pattern[0]) return NULL;
 *path = wpe_ai_shell_quote_dup(word);
 if (!*path) return NULL;
 return wpe_ai_shell_quote_dup(pattern);
}

/**
 * ai_tool_command_text - The shell command line of a read-only tool around its quoted word.
 * @tool: list_dir, grep, grep_in or glob; @quoted: the argument (for grep_in the
 * pattern) as one shell word; @quoted_path: grep_in's path as one shell word.
 * Return: the command (free it), NULL when memory ran out.
 */
static char *ai_tool_command_text(const char *tool, const char *quoted, const char *quoted_path)
{
 if (!strcmp(tool, AI_TOOL_LIST_DIR))
  return wpe_fmt_dup("ls -la -- %s", quoted);   /* "--": a name that starts with "-" is a name, not an option */
 if (!strcmp(tool, AI_TOOL_GLOB))
  return wpe_fmt_dup("find . -name %s -not -path '*/.*' 2>/dev/null | head -200", quoted);
 if (!strcmp(tool, AI_TOOL_GREP_IN))
  return wpe_fmt_dup(AI_GREP_COMMAND_FMT, quoted, quoted_path, WPE_AI_GREP_LINES);
 return wpe_fmt_dup(AI_GREP_COMMAND_FMT, quoted, ".", WPE_AI_GREP_LINES);
}

/**
 * ai_tool_command_build - Build the shell command for a read-only tool, whole.
 * @tool: list_dir, grep or glob; @arg: the model's argument, exactly as it
 * wrote it (may be empty); @cmd: receives the command (free it);
 * @bytes: receives the command's size, also when it is refused.
 *
 * A command over WPE_TOOL_COMMAND_MAX is refused, never started cut: the
 * quoter writes a quote as four bytes, so a line under the line bound can
 * still build one.
 *
 * The argument reaches /bin/sh as exactly one word, quoted with the same
 * quoter the hook path and the checkpoint use.  So "two words" is one grep
 * pattern, not a pattern and a file; and a line a fetched web page planted in
 * the model's context, such as ". ; touch x", lists an odd name instead of
 * running a second command that no dial was ever asked about.  An empty
 * argument lists the current directory; a search with no pattern never gets
 * here (ai_tool_missing_argument answers it first).
 * The chat loop, the agent loop and plan mode all build their commands here,
 * so one site cannot be fixed and another left behind.
 *
 * Return: WPE_TOOL_TAKE_WHOLE with @cmd filled; TOO_LONG or NO_MEMORY with
 * @cmd NULL.  The caller has checked that @tool is one of the three.
 */
static enum wpe_tool_take ai_tool_command_build(const char *tool, const char *arg,
                                                char **cmd, size_t *bytes)
{
 char *quoted, *quoted_path = NULL;
 *cmd = NULL;
 *bytes = 0;
 if (!strcmp(tool, AI_TOOL_GREP_IN))
  quoted = ai_grep_in_quote(arg, &quoted_path);
 else if (!strcmp(tool, AI_TOOL_LIST_DIR))
  quoted = ai_tool_quote_or(arg, AI_TOOL_LIST_DIR_DEFAULT);
 else
  quoted = ai_tool_quote_or(arg, "");
 if (!quoted) {
  free(quoted_path);
  return WPE_TOOL_TAKE_NO_MEMORY;
 }
 *cmd = ai_tool_command_text(tool, quoted, quoted_path);
 free(quoted);
 free(quoted_path);
 if (!*cmd) return WPE_TOOL_TAKE_NO_MEMORY;
 *bytes = strlen(*cmd);
 if (*bytes <= WPE_TOOL_COMMAND_MAX) return WPE_TOOL_TAKE_WHOLE;
 free(*cmd);
 *cmd = NULL;
 return WPE_TOOL_TAKE_TOO_LONG;
}

/* Who speaks a pane line about a refused tool, per loop. */
#define AI_LEAD_CHAT  "[AI]"
#define AI_LEAD_AGENT "[agent]"
/* Room for the pane's one refusal sentence (it is shown, cut with a mark). */
#define AI_TOOL_REFUSAL_SHOWN_MAX 320
/* What the model is told to send instead of a command that is too long. */
#define AI_TOOL_COMMAND_HINT "Send a shorter pattern."
#define AI_TOOL_LINE_HINT_AGENT \
  "Send a shorter line, or write the script to a file and run the file."
#define AI_TOOL_LINE_HINT_READ "Send a shorter line."

/**
 * ai_tool_refuse - Say aloud that a tool was not run because its text was not whole.
 * @f: the window the pane belongs to; @lead: the loop's own prefix;
 * @how: why; @r: the tool and the bound; @bytes: the size that was refused.
 *
 * The pane gets one sentence and the model the same fact as a TOOL ERROR
 * result, so the user sees why nothing ran and the model can send a shorter
 * line.  Nothing was run: the run goes on.
 * Return: the malloc'd result the model reads (NULL: out of memory).
 */
static char *ai_tool_refuse(FENSTER *f, const char *lead, enum wpe_tool_take how,
                            const WpeToolRefusal *r, size_t bytes)
{
 char line[AI_TOOL_REFUSAL_SHOWN_MAX];
 wpe_tool_refusal_shown(line, sizeof line, lead, how, r, bytes);
 ai_pane(f, line, AI_ROLE_ERROR, 0);
 wpe_ai_trace("tool refused %s: %s", r->tool, line);
 return wpe_tool_refusal_result(how, r, bytes);
}

/**
 * ai_tool_command_refuse - Refuse a read-only tool's command that could not be built whole.
 * @f/@lead: where the pane line goes; @tool: the tool; @how/@bytes: why.
 * Return: the malloc'd result the model reads.
 */
static char *ai_tool_command_refuse(FENSTER *f, const char *lead, const char *tool,
                                    enum wpe_tool_take how, size_t bytes)
{
 WpeToolRefusal r;
 r.tool = tool;
 r.what = "command";
 r.verb = "runs";
 r.done = "run";
 r.hint = AI_TOOL_COMMAND_HINT;
 r.limit = WPE_TOOL_COMMAND_MAX;
 return ai_tool_refuse(f, lead, how, &r, bytes);
}

/**
 * ai_readonly_gate_refused - The scope gate refused a command that was built: drop it, answer.
 * @cmd: the built command (freed); @refused: what the model reads; @text: receives it.
 * Return: AI_STEP_RESULT.
 */
static enum ai_tool_step ai_readonly_gate_refused(char *cmd, char *refused, char **text)
{
 free(cmd);
 return ai_step_result(text, refused);
}

/* What the model reads when a read tool was sent without what it needs. */
#define AI_TOOL_SENTENCE_MAX 160
#define AI_TOOL_NEEDS_ARGUMENT_FMT "%s needs an argument"
#define AI_TOOL_NEEDS_PATH_PATTERN_FMT "%s needs a path and a pattern: %s <path> <pattern>"

/**
 * ai_arg_is_blank - Does an argument hold nothing but blanks?
 * @arg: the model's argument.
 * Return: 1 when there is nothing to act on.
 */
static int ai_arg_is_blank(const char *arg)
{
 while (*arg == ' ' || *arg == '\t') arg++;
 return *arg == '\0';
}

/**
 * ai_tool_missing_argument - The answer to a read tool sent with no argument, or NULL when it has one.
 * @tool: the tool; @arg: the model's argument.
 *
 * The one place that says "that needs an argument" for read_file, read_files,
 * read_result, grep, grep_in and glob, so a search sent with no pattern is
 * answered, not run (it used to search for the empty word and dump the whole
 * tree into the model's window), and the chat, the agent and a plan all say
 * the same words.  list_dir needs none: it lists the current folder.
 * Return: the malloc'd "TOOL ERROR: ..." result, NULL when the argument is there
 * (or out of memory: the tool then runs and meets the empty argument itself).
 */
static char *ai_tool_missing_argument(const char *tool, const char *arg)
{
 char sentence[AI_TOOL_SENTENCE_MAX];
 const char *pattern;
 char word[WPE_PATH_SIZE];
 if (!strcmp(tool, AI_TOOL_LIST_DIR)) return NULL;
 if (ai_arg_is_blank(arg)) {
  (void)WPE_FMT_SHOWN(sentence, AI_TOOL_NEEDS_ARGUMENT_FMT, tool);
  return ai_tool_error_alloc(sentence);
 }
 if (strcmp(tool, AI_TOOL_GREP_IN)) return NULL;
 if (wpe_toolread_word(arg, word, sizeof word, &pattern) == 0 && pattern[0]) return NULL;
 (void)WPE_FMT_SHOWN(sentence, AI_TOOL_NEEDS_PATH_PATTERN_FMT, tool, tool);
 return ai_tool_error_alloc(sentence);
}

/**
 * ai_tool_run_readonly - Run list_dir, grep or glob and capture its output.
 * @tool: the tool name; @arg: the model's argument, as it wrote it.
 *
 * The one place the three read-only shell tools are run from, whichever loop
 * asked, so the user gets the same one-word guarantee from a chat
 * investigation, an agent run and a plan study.  The command runs on the
 * editor's loop, so a grep over a large tree no longer freezes the editor:
 * the caller has named its task with ai_page_owner first, and the output
 * reaches that task when the command is done.
 * The scope gate comes first (ai_scope_read_gate): a folder outside the
 * workspace is asked about before anything runs, and the output of a search
 * ends with how many links it left alone.
 * @text: receives the malloc'd result when the step answered at once.
 * Return: AI_STEP_WAITS while it runs (@text is NULL, the output reaches the
 * task later); AI_STEP_RESULT otherwise, with the note the model reads when
 * the command could not be started, the read was refused or @tool is not one
 * of the three (@text may be NULL there: out of memory).
 */
static enum ai_tool_step ai_tool_run_readonly(FENSTER *f, const char *lead, const char *tool,
                                              const char *arg, char **text)
{
 char *cmd, *refused;
 size_t bytes;
 enum wpe_tool_take how;
 enum ai_tool_step step;
 if (!ai_tool_is_shell_readonly(tool))
  return ai_step_result(text, strdup(AI_TOOL_UNKNOWN_RESULT));
 refused = ai_tool_missing_argument(tool, arg);
 if (refused) return ai_step_result(text, refused);
 how = ai_tool_command_build(tool, arg, &cmd, &bytes);
 if (how != WPE_TOOL_TAKE_WHOLE)
  return ai_step_result(text, ai_tool_command_refuse(f, lead, tool, how, bytes));
 if (!ai_scope_read_gate(f, tool, arg, &refused))
  return ai_readonly_gate_refused(cmd, refused, text);
 if (!strcmp(tool, AI_TOOL_GREP) || !strcmp(tool, AI_TOOL_GREP_IN)) ai_taint_note_file(arg);   /* it shows lines of files */
 step = ai_tool_command_start(cmd, 0, 0, text);
 free(cmd);
 if (step == AI_STEP_WAITS)
  ai_page_set_note(ai_scope_skipped_note(tool, arg));
 return step;
}

/* The lead of the result a refused tool line gets, and the pane's reason. */
#define AI_CHAT_REFUSED_UNKNOWN "that tool is not available in the chat"
#define AI_CHAT_REFUSED_WHY_UNKNOWN "no such tool"

/**
 * ai_tool_is_web - Is this tool one of the two web tools?
 * @tool: the name after "TOOL ".
 * Return: 1 for web_search and web_fetch, 0 for anything else.
 */
static int ai_tool_is_web(const char *tool)
{
 if (!strcmp(tool, AI_TOOL_WEB_SEARCH)) return 1;
 if (!strcmp(tool, AI_TOOL_WEB_FETCH)) return 1;
 return 0;
}

/**
 * ai_chat_run_readonly - Run a chat's list_dir, grep or glob on the loop.
 * @s: the chat; @tool/@arg: the request.
 *
 * The chat's task waits for the command as it waits for a web page, and the
 * next turn starts with its output (ai_chat_command_done).
 * @text: receives the note when the command could not start.
 * Return: AI_STEP_WAITS, or AI_STEP_RESULT with the note.
 */
static enum ai_tool_step ai_chat_run_readonly(ai_chat_session *s, const char *tool,
                                              const char *arg, char **text)
{
 if (!ai_page_owner(s->op, ai_chat_command_done, tool, arg))
  return ai_step_result(text, ai_page_no_memory());
 return ai_tool_run_readonly(s->ref, AI_LEAD_CHAT, tool, arg, text);
}

/**
 * ai_line_refuse - Refuse a tool line that was not taken whole, aloud.
 * @f/@lead: where the pane line goes; @at: the line in the reply;
 * @take: the take that failed; @hint: what the model should send instead.
 *
 * Every loop refuses through here, so the user and the model read the same
 * two sentences with the same two numbers whichever loop the line came to,
 * and the run goes on: the model can send a shorter line.
 * Return: the malloc'd result the model reads (NULL: out of memory).
 */
static char *ai_line_refuse(FENSTER *f, const char *lead, const char *at,
                            const WpeToolLine *take_info, enum wpe_tool_take how,
                            const char *hint)
{
 WpeToolRefusal r;
 const char *tool, *arg;
 size_t tool_len, arg_len, line_len;
 char *name, *result;
 const char *nl = strchr(at, '\n');
 if (nl) line_len = (size_t)(nl - at);
 else line_len = strlen(at);
 wpe_tool_line_peek(at, line_len, &tool, &tool_len, &arg, &arg_len);
 name = wpe_fmt_dup("%.*s", (int)tool_len, tool);
 r.tool = name;
 if (!name) r.tool = "";
 r.what = "line";
 r.verb = "runs";
 r.done = "run";
 r.hint = hint;
 r.limit = WPE_TOOL_LINE_MAX;
 result = ai_tool_refuse(f, lead, how, &r, take_info->bytes);
 free(name);
 return result;
}


/**
 * ai_chat_read_file - Read a file for the chat's tool turn.
 * @s: the chat; @tool/@arg: read_file, read_files or read_result and what the model named.
 * @text: receives the file's text, or NULL when none could be made.
 *
 * A read that cannot give its text (memory ran out) still answers the tool
 * turn, so the chat goes on to an answer with a note instead of showing the
 * model's tool line as if it were the answer.  The seam ai-chat-read-no-text
 * (we_testseam.h) lets a test play that case.
 * Return: AI_STEP_RESULT.
 */
static enum ai_tool_step ai_chat_read_file(ai_chat_session *s, const char *tool, const char *arg,
                                           char **text)
{
 char *got = ai_tool_run_read(s->ref, tool, arg);
 if (wpe_test_fault_count(WPE_TEST_FAULT_AI_CHAT_READ_NO_TEXT) != 0) {
  free(got);
  got = NULL;
 }
 return ai_step_result(text, got);
}

/**
 * ai_chat_run_line - Run the tool of a tool line taken whole for the chat.
 * @s: the chat; @tl: the line; @text: receives the result when it came at once.
 * Return: as ai_chat_tool_result.
 */
static enum ai_tool_step ai_chat_run_line(ai_chat_session *s, const WpeToolLine *tl,
                                          char **text)
{
 if (ai_tool_is_read(tl->tool))
  return ai_chat_read_file(s, tl->tool, tl->arg, text);
 if (ai_tool_is_shell_readonly(tl->tool))
  return ai_chat_run_readonly(s, tl->tool, tl->arg, text);
 if (ai_tool_is_web(tl->tool))
  return ai_chat_run_web_tool(s, tl->tool, tl->arg, text);
 return ai_step_result(text, ai_chat_refuse_tool(s->ref, tl->tool, AI_CHAT_REFUSED_UNKNOWN,
                                                 AI_CHAT_REFUSED_WHY_UNKNOWN));
}

/**
 * ai_chat_tool_result - Run the tool a chat reply asks for, or refuse it aloud.
 * @s: the chat; @reply: the model's whole reply.
 *
 * The workspace tools run read-only; a web tool goes through the web switch
 * (and its first-use notice) and then the permission dial; a tool the chat
 * cannot run -- a web tool while the web is off, a name the model invented
 * -- is answered with a result naming the tools it may use, so the turn
 * goes on to an answer instead of dying in silence.  The tool line is found
 * past any reasoning preamble (ai_scan_tool_line).
 * @text: receives the malloc'd result when the step answered at once.
 * Return: AI_STEP_NO_TOOL when the reply has no tool line and is the answer,
 * AI_STEP_WAITS when a page or a command runs on the loop, else
 * AI_STEP_RESULT with the result the model reads next (@text may be NULL
 * there: out of memory is a result, never the answer).
 */
static enum ai_tool_step ai_chat_tool_result(ai_chat_session *s, const char *reply,
                                             char **text)
{
 const char *line = ai_scan_tool_line(reply);
 WpeToolLine tl;
 enum wpe_tool_take how;
 enum ai_tool_step step;
 if (!line)
  return ai_step_no_tool(text);
 how = wpe_tool_line_take(line, &tl);
 if (how != WPE_TOOL_TAKE_WHOLE)
  return ai_step_result(text, ai_line_refuse(s->ref, AI_LEAD_CHAT, line, &tl, how,
                                             AI_TOOL_LINE_HINT_READ));
 step = ai_chat_run_line(s, &tl, text);
 wpe_tool_line_free(&tl);
 return step;
}

/* The bytes of stored conversation a turn sends (message contents summed)
   when the model's window is not known, and the unit the pane line names.
   With a known window the budget is computed from it (ai_history_budget). */
#define AI_HISTORY_BUDGET     65536
#define AI_BYTES_PER_KIB      1024
static size_t ai_budget_bytes_for(int room, const char *model);
/* How much of each sent message the trace shows, so a log reads which
   messages a turn carried without holding them whole. */
#define AI_HISTORY_TRACE_HEAD 40

/* The last line about unsent history the pane was given, empty while a
   turn sends everything: said when the count changes, not on every turn. */
static char g_ai_history_cut_said[AI_CHAT_NOTE_MAX];

/**
 * ai_history_noun - "message" or "messages" for a count.
 */
static const char *ai_history_noun(int n)
{
 if (n == 1)
  return "message";
 return "messages";
}

/**
 * ai_history_cut_line - The pane line for a window that left messages out.
 * @w: the window; @line, @sz: where the line goes.
 *
 * Names the reason: stored but over the budget, or dropped from the saved
 * session, or both with their counts, so the user knows whether starting a
 * new session or a shorter question would bring them back.
 */
static void ai_history_cut_line(const wpe_ai_history_window *w, size_t budget,
                                char *line, size_t sz)
{
 int n = w->over_budget + w->dropped;
 int kib = (int)(budget / AI_BYTES_PER_KIB);
 if (w->dropped == 0)
  snprintf(line, sz, "[AI] %d earlier %s not sent (history over %d KiB)",
           n, ai_history_noun(n), kib);
 else if (w->over_budget == 0)
  snprintf(line, sz, "[AI] %d earlier %s not sent (older than the saved session)",
           n, ai_history_noun(n));
 else
  snprintf(line, sz, "[AI] %d earlier %s not sent (%d: history over %d KiB, "
           "%d: older than the saved session)", n, ai_history_noun(n),
           w->over_budget, kib, w->dropped);
}

/**
 * ai_say_history_cut - Tell the user a turn did not send the whole conversation.
 * @f: the pane's window; @w: the window the turn sends.
 *
 * Without this line a long conversation silently forgets its start and the
 * model's answers stop making sense.  It is said when the count changes,
 * not on every turn, the way the file-cut line is.  The command-line
 * backend resumes its own session and keeps its own history, so it gets no
 * such line.
 */
static void ai_say_history_cut(FENSTER *f, const wpe_ai_history_window *w, size_t budget)
{
 char line[AI_CHAT_NOTE_MAX];
 wpe_ai_trace("ai history window sent=%d over=%d dropped=%d",
              w->count, w->over_budget, w->dropped);
 if (e_ai_backend == WPE_AI_CLAUDECLI)
  return;
 if (w->over_budget + w->dropped == 0) {
  g_ai_history_cut_said[0] = '\0';
  return;
 }
 ai_history_cut_line(w, budget, line, sizeof line);
 if (!strcmp(line, g_ai_history_cut_said))
  return;
 snprintf(g_ai_history_cut_said, sizeof g_ai_history_cut_said, "%s", line);
 wpe_ai_trace("ai history cut said: %s", line);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_trace_history_heads - Record the start of each message a turn sends.
 * @msgs: the request's messages; @n: how many.
 *
 * A log then shows which earlier questions a turn carried and which it
 * left out, without copying a long conversation into it.
 */
static void ai_trace_history_heads(const wpe_ai_msg *msgs, int n)
{
 char head[AI_HISTORY_TRACE_HEAD + 1];
 size_t k;
 int i;
 for (i = 0; i < n; i++) {
  for (k = 0; k < AI_HISTORY_TRACE_HEAD && msgs[i].content[k]; k++)
   head[k] = (msgs[i].content[k] == '\n') ? ' ' : msgs[i].content[k];
  head[k] = '\0';
  wpe_ai_trace("ai history msg %d role=%s bytes=%zu head=%s", i, msgs[i].role,
               strlen(msgs[i].content), head);
 }
}

/**
 * ai_history_budget - The bytes of stored conversation a turn may carry.
 * @share: the part of the window's input room the history may take, 1 for
 * all of it, N for one Nth; @fixed: bytes the turn carries besides history
 * (the chat's system prompt).
 *
 * What the user gets: with a model whose window is known, a long chat or an
 * investigation of many results is cut to what the window holds, newest
 * first, instead of being sent whole to a model that would silently forget
 * its start.  Without a known window the fixed 64 KiB stays.
 * Return: bytes (0 when nothing is left: only the newest message is sent).
 */
static size_t ai_history_budget(int share, size_t fixed)
{
 size_t all = ai_budget_bytes_for(e_ai_max_output, NULL);
 if (!wpe_ai_window_known())
  return AI_HISTORY_BUDGET;
 all = all / 100 * WPE_AI_FOLD_PERCENT / (size_t)share;
 return all > fixed ? all - fixed : 0;
}

/**
 * ai_history_take - The stored messages a turn sends, said in the pane when cut.
 * @f: the pane's window; @lead: free slots wanted before the history;
 * @n: set to the number of history messages; @budget: the bytes it may carry.
 *
 * The one place both the chat and the agent read the conversation from, so
 * the two send the same window and tell the user the same thing about it.
 * The newest question the user typed is always sent with it, so an
 * investigation of many tool results still carries what it answers.
 * Return: a malloc'd array of @lead + *@n messages with the history from
 * index @lead on (the caller fills the first @lead and frees the array),
 * NULL out of memory.
 */
static wpe_ai_msg *ai_history_take(FENSTER *f, int lead, int *n, size_t budget)
{
 wpe_ai_history_window w;
 wpe_ai_msg *msgs;
 int pinned;
 wpe_ai_session_window_pinned(budget, AI_TOOL_RESULT_HEAD, &w);
 pinned = w.pin >= 0 ? 1 : 0;
 msgs = malloc((size_t)(lead + pinned + w.count + 1) * sizeof *msgs);
 if (!msgs)
  return NULL;
 if (pinned)
  (void)wpe_ai_session_message_at(w.pin, msgs + lead);
 *n = pinned + wpe_ai_session_messages(msgs + lead + pinned, w.count);
 ai_say_history_cut(f, &w, budget);
 ai_trace_history_heads(msgs + lead, *n);
 return msgs;
}

/* Start (or continue) a chat turn: rebuild the request from the workspace
 * conversation and stream the reply into the pane.  Reused for the first turn
 * and for each read-only investigation turn. */
static void ai_chat_next_turn(ai_chat_session *s)
{
 FENSTER *f = s->ref;
 wpe_ai_msg *msgs;
 wpe_ai_req req;
 char *sys, err[320];
 int np = 0;

 sys = ai_build_system(f, ai_chat_home_window(f->ed));
 msgs = ai_history_take(f, 1, &np, ai_history_budget(1, sys ? strlen(sys) : 0));
 if (!msgs) {
  free(sys);
  ai_pane(f, "[AI error] out of memory", AI_ROLE_ERROR, 0);
  ai_chat_turn_over(s);
  return;
 }
 msgs[0].role = "system"; msgs[0].content = sys ? sys : "";
 /* After a primary-model failure this turn runs on the configured fallback
    model (req.model overrides e_ai_model for this request only). */
 req.model = s->fell_back ? e_ai_model_fallback : NULL;
 req.msgs = msgs; req.nmsgs = 1 + np;
 req.mode = WPE_AI_REQ_CHAT;
 req.max_output = 0;
 err[0] = '\0';
 s->st = wpe_ai_stream_start(&req, err, sizeof err);
 free(sys);
 free(msgs);
 if (!s->st) {
  ai_pane(f, err[0] ? err : "[AI error] could not start", AI_ROLE_ERROR, 0);
  ai_chat_turn_over(s);
  return;
 }
 s->fd = wpe_ai_stream_fd(s->st);
 s->active = 1;
 s->started = 0;
 s->decided = AI_REPLY_UNDECIDED;
 s->hide_tool = 0;
 s->shown = 0;
 s->flen = 0; if (s->full) s->full[0] = '\0';
 ai_chat_set_pending(s, AI_REPLY_PREFIX);     /* reply streams after "AI: " */
 ai_chat_wait_begin(s);                       /* the waiting line, spun by the heartbeat */
 if (ai_stream_watch(s->fd, s->st, ai_fd_cb, s) < 0)
  return;
 wpe_ai_trace("chat stream fd=%d turn=%d", s->fd, s->turns);
}

/**
 * ai_compose_show_seed - Put the text already typed into the composer and paint it.
 * @w: the composer's scratch window, just opened; @seed: the text.
 *
 * What the user gains: the composer opens showing the prompt they typed in
 * the popup, with the caret after it, instead of a blank window with the file
 * underneath showing through until the first key.  The window is painted the
 * way the editor paints a window it has just opened.
 */
static void ai_compose_show_seed(FENSTER *w, const char *seed)
{
 BUFFER *b = e_window_text(w);
 if (e_eol_replace_all(b, seed, E_BUFFER_STEP_NEW, E_EOL_ROWS) == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the composer's text");
 e_buffer_history_drop(b);                   /* the seed is not the user's to undo */
 /* caret after the text */
 e_buffer_cursor_set(b, b->mxlines - 1, wpe_row_len(b, b->mxlines - 1));
 e_firstl(w, 1);
 e_zlsplt(w);
 e_brk_schirm(w);
 e_schirm(w, 1);
 e_cursor(w, 1);
 e_refresh();
}

/* The composer's scratch window while it is open, NULL otherwise: the editor
   asks e_ai_window_full before it puts a typed or pasted byte into it. */
static FENSTER *g_ai_compose_win = NULL;

static void ai_say_input_limit(FENSTER *f);   /* defined with the input row */

/**
 * ai_compose_row_ends_line - Does row @y of the composer end a line?
 * @b: the composer's buffer.
 *
 * The editor folds a line longer than its row width over several rows and
 * marks only the last of them with a line end; the rows before it carry on
 * the same line.  The composer sends the lines as typed, so only a real line
 * end becomes a line break in the request.
 */
static int ai_compose_row_ends_line(BUFFER *b, int y)
{
 if (y >= b->mxlines - 1 || !wpe_row_stored(b, y))
  return 0;
 return wpe_row_ends_line(b, y);
}

/**
 * ai_compose_bytes - The bytes the composer's text takes as it would be sent.
 * @w: the composer window.
 *
 * Its lines and the line breaks between them: what the limit is checked
 * against, so a refused key and the text sent always agree.
 */
static long ai_compose_bytes(FENSTER *w)
{
 BUFFER *b = e_window_text(w);
 long n = 0;
 int y;
 for (y = 0; y < b->mxlines; y++) {
  if (wpe_row_len(b, y) > 0)
   n += wpe_row_len(b, y);
  if (ai_compose_row_ends_line(b, y))
   n++;
 }
 return n;
}

/**
 * e_ai_window_full - Would @n more bytes take window @f past its limit?
 * @f: the window a key is about to change.
 *
 * Only the composer has a limit: a request holds AI_PROMPT_MAX bytes, and a
 * byte past that is refused at the key, with the words the input row uses,
 * instead of being shown and then left out of what is sent.  A refused
 * key never splits a UTF-8 character: @n is the whole character.
 * Return: 1 when the key must be refused.
 */
int e_ai_window_full(FENSTER *f, int n)
{
 if (!f || f != g_ai_compose_win)
  return 0;
 if (ai_compose_bytes(f) + n <= AI_PROMPT_MAX)
  return 0;
 ai_say_input_limit(f);
 return 1;
}

/**
 * ai_compose_text - The composer's text joined into one string, malloc'd.
 * @w: the composer window.
 *
 * Every line is taken, with no context cap: the composer holds a request,
 * not a file sent as context, so what the user wrote is what is sent.
 */
static char *ai_compose_text(FENSTER *w)
{
 BUFFER *b = e_window_text(w);
 int last = b->mxlines - 1;
 char *t = NULL;

 e_eol_text(b, 0, 0, last, wpe_row_len(b, last), E_EOL_LF, 0, &t);  /* no break after the last row */
 return t;
}

/**
 * ai_compose_trim_end - Drop the line breaks and blanks after the last word.
 */
static void ai_compose_trim_end(char *text)
{
 size_t l = strlen(text);
 while (l && (text[l-1] == '\n' || text[l-1] == '\r' ||
              text[l-1] == ' '  || text[l-1] == '\t'))
  text[--l] = '\0';
}

/**
 * ai_compose_run - Let the user write in the composer until Esc.
 * @cn: the desktop; @w: the composer window.
 * Return: the text written, malloc'd, or NULL.
 */
/* Room for the question asked when the composer's text is over the limit. */
#define AI_COMPOSE_OVER_MAX 160

/**
 * ai_compose_over_limit - The text is longer than a request may be: ask
 * whether to go back and shorten it.
 * @w: the composer window; @bytes: what its text takes.
 *
 * A key past the limit is refused as it is typed, but a block pasted whole
 * (Ctrl-V, Ctrl-K C) arrives in one piece and can take the text past it.
 * The text is never sent cut and never thrown away unasked: the user reads
 * by how much it is over and chooses, with the composer still open, to go
 * back and shorten it (Y) or to give it up (N).  Esc and Cancel back out of
 * the question only, as Esc does everywhere, and so return to the text: a
 * long text is given up on an explicit N, never on a reflex key.
 * Return: 1 to go back to editing, 0 to cancel.
 */
static int ai_compose_over_limit(FENSTER *w, long bytes)
{
 char ask[AI_COMPOSE_OVER_MAX];
 snprintf(ask, sizeof ask,
          "%ld bytes over the limit (%d). Go back and shorten it? (N gives it up)",
          bytes - AI_PROMPT_MAX, AI_PROMPT_MAX);
 return e_message(1, ask, w) != 'N';
}

/**
 * ai_compose_dialog_on_top - Did a menu command put a box with a loop of its
 * own (the File Manager of Save As, a dialog) above the composer?
 * @cn: the desktop.
 * Return: 1 when the window on top is such a box, else 0.
 */
static int ai_compose_dialog_on_top(ECNT *cn)
{
 FENSTER *top = cn->f[cn->mxedt];

 return cn->mxedt > 0 && (top->dtmd == DTMD_FILEMANAGER || top->dtmd == DTMD_DATA);
}

/**
 * ai_compose_run_dialog - Answer the box a menu command opened over the
 * composer, then give the composer back.
 * @cn: the desktop.
 *
 * What the user gets: File > Save As in the composer asks for a name and
 * writes the text there, and the composer is still open afterwards with its
 * text; Esc and the question after it work as before.  The editor's main
 * loop runs such a box; the composer has its own loop, so it runs it here.
 */
static void ai_compose_run_dialog(ECNT *cn)
{
 while (ai_compose_dialog_on_top(cn)) {
  if (cn->f[cn->mxedt]->dtmd == DTMD_FILEMANAGER)
   (void)WpeHandleFileManager(cn);
  else
   (void)e_data_eingabe(cn);
 }
}

/**
 * ai_compose_run - Let the user write in the composer until Esc.
 * @cn: the desktop; @w: the composer window.
 *
 * Esc on a text over the limit asks before anything is lost; the composer
 * closes only with a text that can be sent whole, or on the user's word.
 * The composer's own close key (Ctrl-W) is a cancel: nothing is sent, the
 * window is already gone, and the keys go on to the window that was under
 * it.
 * Return: the text written, malloc'd, or NULL when given up.
 */
static char *ai_compose_run(ECNT *cn, FENSTER *w)
{
 char *text = NULL;
 int editing = 1;
 int ended_by;
 g_ai_compose_win = w;
 while (editing) {
  ended_by = e_eingabe(cn);                  /* the real editor, until Esc     */
  if (!e_window_is_open(cn, w)) {            /* its own close key ended it     */
   g_ai_compose_win = NULL;
   return NULL;                              /* cancelled: w is not read again */
  }
  if (ai_compose_dialog_on_top(cn)) {        /* File > Save As opened its box  */
   ai_compose_run_dialog(cn);                /* answer it, then edit again     */
   continue;
  }
  if (ended_by != WPE_ESC)                   /* a window raised over the composer */
   continue;                                 /* ended (Help, Ctrl-W): edit on  */
  if (ai_compose_bytes(w) <= AI_PROMPT_MAX) {
   text = ai_compose_text(w);
   editing = 0;
  } else if (!ai_compose_over_limit(w, ai_compose_bytes(w)))
   editing = 0;
 }
 g_ai_compose_win = NULL;
 w->save = 0;                                /* skip the "save changes?" prompt */
 (void)e_window_close(w);
 return text;
}

/* Alt-A: prompt for a question and start an asynchronous streaming reply. */
/* Multi-line composer: open a scratch editor window so the user writes the
 * prompt with the FULL editor (many lines, cut/paste, arrows, ...), finish with
 * @key{Esc}, and confirm Send.  Reuses the editor itself as the text area.
 * The text sent is exactly the text shown; a text over the limit (a block
 * pasted in whole) is not sent cut, it is refused with the limit words.
 * Returns 1 and fills `out` on Send, 0 otherwise. */
static int e_ai_compose(char *out, size_t outsz, const char *title,
                        const char *seed, FENSTER *f)
{
 ECNT *cn = f->ed;
 FENSTER *w;
 char *text;

 w = e_window_view_open(cn, WPE_PANE_COMPOSER, title, NULL);
 if (!w) return 0;                           /* scratch window, empty buffer   */
 if (seed && *seed)                          /* carry over what was already typed */
  ai_compose_show_seed(w, seed);
 text = ai_compose_run(cn, w);
 if (!e_window_is_open(cn, f)) {             /* the window the prompt came from */
  free(text);                                /* was closed meanwhile: nothing to */
  return 0;                                  /* send from, and f is not read    */
 }
 if (!text) return 0;
 ai_compose_trim_end(text);
 if (!text[0]) { free(text); return 0; }     /* empty -> cancel                */
 if (strlen(text) >= outsz) {                /* cannot happen: the composer kept it under */
  ai_say_input_limit(f);
  free(text);
  return 0;
 }
 if (e_message(1, "Send this prompt to the AI?", f) != 'Y') { free(text); return 0; }
 strcpy(out, text);
 free(text);
 return 1;
}

/* The prompt popup's field labels, longest first.  The box is AI_PROMPT_BOX_W
 * columns wide where the screen has them, and as wide as the screen where it
 * has fewer; the label starts AI_PROMPT_LABEL_X cells in, and the dialog
 * engine paints it (and the field under it) only while it ends before the
 * right border, so the longest label that fits is the one used: the first is
 * 63 columns, the most a full-width box holds.  A label that does not fit
 * would leave the user no field at all.  The P of "Prompt" is underlined in
 * each: Alt-P moves the focus back to the field. */
#define AI_PROMPT_LABEL "Prompt (Enter/Alt-S Send, Alt-M Multi-line, Alt-C/Esc Cancel):"
#define AI_PROMPT_LABEL_SHORT "Prompt (Enter Send, Esc Cancel):"
#define AI_PROMPT_LABEL_BARE "Prompt:"
#define AI_PROMPT_LABEL_X 3
#define AI_PROMPT_LABEL_UNDERLINE 0
/* The prompt box: its width and first column where the screen has the room, its
 * rows, and the columns of the box the field leaves to the frame and margins. */
#define AI_PROMPT_BOX_W 68
#define AI_PROMPT_BOX_LEFT 6
#define AI_PROMPT_BOX_TOP 4
#define AI_PROMPT_BOX_BOTTOM 11
#define AI_PROMPT_FIELD_MARGIN 6
/* The columns of the three buttons in a full-width box; a narrower box puts each
 * at the same share of its width. */
#define AI_PROMPT_SEND_X 18
#define AI_PROMPT_MULTI_X 32
#define AI_PROMPT_CANCEL_X 50
#define AI_PROMPT_BUTTON_Y 6

/**
 * ai_prompt_box_width - How wide the prompt box is on this screen.
 *
 * What the user gets: in a terminal narrower than the box the prompt is as
 * wide as the terminal, with its field whole, instead of a box cut at the
 * right whose field the dialog engine leaves out, so typing reaches a field
 * the user sees and Enter sends what was typed.
 * Return: AI_PROMPT_BOX_W, or the screen's width when it is smaller.
 */
static int ai_prompt_box_width(void)
{
 if (MAXSCOL < AI_PROMPT_BOX_W) return MAXSCOL;
 return AI_PROMPT_BOX_W;
}

/**
 * ai_prompt_label_for - The longest prompt label that fits a box @w columns wide.
 * @w: the box's width.
 *
 * What the user gets: the key hints while there is room for them, a shorter
 * hint in a narrow terminal, and always a label, so the field is drawn.
 * Return: one of the three labels.
 */
static const char *ai_prompt_label_for(int w)
{
 int room = w - 1 - AI_PROMPT_LABEL_X;
 if ((int)strlen(AI_PROMPT_LABEL) <= room) return AI_PROMPT_LABEL;
 if ((int)strlen(AI_PROMPT_LABEL_SHORT) <= room) return AI_PROMPT_LABEL_SHORT;
 return AI_PROMPT_LABEL_BARE;
}

/** ai_prompt_button_x - The column of a button at @full_x in a full-width box, in a box @w wide. */
static int ai_prompt_button_x(int full_x, int w)
{
 return full_x * w / AI_PROMPT_BOX_W;
}

/* A roomier prompt than e_add_arguments, which caps input at 128 characters.
 * xwpe's dialog widgets are single-line, so the field holds up to AI_PROMPT_MAX
 * and scrolls; a @samp{Multi-line} button opens the full editor composer for a
 * long, multi-line prompt.  Returns 1 and fills `out` on Send, 0 on Cancel. */
static int e_ai_prompt(char *out, const char *title, FENSTER *f)
{
 W_OPTSTR *o = e_init_opt_kst(f);
 static char head[80];
 int ret, w = ai_prompt_box_width();

 if (!o) return 0;
 o->xa = AI_PROMPT_BOX_LEFT;  o->ya = AI_PROMPT_BOX_TOP;
 o->xe = AI_PROMPT_BOX_LEFT + w - 1;  o->ye = AI_PROMPT_BOX_BOTTOM;
 o->bgsw = 0;
 snprintf(head, sizeof head, "%.70s", title);
 o->name = head;
 o->crsw = AltS;   /* Enter confirms via the Send button (sw=AltS), same as Alt-S */
 out[0] = '\0';
 /* The label must end before the frame's right border (the dialog engine
    paints a field only when its label fits whole); its underlined P is the
    key that brings the focus back to the field from a button, Alt-P. */
 e_add_wrstr(AI_PROMPT_LABEL_X, 2, AI_PROMPT_LABEL_X, 3, w - AI_PROMPT_FIELD_MARGIN, AI_PROMPT_MAX,
             AI_PROMPT_LABEL_UNDERLINE, AltP, ai_prompt_label_for(w), out, NULL, o);
 /* The field holds one line; a paste with line breaks goes to the composer
    whole, as if Multi-line had been pressed, instead of running together. */
 o->wstr[0]->lines_key = AltM;
 /* Each button's underlined letter (nc) must match the key that fires it (sw)
    so the accelerator shown is the accelerator that works: Alt-S sends, Alt-M
    opens the multi-line composer, Alt-C cancels.  Enter still sends via crsw
    (AltS) and Esc still cancels via the engine, so both plain keys keep working
    alongside the Alt accelerators. */
 e_add_bttstr(ai_prompt_button_x(AI_PROMPT_SEND_X, w), AI_PROMPT_BUTTON_Y, 1, AltS, " Send ", NULL, o);
 e_add_bttstr(ai_prompt_button_x(AI_PROMPT_MULTI_X, w), AI_PROMPT_BUTTON_Y, 0, AltM, "Multi-line", NULL, o);
 e_add_bttstr(ai_prompt_button_x(AI_PROMPT_CANCEL_X, w), AI_PROMPT_BUTTON_Y, 0, AltC, "Cancel", NULL, o);
 /* The dialog engine owns the screen while it runs, so a background task's
    spinner (whose repaint moves the caret to the pane) waits meanwhile instead
    of stealing focus and eating keystrokes. */
 ret = e_opt_kst(o);
 if (ret != WPE_ESC) {                        /* keep what was typed either way */
  /* The field's capacity is AI_PROMPT_MAX, so what was typed always fits. */
  if (e_opt_field_take(o, 0, out, AI_PROMPT_BUF) != 0)
   out[0] = '\0';
 }
 freeostr(o);
 if (ret == WPE_ESC || ret == AltC) return 0; /* cancel (Esc or the Cancel button) */
 if (ret == AltM)    return 2;                /* Multi-line: caller decides where */
 return 1;                                    /* Send (Enter/crsw=AltS, or Alt-S)  */
}

/* One-shot prompt for Edit/Plan/Agent, which have no persistent input row: the
 * Multi-line button opens the full-editor composer, as before.  (Chat instead
 * carries the text into its fixed input row -- see e_ai_chat.) */
static void ai_question_acted(void);   /* with the questions' rule, below */

static int e_ai_prompt1(char *out, const char *title, FENSTER *f)
{
 int r = e_ai_prompt(out, title, f);
 if (r == 2) {
  char ct[96];
  char *seed = strdup(out);
  if (!seed)
   return 0;
  /* Spell out the two-step exit: in a full editor Esc reads as "cancel", but
     here it FINISHES the prompt and a Send? Y/N confirm follows -- say so.
     The title is the window's label, kept whole whatever it holds, so the
     frame shows the hint in full. */
  snprintf(ct, sizeof ct, "%.40s  [Esc = done, then Y sends, N cancels]", title);
  r = e_ai_compose(out, AI_PROMPT_BUF, ct, seed, f);
  free(seed);
 }
 if (r)
  ai_question_acted();      /* sending a request is his act, as the one that was waiting */
 return r;
}

/* Send `text` as one chat turn: echo "You: ..." above the input row, add it to
 * the workspace conversation (context preserved) and start the async stream. */
/**
 * ai_slash_expand - Expand a leading /command in the chat input to a full,
 * file-scoped instruction, so a common ask is one token.
 * @text: the user's raw input; @out/@n: expansion buffer.
 * Return: 1 and fill @out for a known slash command, else 0 (send verbatim).
 *
 * Any text after the command is kept as a specific focus ("/fix the off-by-one").
 * The transcript still echoes what the user typed; only the model sees the
 * expansion.
 */
/* Room a slash command's expansion adds to the typed text: the longest
   template and its "  (focus: ...)" frame. */
#define AI_SLASH_TEMPLATE_ROOM 160

static int ai_slash_expand(const char *text, char *out, size_t n)
{
 static const struct { const char *cmd, *tmpl; } t[] = {
  { "/explain", "Explain what the current file (or the selected code) does, concisely." },
  { "/fix",     "Find and fix the problem in the current file; use the diagnostics shown, if any." },
  { "/test",    "Write a focused unit test for the main logic of the current file." },
  { "/doc",     "Add clear doc comments to the functions in the current file." },
  { "/review",  "Review the current file for bugs, edge cases and style; list concrete issues." }
 };
 size_t i;
 if (*text != '/') return 0;
 for (i = 0; i < sizeof t / sizeof t[0]; i++) {
  size_t cl = strlen(t[i].cmd);
  const char *rest;
  if (strncmp(text, t[i].cmd, cl) || (text[cl] && text[cl] != ' ')) continue;
  rest = text + cl;
  while (*rest == ' ') rest++;
  if (*rest) snprintf(out, n, "%s  (focus: %s)", t[i].tmpl, rest);
  else       snprintf(out, n, "%s", t[i].tmpl);
  return 1;
 }
 return 0;
}

/**
 * ai_chat_refresh_header - Precede the turn with a header if the setup changed.
 * @f: the window the pane belongs to.
 *
 * Options > AI closed with Ok, Alt-A y, or a provider switch since the last
 * header: the user reads the backend, model and dial this turn runs under,
 * right above their question, and the transcript above stays as it was.
 */
static void ai_chat_refresh_header(FENSTER *f)
{
 FENSTER *wf = ai_pane_win(f);
 if (wf)
  ai_chat_emit_header_if_due(wf);
}

/* Room beside a question for the "You: " prefix (or its indent) and the end. */
#define AI_ECHO_PREFIX_ROOM 8

/**
 * ai_chat_echo_question - Show the user's own line in the transcript.
 * @f: the window the pane belongs to; @text: the question as typed.
 *
 * One transcript line per input line, so a multi-line prompt reads cleanly
 * ("You: ..." then indented continuations) instead of showing an embedded
 * newline as a control glyph.
 */
static void ai_chat_echo_question(FENSTER *f, const char *text)
{
 size_t cap = strlen(text) + AI_ECHO_PREFIX_ROOM;
 char *line = malloc(cap);
 const char *p = text;
 int first = 1;
 if (!line)
  return;
 while (first || *p) {
  const char *nl = strchr(p, '\n');
  int seg = nl ? (int)(nl - p) : (int)strlen(p);
  snprintf(line, cap, "%s%.*s", first ? "You: " : "     ", seg, p);
  ai_pane(f, line, AI_ROLE_USER, 0);           /* inserts above the input region */
  first = 0;
  if (!nl) break;
  p = nl + 1;
 }
 free(line);
}

/** The pane line that says an older conversation file is no longer read. */
#define AI_OLD_SESSION_NOTICE \
 "an older conversation file in this project is no longer read; you may delete it"

/**
 * ai_say_old_session_file - Tell once that a project's old conversation file is unused.
 * @f: the window the pane belongs to.
 *
 * What the user gets: after an upgrade a project's .xwpe-ai-session no longer
 * resumes, and the first chat turn says so in one pane line, once, so the
 * missing history is explained and the file can be deleted.
 */
static void ai_say_old_session_file(FENSTER *f)
{
 if (wpe_ai_old_session_file_due(f))
  ai_pane(f, AI_OLD_SESSION_NOTICE, AI_ROLE_MACHINERY, 1);
}

/**
 * ai_chat_launch - Start one chat turn now: echo, record, stream.
 * @f: the window the pane belongs to; @text: the question as typed.
 *
 * The one launch for a question sent while nothing runs and for a question
 * that waited in the queue behind a running task: either way the user sees
 * "You: ..." and the waiting line at the moment the turn actually starts.
 * The turn is registered as the running task first, so from here Esc
 * cancels it and a further question queues behind it.
 */
static void ai_chat_launch(FENSTER *f, const char *text)
{
 ai_chat_session *s;
 size_t room = strlen(text) + AI_SLASH_TEMPLATE_ROOM;
 char *expanded = malloc(room);
 const char *tosend = text;

 if (expanded && ai_slash_expand(text, expanded, room))
  tosend = expanded;              /* echo what was typed; send the expansion */
 wpe_ai_trace("chat prompt=%s", tosend);
 ai_chat_refresh_header(f);
 ai_chat_echo_question(f, text);
 ai_say_old_session_file(f);
 wpe_ai_session_append(WPE_AI_TURN_USER, tosend);
 wpe_ai_taint_begin(text);
 free(expanded);
 s = calloc(1, sizeof *s);
 if (!s) return;
 s->ref = f;
 g_ai_chat = s;
 ai_chat_op_begin(s);
 /* Stream the reply; the model may take a few read-only tool turns first to
    investigate the workspace, all in the background (see ai_fd_cb). */
 ai_chat_next_turn(s);
}

/**
 * e_ai_chat_send - Send the input row's text as a chat turn, or queue it.
 * @f: the window the pane belongs to; @text: the question as typed.
 *
 * While a reply is still streaming, or an Edit, Complete, Multi-file or
 * Agent task runs, the question is queued the way a second Edit is: the pane
 * says so, the running turn is not cut, and the question starts by itself
 * when the running one ends.
 */
static void e_ai_chat_send(FENSTER *f, const char *text)
{
 if (strcmp(text, AI_RUNS_COMMAND) == 0) {      /* the user's own list, no turn of the model */
  ai_chat_echo_question(f, text);
  ai_runs_command(f);
  return;
 }
 if (wpe_ai_busy()) {
  ai_enqueue(f, ai_chat_launch, text);
  return;
 }
 ai_chat_launch(f, text);
}

/* ----- input-row editing: a small line editor over g_ai_input ------------- */

/**
 * ai_in_prev - Byte index of the character before @p in the input.
 *
 * Steps over the character the editor's own Left and Backspace step over: a
 * letter with the marks typed after it, or one byte of text that is no
 * character, so a request never splits an accent from its letter.
 */
static int ai_in_prev(int p)
{
 if (p <= 0) return 0;
 return e_utf8_cluster_before((const unsigned char *)g_ai_input, p,
                              g_ai_input_len);
}
/**
 * ai_in_next - Byte index of the character after @p in the input.
 *
 * Steps over the character the editor's own Right and Delete step over, the
 * same one ai_in_prev steps back over.
 */
static int ai_in_next(int p)
{
 EUtf8Cluster c;

 if (p >= g_ai_input_len) return g_ai_input_len;
 return p + e_utf8_cluster_at((const unsigned char *)g_ai_input + p,
                              g_ai_input_len - p, &c);
}
/**
 * ai_in_bol - Start of the input line holding byte @p.
 *
 * Home and the arrows work on the line of a multi-line prompt, not on the
 * whole input.
 */
static int ai_in_bol(int p)
{
 while (p > 0 && g_ai_input[p - 1] != '\n') p--;
 return p;
}
/**
 * ai_in_eol - End of the input line holding byte @p.
 */
static int ai_in_eol(int p)
{
 while (p < g_ai_input_len && g_ai_input[p] != '\n') p++;
 return p;
}
/**
 * ai_in_fits - Would @n more bytes keep the input under AI_PROMPT_MAX?
 *
 * The one place that knows the limit, so the key that is refused and the
 * message that says why always agree on where the row ends.
 */
static int ai_in_fits(int n)
{
 return g_ai_input_len + n <= AI_PROMPT_MAX;
}

/**
 * ai_in_insert - Put @n bytes into the input at the caret.
 *
 * Returns 1 when the bytes are in the row, 0 when they would take it past
 * its limit and were left out, so the caller can tell the user instead of
 * letting the row silently stop growing.  A multi-byte character is taken
 * whole or not at all: the row never ends in a broken character.
 */
static int ai_in_insert(const char *bytes, int n)
{
 int i;
 if (n <= 0) return 1;
 if (!ai_in_fits(n)) return 0;
 memmove(g_ai_input + g_ai_input_pos + n, g_ai_input + g_ai_input_pos,
         (size_t)(g_ai_input_len - g_ai_input_pos));
 for (i = 0; i < n; i++) g_ai_input[g_ai_input_pos + i] = bytes[i];
 g_ai_input_len += n;
 g_ai_input_pos += n;
 g_ai_input[g_ai_input_len] = '\0';
 return 1;
}

extern int g_bracketed_paste;           /* we_term.c: set while a paste streams */

/* Room for the words that say an input is full. */
#define AI_LIMIT_WORDS_MAX 64

/**
 * ai_say_input_limit - Say on the status row that a request is at its limit.
 * @f: the window whose screen the bar belongs to.
 *
 * The one place the assistant says it, for the input row and the composer
 * alike, in the words every text field uses; the next key restores the key
 * hints.
 */
static void ai_say_input_limit(FENSTER *f)
{
 char msg[AI_LIMIT_WORDS_MAX];
 e_input_limit_words(msg, sizeof msg, AI_PROMPT_MAX);
 wpe_ai_flash(f, msg);
}

/**
 * ai_in_refuse_at_limit - Say on the status row that the input is full.
 * @wf: the chat pane (the bar row belongs to its screen).
 *
 * The key that did not fit is dropped; without a word about it the row just
 * stops growing and the user wonders whether the keyboard died.  The bar
 * shows "Input at its limit (N bytes)" with the real limit, and the next key
 * restores the key hints.  A paste that crosses the limit keeps what fitted
 * and leaves this same line on the bar when it ends.
 */
static void ai_in_refuse_at_limit(FENSTER *wf)
{
 ai_say_input_limit(wf);
}

/* The window that put off its input-row repaint while a paste streamed in,
   and the desktop it belongs to; NULL when no repaint is owed. */
static FENSTER *g_ai_paste_owed = NULL;
static ECNT    *g_ai_paste_owed_cn = NULL;
static int      g_ai_paste_bytes = 0;

/**
 * ai_in_paste_ended - The paste is over: paint the input row once.
 *
 * Runs from the terminal reader when the paste's end marker arrives, so a
 * paste of thousands of bytes shows up whole at its end instead of the row
 * being repainted after every byte.  Nothing is painted when the pane was
 * closed meanwhile.
 */
static void ai_in_paste_ended(void)
{
 FENSTER *wf = g_ai_paste_owed;
 g_ai_paste_owed = NULL;
 if (!wf || ai_pane_existing(g_ai_paste_owed_cn) != wf)
  return;
 wpe_ai_trace("input paste painted once bytes=%d", g_ai_paste_bytes);
 g_ai_paste_bytes = 0;
 ai_input_render(wf);
}

/**
 * ai_in_render_after_paste - Owe the input row one repaint at the paste's end.
 * @wf: the chat pane; @n: the bytes just taken.
 */
static void ai_in_render_after_paste(FENSTER *wf, int n)
{
 g_ai_paste_owed = wf;
 g_ai_paste_owed_cn = wf->ed;
 g_ai_paste_bytes += n;
 e_paste_end_hook = ai_in_paste_ended;
}

/**
 * ai_in_type - Take @n bytes the user typed or pasted and show the result.
 * @wf: the chat pane.
 *
 * The one entry point for text entering the row: the row repaints when the
 * bytes fit, the status row says so when they do not.  A refused key is
 * never a silent nothing.
 */
static void ai_in_type(FENSTER *wf, const char *bytes, int n)
{
 if (!ai_in_insert(bytes, n)) {
  ai_in_refuse_at_limit(wf);
  return;
 }
 if (g_bracketed_paste) {
  ai_in_render_after_paste(wf, n);
  return;
 }
 ai_input_render(wf);
}

/**
 * ai_in_newline - Break the input line at the caret.
 * @wf: the chat pane.
 *
 * Ctrl-J and a line break inside a paste both land here, so a multi-line
 * prompt looks the same however its lines were entered.
 */
static void ai_in_newline(FENSTER *wf)
{
 ai_in_type(wf, "\n", 1);
}

/**
 * ai_in_paste_break - Is key @c a line break arriving inside a terminal paste?
 *
 * While a bracketed paste streams, Enter is not the Send command: the line
 * breaks in the pasted text are part of it.  Nothing leaves the row until
 * the user presses Enter after the paste, so a multi-line clipboard lands in
 * the input as it was copied instead of firing one turn per line.  The
 * terminal reader delivers a pasted LF as Enter, and the LF of a CR LF pair
 * not at all, so one key here is one line break.
 */
static int ai_in_paste_break(int c)
{
 if (!g_bracketed_paste) return 0;
 return (c == WPE_CR || c == WPE_WR);
}
/**
 * ai_in_cut - Take the bytes [@from, @to) out of the input.
 *
 * The text after the cut closes up and the row stays terminated; the caret
 * is the caller's to place.
 */
static void ai_in_cut(int from, int to)
{
 memmove(g_ai_input + from, g_ai_input + to, (size_t)(g_ai_input_len - to));
 g_ai_input_len -= (to - from);
 g_ai_input[g_ai_input_len] = '\0';
}

/**
 * ai_in_backspace - Delete the character before the caret, whole.
 */
static void ai_in_backspace(void)
{
 int q;
 if (g_ai_input_pos <= 0) return;
 q = ai_in_prev(g_ai_input_pos);
 ai_in_cut(q, g_ai_input_pos);
 g_ai_input_pos = q;
}

/**
 * ai_in_delete - Delete the character at the caret, whole.
 */
static void ai_in_delete(void)
{
 if (g_ai_input_pos >= g_ai_input_len) return;
 ai_in_cut(g_ai_input_pos, ai_in_next(g_ai_input_pos));
}

/**
 * ai_in_cols_between - The columns the characters of the input from byte
 * @from to byte @to take, a character being what Left and Right step over.
 */
static int ai_in_cols_between(int from, int to)
{
 int cols = 0;

 while (from < to)
 {
  EUtf8Cluster c;

  from += e_utf8_cluster_at((const unsigned char *)g_ai_input + from,
                            g_ai_input_len - from, &c);
  cols += c.cols;
 }
 return cols;
}

/**
 * ai_in_caret_on_line - Put the caret at column @col of the line [@bol, @eol].
 *
 * What the user gets: Up and Down keep the column the caret is seen in, and
 * the caret always stands between two characters: a line whose letters take
 * more bytes than the line the caret came from never takes it inside one,
 * where the next key typed would break that letter.  A shorter line takes
 * the caret at its end, as the arrows do in the editor.
 */
static void ai_in_caret_on_line(int bol, int eol, int col)
{
 int pos = bol, at = 0;

 while (pos < eol)
 {
  int next = ai_in_next(pos);
  int cols = ai_in_cols_between(pos, next);

  if (at + cols > col)
   break;
  at += cols;
  pos = next;
 }
 g_ai_input_pos = pos;
}

/* The column the caret was in when Up or Down began, and where it was left by
   the last of them: the column is kept over rows too short for it, and let go
   of as soon as the caret is anywhere else. */
static int g_ai_want_col = 0;
static int g_ai_want_pos = -1;

/**
 * ai_in_caret_in_row - Put the caret at cell @col of the shown row @row, or
 * at its end when the row is shorter.
 *
 * A row the prompt goes on from stops the caret at the row's last character:
 * the place after it is the first of the next row.
 */
static void ai_in_caret_in_row(const AiInputRow *row, int col)
{
 int pos = row->start, at = 0, limit = row->start + row->len;

 if (limit < row->eol && limit > row->start)
  limit = ai_in_prev(limit);
 while (pos < limit) {
  int next = ai_in_next(pos);
  int cols = ai_in_cols_between(pos, next);

  if (at + cols > col)
   break;
  at += cols;
  pos = next;
 }
 g_ai_input_pos = pos;
}

static FENSTER *ai_chat_focused_pane(const FENSTER *f);   /* defined below */

/**
 * wpe_ai_input_clicked - A click put the cursor of @f somewhere: when @f is
 * the pane and the place is in the prompt, the prompt's caret goes there.
 * @f: the window clicked.
 *
 * A click puts the window's own cursor where it landed; the prompt keeps its
 * caret apart, so a letter typed after a click went to the place the caret
 * was before it.  Rows of the transcript are left alone.
 */
void wpe_ai_input_clicked(FENSTER *f)
{
 FENSTER *wf = ai_chat_focused_pane(f);
 BUFFER *b;
 AiInputRow r = {0};
 int first, idx = 0, off;

 if (!wf || g_ai_input_rows <= 0)
  return;
 b = e_window_text(wf);
 first = b->mxlines - g_ai_input_rows;
 if (b->b.y < first || b->b.y >= b->mxlines)
  return;
 off = b->b.x - AI_INPUT_PREFIX_LEN;
 if (off < 0)
  off = 0;
 while (ai_input_rows_next(wf, &r)) {
  if (idx++ == b->b.y - first) {
   int limit = r.start + r.len, pos = r.start;

   if (limit < r.eol && limit > r.start)
    limit = ai_in_prev(limit);
   while (pos < limit && pos - r.start < off)
    pos = ai_in_next(pos);
   g_ai_input_pos = pos;
   ai_pane_caret_to_input(wf);       /* the cursor is drawn where the caret is, not where the click fell */
   return;
  }
 }
}

/**
 * ai_in_home - Home: the start of the row shown, a second Home the start of
 * the line typed.
 * @wf: the pane.
 */
static void ai_in_home(FENSTER *wf)
{
 AiInputAround a;

 ai_input_around(wf, &a);
 if (g_ai_input_pos != a.cur.start)
  g_ai_input_pos = a.cur.start;
 else
  g_ai_input_pos = ai_in_bol(g_ai_input_pos);
}

/**
 * ai_in_end - End: the end of the row shown (before the blank it breaks at,
 * or before its last letter where it breaks inside a word), a second End the
 * end of the line typed.
 * @wf: the pane.
 */
static void ai_in_end(FENSTER *wf)
{
 AiInputAround a;
 int end, target;

 ai_input_around(wf, &a);
 end = a.cur.start + a.cur.len;
 if (end >= a.cur.eol) {
  g_ai_input_pos = a.cur.eol;
  return;
 }
 target = end;
 while (target > a.cur.start && g_ai_input[target - 1] == ' ')
  target--;
 if (target == end)
  target = ai_in_prev(end);
 if (g_ai_input_pos != target)
  g_ai_input_pos = target;
 else
  g_ai_input_pos = a.cur.eol;
}

/**
 * ai_in_vmove - Move the caret to the row shown above (@dir < 0) or below,
 * keeping its column.
 * @wf: the pane, whose width decides the rows.
 *
 * What the user gets: Up and Down go by the rows on the screen, as the fields
 * of a browser, an editor and nano do, not by the lines typed with Ctrl-J.
 * Return: 1 when the caret moved, 0 at the first or last row of the prompt.
 * The callers decide what the key does there: Up browses the transcript,
 * Down does nothing.
 */
static int ai_in_vmove(FENSTER *wf, int dir)
{
 AiInputAround a;
 const AiInputRow *to;
 int col;

 ai_input_around(wf, &a);
 if (g_ai_input_pos != g_ai_want_pos)           /* a column kept only over vertical moves */
  g_ai_want_col = ai_in_cols_between(a.cur.start, g_ai_input_pos);
 col = g_ai_want_col;
 if (dir < 0 && !a.has_prev)
  return 0;
 if (dir > 0 && !a.has_next)
  return 0;
 to = dir < 0 ? &a.prev : &a.next;
 ai_in_caret_in_row(to, col);
 g_ai_want_pos = g_ai_input_pos;
 return 1;
}

/**
 * ai_input_clear - Empty the input text and put the caret at its start.
 *
 * What was typed is gone from the row: after Enter sent it, and when the
 * chat is armed afresh.
 */
static void ai_input_clear(void)
{
 g_ai_input[0] = '\0';
 g_ai_input_len = 0;
 g_ai_input_pos = 0;
}

/**
 * ai_input_drop_rows - Remove the whole input region from the pane.
 * @b: the pane buffer.
 *
 * The transcript above it stays; the pane reads as the plain output window
 * it was before the chat.
 */
static void ai_input_drop_rows(BUFFER *b)
{
 while (g_ai_input_rows > 0 && b->mxlines > 0)
  if (ai_input_drop_last_row(b) != E_BUFFER_OK)
   break;                       /* the rows stay, and the status row says why */
 ai_roles_sync(b);
}

/**
 * e_ai_chat_close - Esc: leave the chat.
 *
 * The "> " input region goes and focus returns to the file the chat was
 * opened from; the transcript stays in the (now ordinary) pane to be read
 * or copied.
 */
static void e_ai_chat_close(void)
{
 FENSTER *wf = g_ai_chat_pane;
 if (!wf) return;
 g_ai_chat_focus = 0;
 g_ai_chat_pane = NULL;
 ai_input_drop_rows(e_window_text(wf));
 ai_pane_paint(wf);
 if (g_ai_home_edt >= 0)
  e_switch_window(g_ai_home_edt, wf);
}

/**
 * ai_chat_remember_home - Note the window Esc returns to when the chat closes.
 * @f: the window the chat was opened from.
 */
static void ai_chat_remember_home(FENSTER *f)
{
 int wi = e_window_slot(f->ed, f);
 g_ai_home_edt = -1;
 if (wi)
  g_ai_home_edt = f->ed->edt[wi];
}

/**
 * ai_chat_raise_pane - Bring the pane in front of the other windows.
 * @f: the window the request came from.
 * @wf: the pane.
 *
 * The user sees the transcript and the input row without hunting for them
 * under the file they were editing.
 */
static void ai_chat_raise_pane(FENSTER *f, FENSTER *wf)
{
 int wi = e_window_slot(f->ed, wf);
 if (wi)
  e_switch_window(f->ed->edt[wi], wf);
}

/**
 * e_ai_chat_arm - Open the chat: dock and focus the pane, add the "> " row.
 * @f: the window the chat was asked for from.
 *
 * From here the pane is an ORDINARY window the main editor loop drives, so
 * mouse, scrolling, resizing and switching to other windows all work; only
 * the input keys are intercepted (see e_ai_chat_key).
 */
static void e_ai_chat_arm(FENSTER *f)
{
 FENSTER *wf;

 ai_chat_remember_home(f);
 wf = ai_pane_win(f);
 if (!wf) return;
 ai_chat_raise_pane(f, wf);
 wf = ai_pane_win(f);
 if (!wf) return;

 g_ai_chat_pane = wf;
 g_ai_chat_focus = 1;
 g_ai_scroll_lock = 0;
 ai_input_clear();
 g_ai_input_rows = 0;
 ai_roles_sync(e_window_text(wf));
 /* The header when the setup changed (or was never shown), the hints once per
    pane: whatever another action wrote to the pane before this arm. */
 ai_chat_emit_header_if_due(wf);
 ai_chat_emit_hints_once(wf);
 ai_input_render(wf);                            /* creates the input region */
}

/**
 * ai_chat_focus_pane - Bring the armed chat pane to the front.
 * @f: the window the request came from.
 *
 * The user's next keystroke lands in the input row; nothing is appended to
 * the transcript.
 */
static void ai_chat_focus_pane(FENSTER *f)
{
 int wi = e_window_slot(f->ed, g_ai_chat_pane);
 if (wi)
  e_switch_window(f->ed->edt[wi], f);
}

/**
 * ai_chat_offer_input - Leave the pane ready to type in after a cancel.
 * @f: the window the cancelled task belonged to.
 *
 * The user can continue right there (ask a follow-up, a new question)
 * instead of facing a dead pane.  A chat that is already armed keeps its
 * input row and its home window; arming it again would leave a second input
 * row in the transcript and forget the file Esc returns to.
 */
static void ai_chat_offer_input(FENSTER *f)
{
 if (g_ai_chat_pane && g_ai_chat_focus) {
  ai_chat_focus_pane(f);
  return;
 }
 e_ai_chat_arm(f);
}

/**
 * ai_chat_focused_pane - The armed chat pane when it is the window on top.
 * @f: the window the editor loop believes is focused.
 *
 * The editor's key loop refreshes its own `f` only at the END of an iteration,
 * so right after the chat was armed from an ASYNC callback (the agent finishing
 * and arming a follow-up), the first key arrives with a STALE `f` -- the window
 * that was focused before the arm.  Answering from the window stack instead
 * sends that first key (or wheel step) to the pane rather than leaking it into
 * the old file.  NULL when the chat is not armed or the user really switched
 * to another window, so the editor keeps the key.
 */
static FENSTER *ai_chat_focused_pane(const FENSTER *f)
{
 if (!g_ai_chat_focus || !g_ai_chat_pane)
  return NULL;
 if (f == g_ai_chat_pane)
  return g_ai_chat_pane;
 if (ai_top_window(f) == g_ai_chat_pane)
  return g_ai_chat_pane;
 return NULL;
}

/**
 * wpe_ai_chat_pane_open - Is the chat pane armed, in whatever window?
 *
 * The owner of the key asks this for the pane's claim; that claim answers
 * only where the user sees the pane (wpe_ai_chat_pane_in_front), so an Esc
 * typed in a file never closes a pane behind it.
 * Return: 1 while the pane is armed.
 */
int wpe_ai_chat_pane_open(void)
{
 return g_ai_chat_pane != NULL;
}

/**
 * wpe_ai_chat_pane_in_front - Is the armed chat pane the window on top?
 * @top: the window the key loop believes is on top.
 *
 * The same test the pane's own key handler makes, so no Esc reaches that
 * handler without the owner of the key having claimed it first: the pane
 * closes on a key from its own window and stays open behind any other.
 * Return: 1 when the user is looking at the pane.
 */
int wpe_ai_chat_pane_in_front(const FENSTER *top)
{
 return ai_chat_focused_pane(top) != NULL;
}

/**
 * wpe_ai_chat_pane_close - Esc in the armed chat pane: leave the chat.
 * @top: the window on top; the pane knows itself.
 *
 * The input row goes, the transcript stays as the plain output window it was
 * before the chat, and the focus returns to the window the chat was opened
 * from.  A task that is still running goes on: the pane is a window, not the
 * assistant's work.
 */
void wpe_ai_chat_pane_close(FENSTER *top)
{
 (void)top;
 e_ai_chat_close();
}

/**
 * e_ai_chat_wheel - One mouse-wheel step while the chat pane is on top.
 * @f: the window the editor loop believes is focused.
 * @c: the key code (WPE_SCROLL_UP or WPE_SCROLL_DOWN).
 *
 * Browses the transcript three lines per step through the same scroller as
 * PgUp/PgDn and the arrows, so the view locks where the wheel left it and the
 * next reply line does not re-pin it to the input row.  Returns 1 when the
 * step was the pane's; 0 lets the editor scroll the focused window as before.
 */
int e_ai_chat_wheel(FENSTER *f, int c)
{
 FENSTER *wf = ai_chat_focused_pane(f);

 if (!wf)
  return 0;
 if (c == WPE_SCROLL_UP) {
  ai_pane_scroll(wf, -WPE_WHEEL_LINES);
  return 1;
 }
 if (c == WPE_SCROLL_DOWN) {
  ai_pane_scroll(wf, +WPE_WHEEL_LINES);
  return 1;
 }
 return 0;
}

/**
 * wpe_ai_pane_browse_key - Let a key browse the pane while a question waits for its answer.
 * @f: any window of the editor; @c: the key.
 * Return: 1 when the key browsed the pane and the caller must read the next
 * one, 0 when the key is not a browsing key or no pane is open.
 *
 * What the user gets: the changeset review waits for a key with the pane on
 * screen, and PgUp, PgDn and the arrows scroll the transcript to the sentence
 * that explains what was not seen, before the user answers.  It goes through
 * the same scroller as the pane's own keys, so the view locks the same way.
 */
int wpe_ai_pane_browse_key(FENSTER *f, int c)
{
 FENSTER *wf = ai_pane_existing(f->ed);
 if (!wf)
  return 0;
 if (c == BUP) {
  ai_pane_scroll(wf, -ai_pane_page_rows(wf));
  return 1;
 }
 if (c == BDO) {
  ai_pane_scroll(wf, +ai_pane_page_rows(wf));
  return 1;
 }
 if (c == CUP) {
  ai_pane_scroll(wf, -1);
  return 1;
 }
 if (c == CDO) {
  ai_pane_scroll(wf, +1);
  return 1;
 }
 return 0;
}

/* What a key does to the input row.  The one list of the keys the chat takes
   from the editor: the key handler reads it to act, and a key not in it goes
   back to the editor with the browsed view left where the user put it. */
enum ai_chat_key_action {
 AI_KEY_NOT_INPUT = 0,   /* the editor's: a window switch, a function key */
 AI_KEY_PASTE_BREAK,     /* a line break inside a terminal paste          */
 AI_KEY_SEND,            /* Enter                                         */
 AI_KEY_NEWLINE,         /* Ctrl-J                                        */
 AI_KEY_BACKSPACE,
 AI_KEY_DELETE,
 AI_KEY_LEFT,
 AI_KEY_RIGHT,
 AI_KEY_BOL,             /* Home, Ctrl-A                                  */
 AI_KEY_EOL,             /* End, Ctrl-E                                   */
 AI_KEY_CHAR             /* a printable character, ASCII or Unicode       */
};

#define AI_ASCII_END       0x80   /* the first code point that needs UTF-8 */
#define AI_UTF8_MAX        4      /* bytes a code point takes at most      */

/**
 * ai_chat_key_is_printable - Is key @c a character to put in the input?
 *
 * A typed letter of any alphabet is; an editor key, which lies above
 * Unicode, is not.
 */
static int ai_chat_key_is_printable(int c)
{
 return wpe_code_is_text(c);
}

/**
 * ai_chat_key_action - What key @c does to the input row.
 *
 * Return: the action, AI_KEY_NOT_INPUT for a key that is the editor's.  Only
 * an input key ends a browse of the transcript: a window switch (the key a
 * click on the file window turns into) or a function key leaves the browsed
 * view where the user left it, so clicking into the file to work there does
 * not lose the place being read in the pane.
 */
static enum ai_chat_key_action ai_chat_key_action(int c)
{
 if (ai_in_paste_break(c)) return AI_KEY_PASTE_BREAK;
 if (c == WPE_CR) return AI_KEY_SEND;
 if (c == WPE_WR) return AI_KEY_NEWLINE;
 if (c == WPE_DC) return AI_KEY_BACKSPACE;
 if (c == ENTF) return AI_KEY_DELETE;
 if (c == CLE) return AI_KEY_LEFT;
 if (c == CRI) return AI_KEY_RIGHT;
 if (c == POS1 || c == CtrlA) return AI_KEY_BOL;
 if (c == ENDE || c == CtrlE) return AI_KEY_EOL;
 if (ai_chat_key_is_printable(c)) return AI_KEY_CHAR;
 return AI_KEY_NOT_INPUT;
}

/**
 * ai_chat_send_input - Enter: send the whole input as the next question.
 * @wf: the pane.
 *
 * The row empties as the question goes out, so the echo "You: ..." above
 * and the fresh "> " row tell the user it was taken.  An empty row sends
 * nothing.
 */
static void ai_chat_send_input(FENSTER *wf)
{
 char *sb;
 if (g_ai_input_len <= 0)
  return;
 ai_question_acted();                 /* the message he sends is his act */
 sb = strdup(g_ai_input);
 if (!sb)
  return;
 ai_input_clear();
 ai_input_render(wf);
 e_ai_chat_send(wf, sb);
 free(sb);
}

/**
 * ai_chat_type_char - Put the character key @c into the input row.
 * @wf: the pane.
 *
 * A code point past ASCII goes in as its UTF-8 bytes, so an accented or
 * CJK character typed on any keyboard layout lands whole.
 */
static void ai_chat_type_char(FENSTER *wf, int c)
{
 unsigned char u8[AI_UTF8_MAX];
 int n;
 if (c >= AI_ASCII_END) {
  n = e_codepoint_to_utf8(c, u8);
 } else {
  u8[0] = (unsigned char)c;
  n = 1;
 }
 ai_in_type(wf, (char *)u8, n);
}

/**
 * ai_chat_input_act - Carry out input @action for key @c and show the result.
 * @wf: the pane.
 *
 * Every edit repaints the row, so the caret and the text never lag behind
 * the key.
 */
static void ai_chat_input_act(FENSTER *wf, enum ai_chat_key_action action, int c)
{
 switch (action) {
 case AI_KEY_PASTE_BREAK:                /* pasted text is literal */
 case AI_KEY_NEWLINE:
  ai_in_newline(wf);
  return;
 case AI_KEY_SEND:
  ai_chat_send_input(wf);
  return;
 case AI_KEY_CHAR:
  ai_chat_type_char(wf, c);
  return;
 case AI_KEY_BACKSPACE:
  ai_in_backspace();
  break;
 case AI_KEY_DELETE:
  ai_in_delete();
  break;
 case AI_KEY_LEFT:
  g_ai_input_pos = ai_in_prev(g_ai_input_pos);
  break;
 case AI_KEY_RIGHT:
  g_ai_input_pos = ai_in_next(g_ai_input_pos);
  break;
 case AI_KEY_BOL:
  ai_in_home(wf);
  break;
 case AI_KEY_EOL:
  ai_in_end(wf);
  break;
 default:
  return;
 }
 ai_input_render(wf);
}

/**
 * ai_chat_key_up - The Up arrow in the chat pane.
 * @wf: the pane.
 *
 * Moves within a multi-line input; at its first line (or a one-line input)
 * it browses the transcript, so the history can be read back with the
 * arrows.  While a browse is on it keeps browsing, older.
 */
static void ai_chat_key_up(FENSTER *wf)
{
 if (g_ai_scroll_lock) {
  ai_pane_scroll(wf, -1);
  return;
 }
 if (ai_in_vmove(wf, -1)) {
  ai_input_render(wf);
  return;
 }
 ai_pane_scroll(wf, -1);                /* top of the input: older */
}

/**
 * ai_chat_key_down - The Down arrow in the chat pane.
 * @wf: the pane.
 *
 * Moves within a multi-line input; while a browse is on it browses newer,
 * back towards the input row.  At the input's last line it does nothing.
 */
static void ai_chat_key_down(FENSTER *wf)
{
 if (g_ai_scroll_lock) {
  ai_pane_scroll(wf, +1);
  return;
 }
 if (ai_in_vmove(wf, 1))
  ai_input_render(wf);
}

/**
 * e_ai_chat_key - One key while the chat pane is the focused window.
 * @f: the window the editor loop believes is focused.
 * @c: the key code.
 *
 * Esc is not read here: it is the chat pane's claim in the owner of the key
 * (we_cancel.c), which closes the pane through wpe_ai_chat_pane_close, so no
 * Esc reaches this handler at all.
 * Return: 1 when the key was the chat's (browsing, an input key), 0 to
 * let the editor handle it as usual (a window switch, a function key).  The
 * mouse is the editor's before this is reached, so dragging, resizing and
 * switching windows all keep working.
 */
int e_ai_chat_key(FENSTER *f, int c)
{
 FENSTER *wf = ai_chat_focused_pane(f);
 enum ai_chat_key_action action;

 if (!wf)
  return 0;
 if (c == BUP) {
  ai_pane_scroll(wf, -ai_pane_page_rows(wf));
  return 1;
 }
 if (c == BDO) {
  ai_pane_scroll(wf, +ai_pane_page_rows(wf));
  return 1;
 }
 /* The arrows come before the scroll-lock reset below, so they keep the
    browsed view. */
 if (c == CUP) {
  ai_chat_key_up(wf);
  return 1;
 }
 if (c == CDO) {
  ai_chat_key_down(wf);
  return 1;
 }
 action = ai_chat_key_action(c);
 if (action == AI_KEY_NOT_INPUT)
  return 0;                             /* the editor's key: the browsed view stays */
 g_ai_scroll_lock = 0;                  /* an input key returns to the input */
 ai_chat_input_act(wf, action, c);
 return 1;
}

/**
 * e_ai_chat - Alt-A: open the chat, or bring the open one to the front.
 * @f: the window the request came from.
 *
 * The assistant must be reachable and a model set; otherwise the pane says
 * what is missing and nothing else changes.  The workspace's saved talk is
 * resumed, and the user types straight into the pane's input row: Enter
 * sends, Ctrl-J breaks the line, Esc leaves.
 */
static void ai_launch_chat(FENSTER *f, const char *goal);

static int e_ai_chat(FENSTER *f)
{
 if (g_ai_chat_pane) {                            /* already open: just refocus it */
  ai_chat_focus_pane(f);
  return 0;
 }
 if (ai_task_ready(f, ai_launch_chat, "", &ai_ready_words_chat) != AI_READY_NOW)
  return 0;

 e_ai_cli_mode = WPE_AI_CLI_TEXTONLY;
 wpe_ai_session_load(f);                         /* resume this workspace's talk */
 /* Open straight into the pane's input row -- no popup.  The pane is now a normal
    window: type and Enter to send, Ctrl-J for a newline, Esc to leave. */
 e_ai_chat_arm(f);
 return 0;
}

/**
 * ai_launch_chat - Open the chat once its model is chosen.
 * @f: the window the chat was asked from; @goal: unused, the chat asks its own.
 */
static void ai_launch_chat(FENSTER *f, const char *goal)
{
 (void)goal;
 e_ai_chat(f);
}

/* ======================= Post-edit hook ================================= */

/* The exit status a hook returns when its work is done; any other status is a
   failure the user is told about, and the buffer is left as it was. */
#define AI_HOOK_OK 0
/* The room the hook's own words get beside the quoted path. */
#define AI_HOOK_WORDS_ROOM 2048
#define AI_HOOK_COMMAND_SIZE (WPE_AI_QUOTED_PATH_SIZE + AI_HOOK_WORDS_ROOM)
/* The longest AIEditHook command that is run: its words, a blank and the
   quoted path then always fit AI_HOOK_COMMAND_SIZE. */
#define AI_HOOK_WORDS_LIMIT (AI_HOOK_WORDS_ROOM - 2)
/* Why ai_hook_command built nothing. */
#define AI_HOOK_PATH_TOO_LONG    (-1)   /* the file's path does not fit */
#define AI_HOOK_COMMAND_TOO_LONG (-2)   /* the configured command is longer than AI_HOOK_WORDS_LIMIT */

/**
 * ai_hook_configured - Whether the user set a post-edit hook (AIEditHook).
 *
 * The hook is optional: with none set every assistant change lands as it is
 * and no "[hook]" line appears in the pane.
 */
static int ai_hook_configured(void)
{
 return e_ai_edit_hook && *e_ai_edit_hook;
}

/**
 * ai_hook_command - Build the hook's command line with the path quoted.
 * @cmd/@sz: the command buffer; @path: the file the hook works on.
 *
 * The path is single-quoted for /bin/sh, so a file called "a b.c", or one
 * with a quote in its name, reaches the hook as one argument instead of
 * being split into two files the user never asked for.  The path is quoted
 * whole or the command is refused: a path cut short could name a parent
 * folder, and a formatter run on it would rewrite every file there.
 * A hook command longer than AI_HOOK_WORDS_LIMIT is refused too: the
 * xwperc line that sets it has no limit, and a command cut short could run
 * something else.
 * Return: 0; AI_HOOK_PATH_TOO_LONG or AI_HOOK_COMMAND_TOO_LONG with @cmd
 * empty when it does not fit.
 */
static int ai_hook_command(char *cmd, size_t sz, const char *path)
{
 char quoted[WPE_AI_QUOTED_PATH_SIZE];

 cmd[0] = '\0';
 if (strlen(e_ai_edit_hook) > AI_HOOK_WORDS_LIMIT)
  return AI_HOOK_COMMAND_TOO_LONG;
 if (wpe_ai_shell_quote_whole(quoted, sizeof quoted, path) != 0)
  return AI_HOOK_PATH_TOO_LONG;
 if ((size_t)snprintf(cmd, sz, "%s %s", e_ai_edit_hook, quoted) >= sz) {
  cmd[0] = '\0';
  return AI_HOOK_COMMAND_TOO_LONG;
 }
 return 0;
}

/**
 * ai_hook_announce - Tell the user which hook runs on which file.
 * @f: the window the pane belongs to; @shown: the file as the user knows it.
 */
static void ai_hook_announce(FENSTER *f, const char *shown)
{
 char line[720];
 snprintf(line, sizeof line, "[hook] %s %s", e_ai_edit_hook, shown);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_hook_report_failure - Say that the hook failed, and with what status.
 * @f: the window the pane belongs to; @shown: the file as the user knows it;
 * @status: the hook's exit status; @out: its merged output, shown when it said
 * anything.
 *
 * A formatter that refuses a file (a syntax error, a missing configuration)
 * exits non-zero: the user sees the status and the tool's own words in the
 * pane, and knows the text on screen is the assistant's, not the hook's.
 */
static void ai_hook_report_failure(FENSTER *f, const char *shown, int status,
                                   const char *out)
{
 char line[720];
 snprintf(line, sizeof line, "[hook] failed, exit status %d: %s "
          "(buffer kept as the assistant left it)", status, shown);
 ai_pane(f, line, AI_ROLE_ERROR, 1);
 if (out && *out) ai_pane_multiline(f, out, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_hook_report_too_long - Say that the hook was not run for want of room.
 * @f: the window the pane belongs to; @shown: the file as the user knows it.
 *
 * The user sees why nothing was reformatted, in the editor's one sentence
 * for a path the system could not hold, and the buffer stays as the
 * assistant left it.
 */
static void ai_hook_report_too_long(FENSTER *f, const char *shown)
{
 char sentence[WPE_PATH_MSG_MAX], line[WPE_PATH_MSG_MAX + 64];

 wpe_path_say_too_long(sentence, sizeof sentence, "hook file");
 snprintf(line, sizeof line, "[hook] not run: %s (buffer kept as the assistant left it)", sentence);
 ai_pane(f, line, AI_ROLE_ERROR, 1);
 wpe_ai_trace("edit hook refused on %s: path too long", shown);
}

/**
 * ai_hook_report_command_too_long - Say that the configured hook command is
 * longer than the editor runs.
 * @f: the window the pane belongs to; @shown: the file as the user knows it.
 *
 * The user is told it is the AIEditHook line that is too long, with the
 * limit, not the file's path.
 */
static void ai_hook_report_command_too_long(FENSTER *f, const char *shown)
{
 char line[WPE_PATH_MSG_MAX + 64];

 snprintf(line, sizeof line, "[hook] not run: the AIEditHook command is longer than %d bytes "
          "(buffer kept as the assistant left it)", AI_HOOK_WORDS_LIMIT);
 ai_pane(f, line, AI_ROLE_ERROR, 1);
 wpe_ai_trace("edit hook refused on %s: command too long", shown);
}

/* ---- the hook runs on the loop --------------------------------------------
 * A formatter on a big file, or a hook that hangs, used to hold the editor:
 * no key, no repaint and no Esc until it ended.  Now the hook is a command on
 * the loop like a tool's: the editor takes keys while it runs, Esc ends it,
 * and the window it works on refuses the user's keys until its result is in.
 * Two kinds of run exist.  After an agent's write the file is already on
 * disk, the step waits (AI_STEP_WAITS), and the continuation reloads the open
 * window in one undo step and hands the model its result.  After an accepted
 * Edit, Complete or multi-file change the buffer's text is in the hook's
 * temporary copy; the accepted text is on screen at once as its own undo step,
 * and the continuation puts the hook's text in that step's place, so one Ctrl-U
 * reverts both and a key typed meanwhile cannot split them. */

/** What the pane says of a hook that was ended before it finished. */
#define AI_HOOK_STOPPED_LINE "[hook] stopped before it ended (buffer kept as the assistant left it)"
/** What the pane says of a hook stopped while it waited for the stopped command to leave. */
#define AI_HOOK_WAIT_STOPPED_LINE "[hook] stopped before it started: it was waiting for the stopped command (buffer kept as the assistant left it)"
/** What the pane says of a hook's result that was dropped: the text moved on, or its copy could not be read. */
#define AI_HOOK_NOT_APPLIED_LINE "[hook] result not applied: the text changed meanwhile or the copy could not be read (the accepted text stays)"
/** What a hook that could not be started is told as, in the pane's failure line. */
#define AI_HOOK_NOT_STARTED_STATUS 127
#define AI_HOOK_NOT_STARTED_OUTPUT "(could not run command)"

typedef enum {
 AI_HOOK_AFTER_WRITE,       /* an agent's write_file or apply_patch */
 AI_HOOK_AFTER_ACCEPT       /* an accepted Edit, Complete or multi-file change */
} ai_hook_kind;

/** One hook on the loop, from its start to the continuation that ends it. */
typedef struct ai_hook_run {
 struct ai_hook_run *next;
 ai_hook_kind        kind;
 wpe_ai_capture     *capture;    /* the command, until its continuation runs  */
 FENSTER            *pane;       /* where the hook's lines go                 */
 ECNT               *cn;         /* pane's editor, to ask whether it is open  */
 FENSTER            *locked;     /* the window closed to keys meanwhile, or NULL */
 struct ai_async_op *op;         /* after a write: the task waiting for its result */
 char               *path;       /* the file the hook works on                */
 char               *shown;      /* the name the pane shows for it            */
 char               *result;     /* after a write: what the model reads      */
 char               *snapshot;   /* after a write: the agent's text in the open window */
 WpeStepToken        accepted;   /* after an accept: the buffer owner's token for its step */
} ai_hook_run;

/* The runs on the loop.  A few at once at most: a multi-file accept starts one
   per file, and an agent waits for one. */
static ai_hook_run *g_ai_hooks;

static void ai_hook_run_done(char *result, int status, int timed_out, void *ud);
static void ai_page_answer(struct ai_async_op *op, char *result);
static void ai_page_forget_for(struct ai_async_op *op);
static void ai_agent_report_undo_hint(FENSTER *f, const char *path);

/**
 * ai_hook_run_new - Make a run, not yet started.
 * @kind: what the hook follows; @pane: the window the hook's lines go to;
 * @path: the file the hook works on; @shown: the name the pane shows for it.
 * Return: the run, or NULL out of memory.
 */
static ai_hook_run *ai_hook_run_new(ai_hook_kind kind, FENSTER *pane, const char *path, const char *shown)
{
 ai_hook_run *run = calloc(1, sizeof *run);

 if (!run) return NULL;
 run->kind = kind;
 run->pane = pane;
 run->cn = pane->ed;
 run->path = strdup(path);
 run->shown = strdup(shown);
 if (run->path && run->shown) return run;
 free(run->path);
 free(run->shown);
 free(run);
 return NULL;
}

/** ai_hook_run_free - Free a run that is no longer on the list. */
static void ai_hook_run_free(ai_hook_run *run)
{
 free(run->path);
 free(run->shown);
 free(run->result);
 free(run->snapshot);
 free(run);
}

/** ai_hook_unlink - Take a run off the list: its window is open to the user again. */
static void ai_hook_unlink(ai_hook_run *run)
{
 ai_hook_run **at = &g_ai_hooks;

 while (*at && *at != run)
  at = &(*at)->next;
 if (*at) *at = run->next;
}

/**
 * ai_hook_window_pending - Is a hook on the loop working on this window?
 * @f: the window.  Return: 1 while the window must refuse the user's keys.
 */
static int ai_hook_window_pending(const FENSTER *f)
{
 const ai_hook_run *run;

 for (run = g_ai_hooks; run; run = run->next)
  if (run->locked == f) return 1;
 return 0;
}

/**
 * ai_hook_accept_pending - Is a hook of an accepted change on the loop?
 * Return: 1 when Esc has such a hook to end.
 */
static int ai_hook_accept_pending(void)
{
 const ai_hook_run *run;

 for (run = g_ai_hooks; run; run = run->next)
  if (run->kind == AI_HOOK_AFTER_ACCEPT) return 1;
 return 0;
}

/**
 * ai_hook_launch - Say which hook runs on which file, and start it.
 * @run: the run, not on the list yet.
 *
 * The pane tells the user when the command is too long or could not start,
 * and the text stays as the assistant left it.
 * Return: 1 when the hook runs (the run is on the list), 0 when it does not.
 */
static int ai_hook_launch(ai_hook_run *run)
{
 char cmd[AI_HOOK_COMMAND_SIZE];
 int built;

 ai_hook_announce(run->pane, run->shown);
 built = ai_hook_command(cmd, sizeof cmd, run->path);
 if (built == AI_HOOK_COMMAND_TOO_LONG) {
  ai_hook_report_command_too_long(run->pane, run->shown);
  return 0;
 }
 if (built == AI_HOOK_PATH_TOO_LONG) {
  ai_hook_report_too_long(run->pane, run->shown);
  return 0;
 }
 run->capture = wpe_ai_capture_start_hook(cmd, e_ai_tool_timeout, ai_hook_run_done, run);
 if (!run->capture && wpe_ai_capture_start_errno() == ECANCELED) {
  ai_pane(run->pane, AI_HOOK_WAIT_STOPPED_LINE, AI_ROLE_MACHINERY, 0);      /* Esc ended the wait: not a hook that failed */
  return 0;
 }
 if (!run->capture) {
  ai_hook_report_failure(run->pane, run->shown, AI_HOOK_NOT_STARTED_STATUS, AI_HOOK_NOT_STARTED_OUTPUT);
  return 0;
 }
 run->next = g_ai_hooks;
 g_ai_hooks = run;
 return 1;
}

/**
 * ai_hook_write_show - Show the open window what the agent's write became.
 * @run: an after-write run, off the list; @formatted: 1 when the hook
 * succeeded, so the disk holds its result.
 *
 * One undo step holds the write and the reformatting, so one Ctrl-U puts back
 * the text from before the write and nothing typed before it.  A hook that
 * failed or was stopped leaves the window showing the agent's text, never
 * what a half-run formatter left on the disk.  A file that is not open, or
 * was closed meanwhile, needs nothing.
 */
static void ai_hook_write_show(ai_hook_run *run, int formatted, const FENSTER *closing)
{
 FENSTER *w = wpe_ai_open_window(run->pane, run->path);
 BUFFER *b;
 int shown;

 if (!w || w == closing) return;
 b = e_window_text(w);
 e_buffer_step_begin(b);
 if (formatted || !run->snapshot)
  shown = wpe_ai_reload_open_window(run->pane, run->path);
 else
  shown = wpe_ai_open_window_put_text(run->pane, run->path, run->snapshot);
 e_buffer_step_end(b);
 if (shown && run->pane != closing) ai_agent_report_undo_hint(run->pane, run->path);
}

/** ai_hook_copy_remove - Remove the temporary copy an accepted change's hook worked on. */
static void ai_hook_copy_remove(const char *path)
{
 unlink(path);
}

/**
 * ai_hook_accept_close - Let an accepted change's window go.
 * @run: an after-accept run, off the list; @formatted: 1 when the hook
 * succeeded, so its copy takes the accepted text's place; @closing: the
 * window that is being freed, or NULL.
 *
 * The copy is removed either way; a failed or stopped hook changes nothing
 * and the window keeps the accepted text.  The window is the user's again.
 */
static void ai_hook_accept_close(ai_hook_run *run, int formatted, const FENSTER *closing)
{
 FENSTER *w = run->locked;

 if (formatted && w != closing
     && wpe_ai_window_fold_file_into_last_step(w, run->path, &run->accepted) == WPE_AI_FOLD_REFUSED) {
  ai_pane(run->pane, AI_HOOK_NOT_APPLIED_LINE, AI_ROLE_ERROR, 1);
  wpe_ai_trace("edit hook result not applied on %s", run->shown);
 }
 ai_hook_copy_remove(run->path);
 wpe_closed_reason_over(WPE_CLOSED_ASSISTANT);
 if (w != closing) e_window_show_replaced_text(w);
}

/**
 * ai_hook_run_done - The hook ended: take its result and let the window go.
 * @result: its output, taken over; @status: its exit status; @timed_out,
 * @ud: unused and the run.
 *
 * What the user sees: the "[hook] failed" line when the status is not 0, the
 * window showing the reformatted text in one undo step, and, after an agent's
 * write, the run going on with the model's result.
 */
static void ai_hook_run_done(char *result, int status, int timed_out, void *ud)
{
 ai_hook_run *run = ud;
 int formatted = status == AI_HOOK_OK;

 (void)timed_out;
 run->capture = NULL;
 ai_hook_unlink(run);
 if (!formatted) ai_hook_report_failure(run->pane, run->shown, status, result);
 free(result);
 wpe_ai_trace("edit hook ran on %s status %d", run->shown, status);
 if (run->kind == AI_HOOK_AFTER_ACCEPT) {
  ai_hook_accept_close(run, formatted, NULL);
  ai_hook_run_free(run);
  return;
 }
 ai_hook_write_show(run, formatted, NULL);
 result = run->result;
 run->result = NULL;
 ai_page_answer(run->op, result);
 ai_hook_run_free(run);
}

/**
 * ai_hook_stop - End a hook that is still running.
 * @run: a run on the list; @closing: the window that is being freed, or NULL.
 *
 * Esc, a task that ends, a window that closes: the command is ended, its
 * result never comes, the window shows the text the assistant left (without
 * the hook's rewrite) and the pane says the hook was stopped.  Nothing is
 * handed to a task: it is gone, or it is the one that ended.
 */
static void ai_hook_stop(ai_hook_run *run, const FENSTER *closing)
{
 int pane_open = run->pane != closing && e_window_is_open(run->cn, run->pane);

 ai_hook_unlink(run);
 wpe_ai_capture_cancel(run->capture);
 run->capture = NULL;
 wpe_ai_trace("edit hook stopped on %s", run->shown);
 if (pane_open) ai_pane(run->pane, AI_HOOK_STOPPED_LINE, AI_ROLE_MACHINERY, 0);
 if (run->kind == AI_HOOK_AFTER_ACCEPT)
  ai_hook_accept_close(run, 0, closing);
 else
  ai_hook_write_show(run, 0, closing);
 ai_hook_run_free(run);
}

/**
 * ai_hook_drop_for_op - The task is ending: stop the hook it waits for.
 * @op: the task being detached.
 *
 * Its write is on disk already; the open window is shown what the agent
 * wrote and the model is told nothing, for the model is gone.
 * Return: 1 when a hook was stopped.
 */
static int ai_hook_drop_for_op(struct ai_async_op *op)
{
 ai_hook_run *run = g_ai_hooks;

 while (run && !(run->kind == AI_HOOK_AFTER_WRITE && run->op == op))
  run = run->next;
 if (!run) return 0;
 ai_hook_stop(run, NULL);
 return 1;
}

/**
 * ai_hook_drop_for_window - A window is about to be freed.
 * @closing: the window.
 *
 * A hook of an accepted change on it is stopped, and the window keeps the
 * accepted text.  An agent's write hook whose pane is the window is stopped
 * with its task (the file's window shows what the agent wrote); one whose
 * file is the window only stops guarding it: the task goes on and finds the
 * file closed.
 */
static void ai_hook_drop_for_window(FENSTER *closing)
{
 ai_hook_run *run, *next;
 struct ai_async_op *op;

 for (run = g_ai_hooks; run; run = next) {
  next = run->next;
  if (run->kind == AI_HOOK_AFTER_ACCEPT && run->locked == closing) {
   ai_hook_stop(run, closing);
  } else if (run->kind == AI_HOOK_AFTER_WRITE && run->pane == closing) {
   op = run->op;
   ai_hook_stop(run, closing);
   ai_page_forget_for(op);
  } else if (run->locked == closing) {
   run->locked = NULL;
  }
 }
}

/**
 * ai_hook_stop_window - Stop the hook that holds a window, if one does.
 * @f: the window an accepted change is about to land in.
 *
 * A second accepted change cannot start while the first one's undo step is
 * open: the first hook ends with its accepted text and the new change goes
 * in its own step.
 */
static void ai_hook_stop_window(FENSTER *f)
{
 ai_hook_run *run;

 for (run = g_ai_hooks; run; run = run->next)
  if (run->locked == f && run->kind == AI_HOOK_AFTER_ACCEPT) {
   ai_hook_stop(run, NULL);
   return;
  }
}

/**
 * ai_hook_cancel_accepted - Esc: end the hooks of accepted changes.
 *
 * What the user gets: a hook that hangs on an accepted Edit is ended and the
 * window is theirs again, with the accepted text in it.
 */
static void ai_hook_cancel_accepted(void)
{
 while (ai_hook_accept_pending()) {
  ai_hook_run *run = g_ai_hooks;

  while (run->kind != AI_HOOK_AFTER_ACCEPT)
   run = run->next;
  ai_hook_stop(run, NULL);
 }
}

/**
 * ai_hook_begin_write - Run the hook on a file the agent just wrote or patched.
 * @op: the agent task; @f: the window the pane belongs to; @path: the file,
 * as the agent named it; @result: what the model reads, malloc'd.
 *
 * The file is already on disk, so the hook works on it in place and the
 * window showing it stays closed to keys until the hook is over.  A no-op
 * without a hook.
 * Return: 1 when the hook runs and took @result, 0 when the caller goes on.
 */
static int ai_hook_begin_write(struct ai_async_op *op, FENSTER *f, const char *path, char *result)
{
 ai_hook_run *run;

 if (!ai_hook_configured()) return 0;
 run = ai_hook_run_new(AI_HOOK_AFTER_WRITE, f, path, path);
 if (!run) return 0;
 run->op = op;
 run->snapshot = wpe_ai_open_window_snapshot(f, path);
 run->locked = wpe_ai_open_window(f, path);
 run->result = result;
 if (ai_hook_launch(run)) return 1;
 run->result = NULL;
 ai_hook_run_free(run);
 return 0;
}

/**
 * ai_hook_after_accept - Run the hook on an accepted change, leaving disk alone.
 * @f: the window holding the accepted text, its accept's undo step closed.
 *
 * An accepted Edit, completion or multi-file change lives in the buffer until
 * the user saves, and that holds with a hook set: the buffer's text goes to a
 * temporary copy beside the file, the hook runs on the copy, and the copy's
 * text takes the accepted text's place in the undo list, so one Ctrl-U
 * reverts both.  The window refuses keys meanwhile.  The copy is removed
 * either way; a failed hook changes nothing.
 * Return: 1 when the hook runs, 0 when there is none to run.
 */
static int ai_hook_after_accept(FENSTER *f)
{
 char tmp[WPE_PATH_SIZE], *shown;
 ai_hook_run *run;

 if (!ai_hook_configured()) return 0;
 if (!wpe_ai_window_hook_copy(f, tmp, sizeof tmp)) return 0;
 shown = e_mkfilename(f->dirct, f->datnam);
 run = ai_hook_run_new(AI_HOOK_AFTER_ACCEPT, f, tmp, shown ? shown : tmp);
 free(shown);
 if (run) {
  run->locked = f;
  wpe_ai_window_step_token(f, &run->accepted);
  if (ai_hook_launch(run)) return 1;
  ai_hook_run_free(run);
 }
 ai_hook_copy_remove(tmp);
 return 0;
}

/* ======================= Edit mode ====================================== */

/**
 * e_ai_apply_text - Put an accepted AI change into the window as one undo step.
 * @f: the window; @newtext: the whole file as accepted.
 *
 * The same one-undo whole-buffer swap a language server's edit uses, so an
 * Edit, a completion or a multi-file change reverts with a single Ctrl-U
 * exactly like a code action, and the lines the change left alone keep their
 * breakpoints, block and colours.  With a post-edit hook set, its
 * reformatting lands inside that same step and the file on disk stays as it
 * was until the user saves.  The step holds the change and nothing the user
 * did before it, and the hook's rewrite takes its place in the undo list
 * when the hook is done.  The hook runs on the loop: the accepted text is on
 * screen at once, the window refuses keys until the hook's result is in, and
 * Esc ends the hook.  The callers do not wait for it.
 */
static void e_ai_apply_text(FENSTER *f, const char *newtext)
{
 BUFFER *b = e_window_text(f);

 ai_hook_stop_window(f);
 e_buffer_step_begin(b);
 if (e_eol_replace_all(b, newtext, E_BUFFER_STEP_NEW, E_EOL_ROWS) == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the new text");
 e_buffer_step_end(b);
 ai_hook_after_accept(f);
 e_window_show_replaced_text(f);
}

/* Reply bytes a fence may be wrapped in: blanks and line breaks around the
   fence are the fence's, the ones inside the reply belong to the user. */
#define AI_FENCE "```"
#define AI_FENCE_LEN 3

/* An Edit reply taken apart at its outermost fence pair.  The code is the
   file; the text before the opening fence and after the closing one is the
   model's commentary, which the user reads in the pane.  All pointers point
   into the reply. */
typedef struct {
 const char *code;    size_t code_len;
 const char *before;  size_t before_len;
 const char *after;   size_t after_len;
 int fenced;
} ai_reply_parts;

/**
 * ai_fence_run_len - How many backticks open a fence on this line.
 * @line: the first byte of a line.
 *
 * A fence is a line whose first non-blank characters are three or more
 * backticks.  The run length matters because a longer run opens a fence that
 * only an equally long run closes, which is how a reply quotes a fence inside
 * a fence without ending the block early.
 *
 * Return: the run length, or 0 when the line is not a fence.
 */
static int ai_fence_run_len(const char *line)
{
 const char *p = line;
 int n = 0;
 while (*p == ' ' || *p == '\t') p++;
 while (*p == '`') { n++; p++; }
 if (n < AI_FENCE_LEN) return 0;
 return n;
}

/**
 * ai_fence_closes - Does this line close a fence opened with @run backticks?
 * @line: the first byte of a line; @run: the opening fence's run length.
 *
 * A closing fence is a run at least as long as the opening one with nothing
 * but blanks after it: "```c" opens, a bare "```" closes, and a "```" met
 * inside a "````" block is content of the block.
 *
 * Return: 1 when the line closes the fence, 0 otherwise.
 */
static int ai_fence_closes(const char *line, int run)
{
 const char *p = line;
 int n = ai_fence_run_len(line);
 if (n < run) return 0;
 while (*p == ' ' || *p == '\t') p++;
 p += n;
 while (*p == ' ' || *p == '\t' || *p == '\r') p++;
 return *p == '\n' || *p == '\0';
}

/**
 * ai_next_line - The first byte of the line after the one @p is on.
 * @p: any byte of a line.
 *
 * Return: the byte after the next newline, or the end of the text.
 */
static const char *ai_next_line(const char *p)
{
 const char *nl = strchr(p, '\n');
 if (!nl) return p + strlen(p);
 return nl + 1;
}

/**
 * ai_find_opening_fence - The first fence line of a reply.
 * @reply: the whole reply.
 *
 * Return: that line's first byte, or NULL when the reply has no fence.
 */
static const char *ai_find_opening_fence(const char *reply)
{
 const char *line = reply;
 while (*line) {
  if (ai_fence_run_len(line)) return line;
  line = ai_next_line(line);
 }
 return NULL;
}

/**
 * ai_find_closing_fence - The line that closes the fence opened at @open.
 * @open: the opening fence line.
 *
 * Return: that line's first byte, or NULL when the model never closed the
 * fence (the code then runs to the end of the reply).
 */
static const char *ai_find_closing_fence(const char *open)
{
 int run = ai_fence_run_len(open);
 const char *line = ai_next_line(open);
 while (*line) {
  if (ai_fence_closes(line, run)) return line;
  line = ai_next_line(line);
 }
 return NULL;
}

/**
 * ai_skip_blanks - The first byte of a text that is not blank.
 * @s: the text.
 *
 * Return: a pointer into @s.
 */
static const char *ai_skip_blanks(const char *s)
{
 while (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t') s++;
 return s;
}

/**
 * ai_reply_split - Take an Edit reply apart into the file and the commentary.
 * @reply: the whole reply; @parts: receives the pieces, pointing into @reply.
 *
 * What the user gains: a model that writes "Here is the updated file:", wraps
 * the code in ```c fences and signs off with "Let me know if you need more."
 * no longer gets that prose into the file.  Only the content of the first
 * fence pair is the file, its language tag dropped; everything around it,
 * a second fenced block included, is commentary for the pane.  A reply with
 * no fence at all is the file whole, leading blank lines dropped, as before.
 */
static void ai_reply_split(const char *reply, ai_reply_parts *parts)
{
 const char *open, *close;
 memset(parts, 0, sizeof *parts);
 open = ai_find_opening_fence(reply);
 if (!open) {
  parts->code = ai_skip_blanks(reply);
  parts->code_len = strlen(parts->code);
  return;
 }
 parts->fenced = 1;
 parts->before = reply;
 parts->before_len = (size_t)(open - reply);
 parts->code = ai_next_line(open);
 close = ai_find_closing_fence(open);
 if (!close) {
  parts->code_len = strlen(parts->code);
  return;
 }
 parts->code_len = (size_t)(close - parts->code);
 parts->after = ai_next_line(close);
 parts->after_len = strlen(parts->after);
}

/**
 * ai_file_text - The text a file reply lands as: LF endings, trimmed, one final newline.
 * @code: the first byte of the code; @len: how many bytes of it.
 *
 * A file ends with a newline however the model closed its answer, so blank
 * lines and spaces at the end are cut and exactly one newline is added; CRLF
 * line endings become LF (e_eol_normalize) before anything is diffed, so a
 * model that answers with Windows line endings does not turn every line of
 * the file into a change.  The review diff ignores a carriage return at the
 * end of a line of the window, so a line the reply leaves alone stays as it
 * is, carriage return and all.
 * This is the cleaner for a reply that is a FILE (Edit, Multi-file); a
 * completion is cleaned by ai_completion_text instead, which keeps the
 * reply's own leading and trailing bytes.
 *
 * Return: a fresh malloc'd copy, or NULL when out of memory.
 */
static char *ai_file_text(const char *code, size_t len)
{
 const char *end = code + len;
 char *out;
 size_t n;
 while (end > code && (end[-1] == '\n' || end[-1] == '\r' ||
                       end[-1] == ' ' || end[-1] == '\t'))
  end--;
 len = (size_t)(end - code);
 out = malloc(len + 2);
 if (!out) return NULL;
 n = e_eol_normalize(out, code, len);
 out[n] = '\n';
 out[n + 1] = '\0';
 return out;
}

/**
 * ai_bytes_have_ink - Is there a printable character among these bytes?
 * @s: the bytes; @len: how many.
 *
 * The blank lines a model leaves around a fence are the fence's spacing, not
 * commentary; only text with a visible character is worth a pane line.
 *
 * Return: 1 when a non-blank byte is present, 0 otherwise.
 */
static int ai_bytes_have_ink(const char *s, size_t len)
{
 size_t i;
 if (!s) return 0;
 for (i = 0; i < len; i++)
  if (s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r') return 1;
 return 0;
}

/**
 * ai_pane_bytes - Show a piece of a reply in the pane, line by line.
 * @f: the file window; @s: the bytes; @len: how many.
 *
 * Blank lines at either end are dropped so the commentary starts with its
 * first word; the lines between are shown as they were written.
 */
static void ai_pane_bytes(FENSTER *f, const char *s, size_t len)
{
 const char *start = s, *end = s + len;
 char *copy;
 while (start < end && (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r'))
  start++;
 while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\n' || end[-1] == '\r'))
  end--;
 len = (size_t)(end - start);
 copy = malloc(len + 1);
 if (!copy) return;
 memcpy(copy, start, len);
 copy[len] = '\0';
 ai_pane_multiline(f, copy, AI_ROLE_ASSISTANT, 0);
 free(copy);
}

/* The pane line that introduces what the model wrote around the code. */
#define AI_COMMENTARY_LINE "[AI edit] the model's commentary (not part of the file):"

/**
 * ai_edit_show_commentary - Put the prose around the fences in the pane.
 * @f: the file window; @parts: the reply taken apart.
 *
 * What the user gains: the sentences the model wrote around the code are
 * neither lost nor mistaken for code.  They appear under one line that says
 * what they are, so a note such as "I also removed the unused include" is
 * read, while the file receives only the code.  Nothing is shown when the
 * reply had no prose.
 */
static void ai_edit_show_commentary(FENSTER *f, const ai_reply_parts *parts)
{
 int before = ai_bytes_have_ink(parts->before, parts->before_len);
 int after = ai_bytes_have_ink(parts->after, parts->after_len);
 if (!before && !after) return;
 ai_pane(f, AI_COMMENTARY_LINE, AI_ROLE_MACHINERY, 0);
 if (before) ai_pane_bytes(f, parts->before, parts->before_len);
 if (after) ai_pane_bytes(f, parts->after, parts->after_len);
 wpe_ai_trace("edit commentary shown (%lu bytes before, %lu after)",
              (unsigned long)parts->before_len, (unsigned long)parts->after_len);
}

/**
 * ai_edit_file_from_reply - The file an Edit reply proposes; the rest to the pane.
 * @f: the file window the edit is for; @reply: the whole reply.
 *
 * The one entry point of the Edit cleaner: the reply is split at its outermost
 * fence pair, the commentary is shown, and the code comes back as file text
 * ending in one newline.  The guard that questions a reply much shorter than
 * the file runs on this result, so a long preamble cannot make a one-line
 * refusal look like a file.
 *
 * Return: malloc'd file text, or NULL when out of memory.
 */
static int ai_file_has_fence_lines(FENSTER *f);

static char *ai_edit_file_from_reply(FENSTER *f, const char *reply)
{
 ai_reply_parts parts;
 /* A file that carries fence lines itself (Markdown, a README with code
    samples) must not be split at its own first fence: for such a file the
    reply is the file, whole, as every reply was before fences were cleaned. */
 if (ai_file_has_fence_lines(f))
  return ai_file_text(reply, strlen(reply));
 ai_reply_split(reply, &parts);
 ai_edit_show_commentary(f, &parts);
 return ai_file_text(parts.code, parts.code_len);
}

/**
 * ai_file_has_fence_lines - Does the file being edited carry fence lines of its own?
 * @f: the file window the edit is for.
 *
 * A Markdown page or a README with code samples has lines of three backticks
 * as content.  A reply that returns such a file unfenced would otherwise be cut
 * at the file's own first fence and most of it shown as commentary: the user
 * would see their document offered back as deletions.  For these files the
 * cleaner steps aside and the reply is taken whole; a wrapper of four or more
 * backticks around such a file is still recognised by the normal path.
 *
 * Return: 1 when a line of the file starts with a fence, 0 otherwise.
 */
static int ai_file_has_fence_lines(FENSTER *f)
{
 char *text = ai_full_file_text(f);
 int found;
 if (!text)
  return 0;
 found = ai_find_opening_fence(text) != NULL;
 free(text);
 return found;
}

/**
 * ai_after_opening_fence - Where a reply's text starts once a leading fence is skipped.
 * @s: the whole reply.
 *
 * A model told not to use fences sometimes does anyway ("```c" on a line of
 * its own); the user wants the code, not the fence line.  A reply with no
 * fence is returned from its first byte, leading blanks included, because at
 * a cursor in the middle of a line those blanks may be the completion.
 *
 * Return: a pointer into @s.
 */
static const char *ai_after_opening_fence(const char *s)
{
 const char *p = s;
 const char *nl;
 while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
  p++;
 if (strncmp(p, AI_FENCE, AI_FENCE_LEN))
  return s;
 nl = strchr(p, '\n');
 if (!nl)
  return p + AI_FENCE_LEN;
 return nl + 1;
}

/**
 * ai_before_closing_fence - Where a reply's text ends once a trailing fence is cut.
 * @start: the text's first byte; @end: one past its last byte.
 *
 * Cuts a closing "```" together with the blanks after it and the line break
 * that put the fence on a line of its own; a reply with no fence keeps every
 * byte, a final newline included, since the model chose to end the completion
 * with a line break.
 *
 * Return: the new end, a pointer into the text.
 */
static const char *ai_before_closing_fence(const char *start, const char *end)
{
 const char *e = end;
 while (e > start && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t'))
  e--;
 if (e - start < AI_FENCE_LEN || strncmp(e - AI_FENCE_LEN, AI_FENCE, AI_FENCE_LEN))
  return end;
 e -= AI_FENCE_LEN;
 if (e > start && e[-1] == '\n')
  e--;
 if (e > start && e[-1] == '\r')
  e--;
 return e;
}

/**
 * ai_completion_text - The text a completion inserts, as the model returned it.
 * @reply: the whole reply.
 *
 * Only markdown fences are removed and CRLF line endings become LF (see
 * e_eol_normalize), so a multi-line completion from a model that answers with
 * Windows line endings does not leave a carriage return at the end of each
 * line.  No newline is added or taken away: a completion goes in at the
 * cursor, which may be in the middle of a line, so "foo(" completed with
 * "bar)" must read "foo(bar)" and not break the line.  (The Edit cleaner,
 * ai_edit_file_from_reply, normalises to one final newline because its reply
 * is a whole file, and sends the prose around the fences to the pane; a
 * completion is a fragment at the cursor, where the bytes before a fence may
 * be the completion itself, so it keeps this simpler edge-only finder.)
 *
 * Return: a fresh malloc'd copy, or NULL when out of memory.
 */
static char *ai_completion_text(const char *reply)
{
 const char *start = ai_after_opening_fence(reply);
 const char *end = ai_before_closing_fence(start, start + strlen(start));
 size_t len = (size_t)(end - start);
 size_t n;
 char *out = malloc(len + 1);
 if (!out) return NULL;
 n = e_eol_normalize(out, start, len);
 out[n] = '\0';
 return out;
}

/* Per-hunk accept/reject.  Shows each change hunk and asks y/n/a/q; returns the
 * reconstructed file text (malloc'd) built from the accepted hunks, or NULL if
 * the user cancelled or accepted nothing. */
/* Unchanged lines shown on each side of a hunk, so the reviewer sees WHERE the
   change lands (like a unified diff's context). */
#define AI_DIFF_CTX 2

/* The bytes the number, gutter and space of a numbered row take, with the end byte and a margin for a big number. */
#define AI_DIFF_NUM_ROOM 24

/* Format one overlay row: a one-char gutter (' ' context, '-' delete, '+' add)
   plus the whole line text; the box wraps it, it never cuts it. */
static char *ai_diff_fmt(char gutter, const char *text)
{
 size_t n = 2 + (text ? strlen(text) : 0);
 char *s = malloc(n);
 if (s) snprintf(s, n, "%c%s", gutter, text ? text : "");
 return s;
}

/* Like ai_diff_fmt but prefixed with the new-file line number (blank for a
   deleted line, which has none), so the reviewer can point at "line 42". */
static char *ai_diff_fmt_n(int lineno, char gutter, const char *text)
{
 size_t n = AI_DIFF_NUM_ROOM + (text ? strlen(text) : 0);
 char *s = malloc(n);
 if (!s) return NULL;
 if (lineno > 0) snprintf(s, n, "%4d %c%s", lineno, gutter, text ? text : "");
 else            snprintf(s, n, "     %c%s", gutter, text ? text : "");
 return s;
}

/* The rows a box needs besides its body: the title row and the key-hint row. */
#define AI_BOX_FRAME_ROWS 2
/* The fewest body rows worth placing beside the hunk; with less room on either
   side the box covers the window body from its top instead, and PgDn scrolls. */
#define AI_BOX_MIN_BODY_ROWS 3

/**
 * ai_window_first_row - The first screen row of a window's text area.
 * @f: the window.
 *
 * Return: the row below the window's top border.
 */
static int ai_window_first_row(const FENSTER *f)
{
 return f->a.y + 1;
}

/**
 * ai_window_last_row - The last screen row of a window's text area.
 * @f: the window.
 *
 * Return: the row above the window's status row, which the box never covers.
 */
static int ai_window_last_row(const FENSTER *f)
{
 return f->e.y - 1;
}

/**
 * ai_box_room_below - Body rows a box can have under a line and stay in the window.
 * @f: the window; @hunk_row: the screen row of the hunk's first line.
 *
 * Return: the room, possibly negative when the line is at the bottom.
 */
static int ai_box_room_below(const FENSTER *f, int hunk_row)
{
 return ai_window_last_row(f) - hunk_row - AI_BOX_FRAME_ROWS;
}

/**
 * ai_box_room_above - Body rows a box can have over a line and stay in the window.
 * @f: the window; @hunk_row: the screen row of the hunk's first line.
 *
 * Return: the room, possibly negative when the line is at the top.
 */
static int ai_box_room_above(const FENSTER *f, int hunk_row)
{
 return hunk_row - ai_window_first_row(f) - AI_BOX_FRAME_ROWS;
}

/**
 * ai_box_place_in_window - Choose where the hunk box goes and how tall it is.
 * @f: the window being edited; @hunk_row: the screen row of the hunk's first
 * line, already scrolled into view; @nrows: the rows the box has to show;
 * @ya: receives the title row; @vis: receives the number of body rows.
 *
 * What the user gains: the box sits one row below the line it is about, so the
 * change reads in place, and it always stays inside the file window: never on
 * the status row, never over the assistant pane under it.  When the box does
 * not fit below it opens above the line; when it fits whole on neither side it
 * takes the side with more room and PgDn scrolls the rest; when neither side
 * has even AI_BOX_MIN_BODY_ROWS it covers the window body from the top, which
 * is the one case where it hides the line itself.
 */
static void ai_box_place_in_window(const FENSTER *f, int hunk_row, int nrows,
                                   int *ya, int *vis)
{
 int below = ai_box_room_below(f, hunk_row);
 int above = ai_box_room_above(f, hunk_row);
 int body = ai_window_last_row(f) - ai_window_first_row(f) + 1 - AI_BOX_FRAME_ROWS;
 if (nrows <= below) {
  *vis = nrows;
  *ya = hunk_row + 1;
  return;
 }
 if (nrows <= above) {
  *vis = nrows;
  *ya = hunk_row - nrows - AI_BOX_FRAME_ROWS;
  return;
 }
 if (below >= above && below >= AI_BOX_MIN_BODY_ROWS) {
  *vis = below;
  *ya = hunk_row + 1;
  return;
 }
 if (above >= AI_BOX_MIN_BODY_ROWS) {
  *vis = above;
  *ya = hunk_row - above - AI_BOX_FRAME_ROWS;
  return;
 }
 *vis = nrows < body ? nrows : body;
 if (*vis < 1) *vis = 1;
 *ya = ai_window_first_row(f);
}

/**
 * ai_box_place_at_top - Place a box that is about no particular line.
 * @nrows: the rows the box has to show; @ya: receives the title row;
 * @vis: receives the number of body rows.
 *
 * The agent's write preview is about a file, not a line of the window, so it
 * opens under the menu bar and may be as tall as the screen allows.
 */
static void ai_box_place_at_top(int nrows, int *ya, int *vis)
{
 *vis = nrows;
 if (*vis > MAXSLNS - 8) *vis = MAXSLNS - 8;
 if (*vis < 1) *vis = 1;
 *ya = 2;
}

/* The frame of a review box on the screen: its corners, its width and how many
   body rows it shows.  Laid out when the box opens and again after every
   terminal resize, so the box always fits the screen it is drawn on. */
typedef struct {
 int xa, ya, xe, ye;     /* the border corners */
 int boxw;               /* columns, border included */
 int vis;                /* body rows shown */
} ai_box_frame;

/* The box's close glyph is this many cells left of its right border on the
   title row: e_draw_titlebar_buttons paints every popup's close box at xe-2,
   and the dialog engine hit-tests the same cell. */
#define AI_BOX_CLOSE_FROM_RIGHT 2
/* Columns the box keeps clear of the screen's edges, both sides together. */
#define AI_BOX_SIDE_MARGIN 4
/* Border columns around the rows: the frame on the left and on the right,
   plus the cell the title row's glyphs need. */
#define AI_BOX_BORDER_COLS 3
/* The frame's top and bottom rows; a row of text is the box's width less this. */
#define AI_BOX_FRAME_ROWS 2
#define AI_BOX_ROW_INSET 2
/* Bit 0 of the mouse layer's button mask is the left button. */
#define AI_MOUSE_LEFT 1

/* The key row while a key that writes is closed: how many lines are not shown, then the free keys. */
#define AI_BOX_UNSHOWN_FMT   " %d lines not shown: PgDn "
#define AI_BOX_UNSHOWN_ONE   " 1 line not shown: PgDn "
#define AI_BOX_UNSHOWN_WIDTH 8       /* room for the count in the widest closed key row */
#define AI_BOX_KEY_ROW_MAX   160
/* The key row says Enter answers nothing yet in a question that opened by itself. */
#define AI_BOX_ENTER_LOCKED  "  Enter after a page or arrow key"
/* The note of a key pressed again too soon: "  Press <key> again in a second"; its
   widest form, with Enter, is the width the key row keeps free for a note. */
#define AI_BOX_PRESS_WORD       "Press "
#define AI_BOX_PRESS_AGAIN_FMT  "  " AI_BOX_PRESS_WORD "%s again in a second"
#define AI_BOX_NOTE_WIDTH       36
#define AI_KEY_WORD_MAX         16
/* What a key of the box decided besides an answer: nothing, or "closed for now". */
#define AI_BOX_KEY_NONE      0
#define AI_BOX_KEY_REFUSED   (-1)
#define AI_BOX_ENTER         13

/**
 * ai_box_text_width - The columns a row of the box has to its text.
 * @fr: the frame.
 */
static int ai_box_text_width(const ai_box_frame *fr)
{
 return fr->boxw - 2;
}

/**
 * wpe_ai_box_wrap_width - The widest a row of any box is on this screen.
 *
 * What the user gets: a caller that must know how many rows a long text takes (to say it is too long to
 * show) counts them at the width the box will use, not at a width of its own.
 */
int wpe_ai_box_wrap_width(void)
{
 return MAXSCOL - AI_BOX_SIDE_MARGIN - 2;
}

/**
 * ai_box_unarmed_row - The key row of a question that opened while the user typed on.
 * @out/@n: where it goes.
 *
 * What the user gets: the row names the key that arms the box, so no letter
 * typed for the text is its answer, and says Esc refuses.
 */
static const char *ai_live_key_label(int action, char *buf, size_t n);

static void ai_box_unarmed_row(char *out, size_t n)
{
 char key[AI_BOX_KEY_ROW_MAX];
 const char *label = ai_live_key_label(WPE_ACT_AI_OPEN_QUESTION, key, sizeof key);

 wpe_fmt_shown(out, n, " %s to answer   Esc refuse ", label ? label : "the arming key");
}

/**
 * ai_box_closed_row - The key row while the keys that write are closed.
 * @out/@n: where it goes; @unshown: how many source lines have not been on the screen;
 * @ask: the question, which says what the free keys are.
 *
 * What the user gets: the row says how many lines remain and that PgDn reads them, and still lists the
 * keys that are always open, so a box is never a place with no way out.
 */
static void ai_box_closed_row(char *out, size_t n, int unshown, const WpeBoxAsk *ask)
{
 WpeFmtText t;

 wpe_fmt_begin_shown(&t, out, n);
 if (unshown == 1) wpe_fmt_add(&t, "%s", AI_BOX_UNSHOWN_ONE);
 else              wpe_fmt_add(&t, AI_BOX_UNSHOWN_FMT, unshown);
 wpe_fmt_add(&t, "%s", ask->free_hint ? ask->free_hint : "");
 if (wpe_fmt_end(&t, NULL) == WPE_FMT_FAILED) out[0] = '\0';
}

/**
 * ai_box_content_width - The widest line the box has to show.
 * @rows: the rows; @title: the caption; @ask: the question (its key rows).
 *
 * Return: columns of the widest source line, title or key row, at most what a screen gives a box;
 * the frame is added by ai_box_frame_fit.  A line wider than that is wrapped, never cut.
 */
static int ai_box_content_width(const WpeBoxRows *rows, const char *title, const WpeBoxAsk *ask)
{
 int maxw = wpe_box_natural_width(rows), limit = wpe_ai_box_wrap_width() - 1;
 int closed = (int)strlen(AI_BOX_UNSHOWN_FMT) + AI_BOX_UNSHOWN_WIDTH + (ask->free_hint ? (int)strlen(ask->free_hint) : 0);

 if (maxw < (int)strlen(title)) maxw = (int)strlen(title);
 if (maxw < (int)strlen(ask->hint) + AI_BOX_NOTE_WIDTH)
  maxw = (int)strlen(ask->hint) + AI_BOX_NOTE_WIDTH;   /* room for the note while Enter waits or a key is held */
 if (maxw < closed + AI_BOX_NOTE_WIDTH)
  maxw = closed + AI_BOX_NOTE_WIDTH;
 if (maxw > limit) maxw = limit;
 return maxw;
}

static void ai_scroll_line_into_view(FENSTER *f, int line);
static int ai_line_screen_row(const FENSTER *f, int line);

/**
 * ai_box_scrolled_top - The first row shown after a page up or down.
 * @top: the first row shown now; @delta: rows to move, negative for up;
 * @nrows: all rows; @vis: body rows the box shows.
 *
 * Return: the new first row, kept so the box never scrolls past the last row
 * or above the first one.  With @delta 0 it only re-clamps @top, which is
 * what a box that just changed height needs.
 */
static int ai_box_scrolled_top(int top, int delta, int nrows, int vis)
{
 top += delta;
 if (top > nrows - vis) top = nrows - vis;
 if (top < 0) top = 0;
 return top;
}

/**
 * ai_box_frame_fit - Lay the box out for the screen as it is right now.
 * @f: the window the box is about; @anchor_row: the screen row of the hunk's
 * first line (0 for a box about no line); @nrows: rows to show;
 * @content_width: from ai_box_content_width; @fr: receives the frame.
 *
 * What the user gains: the same layout rule places the box when it opens and
 * after a resize, so a box on a 60-column screen is 60 columns wide at most and
 * one next to a hunk stays inside the file window (ai_box_place_in_window),
 * whatever the screen was when it first opened.
 */
static void ai_box_frame_fit(const FENSTER *f, int anchor_row, int nrows,
                             int content_width, ai_box_frame *fr)
{
 fr->boxw = content_width + AI_BOX_BORDER_COLS;
 if (fr->boxw > MAXSCOL - AI_BOX_SIDE_MARGIN) fr->boxw = MAXSCOL - AI_BOX_SIDE_MARGIN;
 fr->xa = (MAXSCOL - fr->boxw) / 2;
 if (fr->xa < 1) fr->xa = 1;
 fr->xe = fr->xa + fr->boxw;
 if (anchor_row > 0)
  ai_box_place_in_window(f, anchor_row, nrows, &fr->ya, &fr->vis);
 else
  ai_box_place_at_top(nrows, &fr->ya, &fr->vis);
 fr->ye = fr->ya + fr->vis + 1;
}

/**
 * ai_box_anchor_after_resize - Where the hunk's line is once the windows are relaid.
 * @f: the window the box is about; @anchor_row: the anchor the box opened with.
 *
 * What the user gains: after a resize the box is still next to the hunk it is
 * about.  The terminal layer relays every window and repaints the desk before
 * it reports WPE_RESIZE, so the line the review parked the cursor on may now
 * be drawn on another row or be out of view: it is brought into view again,
 * exactly as when the box opened, and its new row becomes the anchor.  A box
 * about no particular line (the Multi-file approval) keeps its anchor of 0.
 *
 * Return: the screen row to place the box next to, or 0.
 */
static int ai_box_anchor_after_resize(FENSTER *f, int anchor_row)
{
 int line;
 if (anchor_row <= 0)
  return anchor_row;
 line = e_window_text(f)->b.y + 1;
 ai_scroll_line_into_view(f, line);
 return ai_line_screen_row(f, line);
}

/**
 * ai_box_row_colour - The colour a row is drawn in.
 * @f: the window; @attr: what the row's maker gave, or WPE_BOX_ATTR_DEFAULT.
 */
static int ai_box_row_colour(const FENSTER *f, int attr)
{
 if (attr == WPE_BOX_ATTR_DEFAULT) return f->fb->nt.fb;
 return attr;
}

/**
 * ai_box_key_row_say - Draw the key row on the box's bottom border.
 * @f: the window (for the colours); @fr: the frame; @text: the row.
 */
static void ai_box_key_row_say(const FENSTER *f, const ai_box_frame *fr, const char *text)
{
 int len = (int)strlen(text);
 int x = fr->xa + (fr->xe - fr->xa - len) / 2;

 if (x < fr->xa + 1) x = fr->xa + 1;
 e_pr_str(x, fr->ye, (char *)text, f->fb->nr.fb, 0, 0, 0, 0);
}

/**
 * ai_ask_box - The one box's own state: the rows it shows and where it sits,
 * which the layout owner places by rule and draws again on a resize.
 */
typedef struct {
 FENSTER         *f;
 WpeBoxRows      *rows;
 const char      *title;
 const WpeBoxAsk *spec;
 int              ya_pref, width, top;
 int              placed;           /* the first placement used the caller's anchor */
 ai_box_frame     fr;               /* the frame the owner's place was asked for */
 WpeBox           box;
} ai_ask_box;

/**
 * ai_ask_box_frame - The frame the box has on the screen now, for hit tests and drawing.
 * @s: the box, placed.  Return: its corners, width and body rows.
 */
static ai_box_frame ai_ask_box_frame(const ai_ask_box *s)
{
 ai_box_frame fr;
 fr.xa = s->box.at.bx_left;
 fr.ya = s->box.at.bx_top;
 fr.xe = s->box.at.bx_right;
 fr.ye = s->box.at.bx_bottom;
 fr.boxw = fr.xe - fr.xa;
 fr.vis = fr.ye - fr.ya - 1;
 return fr;
}

/** A box row has no hot key: no character is drawn in the other colour. */
#define AI_BOX_NO_HOT (-1)

/**
 * ai_box_put_row - Draw one row of the box, a character at a time.
 * @x/@y: the cell of its first character; @line: the row, as the rows owner padded it;
 * @col: its colour.
 *
 * What the user gets: a character above ASCII (an accented letter, a Chinese word) is on the
 * screen where the text has it, and a wide one takes its two cells, drawn by e_pr_text.
 */
static void ai_box_put_row(int x, int y, const char *line, int col)
{
 (void)e_pr_text(x, y, line, col, 0, AI_BOX_NO_HOT, col);
}

/**
 * ai_key_name - The key as a sentence says it: Enter, or the character.
 * @c: the key.
 * Return: the words, in a buffer the next call overwrites.
 */
static const char *ai_key_name(int c)
{
 static char name[AI_KEY_WORD_MAX];

 if (c == WPE_CR || c == WPE_WR)
  return "Enter";
 if (c >= ' ' && c < 0x7f)
  WPE_FMT_SHOWN(name, "%c", c);
 else
  WPE_FMT_SHOWN(name, "%s", "it");
 return name;
}

/**
 * ai_box_key_row_compose - The key row with the note the question has to say.
 * @row: receives the row; @size: its size; @keys: the keys row; @tail: the note; @room: columns the row has.
 *
 * The note follows the keys.  "Press y again" stands in place of them when both
 * do not fit (a narrow screen), whole: a row cut in the middle of a word
 * ("Press a ag") says nothing.  The note that says when Enter works always
 * follows, since the keys are what he needs to see then.
 */
static void ai_box_key_row_compose(char *row, size_t size, const char *keys, const char *tail, int room)
{
 const char *bare = tail + strspn(tail, " ");

 if (!strncmp(bare, AI_BOX_PRESS_WORD, strlen(AI_BOX_PRESS_WORD)) &&
     (int)(strlen(keys) + strlen(tail)) > room)
  wpe_fmt_shown(row, size, "%s", bare);   /* "Press y again": the keys it would hide are no use to him now */
 else
  wpe_fmt_shown(row, size, "%s%s", keys, tail);
}

/**
 * ai_box_key_note - What the key row adds to say what the question waits for.
 *
 * "Enter after a page or arrow key" while a question that opened by itself takes no
 * Enter; "Press y again in a second" once a key that was pressed again too soon
 * was ignored.  The second says what the user did and what to do.
 */
static const char *ai_box_key_note(void)
{
 static char tail[AI_BOX_KEY_ROW_MAX];
 int again = wpe_ai_question_repeat_key();

 WPE_FMT_SHOWN(tail, "%s", "");
 if (!wpe_ai_question_armed())
  return tail;
 if (again) {
  WPE_FMT_SHOWN(tail, AI_BOX_PRESS_AGAIN_FMT, ai_key_name(again));
 } else if (!wpe_ai_question_enter_ok()) {
  WPE_FMT_SHOWN(tail, "%s", AI_BOX_ENTER_LOCKED);
 }
 return tail;
}

/**
 * ai_ask_box_draw - Draw the box: its frame and title, the rows from top, the key row.
 * @box: the one box's box, placed by the owner.
 *
 * What the user gets: a row is on the screen, refreshed, before the box counts it as shown; the key
 * row is drawn after that count, so it says "N lines not shown" for the lines still left and offers
 * the keys that write only when none is.
 *
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY when the screen could not be saved.
 */
static WpeBoxDrawn ai_ask_box_draw(WpeBox *box)
{
 ai_ask_box *s = box->self;
 FENSTER *f = s->f;
 ai_box_frame fr = ai_ask_box_frame(s);
 char keys[AI_BOX_KEY_ROW_MAX], with_note[AI_BOX_KEY_ROW_MAX];
 int j, drawn = 0, unshown;

 if (wpe_box_frame(box, (char *)s->title, f->fb->nr.fb, f->fb->nt.fb, f->fb->ne.fb) != 0)
  return WPE_BOX_NO_MEMORY;
 for (j = 0; j < fr.vis; j++) {
  int attr = 0;
  const char *line = wpe_box_row(s->rows, s->top + j, &attr);

  if (!line) break;
  ai_box_put_row(fr.xa + 1, fr.ya + 1 + j, line, ai_box_row_colour(f, attr));
  drawn++;
 }
 e_refresh();
 wpe_box_painted(s->rows, s->top, drawn);
 unshown = wpe_box_unshown(s->rows, s->spec->section);
 if (!wpe_ai_question_armed()) ai_box_unarmed_row(keys, sizeof keys);
 else if (unshown == 0)        WPE_FMT_SHOWN(keys, "%s", s->spec->hint);
 else                          ai_box_closed_row(keys, sizeof keys, unshown, s->spec);
 ai_box_key_row_compose(with_note, sizeof with_note, keys, ai_box_key_note(), fr.xe - fr.xa - 1);
 ai_box_key_row_say(f, &fr, with_note);
 e_refresh();
 return WPE_BOX_DRAWN;
}

/**
 * ai_ask_box_scroll_to - Show the box from row @top and draw it again where it is.
 * @s: the box, placed; @top: the first row to show.
 *
 * What the user gets: PgUp, PgDn, the arrows, Home and End move what the box shows without
 * the box moving or the screen under it being lost.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn ai_ask_box_scroll_to(ai_ask_box *s, int top)
{
 s->top = top;
 if (s->box.pic) e_close_view((PIC *)s->box.pic, 1);
 s->box.pic = NULL;
 return wpe_box_redraw(&s->box);
}

/**
 * ai_box_click_closes - Was this mouse report a left click on the box's close glyph?
 * @fr: the box; @c: the negative code e_getch returned for the report.
 *
 * What the user gains: the close glyph on the box's title row does what it does
 * on every other dialog of this editor, it cancels, exactly as q and Esc do
 * (e_opt_mouse and e_error resolve a click on that cell to Esc the same way).
 * A click anywhere else is ignored like an unrelated key.  The rest of the
 * press is swallowed so the release does not reach the editor as a click of
 * its own.  Every display reports the buttons down at the press in e_mouse.b.
 *
 * Return: 1 for a click on the close glyph, 0 for anything else.
 */
static int ai_box_click_closes(const ai_box_frame *fr, int c)
{
#if MOUSE
 extern struct mouse e_mouse;
 if (!(e_mouse.b & AI_MOUSE_LEFT)) return 0;
 if (e_mouse.y != fr->ya) return 0;
 if (e_mouse.x != fr->xe - AI_BOX_CLOSE_FROM_RIGHT) return 0;
 if (!e_hold_until_release("a click on the assistant box's close glyph"))
  return 0;
 return 1;
#else
 (void)fr; (void)c;
 return 0;
#endif
}

/**
 * ai_box_key_in - Is this key one of the letters of a list, ignoring case?
 * @c: the key; @list: upper case letters, or NULL.  Return the upper-cased letter, or 0.
 */
static int ai_box_key_in(int c, const char *list)
{
 int uc;

 if (!list || c <= 0 || c > 0xff) return 0;
 uc = e_toupper(c);
 if (uc > 0 && strchr(list, uc)) return uc;
 return 0;
}

/**
 * ai_box_key_decision - What a key pressed on the box decides, if anything.
 * @c: the key; @ask: the question; @unshown: the source lines its gated keys cover that have not been
 * on the screen whole.
 *
 * What the user gets: Esc and the free keys answer at any time; every other key that writes
 * (a letter of accept, and Enter) answers only when what it covers was shown.  A key typed
 * too early answers nothing, and says so in the trace.
 *
 * Return: 13 for Enter, WPE_ESC for Esc, the upper-cased letter for one in accept, AI_BOX_KEY_NONE for
 * a key the box ignores (it stays open, unchanged), AI_BOX_KEY_REFUSED for one that is closed for now.
 */
static int ai_box_key_decision(int c, const WpeBoxAsk *ask, int unshown)
{
 int uc;

 if (c == WPE_ESC) return WPE_ESC;
 if (c == AI_BOX_ENTER || c == '\r' || c == '\n') uc = ask->enter_ignored ? 0 : AI_BOX_ENTER;
 else                                              uc = ai_box_key_in(c, ask->accept);
 if (uc == 0) return AI_BOX_KEY_NONE;
 if (uc != AI_BOX_ENTER && ai_box_key_in(c, ask->free_keys)) return uc;
 if (unshown > 0) return AI_BOX_KEY_REFUSED;
 return uc;
}

/**
 * ai_box_scroll_key - Where a key that only moves the view puts the first row.
 * @c: the key; @top: the first row shown now; @nrows: all rows; @vis: the body rows.
 *
 * What the user gets: PgUp and PgDn a page, Up and Down a row, Home the first page, End the last.  End
 * marks nothing it did not paint: the lines between stay unshown and PgUp reads them.
 *
 * Return: the new first row, or -1 when the key is not a moving key.
 */
static int ai_box_scroll_key(int c, int top, int nrows, int vis)
{
 if (c == BUP) return ai_box_scrolled_top(top, -vis, nrows, vis);
 if (c == BDO) return ai_box_scrolled_top(top, vis, nrows, vis);
 if (c == CUP) return ai_box_scrolled_top(top, -1, nrows, vis);
 if (c == CDO) return ai_box_scrolled_top(top, 1, nrows, vis);
 if (c == POS1) return 0;
 if (c == ENDE) return ai_box_scrolled_top(nrows, 0, nrows, vis);
 return -1;
}

/**
 * ai_box_layout - Lay the rows out for the screen as it is right now and fit the frame to them.
 * @f: the window the box is about; @rows: the rows; @anchor_row: the screen row of the line the box is
 * about, or 0; @content_width: from ai_box_content_width; @fr: receives the frame.
 *
 * What the user gets: the same layout when the box opens and after a resize.  A line longer than the
 * box is wrapped at the new width, so none is ever cut, and the box is as tall as the rows need,
 * up to what the screen allows.
 */
static void ai_box_layout(const FENSTER *f, WpeBoxRows *rows, int anchor_row, int content_width, ai_box_frame *fr)
{
 ai_box_frame_fit(f, anchor_row, 1, content_width, fr);
 wpe_box_wrap(rows, ai_box_text_width(fr));
 ai_box_frame_fit(f, anchor_row, wpe_box_row_count(rows), content_width, fr);
}

/**
 * ai_box_first_top - The first row the box shows when it opens.
 * @rows: the rows; @ask: the question; @fr: the frame.
 *
 * What the user gets: the box opens at the section it asks about (file by file asks one file's diff
 * at its first row), at the last page when the question says so, else at the top.
 */
static int ai_box_first_top(const WpeBoxRows *rows, const WpeBoxAsk *ask, const ai_box_frame *fr)
{
 int nrows = wpe_box_row_count(rows);

 if (ask->at_end) return ai_box_scrolled_top(nrows, 0, nrows, fr->vis);
 if (ask->section != WPE_BOX_ALL)
  return ai_box_scrolled_top(wpe_box_section_first_row(rows, ask->section), 0, nrows, fr->vis);
 return 0;
}

/**
 * ai_ask_box_refresh - Say what size and anchor the box asks for.
 * @box: the one box's box.
 *
 * Called by the owner before every placement.  The first time the box opens at the section it
 * asks about; after that the terminal layer has relaid the windows and repainted the desk under
 * the box, so the anchor follows the hunk's line again, the rows are wrapped at the new width and
 * what was shown stays shown.
 */
static void ai_ask_box_refresh(WpeBox *box)
{
 ai_ask_box *s = box->self;

 if (s->placed) s->ya_pref = ai_box_anchor_after_resize(s->f, s->ya_pref);
 ai_box_layout(s->f, s->rows, s->ya_pref, s->width, &s->fr);
 if (s->placed) s->top = ai_box_scrolled_top(s->top, 0, wpe_box_row_count(s->rows), s->fr.vis);
 else           s->top = ai_box_first_top(s->rows, s->spec, &s->fr);
 s->placed = 1;
 box->place.anchor = WPE_BOX_TOP_CENTRED;
 box->place.y_hint = s->fr.ya;
 box->place.w = s->fr.boxw + 1;
 box->place.h = s->fr.vis + AI_BOX_FRAME_ROWS;
}

/**
 * ai_ask_box_keys_closed - Are the keys that write still closed, for rows not yet shown?
 * @s: the box.
 *
 * What the user gets: the box can tell when a paint has just shown the last row, so a key typed
 * while those rows were being drawn is not taken for an answer.
 */
static int ai_ask_box_keys_closed(const ai_ask_box *s)
{
 return wpe_box_unshown(s->rows, s->spec->section) > 0;
}

/**
 * ai_box_trace_refused - Write that a key was taken for nothing because the rows it covers were not all shown.
 * @ask: the question; @c: the key; @unshown: the lines not shown.
 */
static void ai_box_trace_refused(const WpeBoxAsk *ask, int c, int unshown)
{
 wpe_ai_trace("box %s key=%c refused unshown=%d", ask->what, e_toupper(c), unshown);
}

/**
 * ai_box_answer_of - What the key the user pressed on the box comes to.
 * @fr: the frame; @c: the key (negative for a mouse report); @ask: the question; @rows: its rows.
 *
 * Return: a decision of ai_box_key_decision.  A click on the close glyph is Esc, a click elsewhere
 * is nothing.
 */
static int ai_box_answer_of(const ai_box_frame *fr, int c, const WpeBoxAsk *ask, const WpeBoxRows *rows)
{
 int unshown = wpe_box_unshown(rows, ask->section), decision;

 if (c < 0 && ai_box_click_closes(fr, c)) return WPE_ESC;
 if (c < 0) return AI_BOX_KEY_NONE;
 decision = ai_box_key_decision(c, ask, unshown);
 if (decision == AI_BOX_KEY_REFUSED) ai_box_trace_refused(ask, c, unshown);
 return decision;
}

/**
 * ai_box_answer_is_held_back - Is this answer of a box one that waits for a second of silence?
 * @decision: what ai_box_answer_of decided.
 *
 * Esc, n and q refuse or leave: they cost nothing, and are never held back.
 * Every other answer allows, keeps or applies, and waits.
 */
static int ai_box_answer_is_held_back(int decision)
{
 return decision != WPE_ESC && decision != 'N' && decision != 'Q';
}

/**
 * wpe_ai_box_ask - Show rows in the one box and return the key that answered.
 * @f: the window the box is about; @rows: the rows (laid out here); @title: the caption; @ask: the question.
 *
 * What the user gets: a boxed, scrollable overlay that cuts nothing, takes no key that writes before
 * every line it covers has been on the screen whole, and answers Esc and its free keys at any time.
 * PgUp and PgDn move a page, Up and Down a row, Home and End the ends.  Enter, a key in accept, Esc
 * or a click on the close glyph ends it; any other key is ignored.  Every key is read by the question
 * owner, so a key typed before the box was drawn, and pasted text, are never an answer, and when a
 * paint opens the gate that was closed the keys waiting are dropped again.  A terminal resize lays
 * the box out again for the new screen with what was shown still shown.
 * Return: 13 for Enter, WPE_ESC for Esc and the close glyph, else the upper-cased key; the box that
 * could not be drawn is WPE_AI_BOX_NOT_SHOWN, which is no answer of the user.
 */
int wpe_ai_box_ask(FENSTER *f, WpeBoxRows *rows, const char *title, const WpeBoxAsk *spec)
{
 ai_ask_box s;
 ai_box_frame fr;
 WpeAsk ask = WPE_ASK(spec->what);
 int ret = WPE_ESC, settled_said = 0, was_closed, was_armed, was_enter, had_note;

 wpe_ai_question_opens(NULL);
 memset(&s, 0, sizeof s);
 s.f = f; s.rows = rows; s.title = title; s.spec = spec;
 s.ya_pref = spec->ya_pref;
 s.width = ai_box_content_width(rows, title, spec);
 s.box.what = "the review box";   /* async paints wait for it */
 s.box.self = &s;
 s.box.refresh = ai_ask_box_refresh;
 s.box.draw = ai_ask_box_draw;
 was_closed = ai_ask_box_keys_closed(&s);
 if (wpe_box_open(&s.box) != WPE_BOX_DRAWN)
  return WPE_AI_BOX_NOT_SHOWN;
 wpe_ai_trace("box %s open rows=%d", spec->what, wpe_box_row_count(rows));
 fk_cursor(0);
 for (;;) {
  int c, decision, scrolled, closed = ai_ask_box_keys_closed(&s);

  if (was_closed && !closed) wpe_paint_ask_again(&ask);
  was_closed = closed;
  ai_pane_ask_settle(f, &ask);          /* the box is drawn: what was typed before is no answer */
  if (!settled_said) wpe_ai_trace("box %s settled", spec->what);   /* a key sent after this line is read */
  settled_said = 1;
  was_armed = wpe_ai_question_armed();
  was_enter = wpe_ai_question_enter_ok();
  had_note = wpe_ai_question_repeat_key();
  wpe_ai_question_settled(&ask);       /* a key typed while it was drawn was dropped: say so */
  if (!had_note && wpe_ai_question_repeat_key() && ai_ask_box_scroll_to(&s, s.top) != WPE_BOX_DRAWN)
   break;                  /* the key row says to press it again */
  c = wpe_ai_question_key(&ask);
  if (c == WPE_RESIZE)
   continue;               /* the owner laid the box out again at the new size */
  if (!was_armed && wpe_ai_question_armed())
   wpe_paint_ask_again(&ask);   /* nothing typed before is in front of the answer */
  if ((!was_armed && wpe_ai_question_armed()) || (!was_enter && wpe_ai_question_enter_ok())) {
   if (ai_ask_box_scroll_to(&s, s.top) != WPE_BOX_DRAWN)
    break;                 /* armed: the key row is the box's own now */
  }
  fr = ai_ask_box_frame(&s);
  scrolled = ai_box_scroll_key(c, s.top, wpe_box_row_count(rows), fr.vis);
  if (scrolled >= 0) {
   int unseen = wpe_box_unshown(rows, spec->section);

   if (ai_ask_box_scroll_to(&s, scrolled) != WPE_BOX_DRAWN)
    break;
   if (unseen > 0 && wpe_box_unshown(rows, spec->section) == 0)
   {
    wpe_ai_trace("question last page shown");
    wpe_paint_quiet_restart();   /* its last page is on the screen now: that page has a second of its own */
   }
   continue;
  }
  decision = ai_box_answer_of(&fr, c, spec, rows);
  if (decision == AI_BOX_KEY_NONE)
   wpe_ai_question_not_mine(c);                   /* none of its keys: he is typing */
  if (decision == AI_BOX_KEY_NONE || decision == AI_BOX_KEY_REFUSED) {
   if (was_armed && !wpe_ai_question_armed() && ai_ask_box_scroll_to(&s, s.top) != WPE_BOX_DRAWN)
    break;                 /* the key row says it is unarmed now */
   continue;                                        /* ignore other keys */
  }
  if (ai_box_answer_is_held_back(decision) && !wpe_ai_question_may_answer(c)) {
   if (ai_ask_box_scroll_to(&s, s.top) != WPE_BOX_DRAWN)
    break;                 /* the key row says to press it again in a second */
   continue;
  }
  ret = decision;
  break;
 }
 if (s.box.pic) e_close_view((PIC *)s.box.pic, 1);
 s.box.pic = NULL;
 wpe_box_close(&s.box);
 fk_cursor(1);
 e_cursor(f, 0);
 wpe_ai_trace("box %s answer=%d", spec->what, ret);
 return ret;
}

/* ---- the waiting box: three rows, painted again while the caller waits for something else ----------
   The title, one body row and the key row on the bottom border.  Not a question: it reads no key, the
   caller's wait does.  The caller says the body again each second.  Like the review box it is placed
   and drawn again after a resize by the layout owner, and saves the screen under it and puts it back
   when it closes. */
#define AI_WAIT_BODY_COLS 40    /* the widest body row the box is made for */

struct wpe_ai_wait_box {
 ai_box_frame  fr;               /* the frame the owner's place was asked for */
 WpeBox        box;
 char          title[AI_BOX_KEY_ROW_MAX];
 char          hint[AI_BOX_KEY_ROW_MAX];
 char          body[AI_WAIT_BODY_COLS + 1];
};

/**
 * ai_wait_box_window - The window the waiting box takes its colours from: the one on top now.
 *
 * The box keeps no window of its own: a window can be closed under the wait it voices, so it is asked
 * for each time one is needed.  The desk's first slot is the clipboard, not a window the user sees.
 * Return: the window, or NULL when none is open.
 */
static FENSTER *ai_wait_box_window(void)
{
 if (!WpeEditor || WpeEditor->mxedt < 1) return NULL;
 return WpeEditor->f[WpeEditor->mxedt];
}

/**
 * ai_wait_box_body_paint - Write the body row over the old one, padded so a shorter text leaves nothing of the old.
 * @b: the waiting box, placed.
 *
 * With no window open the row is left as it is: nothing is drawn in colours that are not there.
 */
static void ai_wait_box_body_paint(struct wpe_ai_wait_box *b)
{
 char row[AI_WAIT_BODY_COLS + 1];
 int w = b->box.at.bx_right - b->box.at.bx_left - 1, i;
 FENSTER *f = ai_wait_box_window();

 if (!f) return;
 for (i = 0; i < w && i < AI_WAIT_BODY_COLS; i++) row[i] = i < (int)strlen(b->body) ? b->body[i] : ' ';
 row[i] = '\0';
 e_pr_str(b->box.at.bx_left + 1, b->box.at.bx_top + 1, row, f->fb->nt.fb, 0, 0, 0, 0);
}

/**
 * ai_wait_box_refresh - Say what size the waiting box asks for.
 * @box: the waiting box's box.
 *
 * Called by the owner before every placement, so the box fits the screen as it is now.
 */
static void ai_wait_box_refresh(WpeBox *box)
{
 struct wpe_ai_wait_box *b = box->self;
 int width = AI_WAIT_BODY_COLS;

 if ((int)strlen(b->title) > width) width = (int)strlen(b->title);
 if ((int)strlen(b->hint) > width) width = (int)strlen(b->hint);
 ai_box_frame_fit(NULL, 0, 1, width, &b->fr);     /* placed at the top of the screen: no window is asked */
 box->place.anchor = WPE_BOX_TOP_CENTRED;
 box->place.y_hint = b->fr.ya;
 box->place.w = b->fr.boxw + 1;
 box->place.h = b->fr.vis + AI_BOX_FRAME_ROWS;
}

/**
 * ai_wait_box_draw - Draw the box whole: the frame and title, the body row, the key row.
 * @box: the waiting box's box, placed by the owner.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY when the screen could not be saved.
 */
static WpeBoxDrawn ai_wait_box_draw(WpeBox *box)
{
 struct wpe_ai_wait_box *b = box->self;
 ai_box_frame fr;
 FENSTER *f = ai_wait_box_window();

 if (!f) return WPE_BOX_DRAWN;                    /* the last window closed under the wait: nothing to take colours from */
 if (wpe_box_frame(box, b->title, f->fb->nr.fb, f->fb->nt.fb, f->fb->ne.fb) != 0)
  return WPE_BOX_NO_MEMORY;
 fr.xa = box->at.bx_left;
 fr.ya = box->at.bx_top;
 fr.xe = box->at.bx_right;
 fr.ye = box->at.bx_bottom;
 ai_wait_box_body_paint(b);
 ai_box_key_row_say(f, &fr, b->hint);
 e_refresh();
 return WPE_BOX_DRAWN;
}

/**
 * ai_wait_box_cursor_hidden - Hide the cursor while the box is up, as the owner's own drawing.
 */
static void ai_wait_box_cursor_hidden(void)
{
 wpe_paint_owner_draws(1);
 fk_cursor(0);
 wpe_paint_owner_draws(0);
}

struct wpe_ai_wait_box *wpe_ai_wait_box_open(const char *title, const char *body, const char *hint)
{
 struct wpe_ai_wait_box *b;

 if (!ai_wait_box_window()) {                   /* no window to take colours from: the wait goes on without a box */
  wpe_ai_trace("wait box refused why=no-window");
  return NULL;
 }
 b = calloc(1, sizeof *b);
 if (!b) {
  wpe_ai_trace("wait box refused why=no-memory");
  return NULL;
 }
 WPE_FMT_SHOWN(b->title, "%s", title);
 WPE_FMT_SHOWN(b->hint, "%s", hint);
 WPE_FMT_SHOWN(b->body, "%s", body);
 b->box.what = "the waiting box";   /* async paints wait for it: the box is ours */
 b->box.self = b;
 b->box.refresh = ai_wait_box_refresh;
 b->box.draw = ai_wait_box_draw;
 ai_wait_box_cursor_hidden();
 if (wpe_box_open(&b->box) != WPE_BOX_DRAWN) {
  wpe_ai_trace("wait box refused why=not-drawn");
  fk_cursor(1);
  free(b);
  return NULL;
 }
 return b;
}

/**
 * wpe_ai_wait_box_say - Say the seconds again, in the box's own drawing.
 * @b: the waiting box, or NULL; @body: the body row.
 *
 * The wait that voices this may have begun in a callback (a child's end report, a timer), so what the
 * row writes is bracketed as the box's own drawing and no paint goes round it.
 */
void wpe_ai_wait_box_say(struct wpe_ai_wait_box *b, const char *body)
{
 if (!b) return;
 WPE_FMT_SHOWN(b->body, "%s", body);
 if (!b->box.pic) {                               /* the box is not on the screen: draw it whole */
  wpe_box_redraw(&b->box);
  return;
 }
 wpe_paint_owner_draws(1);
 ai_wait_box_body_paint(b);                       /* the seconds only: the frame stays, nothing flickers */
 e_refresh();
 wpe_paint_owner_draws(0);
}

/**
 * wpe_ai_wait_box_relayout - The caller saw a resize.
 * @b: the waiting box, or NULL.
 *
 * The layout owner has already placed the box again for the new screen and drawn it, over a desk
 * that was drawn again, so there is nothing left for the caller to do.
 */
void wpe_ai_wait_box_relayout(struct wpe_ai_wait_box *b)
{
 (void)b;
}

/**
 * wpe_ai_wait_box_close - Take the box off the screen and show the cursor again.
 * @b: the waiting box, or NULL.
 *
 * What the user gets: the screen under the box is back whole.  The cursor goes back to the window on
 * top now, not to the one the wait began in, which may be gone.
 */
void wpe_ai_wait_box_close(struct wpe_ai_wait_box *b)
{
 FENSTER *f = ai_wait_box_window();

 if (!b) return;
 wpe_paint_owner_draws(1);
 if (b->box.pic) e_close_view((PIC *)b->box.pic, 1);
 b->box.pic = NULL;
 wpe_box_close(&b->box);
 fk_cursor(1);
 if (f) e_cursor(f, 0);
 wpe_paint_owner_draws(0);
 free(b);
}

/**
 * ai_box_rows_from_text - Put the rows a caller built as text into the rows of one box.
 * @rt/@ra/@nrows: the rows and their colours.
 * Return: the rows with one section, or NULL when memory is short.
 */
static WpeBoxRows *ai_box_rows_from_text(char **rt, int *ra, int nrows)
{
 WpeBoxRows *rows = wpe_box_rows_new();
 int sec, k;

 if (!rows) return NULL;
 sec = wpe_box_section(rows, NULL);
 for (k = 0; sec >= 0 && k < nrows; k++) {
  const char *text = rt[k] ? rt[k] : "";

  if (wpe_box_line(rows, sec, text, strlen(text), ra[k]) != 0) sec = -1;
 }
 if (sec < 0) {
  wpe_box_rows_free(rows);
  return NULL;
 }
 return rows;
}

/* ai_diff_box_show_or_lost - Render rows[] (each with its own colour attr) in the one box
   and return the key the reviewer pressed.  The adapter of the review boxes to
   wpe_ai_box_ask: one section, the rows wrapped and never cut; a key in `accept`
   (case-insensitive) or Enter ends it only when every row was shown, except the
   letters of `free_keys`, which never write and answer at any time, like Esc and
   a click on the close glyph.  `free_hint` is the key row's part for those keys
   while the rest is closed.  Returns 13 for Enter, WPE_ESC for Esc and the close
   glyph, else the uppercased key, or WPE_AI_BOX_NOT_SHOWN when the box could not
   be put up (no memory for its rows, or it could not be drawn): that is no
   answer of the reviewer.  ya_pref > 0 is the screen row of the hunk's
   first line, which the caller has scrolled into view: the box then stays inside
   the window f (see ai_box_place_in_window); ya_pref <= 0 opens it under the
   menu bar. */
static int ai_diff_box_show_or_lost(FENSTER *f, char **rt, int *ra, int nrows,
                                    const char *title, const char *hint, const char *free_hint,
                                    const char *accept, const char *free_keys, int ya_pref)
{
 WpeBoxAsk ask = { "diff-box", hint, free_hint, accept, free_keys, ya_pref, 0, WPE_BOX_ALL };
 WpeBoxRows *rows = ai_box_rows_from_text(rt, ra, nrows);
 int ret;

 if (!rows) return WPE_AI_BOX_NOT_SHOWN;   /* no memory: nothing is allowed */
 ret = wpe_ai_box_ask(f, rows, title, &ask);
 wpe_box_rows_free(rows);
 return ret;
}

/* ai_diff_box_show - ai_diff_box_show_or_lost for a question whose caller reads a box that could not
   be put up as the reviewer's Esc: nothing is allowed either way. */
static int ai_diff_box_show(FENSTER *f, char **rt, int *ra, int nrows,
                            const char *title, const char *hint, const char *free_hint,
                            const char *accept, const char *free_keys, int ya_pref)
{
 int key = ai_diff_box_show_or_lost(f, rt, ra, nrows, title, hint, free_hint, accept, free_keys, ya_pref);

 if (key == WPE_AI_BOX_NOT_SHOWN) return WPE_ESC;
 return key;
}

/**
 * ai_slurp_file_whole - Read a whole file with its length and the reason when nothing was read.
 * @path: the file; @len: receives the byte count; @o: receives why nothing was read.
 *
 * What the user gains: a caller that must tell a file that is not there from one the editor refused
 * (a pipe, a folder, a file over the bound) and must know the text holds a NUL byte, which the
 * string alone would cut.  A model that names a pipe, a device or a file over WPE_AI_BEFORE_IMAGE_MAX
 * cannot make the editor wait or fill its memory; the owner refuses it by what it is.  A link is
 * followed once, to the place the caller resolved, which is opened without following another.
 * Return: the malloc'd text, or NULL with @o saying why.
 */
static char *ai_slurp_file_whole(const char *path, size_t *len, WpeReadOutcome *o)
{
 char real[WPE_PATH_SIZE];
 *len = 0;
 memset(o, 0, sizeof *o);
 if (wpe_path_resolve_for_read(path, real, sizeof real) != 0) {
  wpe_read_outcome_errno(o, errno);
  return NULL;
 }
 return wpe_path_read_judged(real, WPE_AI_BEFORE_IMAGE_MAX, WPE_READ_WHOLE_OR_REFUSE, len, o);
}

/**
 * ai_slurp_file - Read a whole file the model named, for the old text of a write or a patch.
 * @path: the file, as the model named it.
 *
 * The write box shows the old text of a file it could not read as empty.
 * Return: the malloc'd text, or NULL when the file is missing or refused.
 */
static char *ai_slurp_file(const char *path)
{
 size_t len;
 WpeReadOutcome o;
 return ai_slurp_file_whole(path, &len, &o);
}

/**
 * ai_hunk_deletes_more_than_it_adds - Does this hunk remove more lines than it
 * puts back?
 * @seg: the change segment about to be reviewed.
 *
 * This is the shape in which code disappears: the model dropped a block instead
 * of rewriting it.  "Apply the rest" stops on one of these, so the user sees the
 * deletion while it is still a proposal rather than discovering the lines gone.
 *
 * Return: 1 when the deletions outnumber the additions, 0 otherwise.
 */
static int ai_hunk_deletes_more_than_it_adds(const wpe_ai_seg *seg)
{
 return seg->an > seg->bn;
}

/**
 * ai_diff_hunk_hint - Write the key line shown under one hunk.
 * @out: buffer for the hint.
 * @n:   its size.
 * @seg: the change segment being shown.
 *
 * A hunk that deletes more than it adds carries its line tally in front of the
 * keys, so a reviewer who pressed "apply the rest" reads why the box came back
 * and how much text would go, before deciding again.
 */
static void ai_diff_hunk_hint(char *out, size_t n, const wpe_ai_seg *seg)
{
 if (!ai_hunk_deletes_more_than_it_adds(seg)) {
  snprintf(out, n, " y apply  n skip  a all  q cancel  PgUp/PgDn ");
  return;
 }
 snprintf(out, n, " deletes %d adds %d:  y apply  n skip  a all  q cancel  PgUp/PgDn ",
          seg->an, seg->bn);
}

/**
 * ai_review_caption - How the hunk review box is captioned.
 * @title: the box title, or NULL for the Edit review's numbered
 *         " Proposed change n/total ".
 * @hint:  the key line under the box, or NULL for the Edit review's keys
 *         (y/n/a/q, with the deletion tally when a hunk removes more than it adds).
 *
 * The Edit review numbers its hunks; a review that is by nature one hunk, the
 * completion at the cursor, names what the hunk is instead, so the user reads
 * "Proposed completion" and not "change 1/1".
 */
typedef struct {
 const char *title;
 const char *hint;
} ai_review_caption;

/**
 * ai_review_title - Write the title of the hunk being reviewed.
 * @out/@n: the buffer; @caption: the review's caption, NULL for the Edit default;
 * @hunk/@total: this hunk's place among the review's hunks.
 */
static void ai_review_title(char *out, size_t n, const ai_review_caption *caption,
                            int hunk, int total)
{
 if (caption && caption->title) {
  snprintf(out, n, "%s", caption->title);
  return;
 }
 snprintf(out, n, " Proposed change %d/%d ", hunk, total);
}

/**
 * ai_review_hint - Write the key line shown under the hunk being reviewed.
 * @out/@n: the buffer; @caption: the review's caption, NULL for the Edit default;
 * @seg: the hunk, whose line tally the Edit default may mention.
 */
static void ai_review_hint(char *out, size_t n, const ai_review_caption *caption,
                           const wpe_ai_seg *seg)
{
 if (caption && caption->hint) {
  snprintf(out, n, "%s", caption->hint);
  return;
 }
 ai_diff_hunk_hint(out, n, seg);
}

/**
 * ai_diff_context_lines - How many unchanged lines of a neighbouring segment to show.
 * @segs/@nseg: the review's segments; @j: the neighbour's index (may be out of range).
 *
 * Return: up to AI_DIFF_CTX lines when @j is a kept-lines segment, else 0, so
 * a hunk at the very start or end of the file simply has no context on that
 * side instead of reading past the segment array.
 */
static int ai_diff_context_lines(const wpe_ai_seg *segs, int nseg, int j)
{
 if (j < 0 || j >= nseg)
  return 0;
 if (segs[j].is_change)
  return 0;
 if (segs[j].an < AI_DIFF_CTX)
  return segs[j].an;
 return AI_DIFF_CTX;
}

/**
 * ai_hunk_old_start - The line, in the file as it is now, where a hunk begins.
 * @segs: the review's segments; @i: the hunk's index.
 *
 * Return: the 1-based line; one past the last line for an insertion at the end.
 */
static int ai_hunk_old_start(const wpe_ai_seg *segs, int i)
{
 int j, line = 1;
 for (j = 0; j < i; j++) line += segs[j].an;
 return line;
}

/**
 * ai_scroll_line_into_view - Bring a line of the file on screen, cursor on it.
 * @f: the window; @line: the 1-based line.
 *
 * What the user gains: the hunk about to be reviewed is visible in the file
 * before its box opens, however far from the cursor the model's change is.
 * The cursor moves to the line and keeps its column (clamped to the line's
 * length), and the window scrolls exactly as it does for Search and Goto Line:
 * the editor's one scroll-into-view path, e_cursor, so the view behaves as the
 * user already knows it.  A line past the end of the file lands on the last
 * line.  The status row is repainted so it names the line the cursor is on:
 * the review runs outside the key loop, which is what normally repaints it.
 */
static void ai_scroll_line_into_view(FENSTER *f, int line)
{
 BUFFER *b = e_window_text(f);
 int y = line - 1;
 if (y > b->mxlines - 1) y = b->mxlines - 1;
 if (y < 0) y = 0;
 e_buffer_cursor_set(b, y, b->b.x);
 e_cursor(f, 1);
 e_zlsplt(f);
}

/**
 * ai_line_screen_row - The screen row a line of the file is drawn on.
 * @f: the window; @line: the 1-based line, already scrolled into view.
 *
 * Return: the row inside the window's text area, clamped to it.
 */
static int ai_line_screen_row(const FENSTER *f, int line)
{
 int row = f->a.y + (line - 1) - e_window_screen(f)->c.y + 1;
 if (row < ai_window_first_row(f)) row = ai_window_first_row(f);
 if (row > ai_window_last_row(f)) row = ai_window_last_row(f);
 return row;
}

/* The hunk box's keys: y and a write, so they wait for the hunk to be shown; n and q write nothing and
   answer at any time, with Esc. */
#define AI_REVIEW_KEYS      "YNAQ"
#define AI_REVIEW_FREE_KEYS "NQ"
#define AI_REVIEW_FREE_HINT " n skip  q cancel  Esc "

/**
 * ai_review_hunk_in_place - Open the hunk box next to the lines it changes.
 * @f: the window; @segs/@i: the review's segments and this hunk's index;
 * @rt/@ra/@nrows: the box rows and their colours; @title/@hint: its caption.
 *
 * What the user gains: the file scrolls to the hunk's first line first, so the
 * old text is in view, and the box opens one row below that line inside the
 * window (above when there is no room), never on the status row or over the
 * pane.  The file still shows the OLD text while the box is up, so the line is
 * counted in old-file lines.
 *
 * Return: the key the reviewer pressed, as ai_diff_box_show reports it.
 */
static int ai_review_hunk_in_place(FENSTER *f, const wpe_ai_seg *segs, int i,
                                   char **rt, int *ra, int nrows,
                                   const char *title, const char *hint)
{
 int line = ai_hunk_old_start(segs, i);
 int row;
 ai_scroll_line_into_view(f, line);
 row = ai_line_screen_row(f, line);
 return ai_diff_box_show(f, rt, ra, nrows, title, hint, AI_REVIEW_FREE_HINT, AI_REVIEW_KEYS,
                         AI_REVIEW_FREE_KEYS, row);
}

/* ai_diff_review_hunk - Show one proposed hunk in the colored diff box and read
   the reviewer's decision: 'Y' apply, 'N' skip, 'A' apply the rest, 'Q'/Esc
   cancel.  Deleted lines are red, added lines green, context normal.  The
   caption names the review (NULL: the Edit review's numbered hunks). */
static int ai_diff_review_hunk(FENSTER *f, wpe_ai_seg *segs, int nseg,
                               int i, int hunk, int total,
                               const ai_review_caption *caption)
{
 int red = f->fb->db.fb, green = f->fb->dy.fb, ctx = f->fb->nt.fb;
 int pc = ai_diff_context_lines(segs, nseg, i - 1);
 int nc = ai_diff_context_lines(segs, nseg, i + 1);
 int nrows = pc + segs[i].an + segs[i].bn + nc;
 char **rt;
 int   *ra;
 int    idx = 0, k, key, ret;
 char   title[80], hint[80];

 if (nrows <= 0) return 'Y';                    /* nothing to show -> accept */
 rt = malloc((size_t)nrows * sizeof *rt);
 ra = malloc((size_t)nrows * sizeof *ra);
 if (!rt || !ra) { free(rt); free(ra); return 'Q'; }

 { int j, newstart = 1, ln;
   for (j = 0; j < i; j++) newstart += segs[j].is_change ? segs[j].bn : segs[j].an;
   ln = newstart - pc;                          /* context above the change */
   if (pc) {
    for (k = segs[i-1].an - pc; k < segs[i-1].an; k++)
     { rt[idx] = ai_diff_fmt_n(ln++, ' ', segs[i-1].a[k]); ra[idx++] = ctx; }
   }
   for (k = 0; k < segs[i].an; k++)              /* deleted: no new-file number */
    { rt[idx] = ai_diff_fmt_n(0, '-', segs[i].a[k]); ra[idx++] = red; }
   ln = newstart;
   for (k = 0; k < segs[i].bn; k++)              /* added: numbered in the new file */
    { rt[idx] = ai_diff_fmt_n(ln++, '+', segs[i].b[k]); ra[idx++] = green; }
   ln = newstart + segs[i].bn;                   /* context below the change */
   for (k = 0; nc && k < nc; k++)
    { rt[idx] = ai_diff_fmt_n(ln++, ' ', segs[i+1].a[k]); ra[idx++] = ctx; }
 }

 ai_review_title(title, sizeof title, caption, hunk, total);
 ai_review_hint(hint, sizeof hint, caption, &segs[i]);
 key = ai_review_hunk_in_place(f, segs, i, rt, ra, nrows, title, hint);
 if (key == 13 || key == 'Y')      ret = 'Y';
 else if (key == 'N')              ret = 'N';
 else if (key == 'A')              ret = 'A';
 else                              ret = 'Q';   /* 'Q' / Esc / closed */
 for (k = 0; k < nrows; k++) free(rt[k]);
 free(rt); free(ra);
 return ret;
}

/* Mark in a box's gutter for a file the assistant would write outside the
   workspace; the row says so in words too, and the pane repeats it when the
   file is written.  Shared by the Multi-file plan's approval box and the
   agent's write box so the user learns one sign. */
#define AI_PLAN_OUTSIDE_MARK "!"
#define AI_PLAN_OUTSIDE_WORD "outside the workspace"
/* The same mark, for a file inside the workspace that git, the editor or the
   hosted engine runs or obeys (a hook, git's config, xwperc, the project
   instructions, the engine's project settings): the words say why it asks. */
#define AI_PROTECTED_WORD "changes how git, the editor or the engine runs code"
/* The reason for a write into a folder of the editor's own (the scope judge's
   WPE_SCOPE_OWN_PLACE): nothing there runs as code, but the review does not
   show a change in it. */
#define AI_OWN_PLACE_WORD "writes into the editor's own folders (its sessions, checkpoints, run records and approved commands)"
/* The words for a name too long to be placed, which the scope judge still
   calls outside: the write owner refuses it, so the write box says so instead
   of calling it a place beyond the workspace (ai_outside_word). */
#define AI_TOO_LONG_WORD "name too long, nothing will be written"

/* What a write box marks on its first row. */
#define AI_WRITE_MARK_NONE      0   /* an ordinary file inside the workspace */
#define AI_WRITE_MARK_OUTSIDE   1   /* beyond the workspace                  */
#define AI_WRITE_MARK_PROTECTED 2   /* inside, but a file that runs code     */
#define AI_WRITE_MARK_OWN_PLACE 3   /* inside, in a folder of the editor's   */

/* What else a write box warns of, as bits: it joins the box's mark, and a box
   with any warning takes only "y" as yes. */
#define AI_WRITE_WARN_LINKED    1u  /* a file with several names on disk     */
#define AI_WRITE_WARN_REPLACED  2u  /* the open window's file was replaced   */
#define AI_WRITE_WARN_CHANGED   4u  /* the open window's file was changed, or
                                       replaced: the judge cannot tell which */
/* The most rows the warnings of one box take: each has three. */
#define AI_WRITE_WARN_ROWS      6

/* The Multi-file edit (Alt-A f) has one name wherever the user meets it: the
   menu row, the prompt, every pane line and the approval box's title all say
   "Multi-file edit", so a line in the pane is read as belonging to the action
   the menu offered and not to some other "plan". */
#define AI_MULTIFILE_NAME   "Multi-file edit"
#define AI_MULTIFILE_PREFIX "[" AI_MULTIFILE_NAME "]"

/* Room for a folder the user may grant (a place that does not fit is not offered). */
#define AI_LANDING_PLACE_MAX  1200

/**
 * ai_landing_clause - Say where a file really goes when a link on its path leads elsewhere.
 * @f: the window the pane belongs to; @path: the file, as the model named it.
 *
 * The box and the pane name the path the way the model wrote it, so a write
 * to "vendor/x.c" through a link to another project reads as that and not as
 * a surprise; this clause adds the place the bytes will go, so the user can
 * judge it.  The place is held whole however long it is.
 * Return: " (lands at <place>)" in memory of its own (free it), or NULL when
 * the path names the place itself (or memory is short).
 */
static char *ai_landing_clause(FENSTER *f, const char *path)
{
 char real[WPE_PATH_RESOLVED_MAX];

 wpe_ai_path_real(f, path, real, sizeof real);
 if (!real[0]) return NULL;
 return wpe_fmt_dup(" (lands at %s)", real);
}

/* A marked write box carries two more rows: the mark, and the real place when
   a link makes it differ from the name. */
#define AI_DIFF_OUTSIDE_ROWS 2

/**
 * ai_outside_word - The words of a write box for a path the scope judge calls outside.
 * @path: the file, as the model named it.
 *
 * What the user gets: a name that is only too long to be placed is told as
 * that, with the true result (nothing is written), not as a place beyond the
 * workspace.  Only the words change; the judge's answer and every decision
 * after it stay as they are.  Only for a write box whose write goes through
 * the write owner, which refuses exactly the names the judge cannot make
 * absolute (wpe_path_look_write); a hosted write box never shows such a name,
 * because host_write_place refuses a place it cannot form before the box
 * opens.  A Multi-file edit opens such a name in a
 * window and a read tool lists or reads it relative to the working folder, so
 * it may well land beyond the workspace: their words stay "outside the
 * workspace".
 * Return: AI_TOO_LONG_WORD or AI_PLAN_OUTSIDE_WORD.
 */
static const char *ai_outside_word(const char *path)
{
 if (wpe_ai_scope_unplaced_too_long(path)) return AI_TOO_LONG_WORD;
 return AI_PLAN_OUTSIDE_WORD;
}

/**
 * ai_write_mark_word - The words a marked write box opens with.
 * @mark: AI_WRITE_MARK_OUTSIDE, AI_WRITE_MARK_PROTECTED or AI_WRITE_MARK_OWN_PLACE;
 * @path: the file, as the model named it.
 * Return: "outside the workspace" (or "name too long" for a name that cannot be placed), or why a
 * protected file or a folder of the editor's asks.
 */
static const char *ai_write_mark_word(int mark, const char *path)
{
 if (mark == AI_WRITE_MARK_PROTECTED) return AI_PROTECTED_WORD;
 if (mark == AI_WRITE_MARK_OWN_PLACE) return AI_OWN_PLACE_WORD;
 return ai_outside_word(path);
}

/** How a question was answered.  LOST is no answer of the user: the question could not be put. */
enum ai_answer { AI_ANSWER_NO = 0, AI_ANSWER_YES = 1, AI_ANSWER_LOST = 2 };

/* What the pane says when a write box could not be put up although it had its rows. */
#define AI_WRITE_BOX_NOT_SHOWN_LINE "[agent] not written: the change could not be shown"
/* The write box's caption when the file's name could not be put in it, and its key row. */
#define AI_WRITE_BOX_TITLE_PLAIN " Write file ? "
/* The word the editor's own write puts first in its box's title. */
#define AI_WRITE_BOX_VERB "Write"
#define AI_WRITE_BOX_HINT        " y allow  n / Esc deny  PgUp/PgDn "
/* Test-only seams of the write box (we_testseam.h), without effect in a
   user's session: ai-write-box-no-rows (the rows of a write box cannot be
   made, as when memory runs out), ai-diff-row-lost (one row of a write box
   is lost, as when the memory for it runs out), ai-diff-no-segments (the
   diff of a write box cannot be made, as when memory runs out inside the
   diff) and ai-write-box-not-drawn (a write box cannot be drawn, as when
   its window cannot be made). */
/* What the pane says when a write was refused for want of memory to show it. */
#define AI_WRITE_BOX_NO_MEMORY_LINE "[agent] not written: no memory left to show the change"

/**
 * ai_write_box_segments - The diff of a write box's two texts.
 * @old_text/@new_text: the two texts; @segs: receives the segments (freed by wpe_ai_segs_free).
 *
 * Return: the segment count.  Under the test hook the diff comes back empty although the texts
 * differ, the way a diff that ran out of memory does.
 */
static int ai_write_box_segments(const char *old_text, const char *new_text, wpe_ai_seg **segs)
{
 int n = wpe_ai_diff_segments(old_text, new_text, segs);

 if (wpe_test_fault_count(WPE_TEST_FAULT_AI_DIFF_NO_SEGMENTS) == 0) return n;
 wpe_ai_segs_free(*segs, n);
 *segs = NULL;
 return 0;
}

/**
 * ai_write_box_alloc - Make the arrays that hold a write box's rows and their colours.
 * @cap: how many rows; @rt/@ra: receive the arrays.
 * Return: 0, or -1 when memory is short (nothing is left allocated).
 */
static int ai_write_box_alloc(int cap, char ***rt, int **ra)
{
 *rt = NULL;
 *ra = NULL;
 if (wpe_test_fault_count(WPE_TEST_FAULT_AI_WRITE_BOX_NO_ROWS) != 0) return -1;
 *rt = malloc((size_t)cap * sizeof **rt);
 *ra = malloc((size_t)cap * sizeof **ra);
 if (*rt && *ra) return 0;
 free(*rt);
 free(*ra);
 *rt = NULL;
 *ra = NULL;
 return -1;
}

/**
 * ai_write_box_no_memory - Refuse a write whose box cannot be built, and say so.
 * @f: the window the pane belongs to; @path: the file; @segs/@nseg: the diff, freed here.
 *
 * What the user gets: a write the editor has no room to show is never allowed unseen.  The file is
 * left as it was and the pane says why.
 * Return: AI_ANSWER_LOST: nobody was asked, so it is not the user's no.
 */
static enum ai_answer ai_write_box_no_memory(FENSTER *f, const char *path, wpe_ai_seg *segs, int nseg)
{
 wpe_ai_segs_free(segs, nseg);
 ai_pane(f, AI_WRITE_BOX_NO_MEMORY_LINE, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("agent write box has no memory %s", path ? path : "file");
 return AI_ANSWER_LOST;
}

/* The rows of a preview box as they are built: the text, the colour of each
   row, how many there are, how many there is room for, and whether a row was
   lost on the way.  Carried as one thing so the emitters below take the sink
   and the segment they are rendering rather than four parallel arguments that
   must be kept in step by hand. */
typedef struct {
 char **text;
 int   *attr;
 int    n;
 int    cap;
 int    lost;     /* a row could not be built: the box must answer deny */
} ai_diff_rows;

/**
 * ai_diff_add_row - Put one finished row, in the box's warning colour, in a write box.
 * @rows: the box rows; @text: the row, in memory the rows then own (NULL when
 * there was no memory: no row is added); @attr: its colour.
 *
 * The one place a write box's rows are taken in.  A row's text is whole,
 * however long its path: the box wraps it, nothing is cut here.
 *
 * A row that could not be built is recorded as lost, not dropped in silence:
 * a box that shows a diff without the mark that says where the bytes go is a
 * box the user cannot judge, so the write is denied instead.
 */
static void ai_diff_add_row(ai_diff_rows *rows, char *text, int attr)
{
 if (wpe_test_fault_count(WPE_TEST_FAULT_AI_DIFF_ROW_LOST) != 0 && !rows->lost) {
  free(text); rows->lost = 1; return;      /* the hook loses the first row only */
 }
 if (!text) { rows->lost = 1; return; }
 if (rows->n >= rows->cap) { free(text); rows->lost = 1; return; }
 rows->text[rows->n] = text;
 rows->attr[rows->n] = attr;
 rows->n++;
}

/**
 * ai_diff_add_mark_row - Put the box's mark at the top of a write box.
 * @rows: the box rows; @path: the file, as the model named it; @attr: the
 * deletion colour; @mark: AI_WRITE_MARK_OUTSIDE, AI_WRITE_MARK_PROTECTED or
 * AI_WRITE_MARK_OWN_PLACE.
 *
 * The first thing the user reads in the box is "! outside the workspace:
 * <path>", or "! changes how git, the editor or the engine runs code:
 * <path>", in the colour of a deletion, so a write that reaches beyond the
 * project, or one that plants something another program will run, is seen
 * as such before the diff below it is judged.  The words come before the
 * path so they stay on screen when the path is too long for the box.  When a
 * link on the path leads elsewhere, the place the bytes will really go has a
 * row of its own below it, so a long path never pushes it off the edge of
 * the box.
 */
static void ai_diff_add_mark_row(FENSTER *f, ai_diff_rows *rows,
                                 const char *path, int attr, int mark)
{
 char *clause = ai_landing_clause(f, path);

 ai_diff_add_row(rows,
                 wpe_fmt_dup("%s %s: %s", AI_PLAN_OUTSIDE_MARK, ai_write_mark_word(mark, path), path), attr);
 if (clause) ai_diff_add_row(rows, wpe_fmt_dup("  %s", clause + 1), attr);   /* the clause starts with a space */
 free(clause);
}

/* The write box's keys: y writes, so it waits for the whole diff to be shown; n and Esc never do. */
#define AI_WRITE_BOX_FREE_KEYS "N"
#define AI_WRITE_BOX_FREE_HINT " n / Esc deny "

/**
 * ai_write_box_show - Put a write box's rows on the screen and read the reviewer's key.
 * @f: the window; @rt/@ra/@nrows: the rows and their colours; @title: the box's caption.
 * Return: the key, or WPE_AI_BOX_NOT_SHOWN when the box could not be drawn (under the test hook
 * it never is), which is no answer of the reviewer.
 */
static int ai_write_box_show(FENSTER *f, char **rt, int *ra, int nrows, const char *title)
{
 if (wpe_test_fault_count(WPE_TEST_FAULT_AI_WRITE_BOX_NOT_DRAWN) != 0) return WPE_AI_BOX_NOT_SHOWN;
 return ai_diff_box_show_or_lost(f, rt, ra, nrows, title, AI_WRITE_BOX_HINT,
                                 AI_WRITE_BOX_FREE_HINT, "YN", AI_WRITE_BOX_FREE_KEYS, -1);
}

/**
 * ai_write_box_allows - Does the key that closed a write box mean yes?
 * @warn: the box's warnings (AI_WRITE_WARN_*); @key: what ai_diff_box_show returned.
 * Return: 1 to allow.  "y" always does; Enter does too, except for a box
 * that carries a warning.
 *
 * What the user gets: a stray Enter never says yes to a write that changes a
 * file reachable by other names, or the file that took a name under an open
 * window.  Enter still allows the ordinary boxes.
 */
static int ai_write_box_allows(unsigned warn, int key)
{
 if (key == 'Y') return 1;
 if (warn != 0) return 0;
 return key == 13;
}

/**
 * ai_diff_add_path_row - Put the whole path on a row of its own.
 * @rows: the box rows; @path: the file, as the model named it; @attr: the colour.
 *
 * Two files in different folders that share a name are told apart only by
 * their path, and a path kept in a sentence or a title is cut at the end of
 * the box; on a row of its own it is read whole.
 */
static void ai_diff_add_path_row(ai_diff_rows *rows, const char *path, int attr)
{
 ai_diff_add_row(rows, wpe_fmt_dup("  %s", path), attr);
}

/**
 * ai_diff_add_linked_rows - The warning for a file with several names.
 * @rows: the box rows; @path: the file; @attr: the colour; @links: how many names it has.
 *
 * "! This file has 3 names on disk; one may lie outside the workspace.", the
 * full path, and "Writing changes all of them. Allow? (y/n)".  The count is
 * fixed text at the start of the row, so no path can push it off the box.
 */
static void ai_diff_add_linked_rows(ai_diff_rows *rows, const char *path, int attr,
                                    unsigned long links)
{
 ai_diff_add_row(rows,
                 wpe_fmt_dup("%s This file has %lu names on disk; one may lie outside the workspace.",
                             AI_PLAN_OUTSIDE_MARK, links), attr);
 ai_diff_add_path_row(rows, path, attr);
 ai_diff_add_row(rows, wpe_fmt_dup("  Writing changes all of them. Allow? (y/n)"), attr);
}

/**
 * ai_diff_add_replaced_rows - The warning for a file replaced under its window.
 * @rows: the box rows; @path: the file; @attr: the colour; @unsure: the judge
 * could not tell whether the file is another one or the same one touched.
 *
 * "! t.c was replaced on disk since this window read it;", the full path and
 * "the text goes into the file now there, as a copy. Allow? (y/n)".  When the
 * judge cannot tell, the first row says "was changed or replaced since this
 * window read it;" instead: the box claims only what is known.
 */
static void ai_diff_add_replaced_rows(ai_diff_rows *rows, const char *path, int attr,
                                      int unsure)
{
 const char *slash = strrchr(path, '/');
 const char *base = (slash && slash[1]) ? slash + 1 : path;
 if (unsure)
  ai_diff_add_row(rows,
                  wpe_fmt_dup("%s %s was changed or replaced since this window read it;",
                              AI_PLAN_OUTSIDE_MARK, base), attr);
 else
  ai_diff_add_row(rows,
                  wpe_fmt_dup("%s %s was replaced on disk since this window read it;",
                              AI_PLAN_OUTSIDE_MARK, base), attr);
 ai_diff_add_path_row(rows, path, attr);
 ai_diff_add_row(rows,
                 wpe_fmt_dup("  the text goes into the file now there, as a copy. Allow? (y/n)"), attr);
}

/**
 * ai_diff_add_marks - Put the box's mark and warnings at the top of a write box.
 * @f: the window; @rows: the box rows; @path: the file; @attr:
 * the deletion colour; @mark: the box's mark; @warn: its warnings
 * (AI_WRITE_WARN_*); @links: the names of the file, for the linked warning.
 *
 * A file that is both replaced and linked shows both warnings in the one box.
 */
static void ai_diff_add_marks(FENSTER *f, ai_diff_rows *rows, const char *path,
                              int attr, int mark, unsigned warn, unsigned long links)
{
 if (mark != AI_WRITE_MARK_NONE)
  ai_diff_add_mark_row(f, rows, path, attr, mark);
 if (warn & AI_WRITE_WARN_LINKED)
  ai_diff_add_linked_rows(rows, path, attr, links);
 if (warn & AI_WRITE_WARN_REPLACED)
  ai_diff_add_replaced_rows(rows, path, attr, 0);
 if (warn & AI_WRITE_WARN_CHANGED)
  ai_diff_add_replaced_rows(rows, path, attr, 1);
}

/**
 * ai_diff_emit_change - Render one changed segment: the old lines, then the new.
 * @rows: the sink; @seg: the segment; @nl: the running new-file line number,
 * advanced past every line this adds to the new file; @red/@green: the colours.
 *
 * A deleted line carries no new-file number, because it is not in the new file
 * to be numbered; an added line takes the next one.  That is why the counter is
 * passed by pointer and only the additions move it.
 */
static void ai_diff_emit_change(ai_diff_rows *rows, const wpe_ai_seg *seg,
                                int *nl, int red, int green)
{
 int k;
 for (k = 0; k < seg->an; k++)
  ai_diff_add_row(rows, ai_diff_fmt_n(0, '-', seg->a[k]), red);
 for (k = 0; k < seg->bn; k++)
  ai_diff_add_row(rows, ai_diff_fmt_n((*nl)++, '+', seg->b[k]), green);
}

/**
 * ai_diff_emit_context - Render one unchanged segment, collapsing a long run.
 * @rows: the sink; @seg: the segment; @head: context lines to keep after a
 * change; @tail: lines to keep before the next one; @nl: the running new-file
 * line number; @ctx: the colour.
 *
 * A long unchanged run is what makes a preview unreadable, so only the lines
 * next to a change are kept and the rest become one "..." row.  The hidden
 * lines still advance the line number, so every number the user reads is the
 * line that text really has in the new file.
 */
static void ai_diff_emit_context(ai_diff_rows *rows, const wpe_ai_seg *seg,
                                 int head, int tail, int *nl, int ctx)
{
 int an = seg->an, k;

 if (an <= head + tail) {
  for (k = 0; k < an; k++)
   ai_diff_add_row(rows, ai_diff_fmt_n((*nl)++, ' ', seg->a[k]), ctx);
  return;
 }
 for (k = 0; k < head; k++)
  ai_diff_add_row(rows, ai_diff_fmt_n((*nl)++, ' ', seg->a[k]), ctx);
 ai_diff_add_row(rows, ai_diff_fmt_n(0, ' ', "..."), ctx);
 *nl += an - head - tail;
 for (k = an - tail; k < an; k++)
  ai_diff_add_row(rows, ai_diff_fmt_n((*nl)++, ' ', seg->a[k]), ctx);
}

/* ai_diff_confirm_write - Preview what a write of `path` would do to it
   as a colored diff (new file: all-green additions; overwrite: a real diff with
   context) and ask a single allow/deny.  So the user SEES the change before it
   lands, instead of approving a blind "write_file x (N bytes)".  `verb` names the
   write in the box's title ("Write" for the editor's own write_file, the engine's
   tool name for a hosted one).  Returns AI_ANSWER_YES to allow, AI_ANSWER_NO when
   the user said no, AI_ANSWER_LOST when the box could not be put up (no memory for
   its rows, a row lost, no diff for two texts that differ, the box not drawn): that
   is nobody's answer, and the caller must not call it the user's no.
   Long unchanged runs collapse to a few context lines.
   `mark` other than AI_WRITE_MARK_NONE says the file lies outside the
   workspace, or is a protected file inside it: the box then opens even for an
   unchanged file and its first row carries the mark and the reason.  `warn`
   (AI_WRITE_WARN_LINKED, AI_WRITE_WARN_REPLACED, AI_WRITE_WARN_CHANGED) adds the warnings of a file
   with several names (`links` is how many) and of a file replaced under its
   window, each with the full path on a row of its own, and then only "y"
   allows: Enter does not.  `old_unknown` says the file's old text is not known: the file is not
   there yet (creating it is a change the user is asked about) or it is there and could not be
   read.  The box then opens even for an empty text.  This is the one box under ask. */
static enum ai_answer ai_diff_confirm_write(FENSTER *f, const char *verb, const char *path,
                                            const char *oldtext, const char *newtext,
                                            int mark, unsigned warn, unsigned long links, int old_unknown)
{
 int marked = (mark != AI_WRITE_MARK_NONE || warn != 0);
 int red = f->fb->db.fb, green = f->fb->dy.fb, ctx = f->fb->nt.fb;
 wpe_ai_seg *segs;
 const char *old_text = oldtext ? oldtext : "", *new_text = newtext ? newtext : "";
 int nseg = ai_write_box_segments(old_text, new_text, &segs);
 int i, k, cap = 0, nrows = 0, key;
 int nl, head, tail;
 char **rt = NULL;
 int   *ra = NULL;
 ai_diff_rows rows;
 char  *title;
 const char *shown, *name;

 for (i = 0; i < nseg; i++)            /* upper bound on the rows we may emit */
  cap += segs[i].an + segs[i].bn + 1;
 if (cap <= 0 && strcmp(old_text, new_text) != 0) {   /* two texts that differ and no diff of them */
  wpe_ai_segs_free(segs, nseg);
  ai_pane(f, AI_WRITE_BOX_NO_MEMORY_LINE, AI_ROLE_MACHINERY, 0);
  wpe_ai_trace("agent write box has no diff %s", path ? path : "file");
  return AI_ANSWER_LOST;
 }
 if (cap <= 0 && !marked && !old_unknown) { wpe_ai_segs_free(segs, nseg); return AI_ANSWER_YES; }   /* no change to a file that is there -> allow */
 cap += AI_DIFF_OUTSIDE_ROWS + AI_WRITE_WARN_ROWS;
 if (ai_write_box_alloc(cap, &rt, &ra) != 0) return ai_write_box_no_memory(f, path, segs, nseg);
 name = path;
 if (!name) name = "file";

 rows.text = rt; rows.attr = ra; rows.n = 0; rows.cap = cap; rows.lost = 0;
 if (marked) ai_diff_add_marks(f, &rows, name, red, mark, warn, links);
 else ai_diff_add_path_row(&rows, name, ctx);   /* the title is only as wide as the box: the whole path is a row */

 nrows = rows.n;
 nl = 1;                                         /* running new-file line number */
 for (i = 0; i < nseg; i++) {
  if (segs[i].is_change) {
   ai_diff_emit_change(&rows, &segs[i], &nl, red, green);
   continue;
  }
  /* Context lines are kept next to a change and collapsed in between, so the
     head is there only after a change and the tail only before the next. */
  head = (i > 0) ? AI_DIFF_CTX : 0;
  tail = (i + 1 < nseg) ? AI_DIFF_CTX : 0;
  ai_diff_emit_context(&rows, &segs[i], head, tail, &nl, ctx);
 }
 nrows = rows.n;
 if (rows.lost) {
  /* A row was lost to allocation failure: deny and say so. */
  wpe_ai_segs_free(segs, nseg);
  for (k = 0; k < nrows; k++) free(rt[k]);
  free(rt); free(ra);
  ai_pane(f, "[agent] not written: a row of the diff could not be built", AI_ROLE_MACHINERY, 0);
  wpe_ai_trace("agent write box lost a row %s", path ? path : "file");
  return AI_ANSWER_LOST;
 }
 title = wpe_fmt_dup(" %s %s ? ", verb, name);
 shown = title;
 if (!shown) shown = AI_WRITE_BOX_TITLE_PLAIN;
 wpe_ai_mock_hold("write");
 key = ai_write_box_show(f, rt, ra, nrows, shown);
 free(title);
 for (k = 0; k < nrows; k++) free(rt[k]);
 free(rt); free(ra);
 wpe_ai_segs_free(segs, nseg);
 if (key == WPE_AI_BOX_NOT_SHOWN) {
  ai_pane(f, AI_WRITE_BOX_NOT_SHOWN_LINE, AI_ROLE_MACHINERY, 0);
  wpe_ai_trace("agent write box not shown %s", path ? path : "file");
  return AI_ANSWER_LOST;
 }
 if (ai_write_box_allows(warn, key)) return AI_ANSWER_YES;
 return AI_ANSWER_NO;
}

/**
 * ai_cursor_to_first_accepted - Park the cursor where the first accepted hunk lands.
 * @f: the window; @segs/@nseg: the review's segments; @acc: which were accepted.
 *
 * What the user gains: when the review ends, the first change they said yes to
 * is on screen with the cursor on its first line, column kept, instead of the
 * view resting wherever the last hunk was reviewed.  Every segment before that
 * hunk keeps its old lines, so its line is the same in the old and the new
 * file; the whole-buffer swap that follows keeps the cursor's row and column,
 * clamped to the new text.  Nothing moves when no hunk was accepted.
 */
static void ai_cursor_to_first_accepted(FENSTER *f, const wpe_ai_seg *segs, int nseg,
                                        const int *acc)
{
 int i, line = 1;
 for (i = 0; i < nseg; i++) {
  if (segs[i].is_change && acc[i]) break;
  line += segs[i].an;
 }
 if (i >= nseg) return;
 ai_scroll_line_into_view(f, line);
}

/**
 * ai_hunk_count_changes - How many hunks the review will offer.
 * @segs/@nseg: the diff's segments.
 *
 * The user is told "hunk 2 of 5", so the total has to be known before the
 * first one is shown.
 * Return: the number of changed segments.
 */
static int ai_hunk_count_changes(const wpe_ai_seg *segs, int nseg)
{
 int i, total = 0;
 for (i = 0; i < nseg; i++)
  if (segs[i].is_change) total++;
 return total;
}

/**
 * ai_hunk_collect_decisions - Ask about each hunk and record what was accepted.
 * @f: the window; @segs/@nseg: the segments; @caption: the review's wording;
 * @acc: one flag per segment, written here; @naccepted: how many were taken.
 *
 * One job: the conversation with the user. Leaving the text building to its
 * own function is what lets each be read on its own, and the two were the
 * reason this was the longest function in the review path.
 * Return: 1 when the user cancelled the whole review, else 0.
 */
static int ai_hunk_collect_decisions(FENSTER *f, wpe_ai_seg *segs, int nseg,
                                     const ai_review_caption *caption,
                                     int *acc, int *naccepted)
{
 int i, hunk = 0, all = 0, nacc = 0;
 int total = ai_hunk_count_changes(segs, nseg);

 for (i = 0; i < nseg; i++) {
  int decision;
  if (!segs[i].is_change) continue;
  hunk++;
  /* "Apply the rest" never removes text unseen: a hunk that deletes more than
     it adds ends the blanket accept and is shown for its own decision. */
  if (all && ai_hunk_deletes_more_than_it_adds(&segs[i]))
   all = 0;
  if (all) { acc[i] = 1; nacc++; continue; }
  decision = ai_diff_review_hunk(f, segs, nseg, i, hunk, total, caption);
  if (decision == 'Y')      { acc[i] = 1; nacc++; }
  else if (decision == 'A') { acc[i] = 1; nacc++; all = 1; }
  else if (decision == 'N') { acc[i] = 0; }
  else {
   if (naccepted) *naccepted = nacc;
   return (1);                                     /* 'Q' / Esc */
  }
 }
 if (naccepted) *naccepted = nacc;
 return (0);
}

/**
 * ai_diff_say_nomem - Say that a change could not be compared for want of memory.
 * @f: the window the change was for.
 *
 * What the user gets: a reply or a proposal the diff owner could not lay out is
 * said as such and nothing of it is applied, so the window is never given a text
 * built from part of the change, and a quiet screen is not read as "no change".
 */
static void ai_diff_say_nomem(FENSTER *f)
{
 wpe_buffer_say_nomem(e_window_text(f), "the diff of the change");
}

/**
 * ai_segs_join_chosen - Build the file's new text from the accepted hunks.
 * @segs/@nseg: the segments; @acc: which changed segments were accepted.
 *
 * An unchanged segment contributes its lines; a changed one contributes the
 * new lines when it was accepted and the old lines when it was not, which is
 * what makes a partial accept produce a file rather than a patch.
 * Return: the malloc'd text, or NULL when it could not be built.
 */
static char *ai_segs_join_chosen(const wpe_ai_seg *segs, int nseg, const int *acc)
{
 size_t cap = 1024, len = 0;
 char *out = malloc(cap);
 int i, k;

 if (!out) return NULL;
 out[0] = '\0';
 for (i = 0; i < nseg; i++) {
  char **texts = segs[i].a;
  int n2 = segs[i].an;
  if (segs[i].is_change && acc[i]) { texts = segs[i].b; n2 = segs[i].bn; }
  for (k = 0; k < n2; k++) {
   size_t ll = strlen(texts[k]);
   if (len + ll + 2 > cap) {
    char *bigger;
    while (len + ll + 2 > cap) cap *= 2;
    bigger = realloc(out, cap);
    if (!bigger) { free(out); return NULL; }   /* the old pointer was the only one */
    out = bigger;
   }
   memcpy(out + len, texts[k], ll);
   len += ll;
   out[len++] = '\n';
  }
 }
 out[len] = '\0';
 return out;
}

static char *ai_hunk_apply(FENSTER *f, wpe_ai_seg *segs, int nseg,
                           const ai_review_caption *caption,
                           int *naccepted, int *ntotal)
{
 int *acc = calloc(nseg > 0 ? nseg : 1, sizeof *acc);
 int nacc = 0, cancel;
 char *out;

 if (naccepted) *naccepted = 0;
 if (ntotal) *ntotal = 0;
 if (!acc) return NULL;
 if (ntotal) *ntotal = ai_hunk_count_changes(segs, nseg);

 cancel = ai_hunk_collect_decisions(f, segs, nseg, caption, acc, &nacc);
 if (naccepted) *naccepted = nacc;
 if (cancel || nacc == 0) { free(acc); return NULL; }

 ai_cursor_to_first_accepted(f, segs, nseg, acc);
 out = ai_segs_join_chosen(segs, nseg, acc);
 free(acc);
 return out;
}

/* ================= asynchronous operations (non-blocking) =================
 * Edit/Plan/Agent used to block the editor in a nested poll loop while the model
 * generated.  Instead they now run on the shared fd-loop like chat: start the
 * stream, return control to the editor at once, and finish (show the diff, run
 * the next agent turn) from the fd callback.  A periodic "heartbeat" timer of
 * the fd-loop animates the spinner during model silence -- the editor stays
 * fully live.
 */

/* --- heartbeat: a periodic timer, present only while AI work is in flight,
 * so the idle wpe_fd_poll(-1) gets the wakeups it needs to spin. */
#define AI_HB_TICK_NS 120000000L
static int  g_ai_hb_timer = WPE_TIMER_NONE;
static int  g_ai_hb_refs = 0;
static void (*g_ai_hb_tick)(void) = NULL;   /* animates the active spinner */

/**
 * ai_hb_fire - The heartbeat ticked: turn the active spinner.
 * @data: unused.
 *
 * Runs while the model is silent too, so the spinner and its seconds keep
 * moving and the user sees the task is alive.
 */
static void ai_hb_fire(void *data)
{
 (void)data;
 if (g_ai_hb_tick)
  g_ai_hb_tick();
}

/**
 * ai_hb_acquire - Start (or share) the heartbeat for an operation in flight.
 * @tick: what turns that operation's spinner.
 */
static void ai_hb_acquire(void (*tick)(void))
{
 g_ai_hb_tick = tick;
 if (g_ai_hb_refs++ > 0)
  return;
 g_ai_hb_timer = wpe_timer_add(AI_HB_TICK_NS / WPE_TIMER_NS_PER_MS, 1, ai_hb_fire, NULL);
 if (g_ai_hb_timer < 0)
  g_ai_hb_timer = WPE_TIMER_NONE;
}

/**
 * ai_hb_release - The operation ended: stop the heartbeat once nobody shares it.
 *
 * The idle editor then sleeps until a key again.
 */
static void ai_hb_release(void)
{
 if (--g_ai_hb_refs > 0)
  return;
 g_ai_hb_refs = 0;
 g_ai_hb_tick = NULL;
 wpe_timer_del(g_ai_hb_timer);
 g_ai_hb_timer = WPE_TIMER_NONE;
}

/* growable conversation (message list) -- shared by the multi-turn ops */
struct ai_mlist { char **role; char **content; int n, cap; };
static void ai_ml_add(struct ai_mlist *m, const char *role, const char *content)
{
 if (m->n == m->cap) {
  m->cap = m->cap ? m->cap * 2 : 8;
  m->role = realloc(m->role, m->cap * sizeof *m->role);
  m->content = realloc(m->content, m->cap * sizeof *m->content);
 }
 m->role[m->n] = strdup(role);
 m->content[m->n] = strdup(content ? content : "");
 m->n++;
}
static void ai_ml_free(struct ai_mlist *m)
{
 int i;
 for (i = 0; i < m->n; i++) { free(m->role[i]); free(m->content[i]); }
 free(m->role); free(m->content);
 m->role = NULL; m->content = NULL; m->n = m->cap = 0;
}

/**
 * ai_ml_add_identity - State which backend/model is answering, as a system turn.
 * @m: the conversation being seeded.
 *
 * Keeps the assistant from claiming a different maker when the history was built
 * by another backend (see ai_identity_text).
 */
static void ai_ml_add_identity(struct ai_mlist *m)
{
 char id[512];
 ai_identity_text(id, sizeof id);
 ai_ml_add(m, "system", id);
}

/**
 * ai_ml_add_open_files - Hand the editor's open files to the model as a system
 * turn, so a mode knows the user's working set without having to discover it.
 * @m: the conversation being seeded.
 * @f: the window the mode was invoked from (used to mark the focused file).
 *
 * A no-op when nothing qualifies (no real file windows open).
 */
static void ai_ml_add_open_files(struct ai_mlist *m, FENSTER *f)
{
 char ow[1400];
 if (wpe_ai_open_windows_block(f, ow, sizeof ow)[0])
  ai_ml_add(m, "system", ow);
}

/**
 * ai_ml_wants_project_memory - Does a mode that acts on the repository carry the instructions?
 *
 * Asks ai_project_instructions_wanted for the Agent, the Multi-file edit and
 * Build & fix; only the key set to off leaves them out, and a run left out is
 * traced so the user can see why the model never saw the file.
 * Return: 1 when the block belongs in the conversation.
 */
static int ai_ml_wants_project_memory(void)
{
 if (ai_project_instructions_wanted(AI_PROMPT_ACTS, 0)) return 1;
 wpe_ai_trace("project instructions left out scope=%s mode=acts",
              wpe_ai_project_scope_name(e_ai_project_scope));
 return 0;
}

/**
 * ai_ml_add_project_memory - Seed the conversation with the project's standing
 * AI instructions (.xwpe-ai.md, else AGENTS.md), as a system turn.  A no-op
 * when the key is off or there is no file.
 * @m: the conversation being seeded; @f: the window the pane belongs to.
 *
 * The message-list peer of ai_append_project_memory, so the agent and the other
 * async modes follow the same repo conventions the chat does.  The block ends
 * with the sentence that keeps the tool list in force, and the pane names the
 * file and its size at launch, so the user knows which rules the run follows
 * and whether the file was cut.
 */
static void ai_ml_add_project_memory(struct ai_mlist *m, FENSTER *f)
{
 char *body, *block;
 struct ai_project_memory_info info;
 if (!ai_ml_wants_project_memory()) return;
 body = ai_project_memory(f, &info);
 if (!body) return;
 block = ai_project_block_alloc(&info, body);
 free(body);
 if (!block) return;
 ai_ml_add(m, "system", block);
 free(block);
 ai_project_memory_announce(f, &info);
}

/**
 * ai_ml_add_diagnostics - Fold the current file's live language-server
 * diagnostics into the conversation as a system turn, so "fix this" needs no
 * pasting.
 * @m: the conversation being seeded.
 *
 * A no-op when the language server has reported nothing.
 */
static void ai_ml_add_diagnostics(struct ai_mlist *m)
{
 char diag[1700];
 if (ai_diag_block(diag, sizeof diag)[0])
  ai_ml_add(m, "system", diag);
}

/* The kinds of background task, named so the pane text, the traces and the
 * "does this task lock its window" test all agree on one spelling. */
#define AI_KIND_EDIT     "edit"
#define AI_KIND_COMPLETE "complete"
#define AI_KIND_AGENT    "agent"
#define AI_KIND_PLAN     "plan"
#define AI_KIND_CHAT     "chat"
#define AI_KIND_READY    "ready"   /* the check before a task: server, model */

/* --- one background operation at a time.  A single-turn op (Edit) leaves
 * `process` NULL; a multi-turn op (Agent, Plan) supplies process()/finish() and
 * the driver keeps taking turns until process() says stop. */
typedef struct ai_async_op ai_async_op;

/* The done path a kept reply goes to at the turn: a kind, never a function
   pointer, so the paths are called by name from ai_op_deliver_held and are no
   callback roots. */
enum ai_done_path {
 AI_REPLY_NONE,
 AI_REPLY_READY,      /* the check before a task: go on or say why   */
 AI_REPLY_EDIT,       /* Edit: review and apply                      */
 AI_REPLY_CONV,       /* Agent, Plan, chat turn: process the reply   */
 AI_REPLY_COMPLETE,   /* Complete: review and insert                 */
 AI_REPLY_FINISH      /* a run that ended in its callback: wrap up   */
};

/* A "yes" to the question about a file with several names, kept for the rest
   of the run.  It belongs to the file and the number of names it had when the
   user answered, not to a path: a name that is added afterwards, or the same
   path leading to another file, asks again. */
typedef struct {
 WpeSeen seen;
 nlink_t nlink;
} ai_linked_yes;
#define AI_LINKED_YES_MAX 16
/* Room for the "tool argument" a stopped run names (longer is cut). */
#define AI_LOOP_REPEATED_MAX 400

struct ai_async_op {
 wpe_ai_stream *st;
 int      fd;
 FENSTER *f;                 /* target window -- validated before applying     */
 ECNT    *cn;
 const char *kind;           /* "edit", "complete", "agent", "plan": names the
                                task in traces and in the pane when it is dropped */
 int      save_id;
 ai_spin  spin;
 wpe_ai_live live;           /* what the wait for this stream has said so far (we_ai_live.c) */
 long     live_stream;       /* the stream `live` describes: 0 until the first tick */
 wpe_ai_live_probe *probe;   /* the ask of the server in flight, or NULL         */
 int      live_gone;         /* the ask found nobody at the server's address     */
 time_t   start;
 char    *acc;               /* current turn's reply collected from the stream */
 size_t   acc_len, acc_cap;
 int      had_error;          /* the finished turn was a backend failure         */
 char    *err_msg;            /* the backend's own words for that failure, kept
                                from the stream before it is freed               */
 int      transport_failed;   /* the run ended because the connection died: the
                                pane's last word is the error, no follow-up      */
 int      sel_y0, sel_y1;     /* Edit scope: selected line range, or -1 = whole file */
 /* multi-turn state (unused by single-turn Edit) */
 struct ai_mlist ml;         /* the running conversation                        */
 const char *label;          /* spinner label, e.g. "[agent] working"          */
 int      iter, max_iter;
 int      checkpointed;      /* this run took its checkpoint: at launch, or before
                                the first write after the dial was raised        */
 int      stop_asked;        /* a step stopped the run (its checkpoint was stopped):
                                the driver cancels the task when the step is over */
 ai_linked_yes linked_yes[AI_LINKED_YES_MAX];  /* files with several names the user
                                allowed this run to write (ai_agent_names_need_asking) */
 int      linked_yes_n;
 int      paused;            /* skip the spinner while a modal (approval) is up */
 int      ready;             /* the reply is complete and kept: it is delivered at the
                                key loop's turn, never inside the callback that
                                saw it end                                      */
 int      reply_kind;        /* which done path delivers it (enum ai_done_path)  */
 int    (*process)(ai_async_op *op, char *reply);  /* 0=continue 1=done -1=abort */
 void   (*finish)(ai_async_op *op);                /* finalize (apply, save)     */
 void    *ud;               /* op-specific payload (proposals, scope, ...)      */
 void   (*free_ud)(void *ud);                      /* free ud on finish/cancel   */
 char    *sent_text;        /* Edit, Complete: the whole text of the window when
                               the request left, to tell a reply that came after
                               the text changed                                 */
 /* What the server said about the turns of a multi-turn run (Agent, Plan). */
 wpe_ai_usage usage;        /* the turn that just finished                      */
 long     tokens_in, tokens_out;   /* the run's totals so far                    */
 long     ctx_last;         /* prompt + answer tokens of the last turn: how full
                               the window was                                   */
 int      turns, tool_calls;       /* turns answered, and those that ran a tool  */
 time_t   run_start;        /* when the first turn left                         */
 const char *end_reason;    /* why the run ended, for the trace; NULL = done    */
 long     turn_start_ms;    /* when the turn in flight left                     */
 int      max_output;       /* the room replies are given once one was cut; 0 =
                               AIMaxOutputTokens                                */
 int      cut_turn, cut_run; /* times the turn in flight, and the run, asked again
                               after a cut reply                                */
 int      stall_retries;    /* times the run sent a held turn again with less
                               context (Alt-A L or AIStallPolicy), at most
                               WPE_AI_STALL_RETRIES_RUN; its own count, a cut
                               retry never spends it                            */
 /* The in-run window budget (ai_budget_*): what was composed at launch is
    never folded, and what folds away is kept as a ledger right after it. */
 int      anchor_n;         /* messages composed at launch: never folded          */
 int      ledger_at;        /* index of the ledger message, -1 before the first fold */
 wpe_ai_ledger ledger;      /* the record of the folded exchanges                 */
 int      folds;            /* folds made in this run                              */
 int      exceeded;         /* answers in a row that said the prompt did not fit   */
 char    *model;            /* the larger-window model the run moved to, or NULL
                               for the configured one                            */
 char     repeated[AI_LOOP_REPEATED_MAX];  /* "tool arg" of the latest call that
                               counted as a repeat: what a stopped run names  */
 struct wpe_ai_loop loop;   /* what the agent's tool calls so far say about a
                               run that goes round in circles (ai_loop_*)        */
 unsigned long gen;         /* which run this is: work kept for a later turn names it
                               by this number, never by the address, which a later
                               run can have again                               */
};

static ai_async_op *g_ai_op = NULL;
static unsigned long g_ai_op_gen = 0;

/**
 * ai_op_make_current - The task that runs now: give it its own number.
 * @op: the task.
 *
 * What the user gets: work kept for the key loop's turn on behalf of one run
 * (the stall policy's keep or retry) is never done to the next run that
 * happens to be allocated at the same address.
 */
static void ai_question_acted(void);   /* with the questions' rule, below */

static void ai_op_make_current(ai_async_op *op)
{
 op->gen = ++g_ai_op_gen;
 g_ai_op = op;
}

/** ai_op_of_gen - The running task of generation @gen, or NULL when it has ended. */
static ai_async_op *ai_op_of_gen(unsigned long gen)
{
 if (g_ai_op && ai_gen_still_current(1, g_ai_op->gen, gen))
  return g_ai_op;
 return NULL;
}

/* True while a background op is running -- a new AI action is queued behind it
 * until it ends (or the user cancels it). */
int wpe_ai_busy(void) { return g_ai_op != NULL; }

/**
 * ai_op_splices_its_window - Does this task write back over the lines it sent?
 * @op: the running task.  Return: 1 for Edit and Complete, 0 otherwise.
 *
 * Edit and Complete rebuild the file from text captured when the request left
 * and splice the reply at the line numbers captured with it.  Agent and Plan
 * read the buffer again at the moment they write, so they keep the file
 * editable while they think.
 */
static int ai_op_splices_its_window(const ai_async_op *op)
{
 if (!op->kind)
  return 0;
 if (!strcmp(op->kind, AI_KIND_EDIT))
  return 1;
 if (!strcmp(op->kind, AI_KIND_COMPLETE))
  return 1;
 return 0;
}

/**
 * wpe_ai_window_locked - Is this window waiting for a reply of its own?
 * @f: the window the editor is about to change.  Return: 1 while it waits.
 *
 * What the user gains: the text an Edit or a Complete is about to splice back
 * is still the text that was sent, so the change lands where it was meant to
 * and the review shows the model's work only -- never a hunk that undoes what
 * was typed during the wait.  A window an edit hook is rewriting is closed
 * the same way, whatever task is running, so the hook's result cannot land
 * over text typed meanwhile.  Every other window stays fully editable.
 */
int wpe_ai_window_locked(const FENSTER *f)
{
 ai_async_op *op = g_ai_op;
 if (f && ai_hook_window_pending(f))
  return 1;
 if (!op || !f || op->f != f)
  return 0;
 return ai_op_splices_its_window(op);
}

/**
 * wpe_ai_cancellable - Is there an assistant activity Esc can end?
 *
 * A running task, or the edit hook of an accepted change: Esc then frees the
 * window the hook holds, with the accepted text in it.
 */
int wpe_ai_cancellable(void)
{
 return g_ai_op != NULL || ai_hook_accept_pending();
}

/**
 * wpe_ai_task_in_front - Is the running task's promise in the window on top?
 * @top: the window the key loop believes is on top.
 *
 * A task promises the key in two places: its spinner in the chat pane, and
 * the window an Edit or a Complete locked, which says there that Esc cancels
 * the task.  Those two are where the user reads the promise, so those two are
 * where the owner of the key finds the task in front.  An Agent or a Plan
 * works on a window and leaves it editable with no promise in it, so from
 * there the key goes on to the next claim, as it did before the table.
 * Return: 1 when the task's promise is on screen.
 */
int wpe_ai_task_in_front(const FENSTER *top)
{
 if (ai_chat_focused_pane(top) != NULL)
  return 1;
 return wpe_ai_window_locked(top);
}

/**
 * wpe_ai_report_window_locked - Say on the status row why the key was refused.
 * @f: the locked window.
 *
 * What the user gains: a refused keystroke is never silent.  The bottom row
 * names the reason and the way out (Esc cancels the task and frees the
 * window); the next keystroke restores the ordinary key hints.
 */
void wpe_ai_report_window_locked(FENSTER *f)
{
 wpe_ai_flash(f, " The assistant is working on this window (Esc cancels)");
}

static void ai_op_collect(const char *delta, void *ud)
{
 ai_async_op *op = ud;
 size_t dl = strlen(delta);
 if (op->acc_len + dl + 1 > op->acc_cap) {
  size_t nc = op->acc_cap ? op->acc_cap : 1024;
  char *nb;
  while (op->acc_len + dl + 1 > nc) nc *= 2;
  nb = realloc(op->acc, nc);
  if (!nb) return;
  op->acc = nb; op->acc_cap = nc;
 }
 memcpy(op->acc + op->acc_len, delta, dl);
 op->acc_len += dl;
 op->acc[op->acc_len] = '\0';
}

/**
 * ai_op_stream - The stream a running task waits on: its own, or its chat's.
 * @op: the task.
 *
 * Return: the stream, or NULL when the task has none in flight.
 */
static wpe_ai_stream *ai_op_stream(ai_async_op *op)
{
 ai_chat_session *s;
 if (!op->kind || strcmp(op->kind, AI_KIND_CHAT))
  return op->st;
 s = op->ud;
 if (!s || !s->active)
  return NULL;
 return s->st;
}

/**
 * ai_op_end_if_overdue - End the task whose server let its deadline pass.
 * @op: the running task.
 *
 * While a server stays silent nothing but the heartbeat wakes, so the
 * heartbeat is what notices; the stream's own callback then ends the task
 * with "no answer from host:port within N s", the way it ends any failed
 * stream, and the waiting line does not stand until the user presses Esc.
 */
static void ai_op_end_if_overdue(ai_async_op *op)
{
 wpe_ai_stream *st = ai_op_stream(op);
 if (st && wpe_ai_stream_overdue(st))
  wpe_fd_dispatch(wpe_ai_stream_fd(st));
}

static long ai_op_tokens_of_reply(const ai_async_op *op);

/**
 * ai_op_feed_gauge - Hand the spinner what its gauge shows, for a run with turns.
 * @op: the running task.
 *
 * Only the Agent and the Plan keep run figures; any other waiting line keeps
 * its seconds and nothing more.  The window is shown only when the backend
 * has one to name.
 */
static void ai_op_feed_gauge(ai_async_op *op)
{
 if (!op->run_start)
  return;
 op->spin.out_tok = ai_op_tokens_of_reply(op);
 op->spin.ctx_tok = op->ctx_last;
 op->spin.win_tok = wpe_ai_window_known() ? wpe_ai_window_tokens() : 0;
}

/* ----- what the wait says: the glue of the owner we_ai_live.c ------------ */

static void ai_spin_end(ai_spin *sp, ECNT *cn);   /* with the task's end, below */
static int  ai_menu_style(void);                  /* with the menu, below */
static const char *ai_live_key_label(int action, char *buf, size_t n);   /* with the choices of the wait, below */
static int  ai_live_retry_state(ai_async_op *op); /* with the retry, below */
static int  ai_live_apply_policy(ai_async_op *op, wpe_ai_stream *st, const wpe_ai_live_in *in);

/* Room for host:port in the words, and for the line that says a server is gone. */
#define AI_LIVE_PEER_MAX 160
#define AI_LIVE_WHY_MAX  320
/* Room for a key as the table spells it ("Alt-A W"). */
#define AI_KEY_LABEL_MAX 24
/* Milliseconds in a second, for the wait's figures. */
#define AI_LIVE_MS_PER_S  1000L
/* The expected time is held to this share of AIAnswerTimeout: 1 / AI_LIVE_HALF. */
#define AI_LIVE_HALF      2

/**
 * ai_live_cancel_probe - Stop asking the server what it is doing.
 * @op: the task.
 *
 * Every end of a request (the stream closed, Esc, the next turn, the editor's
 * end) comes through here, so an answer never lands on a task that has moved
 * on or is gone.
 */
static void ai_live_cancel_probe(ai_async_op *op)
{
 if (!op->probe)
  return;
 wpe_ai_live_probe_cancel(op->probe);
 op->probe = NULL;
 wpe_ai_live_probe_cancelled(&op->live);
 wpe_ai_trace("agent wait probe cancelled");
}

/**
 * ai_live_forget - The stream the wait described is over: start the next clean.
 * @op: the task.
 */
static void ai_live_forget(ai_async_op *op)
{
 ai_live_cancel_probe(op);
 wpe_ai_live_reset(&op->live);
 op->live_gone = 0;
 op->live_stream = 0;
 WPE_FMT_SHOWN(op->spin.words, "%s", "");
}

/**
 * ai_live_take_answer - Keep what the server was found to be doing.
 * @op: the task; @v: the finding.
 */
static void ai_live_take_answer(ai_async_op *op, const wpe_ai_live_verdict *v)
{
 if (v->verdict == WPE_AI_LIVE_GONE)
  op->live_gone = 1;
 wpe_ai_live_probe_answer(&op->live, v);
}

/**
 * ai_live_probe_done - The server's answer came on the loop.
 * @v: the finding; @ud: the task.
 */
static void ai_live_probe_done(const wpe_ai_live_verdict *v, void *ud)
{
 ai_async_op *op = ud;
 op->probe = NULL;                 /* the stream layer frees it after this call */
 ai_live_take_answer(op, v);
}

/**
 * ai_live_learn_turn - Teach the wait how fast this model reads a prompt.
 * @st: the finished turn's stream; @u: what its server reported.
 *
 * From the second turn on, the waiting line says how long a prompt of this
 * size usually takes, so a long wait that is normal is not called late.
 * The speed is taught in the same measure the expectation is made in: the
 * estimated size of the whole request over the time the server took to read
 * it.  A server that keeps the start of the conversation cached reads only the
 * new part, so a count of evaluated tokens would teach a speed that the whole
 * request is then divided by, and a warm turn would be expected to take too
 * long.  A server that reports no prompt time teaches nothing.
 */
static void ai_live_learn_turn(const wpe_ai_stream *st, const wpe_ai_usage *u)
{
 long tokens;
 if (!u->have || u->prompt_ms <= 0)
  return;
 tokens = wpe_ai_tokens_for_bytes((size_t)wpe_ai_stream_request_bytes(st));
 wpe_ai_live_learn(wpe_ai_stream_model(st), tokens, u->prompt_ms, u->load_ms);
}

/**
 * ai_live_ask - Ask the server what it is doing with this request's model.
 * @op: the task; @st: its stream.
 */
static void ai_live_ask(ai_async_op *op, wpe_ai_stream *st)
{
 wpe_ai_live_verdict now;
 wpe_ai_live_probe_sent(&op->live, wpe_http_now_ms());
 op->probe = wpe_ai_live_probe_start(st, ai_live_probe_done, op, &now);
 if (!op->probe)
  ai_live_take_answer(op, &now);   /* it failed at once: that is the answer */
}

/**
 * ai_live_follow - Start the wait's state afresh when the stream is a new one.
 * @op: the task; @st: its stream.
 *
 * A multi-turn run opens a stream per turn; each turn's wait starts clean,
 * and an ask still out for the last one is cancelled.
 */
static void ai_live_follow(ai_async_op *op, const wpe_ai_stream *st)
{
 long id = wpe_ai_stream_id(st);
 if (op->live_stream == id)
  return;
 ai_live_forget(op);
 op->live_stream = id;
}

/**
 * ai_live_read_stream - What the stream says about itself, for one heartbeat.
 * @st: the stream; @in: the facts the owner decides from.
 *
 * The only place that reads the stream's phase and silence, so the notice
 * and the answer deadline see one stream and one clock.  A command-line child
 * that is no longer running has no wait to describe: its end is told by the
 * path that reads its output.
 */
static void ai_live_read_stream(const wpe_ai_stream *st, wpe_ai_live_in *in)
{
 long tokens = wpe_ai_tokens_for_bytes((size_t)wpe_ai_stream_request_bytes(st));
 long long half_limit_ms = (long long)e_ai_answer_timeout * AI_LIVE_MS_PER_S / AI_LIVE_HALF;   /* 64 bits: a 32-bit long wraps for a large AIAnswerTimeout */
 memset(in, 0, sizeof *in);
 in->now_ms = wpe_http_now_ms();
 in->phase = wpe_ai_stream_phase(st);
 in->silence_ms = wpe_ai_stream_silence_ms(st, in->now_ms);
 in->notice_key_s = wpe_ai_stall_notice_seconds();
 in->expected_ms = wpe_ai_live_expected_ms(wpe_ai_stream_model(st), tokens);
 if (in->expected_ms > half_limit_ms)
  in->expected_ms = (long)half_limit_ms;   /* a notice after the end is no notice */
 in->can_ask = wpe_ai_live_can_probe(st);
 if (in->phase == WPE_AI_LIVE_PHASE_PROCESS && !wpe_ai_stream_child_alive(st))
  in->phase = WPE_AI_LIVE_PHASE_NONE;
}

/**
 * ai_live_view - Gather what the words of the wait are told.
 * @op: the task; @st: its stream; @in: this heartbeat's facts.
 * @peer: room for host:port; @v: the view.
 */
static void ai_live_view(ai_async_op *op, const wpe_ai_stream *st, const wpe_ai_live_in *in,
                         char *peer, size_t peer_n, wpe_ai_live_view *v)
{
 memset(v, 0, sizeof *v);
 wpe_ai_stream_peer(st, peer, peer_n);
 v->prefix = op->run_start ? "[agent]" : "[AI]";
 v->phase = in->phase;
 v->silence_s = in->silence_ms / AI_LIVE_MS_PER_S;
 v->found = op->live.found;
 v->model = wpe_ai_stream_model(st);
 v->peer = *peer ? peer : NULL;
 v->tokens = wpe_ai_tokens_for_bytes((size_t)wpe_ai_stream_request_bytes(st));
 v->expected_s = (in->expected_ms + AI_LIVE_MS_PER_S / 2) / AI_LIVE_MS_PER_S;
 v->answer_limit_s = e_ai_answer_timeout;
 v->is_test = wpe_ai_stream_is_test(st);
 v->is_process = in->phase == WPE_AI_LIVE_PHASE_PROCESS;
 v->noticed = op->live.noticed;
}

/**
 * ai_live_name_keys - Name the keys the notice offers, as the key table binds them.
 * @op: the task; @v: the view of the notice row; @keep, @retry: room for the
 * two labels, @n bytes each.
 *
 * Keep waiting is always on offer while the notice stands; Retry with less
 * context only when the run can be sent again shorter, so the row never
 * names a key that would do nothing.
 */
static void ai_live_name_keys(ai_async_op *op, wpe_ai_live_view *v, char *keep, char *retry, size_t n)
{
 v->keep_key = ai_live_key_label(WPE_ACT_AI_KEEP_WAITING, keep, n);
 if (ai_live_retry_state(op) == WPE_AI_LIVE_RETRY_NOW)
  v->retry_key = ai_live_key_label(WPE_ACT_AI_RETRY_SHORTER, retry, n);
}

/**
 * ai_live_spin_again - Open a fresh waiting line below the notice just written.
 * @op: the task.
 *
 * The sequence a cut retry uses: the waiting line ends, the row is written
 * where it stood, and a new waiting line begins under it.  A chat's waiting
 * line is the reply's, so it keeps the reply's colour.
 */
static void ai_live_spin_again(ai_async_op *op)
{
 FENSTER *wf = ai_pane_win(op->f);
 op->spin = ai_spin_begin(op->f, op->spin.label);
 if (wf && op->kind && !strcmp(op->kind, AI_KIND_CHAT))
  ai_pane_set_last_role(wf, AI_ROLE_ASSISTANT);
}

/**
 * ai_live_write_notice - Tell the user that the wait runs long, and why it may.
 * @op: the task; @st: its stream; @in: this heartbeat's facts.
 *
 * What the user gets: one wrapped row that names the silence, what the server
 * reports, how long a prompt this size usually takes and the keys they have,
 * written above the waiting line instead of replacing it.  It does not raise
 * the pane over what the user is doing.
 */
static void ai_live_write_notice(ai_async_op *op, wpe_ai_stream *st, const wpe_ai_live_in *in)
{
 char peer[AI_LIVE_PEER_MAX], text[WPE_AI_LIVE_LINE_MAX], row[WPE_AI_LIVE_LINE_MAX + sizeof AI_ATTN_MARK];
 char keep[AI_KEY_LABEL_MAX], retry[AI_KEY_LABEL_MAX];
 wpe_ai_live_view v;
 ai_live_view(op, st, in, peer, sizeof peer, &v);
 ai_live_name_keys(op, &v, keep, retry, sizeof keep);
 wpe_ai_live_notice_text(&v, text, sizeof text);
 WPE_FMT_SHOWN(row, "%s%s", AI_ATTN_MARK, text);
 if (op->spin.open && e_window_is_open(op->cn, op->f)) {
  ai_spin_end(&op->spin, op->cn);
  ai_pane(op->f, row, AI_ROLE_ATTENTION, 0);
  ai_live_spin_again(op);
 }
 wpe_ai_live_notice_written(&op->live);
 wpe_ai_trace("agent wait notice=%d probe=%s silence_s=%ld expected_s=%ld",
              op->live.notices, wpe_ai_live_verdict_name(op->live.found.verdict),
              v.silence_s, v.expected_s);
}

/**
 * ai_live_end_if_gone - End the request whose server is no longer there.
 * @op: the task; @st: its stream.
 *
 * The ask found nobody at the address: the stream ends as the transport error
 * it is, naming host:port, through the path every failed stream takes.  A
 * probe that merely timed out never comes here.
 */
static void ai_live_end_if_gone(ai_async_op *op, wpe_ai_stream *st)
{
 char peer[AI_LIVE_PEER_MAX], why[AI_LIVE_WHY_MAX];
 if (!op->live_gone)
  return;
 op->live_gone = 0;
 wpe_ai_stream_peer(st, peer, sizeof peer);
 WPE_FMT_SHOWN(why, "no answer from %s: nothing is listening there any more", peer);
 wpe_ai_stream_abandon(st, why);
 wpe_fd_dispatch(wpe_ai_stream_fd(st));
}

/**
 * ai_live_tick - One heartbeat of the wait: ask, tell, or end it.
 * @op: the running task.
 *
 * What the user gets while a model is slow: the waiting line says what the
 * editor is waiting for, a long silence becomes a notice that says what the
 * server reports, and a server that is gone ends the request at once instead
 * of leaving the waiting line to stand until the answer deadline.  Nothing
 * here ends a request because it is slow.
 */
static void ai_live_tick(ai_async_op *op)
{
 wpe_ai_stream *st = ai_op_stream(op);
 wpe_ai_live_in in;
 wpe_ai_live_view v;
 char peer[AI_LIVE_PEER_MAX];
 int act;
 if (!st) {
  ai_live_forget(op);
  return;
 }
 ai_live_follow(op, st);
 ai_live_read_stream(st, &in);
 act = wpe_ai_live_step(&op->live, &in);
 if (act & WPE_AI_LIVE_DO_PROBE)
  ai_live_ask(op, st);
 if (op->live_gone) {
  ai_live_end_if_gone(op, st);
  return;
 }
 if (act & WPE_AI_LIVE_DO_NOTICE) {
  ai_live_write_notice(op, st, &in);
  if (ai_live_apply_policy(op, st, &in))
   return;                       /* the policy sent the turn again or ended the run: the stream is not this one */
 }
 ai_live_view(op, st, &in, peer, sizeof peer, &v);
 wpe_ai_live_wait_words(&v, op->spin.words, sizeof op->spin.words);
}

/* animate the in-flight op's spinner (called from the heartbeat) -- but not
 * while it is paused (a modal approval / review is on the pane) -- and end
 * the task when its server let the deadline pass. */
static void ai_op_tick(void)
{
 ai_async_op *op = g_ai_op;
 if (!op || op->paused)
  return;
 ai_op_feed_gauge(op);
 ai_live_tick(op);
 if (g_ai_op != op)             /* the wait found the server gone: the task has ended */
  return;
 ai_spin_cb(&op->spin, (int)(time(NULL) - op->start));
 ai_op_end_if_overdue(op);
}

/* Close just the stream fd (between turns of a multi-turn op the heartbeat and
 * conversation must survive). */
static void ai_op_stream_close(ai_async_op *op)
{
 ai_live_cancel_probe(op);
 if (op->fd >= 0) { wpe_fd_del(op->fd); op->fd = -1; }
 if (op->st) { wpe_ai_stream_free(op->st); op->st = NULL; }
}

/**
 * ai_op_capture_failure - Keep what the finished stream says about a failed turn.
 * @op: the task whose stream just completed.
 *
 * The pane line for a backend error is built after the stream is closed, and
 * the stream owns the server's message; read both the flag and the message
 * here, while the stream is still there, so the user reads "model m is on
 * fire" instead of "no result".  Shared by Edit, Complete and the multi-turn
 * driver, so none of them can lose the message again.
 */
static void ai_op_capture_failure(ai_async_op *op)
{
 op->had_error = wpe_ai_stream_had_error(op->st);
 free(op->err_msg);
 op->err_msg = wpe_ai_stream_error_message(op->st);
}

/* Why a run ended, as the trace's end line names it. */
#define AI_END_DONE       "done"
#define AI_END_STEP_LIMIT "step-limit"
#define AI_END_ERROR      "error"
#define AI_END_TRANSPORT  "transport"
#define AI_END_CANCELLED  "cancelled"
#define AI_END_CUT        "cut"
#define AI_END_STALL      "stall"
#define AI_END_WINDOW     "window"
#define AI_END_LOOP       "loop"
/* Room for the pane line that says a reply was cut. */
#define AI_CUT_LINE_MAX   160

/* Milliseconds in a second, and nanoseconds in a millisecond. */
#define AI_MS_PER_SEC 1000L
#define AI_NS_PER_MS  1000000L

/** ai_now_ms - A steady clock in milliseconds, for the duration of a turn. */
static long ai_now_ms(void)
{
 struct timespec ts;
 clock_gettime(CLOCK_MONOTONIC, &ts);
 return (long)ts.tv_sec * AI_MS_PER_SEC + ts.tv_nsec / AI_NS_PER_MS;
}

/**
 * ai_op_capture_usage - Keep what the server said about the turn that just finished.
 * @op: the multi-turn task whose stream just completed.
 *
 * Read while the stream is still there, like the failure: the figures feed
 * the trace of the turn, the run's totals and the window gauge, so the user
 * and a test can see how full the window was.
 */
static void ai_op_capture_usage(ai_async_op *op)
{
 wpe_ai_stream_usage(op->st, &op->usage);
 ai_live_learn_turn(op->st, &op->usage);
}

/**
 * ai_ml_bytes - The bytes of a conversation: what the next request weighs.
 * @m: the messages.  Return: the sum of their sizes.
 */
static size_t ai_ml_bytes(const struct ai_mlist *m)
{
 size_t total = 0;
 int i;
 for (i = 0; i < m->n; i++)
  total += strlen(m->content[i]);
 return total;
}

/**
 * ai_op_model_name - The model @op talks to: its fallback when it moved, else the configured one.
 * Return: a name, "" when none is set; never NULL.
 */
static const char *ai_op_model_name(const ai_async_op *op)
{
 if (op->model)
  return op->model;
 return e_ai_model ? e_ai_model : "";
}

/**
 * ai_op_note_turn - Count a finished turn: the trace line and the run's totals.
 * @op: the multi-turn task (Agent, Plan); called before the reply joins the
 * conversation, so the estimate is of what was sent.
 *
 * The line `agent turn=N tokens_in= tokens_out= ctx= est_before= reason= ms=`
 * is how a run is read afterwards: how big each request was, how full the
 * window got and why the turn stopped.  tokens are -1 when the server did not
 * say.
 */
static void ai_op_note_turn(ai_async_op *op)
{
 const wpe_ai_usage *u = &op->usage;
 const char *reason = "unknown";
 long in = -1, out = -1;
 op->turns++;
 ai_placement_ask(op->f);
 wpe_ai_cpt_use_model(ai_op_model_name(op));
 if (u->have) {
  in = u->in;
  out = u->out;
  op->tokens_in += in;
  op->tokens_out += out;
  op->ctx_last = (u->prompt > 0 ? u->prompt : in) + out;      /* the cached part is in the window too */
  if (u->prompt > 0)                                           /* a prompt of unknown size teaches nothing */
   wpe_ai_cpt_learn(u->prompt, ai_ml_bytes(&op->ml));          /* the ratio of this model */
 }
 if (op->had_error)
  reason = "error";
 else if (u->reason[0])
  reason = u->reason;
 wpe_ai_trace("agent turn=%d tokens_in=%ld tokens_out=%ld ctx=%d est_before=%zu "
              "reason=%s ms=%ld fold=%d cached=%ld cpt=%d prompt=%ld ctx_used=%ld",
              op->turns, in, out, wpe_ai_window_tokens(),
              ai_ml_bytes(&op->ml) / WPE_AI_BYTES_PER_TOKEN, reason,
              ai_now_ms() - op->turn_start_ms, op->folds, u->cached, wpe_ai_cpt_milli(),
              u->prompt, op->ctx_last);
}

/**
 * ai_op_trace_end - Say in the trace why a multi-turn run ended and what it cost.
 * @op: the task; @reason: done, step-limit, error, transport or cancelled.
 *
 * One line per run: `agent end reason= turns= tool_calls= tokens_in=
 * tokens_out= wall_s=`, so a run is judged from its trace alone.
 */
static void ai_op_trace_end(const ai_async_op *op, const char *reason)
{
 if (!op->turns && !op->run_start)
  return;
 wpe_ai_trace("agent end reason=%s turns=%d tool_calls=%d tokens_in=%ld tokens_out=%ld wall_s=%ld",
              reason, op->turns, op->tool_calls, op->tokens_in, op->tokens_out,
              (long)(time(NULL) - op->run_start));
}

/**
 * ai_op_tokens_of_reply - The answer's tokens so far, estimated from its bytes.
 * @op: the running task.  Return: tokens (0 while nothing has streamed).
 */
static long ai_op_tokens_of_reply(const ai_async_op *op)
{
 return (long)(op->acc_len / WPE_AI_BYTES_PER_TOKEN);
}

/**
 * ai_op_backend_error_text - The words the pane shows for a failed turn.
 * @op: the task whose turn the backend answered with an error.
 * @none: what to say when the server left no message and streamed no text.
 *
 * The server's own message first ("model m is on fire", "Internal server
 * error", "The model `x` does not exist"), then whatever text the turn
 * streamed (the claude CLI's "not logged in"), and @none only when there is
 * nothing else to say.  Shared by Edit and the multi-turn driver so an
 * error the server sent, by status or by an event inside the stream, reads
 * the same whichever action asked for it.
 * Return: a string owned by the op (or @none), valid until its next turn.
 */
static const char *ai_op_backend_error_text(const ai_async_op *op, const char *none)
{
 if (op->err_msg && op->err_msg[0]) return op->err_msg;
 if (op->acc && op->acc[0]) return op->acc;
 return none;
}

/**
 * ai_op_said_context_exceeded - Did the server, not the model, say the prompt did not fit?
 * @op: the task whose turn ended in an error.
 *
 * What the user gets: a model that happens to write "context window" in its
 * own words is never taken for a server's answer, so a different failure
 * is reported as the failure it is.  The server's own error message is read;
 * for the claude CLI, whose error is its result text, the streamed text,
 * which is then the CLI's diagnostic.
 * Return: 1 when it says so, else 0.
 */
static int ai_op_said_context_exceeded(const ai_async_op *op)
{
 if (op->err_msg && op->err_msg[0])
  return wpe_ai_context_exceeded_text(op->err_msg);
 if (e_ai_backend == WPE_AI_CLAUDECLI)
  return wpe_ai_context_exceeded_text(op->acc);
 return 0;
}

/**
 * ai_spin_end - The task is over: take its waiting line out of the pane.
 * @sp: the task's spinner; @cn: the desktop its pane is on.
 *
 * The result line the task writes next ("[AI edit] applied 2 of 2 hunks",
 * "[AI] cancelled", the agent's first tool line) lands where the waiting
 * line stood, the way the chat's answer takes over "AI: (gathering the
 * answer...)": the user never reads "working - 5s (Esc cancels)" frozen
 * above a result that has already come.  The status row's "working on this
 * window" goes at the same moment.  Edit, Complete, Multi-file, Agent and
 * Plan all end through here, so they all end alike; a second call finds
 * nothing to do.
 */
/* A pane buffer never goes below one row; a waiting line that is the only
   row is emptied rather than removed. */
#define AI_PANE_LONE_ROW 1

static void ai_spin_end(ai_spin *sp, ECNT *cn)
{
 FENSTER *wf;
 if (!sp->open) return;
 sp->open = 0;
 if (e_window_is_open(cn, sp->f))
  wpe_ai_flash_clear(sp->f);
 wf = ai_pane_existing(cn);
 if (!wf) return;
 if (e_window_text(wf)->mxlines <= AI_PANE_LONE_ROW) {  /* the buffer keeps one row: empty it */
  ai_pane_set_last(wf, "");
  return;
 }
 if (ai_pane_rows_drop(e_window_text(wf), ai_stream_y(wf), 1) != E_BUFFER_OK) {
  ai_pane_set_last(wf, "");     /* the row stays: empty it, as a lone row is */
  return;
 }
 e_buffer_cursor_set(e_window_text(wf), e_window_text(wf)->b.y, e_window_text(wf)->b.x);
 ai_pane_paint(wf);
}

/* Detach the op from the fd-loop and free it.  Must run BEFORE any modal review
 * so no AI callbacks (this stream, the heartbeat) fire underneath it.  The
 * waiting line goes here too: every result line written after it takes its
 * place. */
static void ai_page_drop_for(ai_async_op *op);   /* with the web tools, below */

static void ai_op_detach(ai_async_op *op)
{
 ai_page_drop_for(op);
 ai_spin_end(&op->spin, op->cn);
 ai_live_cancel_probe(op);
 if (op->fd >= 0) wpe_fd_del(op->fd);
 ai_hb_release();
 wpe_ai_stream_free(op->st);
 op->st = NULL;
 op->fd = -1;
 if (g_ai_op == op) {
  g_ai_op = NULL;
  wpe_closed_reason_over(WPE_CLOSED_ASSISTANT);   /* the window is free again */
 }
 g_ai_bg_win = NULL;          /* pane caret handling returns to normal */
}

static void ai_question_forget(ai_async_op *op);   /* with the questions' rule, below */

static void ai_op_free(ai_async_op *op)
{
 ai_question_forget(op);
 ai_live_cancel_probe(op);
 if (op->free_ud && op->ud) op->free_ud(op->ud);
 ai_ml_free(&op->ml);
 wpe_ai_ledger_free(&op->ledger);
 free(op->model);
 free(op->acc);
 free(op->err_msg);
 free(op->sent_text);
 free(op);
}

/**
 * ai_op_target_changed - Has the window's text changed since the request left?
 * @op: an Edit or a Complete whose reply is in.
 *
 * Their reply is spliced at the lines captured when the request left; the
 * window is locked meanwhile, and this is the check that holds whatever
 * path changed the text anyway.  Return: 1 when the text is not the one sent.
 */
static int ai_op_target_changed(const ai_async_op *op)
{
 char *now;
 int changed;
 if (!op->sent_text)
  return 0;
 now = ai_full_file_text(op->f);
 changed = (!now || strcmp(now, op->sent_text) != 0);
 free(now);
 return changed;
}

/**
 * ai_op_drop_stale - Say that a reply came after the file changed, and drop it.
 * @op: the Edit or Complete, already detached; @prefix: "[AI edit]" or
 * "[AI complete]".
 *
 * What the user gains: a change is never applied at lines that no longer
 * hold the text the model was given; the pane says why nothing happened.
 */
static void ai_op_drop_stale(ai_async_op *op, const char *prefix)
{
 char line[AI_OP_FAILURE_LINE_MAX];
 snprintf(line, sizeof line, "%s dropped: the file changed while the model answered",
          prefix);
 ai_pane(op->f, line, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("%s dropped (the text changed)", op->kind ? op->kind : "task");
 ai_op_free(op);
}

/* ---- a reply is delivered at the key loop's turn ----------------------------
 * The fd-loop that completes a reply is pumped from inside the key read of
 * every dialog, prompt, picker and the file manager, and a done path opens
 * the review, the approval or the diff box, which read keys.  Run from the
 * callback that saw the reply end, such a box would stack over an open dialog
 * and read the next key the user typed into that dialog as its answer (an
 * "a" meant for a task description applied the whole edit unseen), or take
 * the screen from a replay.  So a finished reply is never delivered where it
 * landed: it is kept, stream closed, and the key loop's turn delivers it
 * between two keys, after every key already typed has been handled. */

/**
 * ai_screen_idle - Is the editor idle: a text window on top and no box open?
 *
 * The one place the assistant asks the screen's owner, so a reply, a heartbeat
 * and Alt-A O all judge a moment alike.
 */
static int ai_screen_idle(void)
{
 return wpe_paint_idle();
}

/**
 * ai_op_hold_reply - Keep a finished reply for the key loop's turn.
 * @op: the task whose reply is complete; @kind: its done path;
 * @idle: whether the editor was idle when the reply landed.
 *
 * When a dialog is open the user sees the spinner line change to "reply
 * ready" and keeps using the dialog undisturbed; the review opens by itself
 * once the dialog closes.  When the editor is idle nothing is said: the box
 * opens at the next turn.  The stream is closed here, so the done path later
 * finds nothing left to read, and Esc-cancel or closing the target window
 * meanwhile drops the reply the usual way, since the task stays the running
 * one until it is delivered.
 */
static void ai_op_hold_reply(ai_async_op *op, enum ai_done_path kind, int idle)
{
 FENSTER *wf = ai_pane_existing(op->cn);   /* never open the pane under a dialog */
 char line[120];
 const char *what = op->kind ? op->kind : "task";
 ai_op_stream_close(op);
 op->ready = 1;
 op->reply_kind = kind;
 op->paused = 1;                        /* no spinner: the wait is not the model's */
 if (idle || kind == AI_REPLY_FINISH) {   /* a run's end already said its line */
  wpe_ai_trace("%s reply kept for the turn", what);
  return;
 }
 snprintf(line, sizeof line, "[AI %s] reply ready - shown when the dialog closes", what);
 if (wf)
  ai_pane_set_last_as(wf, line, AI_ROLE_MACHINERY);
 /* This text has taken the waiting line's row, so the row is no longer the
    task's to remove when it ends: the transcript keeps the note that the
    reply waited for the user's dialog, as it keeps every other line. */
 op->spin.open = 0;
 wpe_ai_trace("%s reply held (dialog open)", what);
}

static void ai_ready_deliver(ai_async_op *op);
static void ai_edit_deliver(ai_async_op *op);
static void ai_conv_on_reply(ai_async_op *op);
static void ai_complete_deliver(ai_async_op *op);
static void ai_conv_finish(ai_async_op *op);

/**
 * ai_op_deliver_held - Run the done path of a kept reply, once.
 * @op: a task with a kept reply, at the key loop's turn.
 *
 * From here on the task behaves exactly as if its reply had just landed: the
 * review box opens (Edit, Multi-file, Complete), the next agent turn runs.
 * The reply is marked taken before the path runs, so it is never delivered
 * twice.
 */
static void ai_op_deliver_held(ai_async_op *op)
{
 int kind = op->reply_kind;
 op->ready = 0;
 op->reply_kind = AI_REPLY_NONE;
 wpe_ai_trace("%s reply delivered", op->kind ? op->kind : "task");
 if (kind == AI_REPLY_READY)
  ai_ready_deliver(op);
 else if (kind == AI_REPLY_EDIT)
  ai_edit_deliver(op);
 else if (kind == AI_REPLY_CONV)
  ai_conv_on_reply(op);
 else if (kind == AI_REPLY_COMPLETE)
  ai_complete_deliver(op);
 else if (kind == AI_REPLY_FINISH)
  ai_conv_finish(op);
}

/* ---- a question opens by itself only for a user who is waiting for it -------
 * The assistant's questions and reviews (a tool's approval, a diff, a review,
 * a web notice) read keys.  A user who typed on in another window since the
 * request would answer one by accident with a letter meant for the text.  So
 * a question opens by itself only when the user has pressed no key and no
 * mouse button since the act that led to it: the request he sent, or his
 * answer to the question before.  Otherwise the step waits, and the pane says
 * which key opens it; that key is never the answer.  The count of the user's
 * events is the key reader's owner's (wpe_paint_user_events). */
static unsigned long g_ai_acted = 0;        /* the user's events at his last act  */
static int           g_ai_question_asked = 0;  /* a box opened in the step that ran */
static unsigned long g_ai_waiting_gen = 0;  /* the task whose question waits, or 0 */

/**
 * ai_question_acted - The user acted: the next question may open by itself.
 */
static void ai_question_acted(void)
{
 g_ai_acted = wpe_paint_user_events();
}

/**
 * wpe_ai_question_acted - The user finished a dialog of the assistant's: the next question follows it.
 *
 * What the user gets: the commit message he typed and confirmed is his act, as
 * the request he sent is, so the question the commit then asks opens for him
 * and does not wait for a key he never presses.
 */
void wpe_ai_question_acted(void)
{
 ai_question_acted();
}

/**
 * ai_question_may_open - Is the user waiting for a question to open?
 * Return: 1 when no key or mouse button was pressed since his last act.
 */
static int ai_question_may_open(void)
{
 return wpe_paint_user_events() == g_ai_acted;
}

/* ---- the net: a question that opens for a user who is typing is unarmed -----
 * Every opener of a question of the assistant calls wpe_ai_question_opens.
 * When the user pressed keys since his last act, the box opens unarmed: its
 * last row says which key arms it, no key and no click is an answer until
 * that key comes, and Esc is a no.  The step that asked is known when it
 * ends, and the answer counts as the user's act. */
static int g_ai_net_armed = 1;     /* the open question takes answers      */
static int g_ai_net_prefix = 0;    /* the assistant's prefix key was seen  */
/* Enter answers a question the user opened with his own key; a question that
   opened by itself takes no Enter until he has pressed another key in it: a
   terminal cannot tell a held key (the Enter that sent the request) from a
   new one. */
static int g_ai_net_enter_ok = 1;
static int g_ai_net_by_key = 0;      /* the open question was opened by his own key */
/* Alt-A O was pressed for the run of this generation: good for that run's
   question only, and for nobody else's (a run that was cancelled, or whose
   step waits again, loses it). */
static unsigned long g_ai_key_gen = 0;
static unsigned long g_ai_delivering_gen = 0;   /* the run whose reply is being delivered */
static int g_ai_net_settle_pending = 0;   /* the keys dropped as it opened are not yet judged */
static int g_ai_net_repeat_key = 0;       /* the key ignored as a repeat, said once per question */
static int g_ai_net_held_key = 0;         /* the key just ignored as a repeat, for a box to judge */
static int g_ai_net_in_pane = 0;          /* the question speaks in the pane (a box says it on its key row) */

/**
 * ai_net_key_drop - The key Alt-A O left for this run is used up or void.
 * @gen: the run.
 */
static void ai_net_key_drop(unsigned long gen)
{
 if (g_ai_key_gen == gen)
  g_ai_key_gen = 0;
}

/**
 * ai_net_end - A question's state ends: the next one begins from nothing.
 *
 * The one place the net's state is let go: when the question has been
 * answered or refused, when the task that asked it is gone, and when the step
 * that was to open it waits again.  Nothing of one question reaches the next.
 */
static void ai_net_end(void)
{
 g_ai_net_armed = 1;
 g_ai_net_prefix = 0;
 g_ai_net_enter_ok = 1;
 g_ai_net_by_key = 0;
 g_ai_net_settle_pending = 0;
 g_ai_net_repeat_key = 0;
 g_ai_net_held_key = 0;
 g_ai_net_in_pane = 0;
}

/**
 * ai_question_quiet - The open question has been quiet for a full second: the trace says it.
 *
 * From now on a plain key answers it.  A row that answers waits for this line
 * instead of a clock.
 */
static void ai_question_quiet(void)
{
 wpe_ai_trace("question quiet for a second");
}

/**
 * ai_question_quiet_need - How much silence a question of the assistant waits for.
 *
 * A second.  A test of something that is not the second may arm the seam
 * "ai-answer-quiet:N", which asks for N-1 ticks instead of ten.
 */
static void ai_question_quiet_need(void)
{
 int armed = wpe_test_fault_count(WPE_TEST_FAULT_AI_ANSWER_QUIET);

 wpe_paint_quiet_need(armed > 0 ? armed - 1 : WPE_PAINT_QUIET_TICKS);
}

/**
 * wpe_ai_question_opens - A question of the assistant opens now.
 * @f: the window the pane belongs to, for the line that says how to answer
 * (NULL for a box, which says it on its own last row).
 *
 * Return: 1 when it is armed (the user is waiting for it), 0 when keys were
 * pressed since his last act and it waits for the arming key.
 */
int wpe_ai_question_opens(FENSTER *f)
{
 char key[AI_KEY_LABEL_MAX], line[120];
 const char *label;

 g_ai_question_asked = 1;
 wpe_paint_quiet_hook(ai_question_quiet);
 ai_question_quiet_need();
 ai_net_end();                              /* nothing of the question before this one stays */
 g_ai_net_by_key = (g_ai_key_gen != 0 && g_ai_key_gen == g_ai_delivering_gen);
 g_ai_key_gen = 0;
 g_ai_net_enter_ok = g_ai_net_by_key;
 g_ai_net_settle_pending = 1;
 g_ai_net_in_pane = (f != NULL);
 /* Letters already waiting when it is drawn were typed by a user who is typing:
    it waits for his key.  A key that comes after, in the time the display takes
    to settle, is dropped and said (wpe_ai_question_settled), not held against him. */
 g_ai_net_armed = ai_question_may_open() &&
                  (g_ai_net_by_key || wpe_paint_keys_waiting_text() == 0); if (g_ai_net_armed)
  return 1;
 wpe_ai_trace("question opens unarmed (events %lu, acted %lu)", wpe_paint_user_events(), g_ai_acted);
 label = ai_live_key_label(WPE_ACT_AI_OPEN_QUESTION, key, sizeof key);
 if (f && label && e_window_is_open(WpeEditor, f)) {
  WPE_FMT_SHOWN(line, "[AI] %s to answer, Esc to refuse", label);
  ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 }
 return 0;
}

/**
 * ai_question_arm_step - Does this key arm the open question?
 * @c: the key the unarmed question read.
 *
 * The arming key is the assistant's prefix and its letter for "open the
 * question", as the key table binds them.
 * Return: 1 when the key was part of the arming sequence and is used up.
 */
static int ai_question_arm_step(int c)
{
 int prefix = wpe_binding_first_code(WPE_ACT_AI_PREFIX, ai_menu_style(), WPE_CTX_PROGRAM);
 int letter = wpe_binding_first_code(WPE_ACT_AI_OPEN_QUESTION, ai_menu_style(), WPE_CTX_PREFIX_AI);

 if (g_ai_net_prefix) {
  g_ai_net_prefix = 0;
  if (letter > 0 && e_toupper(c) == letter) {
   g_ai_net_armed = 1;
   g_ai_net_enter_ok = 1;         /* he opened it with his own key */
   g_ai_net_by_key = 1;
   wpe_ai_trace("question armed");
   ai_question_acted();
  }
  return 1;
 }
 if (prefix > 0 && c == prefix) {
  g_ai_net_prefix = 1;
  return 1;
 }
 return 0;
}

/**
 * ai_key_is_enter - Is this key Enter?
 */
static int ai_key_is_enter(int c)
{
 return c == WPE_CR || c == '\r' || c == '\n';
}

/**
 * ai_key_moves - Is this a key that moves in the box (an arrow, Tab, a page, an end)?
 */
static int ai_key_moves(int c)
{
 return c == CUP || c == CDO || c == CLE || c == CRI || c == BUP || c == BDO ||
        c == POS1 || c == ENDE || c == WPE_TAB;
}

/**
 * ai_key_is_text - Is this key a character of text (a letter, a digit, a sign)?
 *
 * Only text says the user is typing; a click, a page key, a resize or a
 * control key is the user working in the box or the pane, not writing.
 */
static int ai_key_is_text(int c)
{
 return c >= ' ' && c != 0x7f && c < WPE_KEY_BASE;
}

/**
 * wpe_ai_question_not_mine - The open question ignored a key: the user is typing.
 *
 * Called by the owner of a question at the one place where it ignores a key
 * that is none of its answers and none of its commands.  A question that
 * opened by itself becomes unarmed at that key, as if it had opened so, so
 * the text "hey" approves nothing; one the user opened with Alt-A O stays
 * armed through a mistyped letter.
 */
void wpe_ai_question_not_mine(int c)
{
 if (!g_ai_net_armed || g_ai_net_by_key || !ai_key_is_text(c))
  return;
 g_ai_net_armed = 0;
 g_ai_net_enter_ok = 0;
 g_ai_net_prefix = 0;
 wpe_ai_trace("question became unarmed: the user is typing");
}

/**
 * wpe_ai_question_opens_by_key - A question the user's own key opens now.
 * @f: the window the pane belongs to.
 *
 * The first-use notice that Alt-A shows: he pressed the key, so he waits for
 * it and Enter answers it as it always did.
 */
int wpe_ai_question_opens_by_key(FENSTER *f)
{
 ai_question_acted();
 (void)wpe_ai_question_opens(f);
 g_ai_net_enter_ok = 1;
 g_ai_net_by_key = 1;
 return 1;
}

/**
 * ai_question_say_repeat - Say once that a key pressed again too soon was ignored.
 * @c: the key.
 *
 * The user pressed y, then y again at once: the second answers nothing,
 * because a terminal cannot tell a held key from a new press.  The words say
 * what to do: press it again in a second.  A box says it on its key row, a
 * question in the pane says it in the pane.
 */
static void ai_question_say_repeat(int c)
{
 char line[120];
 FENSTER *win;

 if (g_ai_net_repeat_key)
  return;
 g_ai_net_repeat_key = c;
 wpe_ai_trace("question ignored a key pressed again within a second");
 win = g_ai_net_in_pane ? ai_wait_box_window() : NULL;
 if (!win)
  return;
 WPE_FMT_SHOWN(line, "[AI] Press %s again in a second", ai_key_name(c));
 ai_pane(win, line, AI_ROLE_MACHINERY, 0);
}

/**
 * wpe_ai_question_may_answer - May this answer key answer the question now?
 * @c: the key the owner of the question took for one of its answers.
 *
 * What the user gets: a question takes an answer only after it was on the
 * screen for a full second with no key at all (wpe_paint_key_after_silence),
 * so a held key, a double press or a key typed as it was drawn never answers
 * it unread.  A key inside the second says "Press y again" and the question
 * stays armed.  A question he opened himself with Alt-A O is not under the
 * second: the press that follows his opening key answers.  Esc, which
 * refuses, is never held back; the owner of the question asks for the keys
 * that answer, so a key that is no answer unarms the question instead.
 * Return: 1 when it answers.
 */
int wpe_ai_question_may_answer(int c)
{
 if (!g_ai_net_armed)
  return 0;
 if (g_ai_net_by_key || wpe_paint_key_after_silence())
  return 1;
 g_ai_net_held_key = c;
 ai_question_say_repeat(c);
 return 0;
}

/**
 * wpe_ai_question_repeat_key - The key said to be pressed again, or 0.
 */
int wpe_ai_question_repeat_key(void)
{
 return g_ai_net_repeat_key;
}

/**
 * wpe_ai_question_settled - The question was shown and what was typed before it dropped.
 * @ask: the question, settled.
 *
 * A key typed while the question was being drawn was dropped, since nothing
 * typed before the question was on the screen answers it: the question stays
 * armed and says "Press <key> again", and does not cost him the arming key.
 * (Letters waiting when it opens made it unarmed already: see opens.)
 * Once per question.
 */
void wpe_ai_question_settled(const WpeAsk *ask)
{
 if (!g_ai_net_settle_pending)
  return;
 g_ai_net_settle_pending = 0;
 wpe_ai_trace("question settled");           /* its second of silence counts from here */
 if (!g_ai_net_armed || wpe_paint_ask_dropped_text(ask) == 0)
  return;
 wpe_ai_trace("question dropped a key typed while it was drawn");
 ai_question_say_repeat(wpe_paint_ask_dropped_key(ask));
}

/**
 * wpe_ai_question_key - Read the key of a question of the assistant.
 * @ask: the question, as wpe_paint_ask_key takes it.
 *
 * What the user gets: an armed question reads as every question does.  An
 * unarmed one answers nothing: a letter, Enter or a click typed for the text
 * is lost to it and nothing is approved; Esc is a no, and the arming key
 * arms it, after which nothing typed before is in front of its answer.
 * Return: the key that answers, Esc, or WPE_RESIZE.
 */
int wpe_ai_question_key(WpeAsk *ask)
{
 int c;

 wpe_paint_ask_settle(ask);
 wpe_ai_question_settled(ask);
 for (;;) {
  c = wpe_paint_ask_key(ask);
  if (g_ai_net_armed && !g_ai_net_enter_ok && ai_key_is_enter(c)) {
   wpe_ai_trace("question ignored an Enter");
   continue;                      /* may be the held key that sent the request */
  }
  if (g_ai_net_armed && ai_key_moves(c))
   g_ai_net_enter_ok = 1;         /* a key that moves in the box: he is looking at it */
  if (g_ai_net_armed)
   ai_question_acted();           /* his key at an armed question is his act */
  if (g_ai_net_armed || c == WPE_ESC || c == WPE_RESIZE)
   return c;
  ai_question_arm_step(c);        /* the arming key is used up; the box asks again itself */
 }
}

/**
 * wpe_ai_question_armed - Does the open question take answers?
 */
int wpe_ai_question_armed(void)
{
 return g_ai_net_armed;
}

/**
 * wpe_ai_question_enter_ok - Does Enter answer the open question?
 */
int wpe_ai_question_enter_ok(void)
{
 return g_ai_net_enter_ok;
}

/* The tools whose step asks the user first unless the dial passes them: the
   name the model writes, and 1 for a command or a web tool, 0 for a write
   (the dial's own difference, ai_dial_passes). */
static const struct { const char *name; int is_run; } ai_tools_that_ask[] = {
 { "TOOL run_command", 1 }, { "TOOL write_file", 0 }, { "TOOL apply_patch", 0 },
 { "TOOL web_fetch", 1 }, { "TOOL web_search", 1 }
};
#define AI_TOOLS_THAT_ASK ((int)(sizeof ai_tools_that_ask / sizeof ai_tools_that_ask[0]))

static int ai_dial_passes(int is_run);   /* the dial's owner, below */

/**
 * ai_step_will_ask - Does delivering this kept reply open a question or review?
 * @op: the task whose reply is kept.
 *
 * An Edit and a Complete always review their reply, the end of an agent's or a
 * plan's run may review what it changed, and a turn that names a tool the
 * dial does not pass asks first.  Every other reply goes on at once.  This is
 * the comfortable case: the step waits and says so.  A question it does not
 * foresee still opens unarmed (wpe_ai_question_opens), so a wrong guess costs
 * a keystroke and never an approval.
 * Return: 1 when it may.
 */
static int ai_step_will_ask(const ai_async_op *op)
{
 int i;

 if (op->reply_kind == AI_REPLY_EDIT || op->reply_kind == AI_REPLY_COMPLETE)
  return 1;
 if (op->reply_kind == AI_REPLY_FINISH)
  return op->checkpointed;        /* the end of a run reviews only what it changed */
 if (op->reply_kind != AI_REPLY_CONV || !op->acc)
  return 0;
 for (i = 0; i < AI_TOOLS_THAT_ASK; i++)
  if (strstr(op->acc, ai_tools_that_ask[i].name) &&
      !ai_dial_passes(ai_tools_that_ask[i].is_run))
   return 1;
 return 0;
}

static const char *ai_live_key_label(int action, char *buf, size_t n);

/**
 * ai_question_wait - Say that a question waits, and keep the step.
 * @op: the task.
 *
 * The run stands still, as it does under an open question; the pane says in
 * one line which key opens it.  The line stays until the question is
 * answered or the run ends.
 */
static void ai_question_wait(ai_async_op *op)
{
 char key[AI_KEY_LABEL_MAX], line[160];
 const char *label = ai_live_key_label(WPE_ACT_AI_OPEN_QUESTION, key, sizeof key);

 if (g_ai_waiting_gen == op->gen)
  return;
 g_ai_waiting_gen = op->gen;
 wpe_ai_trace("%s question waits for the user", op->kind ? op->kind : "task");
 WPE_FMT_SHOWN(line, "%s: a question waits for you%s%s%s", op->label ? op->label : "[AI]",
               label ? " - " : "", label ? label : "", label ? " opens it" : "");
 if (e_window_is_open(op->cn, op->f))
  ai_pane(op->f, line, AI_ROLE_MACHINERY, 0);
 e_status_stand(line);          /* stays on the status row through the user's keys */
}

/**
 * ai_question_unwait - No question waits for the user any more.
 *
 * The standing line on the status row goes with it.
 */
static void ai_question_unwait(void)
{
 if (g_ai_waiting_gen == 0)
  return;
 g_ai_waiting_gen = 0;
 e_status_stand_end();
}

/**
 * ai_question_forget - The task ends, is cancelled or loses its window.
 * @op: the task: its waiting question, if it has one, ends with it.
 */
static void ai_question_forget(ai_async_op *op)
{
 ai_net_key_drop(op->gen);
 if (g_ai_waiting_gen == op->gen)
  ai_question_unwait();
}

/**
 * ai_reply_turn - Deliver a kept reply at the key loop's turn.
 * @data: the generation of the task whose reply it is, not its address.
 *
 * The screen's owner runs this between two keys, after every key already
 * typed was handled, so a key typed in the gap is never the review's answer.
 * A reply whose task was cancelled (Esc) or whose window was closed meanwhile
 * is not there any more, even when a later task has the same address.  A step
 * that opens a question waits for the user to open it when keys were pressed
 * since his last act (ai_question_may_open).
 */
static void ai_reply_turn(void *data)
{
 unsigned long gen = (unsigned long)(uintptr_t)data;
 ai_async_op *op = ai_op_of_gen(gen);
 if (!op || !op->ready) {
  ai_net_key_drop(gen);                 /* the run is gone: nobody has Alt-A O's key */
  return;
 }
 if (ai_step_will_ask(op) && !ai_question_may_open()) {
  ai_net_key_drop(gen);                 /* it waits again: that key was for a question that did not open */
  ai_question_wait(op);
  return;
 }
 ai_question_unwait();
 g_ai_question_asked = 0;
 g_ai_delivering_gen = gen;
 ai_op_deliver_held(op);
 g_ai_delivering_gen = 0;
 ai_net_key_drop(gen);
}

/**
 * ai_turn_refused - A step could not be kept for the turn: end the task, saying so.
 * @op: the running task.
 *
 * The queue of the turn is full.  The task ends with a line on its pane, so
 * the user is never left waiting for a step that nothing will run.
 */
static void ai_turn_refused(ai_async_op *op)
{
 wpe_ai_trace("step refused by the turn");
 if (e_window_is_open(op->cn, op->f))
  ai_pane(op->f, "[AI] the next step could not be shown: the editor is busy", AI_ROLE_ERROR, 0);
 wpe_ai_cancel();
}

/**
 * ai_op_reply_complete - A task's reply is complete: keep it for the turn.
 * @op: the task; @kind: its done path (review, apply, next turn).
 *
 * Called from the stream callback the moment the backend is done.  Nothing of
 * the task runs here: the reply is kept, and the key loop's turn delivers it,
 * so the box it opens never starts inside a callback.  A reply that cannot be
 * kept for the turn ends the task with a line saying so, as a reply the user
 * would have lost without a word.
 */
static void ai_op_reply_complete(ai_async_op *op, enum ai_done_path kind)
{
 void *gen = (void *)(uintptr_t)op->gen;
 if (op->ready) {
  wpe_ai_trace("reply already kept");
  return;
 }
 ai_op_hold_reply(op, kind, ai_screen_idle());
 if (wpe_paint_at_turn(ai_reply_turn, gen, "the assistant's reply") == WPE_PAINT_REFUSED)
  ai_turn_refused(op);
}

/**
 * ai_conv_end - End a multi-turn run: wrap it up at the key loop's turn.
 * @op: the run (an agent's, a plan's, the chat's), whose last step is over.
 *
 * The one door by which a run ends, however it ends: the last answer, a stop
 * for going round, the step limit, an error, a window that no longer fits, a
 * tool's end.  Most of those happen inside a callback (a child's end, the
 * stream's close), and the wrap-up opens the review of what the run wrote, so
 * it is kept for the turn and runs there (ai_conv_finish), where a box may
 * read keys.  What the user gets: the review always opens between two keys,
 * never under a callback, and a key typed in the gap is never its answer.
 */
static void ai_conv_end(ai_async_op *op)
{
 ai_op_reply_complete(op, AI_REPLY_FINISH);
}

/* ---- request queue (stack depth 1) ------------------------------------------
 * A second request started while a task runs is queued rather than cancelling
 * the first (or being refused): it launches automatically when the current task
 * ends.  Depth 1 keeps it predictable -- one running plus one waiting, the
 * newest replacing any already waiting -- and a cancel (Esc) discards it. */
static struct {
 int      pending;
 void   (*launch)(FENSTER *f, const char *goal);
 char     goal[AI_PROMPT_BUF];
 FENSTER *f;
 ECNT    *cn;
} g_ai_queue;

/* Room the queued line adds around the request's text. */
#define AI_QUEUE_LINE_ROOM 64

/** ai_queue_clear - Drop any queued request (e.g. on cancel). */
static void ai_queue_clear(void) { g_ai_queue.pending = 0; }

/**
 * ai_pane_open_spinner_line - Give the progress indicator a line of its own.
 * @f: the window the pane belongs to.
 *
 * The indicator rewrites the pane's LAST line on every tick, so a notice
 * appended while a task runs is erased within a fraction of a second and the
 * user never reads it.  Opening a fresh line after the notice leaves the
 * indicator that empty line to live on and the notice stays where it was
 * written, scrolling up with the rest of the transcript.
 */
static void ai_pane_open_spinner_line(FENSTER *f)
{
 FENSTER *wf = ai_pane_win(f);
 if (wf)
  ai_pane_commit(wf);   /* refused for memory: the status row says so, the stream line stays */
}

/* Room for the notice that the model is partly on the CPU. */
#define AI_PLACEMENT_LINE_MAX 300
/* The desktop whose assistant pane gets the notice that the model is partly on
   the CPU: the pane is looked up when the answer comes, so no window is kept. */
static ECNT *g_ai_placement_cn = NULL;

/**
 * ai_placement_report - The server told where the model sits: warn when it is split.
 * @size: the model's bytes in memory; @size_vram: those held on the GPU; @ud: unused.
 *
 * What the user gains: a reply that comes slowly because the model spilled
 * onto the CPU is explained, and the setting that fixes it is named, instead
 * of the editor just looking hung.
 */
static void ai_placement_report(long size, long size_vram, void *ud)
{
 char line[AI_PLACEMENT_LINE_MAX], win[16];
 const char *model = e_ai_model ? e_ai_model : "the model";
 FENSTER *pane = NULL;
 (void)ud;
 if (size_vram >= size || !g_ai_placement_cn)
  return;
 pane = e_window_pane_open(g_ai_placement_cn, WPE_PANE_ASSISTANT);
 if (!pane)
  return;                           /* the pane was closed meanwhile: nobody to tell */
 wpe_ai_tokens_short(wpe_ai_window_tokens(), win, sizeof win);
 WPE_FMT_SHOWN(line,
                "[AI] %s is partly on the CPU at ctx %s - expect it slow; lower AIContextTokens",
                model, win);
 ai_pane(pane, line, AI_ROLE_MACHINERY, 1);
 ai_pane_open_spinner_line(pane);
}

/**
 * ai_placement_ask - After a reply, find out once per model where it is held.
 * @f: the window whose pane would carry the notice.
 */
static void ai_placement_ask(FENSTER *f)
{
 g_ai_placement_cn = f->ed;
 wpe_ai_placement_check(ai_placement_report, NULL);
}

/**
 * ai_enqueue - Queue `goal` to be launched by `launch` when the running task
 * ends.  @f is the window it belongs to.  Replaces an already-queued request.
 */
static void ai_enqueue(FENSTER *f, void (*launch)(FENSTER *, const char *),
                       const char *goal)
{
 size_t cap = strlen(goal) + AI_QUEUE_LINE_ROOM;
 char *line = malloc(cap);
 ai_question_acted();               /* queueing a request is his act, as sending one */
 if (g_ai_queue.pending)
  ai_pane(f, "[AI] replaced the queued request", AI_ROLE_MACHINERY, 0);
 g_ai_queue.pending = 1;
 g_ai_queue.launch  = launch;
 g_ai_queue.f       = f;
 g_ai_queue.cn      = f->ed;
 strncpy(g_ai_queue.goal, goal, sizeof g_ai_queue.goal - 1);
 g_ai_queue.goal[sizeof g_ai_queue.goal - 1] = '\0';
 if (!line)
  return;
 if (goal[0])
  snprintf(line, cap,
           "[AI] queued \"%s\" - it starts when the running one ends", goal);
 else
  snprintf(line, cap, "[AI] queued - it starts when the running one ends");
 ai_pane(f, line, AI_ROLE_MACHINERY, 1);
 free(line);
 ai_pane_open_spinner_line(f);
}

/**
 * ai_queue_launch - The screen's owner launches the queued request.
 * @data: unused.
 *
 * The launch opens the task's pane, so it runs when no box or held button
 * owns the screen: at once, or once the editor is back in its key loop.
 */
static void ai_queue_launch(void *data)
{
 void (*launch)(FENSTER *, const char *) = g_ai_queue.launch;
 FENSTER *f = g_ai_queue.f;
 (void)data;
 if (!g_ai_queue.pending) return;
 g_ai_queue.pending = 0;                 /* clear before launching (re-entrancy) */
 if (launch && e_window_is_open(g_ai_queue.cn, f))
  launch(f, g_ai_queue.goal);
}

/**
 * ai_queue_run - Launch the queued request, if any, now nothing is running.
 *
 * A request that failed while the user holds a button or has a box open
 * starts after the release or the close, not over it.
 */
static void ai_queue_run(void)
{
 if (!g_ai_queue.pending) return;
 wpe_paint_request(ai_queue_launch, NULL, "the queued request");
}

/* Cancel whatever background op is running (user asked, or a new action starts).*/
void wpe_ai_cancel(void)
{
 ai_async_op *op = g_ai_op;
 FENSTER *f;
 int alive;
 const char *kind;
 ai_queue_clear();                    /* a cancel discards any queued follow-up */
 if (!op) {
  ai_hook_cancel_accepted();         /* no task: the hook of an accepted change */
  return;
 }
 f = op->f;
 kind = op->kind ? op->kind : "task";
 alive = e_window_is_open(op->cn, f);
 wpe_ai_trace("%s cancelled", kind);
 ai_op_trace_end(op, AI_END_CANCELLED);
 ai_op_detach(op);
 if (alive) ai_pane(f, "[AI] cancelled", AI_ROLE_MACHINERY, 0);
 ai_op_free(op);
 /* Leave the pane ready to type in, so the user can continue right there
    (ask a follow-up / a new question) instead of facing a dead pane.  A
    check before a task is the exception: no model may be chosen yet, so a
    question typed there would go out without one; the user stays in the
    window the task was asked from. */
 if (alive && strcmp(kind, AI_KIND_READY) != 0) ai_chat_offer_input(f);
}

/* ---- before a task: is the server there, and which model --------------------
 * A task on an HTTP backend first checks that something listens at the
 * endpoint, and with AIModel empty it must also learn the server's models
 * before it can name one.  Both are a task of their own on the loop (kind
 * "ready"): the pane shows the waiting line, the editor takes keys, Esc
 * cancels and nothing is sent, a second request queues behind it, and once
 * both are settled the task that asked starts as if it had just been asked.
 * Nothing of the target window is captured until then, so that window stays
 * editable meanwhile, as for a queued request.  On a local server the
 * connect settles within the same loop pass. */

/* Room for the waiting line of a check before a task. */
#define AI_MODEL_LINE_MAX 400

/* Room for the reason a start refused, before a task or of the hosted
   engine.  Every owner that answers builds its sentence whole and hands it
   over here; the longest of them is a containment note, which names the
   folder an engine was found in and the option that allows it.  A shorter
   line cut that remedy off a long folder, so the reason is as big as the
   note that fills it (we_contain.h). */
#define AI_START_WHY_MAX WPE_CONTAIN_NOTE_MAX

/* Where the check before a task stands, as it ends. */
enum { AI_READY_STEP_READY = 0, AI_READY_STEP_WAITS, AI_READY_STEP_FAILED };

typedef struct {
 wpe_ai_reach         *reach;      /* the reachability connect still out, or NULL */
 wpe_ai_listing       *listing;    /* the model listing still out, or NULL        */
 wpe_ai_profile_get   *profile;    /* the model's window being read, or NULL      */
 int                   profile_inline;  /* the profile callback runs inside its start */
 int                   profile_fallback; /* the profile being read is the fallback model's */
 ai_launch_fn          launch;     /* the task to start once it is settled        */
 char                 *goal;       /* its goal, as the user typed it              */
 const ai_ready_words *words;      /* how the task words a failure                */
 int                   ready;      /* the task may start                          */
 int                   unreachable;/* the failure is the server's absence         */
 char                  label[AI_MODEL_LINE_MAX];   /* the waiting line           */
 char                  why[AI_START_WHY_MAX];      /* the reason it cannot start */
} ai_ready_wait;

/* The task now starting was just cleared by its check; it does not ask again. */
static int g_ai_ready_passed = 0;

/**
 * ai_ready_wait_free - Let go of a check's payload.
 * @ud: the payload.
 *
 * Runs when the check ends however it ends: on Esc and when its window
 * closes the connect or the listing is still out and is given up here, so
 * its answer is never acted on.
 */
static void ai_ready_wait_free(void *ud)
{
 ai_ready_wait *w = ud;
 if (!w) return;
 wpe_ai_preflight_cancel(w->reach);
 wpe_ai_list_models_cancel(w->listing);
 wpe_ai_profile_cancel(w->profile);
 free(w->goal);
 free(w);
}

/**
 * ai_ready_lead - The words the failure line starts with.
 * @w: the check.
 * Return: the task's own lead, or the one for a server that is not there.
 */
static const char *ai_ready_lead(const ai_ready_wait *w)
{
 if (w->unreachable)
  return w->words->unavailable;
 return w->words->lead;
}

/**
 * ai_ready_reason - The reason the check kept.
 * @w: the check.
 * Return: that reason, or the task's words for a check that gave none.
 */
static const char *ai_ready_reason(const ai_ready_wait *w)
{
 if (w->unreachable || w->why[0])
  return w->why;
 return w->words->none;
}

/**
 * ai_ready_say_failed - Tell the user why the task cannot start.
 * @f: the window the task was asked from; @w: the check.
 *
 * What the user gets: the whole reason, however long the folder it names.
 * The line is built in memory of its own and the pane wraps it, so the remedy
 * at its end is read and not cut off by a line of a fixed size.
 */
static void ai_ready_say_failed(FENSTER *f, const ai_ready_wait *w)
{
 char *line = wpe_fmt_dup("%s%s", ai_ready_lead(w), ai_ready_reason(w));

 if (!line)
  return;
 ai_pane(f, line, AI_ROLE_ERROR, 1);
 free(line);
}

/**
 * ai_ready_start_task - The check passed: start the task it was for.
 * @f: its window; @w: the check.
 *
 * The task goes through its own start exactly as when it was asked, and its
 * check, met again there, lets it through at once.
 */
static void ai_ready_start_task(FENSTER *f, const ai_ready_wait *w)
{
 g_ai_ready_passed = 1;
 w->launch(f, w->goal);
 g_ai_ready_passed = 0;
}

/**
 * ai_ready_deliver - The check is over and the editor is idle: go on.
 * @op: the check's task.
 *
 * The check's task ends first, so the task it was for finds nothing running
 * and starts at once; otherwise the reason takes the waiting line's place.
 * Whenever nothing runs afterwards (the check failed, the task could not
 * start, or it was the chat, which opens without a request) the queue moves
 * on, so a request queued behind the check is never stranded.
 */
static void ai_ready_deliver(ai_async_op *op)
{
 ai_ready_wait *w = op->ud;
 FENSTER *f = op->f;
 int alive = e_window_is_open(op->cn, f);
 int starts = alive && w->ready;
 ai_op_detach(op);
 if (starts)
  ai_ready_start_task(f, w);
 else if (alive)
  ai_ready_say_failed(f, w);
 ai_op_free(op);
 if (!wpe_ai_busy())
  ai_queue_run();                   /* nothing runs: not this task, nor its failure */
}

/**
 * ai_ready_label - The waiting line: what is being done, and where.
 * @w: the check; @doing: "reaching" or "choosing a model from".
 */
static void ai_ready_label(ai_ready_wait *w, const char *doing)
{
 char host[256], path[512], at[AI_UI_PEER_MAX];
 int port = 0, https = 0;
 const char *url = e_ai_endpoint ? e_ai_endpoint : "";
 if (wpe_http_parse_url(url, host, sizeof host, &port, &https, path, sizeof path)) {
  snprintf(w->label, sizeof w->label, "[AI] %s the server", doing);
  return;
 }
 wpe_http_hostport(at, sizeof at, host, port);
 snprintf(w->label, sizeof w->label, "[AI] %s %.200s", doing, at);
}

static void ai_ready_profiled(int window, const char *why, void *ud);

/**
 * ai_ready_fallback_step - Read the AIModelFallback model's window too, before the task starts.
 * @op: the check's task.
 *
 * What the user gains: a task that outgrows the model's window may move to
 * the fallback model only when the server itself said that model's window,
 * so it never moves to a model with less room than assumed.
 * Return: AI_READY_STEP_READY when nothing had to be asked, else _WAITS.
 */
static int ai_ready_fallback_step(ai_async_op *op)
{
 ai_ready_wait *w = op->ud;
 const char *fb = e_ai_model_fallback;
 w->profile_fallback = 1;
 if (!fb || !*fb || (e_ai_model && !strcmp(fb, e_ai_model)))
  return AI_READY_STEP_READY;
 w->profile_inline = 1;
 w->profile = wpe_ai_profile_start_for(fb, ai_ready_profiled, op);
 w->profile_inline = 0;
 if (!w->profile)
  return AI_READY_STEP_READY;
 ai_ready_label(w, "reading the fallback model's window from");
 return AI_READY_STEP_WAITS;
}

/**
 * ai_ready_profiled - The server told the model's window (or could not).
 * @window: the model's context length, 0 when unknown; @why: the reason when
 * it did not answer; @ud: the check's task.
 *
 * A server that does not answer never stops the task: the window then comes
 * from AIContextTokens or the default.  Called inside wpe_ai_profile_start
 * when nothing needed asking (the step then goes on by itself).
 */
static void ai_ready_profiled(int window, const char *why, void *ud)
{
 ai_async_op *op = ud;
 ai_ready_wait *w = op->ud;
 (void)window;
 (void)why;
 if (w->profile_inline)
  return;
 w->profile = NULL;
 if (!w->profile_fallback && ai_ready_fallback_step(op) == AI_READY_STEP_WAITS)
  return;                           /* the fallback model's window is being read */
 ai_op_reply_complete(op, AI_REPLY_READY);
}

/**
 * ai_ready_profile_step - The model is chosen: read its window before the task starts.
 * @op: the check's task.
 *
 * What the user gains: the window the task is sized for is known before the
 * pane header is written and before the first request, so the header says
 * "ctx: 32k" truthfully and no request is sent for a window the model lacks.
 * Return: AI_READY_STEP_READY when nothing had to be asked, else _WAITS (the
 * check goes on from ai_ready_profiled).
 */
static int ai_ready_profile_step(ai_async_op *op)
{
 ai_ready_wait *w = op->ud;
 w->profile_fallback = 0;
 w->profile_inline = 1;
 w->profile = wpe_ai_profile_start(ai_ready_profiled, op);
 w->profile_inline = 0;
 if (!w->profile)
  return ai_ready_fallback_step(op);    /* nothing to ask for the model; the fallback's turn */
 ai_ready_label(w, "reading the model's window from");
 return AI_READY_STEP_WAITS;
}

/**
 * ai_ready_listed - The model listing answered (or failed).
 * @n, @names: the models; @why: the reason when n < 0; @ud: the check's task.
 */
static void ai_ready_listed(int n, char **names, const char *why, void *ud)
{
 ai_async_op *op = ud;
 ai_ready_wait *w = op->ud;
 w->listing = NULL;
 snprintf(w->why, sizeof w->why, "%s", why ? why : "");
 w->ready = (wpe_ai_take_model(names, n, w->why, sizeof w->why) == 0);
 wpe_ai_trace("model chosen=%d %s", w->ready, w->ready ? e_ai_model : w->why);
 if (w->ready && ai_ready_profile_step(op) == AI_READY_STEP_WAITS)
  return;                           /* the model's window is being read */
 ai_op_reply_complete(op, AI_REPLY_READY);
}

/**
 * ai_ready_model_step - The server is there: has the session a model?
 * @op: the check's task (registered or not yet).
 *
 * Return: AI_READY_STEP_READY when the task may start, _WAITS while the
 * server's models are listed (ai_ready_listed goes on), _FAILED with the
 * reason in the payload.
 */
static int ai_ready_model_step(ai_async_op *op)
{
 ai_ready_wait *w = op->ud;
 int rc;
 w->why[0] = '\0';
 rc = wpe_ai_ensure_model_now(w->why, sizeof w->why);
 if (rc == 0) {
  w->ready = 1;
  return ai_ready_profile_step(op);
 }
 if (rc != WPE_AI_LIST_ONLINE)
  return AI_READY_STEP_FAILED;
 w->listing = wpe_ai_list_models_start(e_ai_backend, ai_ready_listed, op,
                                       w->why, sizeof w->why);
 if (!w->listing)
  return AI_READY_STEP_FAILED;
 ai_ready_label(w, "choosing a model from");
 return AI_READY_STEP_WAITS;
}

/**
 * ai_ready_reached - The reachability connect settled.
 * @ok: something listens; @why: the reason when not, with what to do; @ud:
 * the check's task.
 */
static void ai_ready_reached(int ok, const char *why, void *ud)
{
 ai_async_op *op = ud;
 ai_ready_wait *w = op->ud;
 w->reach = NULL;
 if (!ok) {
  w->unreachable = 1;
  snprintf(w->why, sizeof w->why, "%s", why ? why : "");
  ai_op_reply_complete(op, AI_REPLY_READY);
  return;
 }
 if (ai_ready_model_step(op) == AI_READY_STEP_WAITS)
  return;                           /* the listing goes on; the line now says so */
 ai_op_reply_complete(op, AI_REPLY_READY);
}

/**
 * ai_ready_new - The check's task for @launch with @goal, not yet running.
 * Return: the task, or NULL out of memory.
 */
static ai_async_op *ai_ready_new(FENSTER *f, ai_launch_fn launch, const char *goal,
                                 const ai_ready_words *words)
{
 ai_async_op *op = calloc(1, sizeof *op);
 ai_ready_wait *w = calloc(1, sizeof *w);
 if (w) w->goal = strdup(goal ? goal : "");
 if (!op || !w || !w->goal) {
  free(op);
  ai_ready_wait_free(w);
  return NULL;
 }
 w->launch = launch;
 w->words = words;
 op->f = f; op->cn = f->ed; op->fd = -1; op->save_id = -1;
 op->kind = AI_KIND_READY;
 op->ud = w; op->free_ud = ai_ready_wait_free;
 return op;
}

static void ai_plan_back_to_window(ECNT *cn, FENSTER *w);   /* with Multi-file */

/**
 * ai_ready_run - Let the check's task wait on the loop with its waiting line.
 * @op: the check's task.
 *
 * The waiting line may open the pane on top; the window the task was asked
 * from goes back on top, so what the user types meanwhile lands there, as
 * it does while an Edit waits for its reply.
 */
static void ai_ready_run(ai_async_op *op)
{
 ai_ready_wait *w = op->ud;
 op->start = time(NULL);
 op->spin = ai_spin_begin(op->f, w->label);
 ai_plan_back_to_window(op->cn, op->f);
 ai_op_make_current(op);
 ai_hb_acquire(ai_op_tick);
}

/**
 * ai_ready_settled_now - The check ended without waiting: go on or say why.
 * @op: the check's task, not running; @step: AI_READY_STEP_*.
 * Return: AI_READY_NOW, AI_READY_LATER or AI_READY_NEVER.
 */
static int ai_ready_settled_now(ai_async_op *op, int step)
{
 if (step == AI_READY_STEP_WAITS) {
  ai_ready_run(op);
  return AI_READY_LATER;
 }
 if (step == AI_READY_STEP_FAILED)
  ai_ready_say_failed(op->f, op->ud);
 ai_op_free(op);
 if (step == AI_READY_STEP_READY)
  return AI_READY_NOW;
 return AI_READY_NEVER;
}

/**
 * ai_ready_while_busy - A task asked while another one runs: may it start?
 * @f: the window it was asked from; @launch, @goal: the task.
 *
 * Only the chat opens while a task runs (every other request queues before
 * it gets here).  The running task passed this same check, so the server
 * was there and a model chosen: the chat opens at once, as it always has,
 * and the running task keeps its place, its lock and its Esc.  While a
 * check of its own is still out the chat queues behind it instead.
 * Return: AI_READY_NOW, or AI_READY_LATER when it was queued.
 */
static int ai_ready_while_busy(FENSTER *f, ai_launch_fn launch, const char *goal)
{
 if (strcmp(g_ai_op->kind ? g_ai_op->kind : "", AI_KIND_READY) != 0)
  return AI_READY_NOW;
 ai_enqueue(f, launch, goal);
 return AI_READY_LATER;
}

/**
 * ai_task_ready - May the task start: is the server there, has it a model?
 * @f: the window the task was asked from; @launch, @goal: the task, to start
 * again once the check passes; @words: how the task words a failure.
 *
 * What the user gains: the editor never freezes before a request.  A server
 * that is down is named with what to do; with AIModel empty the server's
 * models are listed and the best taken; meanwhile the pane says what it is
 * waiting for, Esc cancels and nothing is sent, and the task starts by
 * itself once both are settled.
 * Return: AI_READY_NOW, AI_READY_LATER or AI_READY_NEVER.
 */
static int ai_task_ready(FENSTER *f, ai_launch_fn launch, const char *goal,
                         const ai_ready_words *words)
{
 ai_async_op *op;
 ai_ready_wait *w;
 int rc;
 if (g_ai_ready_passed) {
  g_ai_ready_passed = 0;
  return AI_READY_NOW;
 }
 if (wpe_ai_busy())
  return ai_ready_while_busy(f, launch, goal);
 op = ai_ready_new(f, launch, goal, words);
 if (!op) return AI_READY_NEVER;
 w = op->ud;
 rc = wpe_ai_preflight_start(e_ai_backend, ai_ready_reached, op, &w->reach,
                             w->why, sizeof w->why);
 if (rc == WPE_AI_REACH_PENDING) {
  ai_ready_label(w, "reaching");
  ai_ready_run(op);
  return AI_READY_LATER;
 }
 if (rc == WPE_AI_REACH_FAILED) {
  w->unreachable = 1;
  return ai_ready_settled_now(op, AI_READY_STEP_FAILED);
 }
 return ai_ready_settled_now(op, ai_ready_model_step(op));
}

/* ---- the chat turn as a background task ------------------------------------
 * A chat reply streams through its own painter (ai_delta_cb), but the turn is
 * owned by the same machinery as Edit, Complete, Multi-file and Agent: while it
 * runs the editor is "busy", so Esc cancels it with the shared line, a second
 * question (or any other action) queues behind it, the heartbeat spins its
 * waiting line, and closing the pane drops it.  The task carries no stream of
 * its own: the session keeps the stream, and the task's payload is the
 * session, so ending the task ends the session. */

/**
 * ai_chat_op_release - End the chat session when its task is dropped.
 * @ud: the chat session the task carried.
 *
 * Runs from the task's free path on Esc and when the pane closes: the stream
 * is closed, nothing more is painted, and the partial answer stays as far as
 * it got.
 */
static void ai_chat_op_release(void *ud)
{
 ai_chat_session *s = ud;
 if (!s) return;
 s->op = NULL;
 s->active = 0;
 ai_chat_finish(s);
}

/**
 * ai_chat_op_begin - Register the chat turn as the running background task.
 * @s: the chat session that is about to stream.
 *
 * From here Esc cancels the turn, a second question is queued, and the
 * heartbeat rewrites the waiting line.  The caret stays in the pane's input
 * row (no background window), so the next question can be typed meanwhile.
 */
static void ai_chat_op_begin(ai_chat_session *s)
{
 ai_async_op *op = calloc(1, sizeof *op);
 if (!op) return;                     /* the turn still streams, just not as a task */
 op->f = s->ref;
 op->cn = s->ref->ed;
 op->kind = AI_KIND_CHAT;
 op->fd = -1;
 op->save_id = -1;
 op->start = time(NULL);
 op->spin.f = s->ref;
 op->spin.label = AI_CHAT_WAIT_LABEL;
 op->spin.i = 0;
 op->ud = s;
 op->free_ud = ai_chat_op_release;
 s->op = op;
 ai_op_make_current(op);
 ai_hb_acquire(ai_op_tick);
}

/**
 * ai_chat_op_end - Let go of the task when the chat turn ended on its own.
 * @s: the chat session whose stream is complete (or failed).
 *
 * The session ends itself afterwards, so the task must not end it again:
 * the payload is detached before the task is freed.  The chat has written
 * its own ending over the waiting line by now (the answer, "(no answer)",
 * the transport line), so that line is kept, not taken out as a task's is.
 */
static void ai_chat_op_end(ai_chat_session *s)
{
 ai_async_op *op = s->op;
 s->op = NULL;
 if (!op) return;
 op->ud = NULL;
 op->spin.open = 0;
 ai_op_detach(op);
 ai_op_free(op);
}

/**
 * ai_chat_turn_over - The chat turn is over: free everything, run the queue.
 * @s: the chat session that finished, failed or could not start.
 *
 * The one end for every outcome but a cancel, so a question queued behind
 * the turn starts by itself whichever way the turn ended.  The pane is painted
 * once more: its stream row is no longer live, so the rows a task wrote whole
 * while it was are laid out at the pane's width now, and what a task said last
 * is read whole instead of staying clipped until the next key.  The session is
 * freed before that paint, so the window it began in is read first.
 */
static void ai_chat_turn_over(ai_chat_session *s)
{
 FENSTER *began_in = s->ref;

 s->active = 0;
 ai_chat_op_end(s);
 ai_chat_finish(s);
 ai_pane_paint(began_in);
 ai_queue_run();
}

/**
 * ai_chat_wait_begin - Open the waiting line for a turn and start it spinning.
 * @s: the chat session starting a turn (the first, or a tool turn).
 *
 * The line reads "AI: (gathering the answer...)" and the heartbeat appends
 * the spinner glyph, the seconds and "(Esc cancels)" to it, so a slow model
 * looks alive and the way out is named.  Without a task (allocation failed)
 * the line is written once, as before.
 */
static void ai_chat_wait_begin(ai_chat_session *s)
{
 FENSTER *wf = ai_pane_win(s->ref);
 if (!wf) return;
 if (s->op) {
  s->op->spin = ai_spin_begin(s->ref, AI_CHAT_WAIT_LABEL);
  ai_pane_set_last_role(wf, AI_ROLE_ASSISTANT);   /* the "AI:" line is the reply's */
  s->op->start = time(NULL);
  s->op->paused = 0;
 } else if (ai_pane_commit(wf) == E_BUFFER_OK) {
  ai_pane_set_last(wf, AI_CHAT_WAIT_LABEL);
 }
 s->started = 1;
}

/**
 * ai_chat_wait_end - The stream line now holds content: stop the spinner.
 * @s: the chat session whose painter decided what the reply is.
 *
 * From the first painted byte of an answer, or the dim tool status, the line
 * belongs to the reply; a heartbeat tick must not write the waiting text over
 * it.  The spinner starts again with the next turn's waiting line.
 */
static void ai_chat_wait_end(ai_chat_session *s)
{
 if (!s->op) return;
 s->op->paused = 1;
 s->op->spin.open = 0;             /* the reply owns the line: it is not removed */
}

/* Share of the file's lines a reply must keep to be taken at face value as the
   new file.  Under it the reply is a refusal ("I cannot do that"), a stray
   sentence or a generation that stopped early, so it is questioned before
   anything is reviewed instead of being diffed as if it were code. */
#define AI_REPLY_KEEP_PCT 60
/* Denominator of the share above, named so the comparison holds no bare number. */
#define AI_PCT_WHOLE 100

/**
 * ai_text_line_count - How many lines this text holds.
 * @text: the text to measure, or NULL.
 *
 * Both line counts the confirmation names come from here, so the question the
 * user reads matches what the editor compared.
 *
 * Return: the number of lines, counting a last line that has no newline.
 */
static int ai_text_line_count(const char *text)
{
 const char *p;
 int n = 0;
 if (!text) return 0;
 for (p = text; *p; p++)
  if (*p == '\n') n++;
 if (p > text && p[-1] != '\n') n++;
 return n;
}

/**
 * ai_text_is_blank - Is there nothing but whitespace in this text?
 * @text: the text to inspect, or NULL.
 *
 * Catches the replies that would leave an empty buffer: a whitespace-only answer
 * and a bare fence pair, which the fence stripper reduces to nothing.
 *
 * Return: 1 when no printable character is present, 0 otherwise.
 */
static int ai_text_is_blank(const char *text)
{
 const char *p;
 if (!text) return 1;
 for (p = text; *p; p++)
  if (*p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') return 0;
 return 1;
}

/**
 * ai_reply_truncates_file - Would taking this reply drop much of the file?
 * @reply_lines: lines the reply would leave.
 * @file_lines:  lines the file has now.
 *
 * The one test that covers both a prose refusal (a sentence where a file was
 * asked for) and a generation that stopped halfway: either way the user would
 * be asked to review a file that is mostly gone.
 *
 * Return: 1 when the reply keeps less than AI_REPLY_KEEP_PCT of the lines.
 */
static int ai_reply_truncates_file(int reply_lines, int file_lines)
{
 return reply_lines * AI_PCT_WHOLE < file_lines * AI_REPLY_KEEP_PCT;
}

/**
 * ai_reply_would_destroy_file - Is this reply too small to be the new file?
 * @filetext: the file as it stands.
 * @reply:    the cleaned reply, spliced into place already.
 *
 * Return: 1 when the reply is blank or a truncation of the file, 0 otherwise.
 */
static int ai_reply_would_destroy_file(const char *filetext, const char *reply)
{
 if (ai_text_is_blank(reply) && !ai_text_is_blank(filetext))
  return 1;
 return ai_reply_truncates_file(ai_text_line_count(reply),
                                ai_text_line_count(filetext));
}

/**
 * ai_line_word - "line" or "lines", for a count the user reads.
 * @n: the count the word belongs to.
 *
 * Return: the singular form for one line, the plural otherwise.
 */
static const char *ai_line_word(int n)
{
 if (n == 1) return "line";
 return "lines";
}

/**
 * ai_reply_confirm_question - Write the question that names both line counts.
 * @out:         buffer for the question.
 * @n:           its size.
 * @reply_lines: lines the reply would leave.
 * @file_lines:  lines the file has now.
 *
 * The numbers are what makes the question answerable: "reply has 1 line, file
 * has 3" tells the user it is a refusal, not a rewrite, without reading a diff.
 */
static void ai_reply_confirm_question(char *out, size_t n,
                                      int reply_lines, int file_lines)
{
 snprintf(out, n, "reply has %d %s, file has %d: review anyway?",
          reply_lines, ai_line_word(reply_lines), file_lines);
}

/**
 * ai_edit_reply_trusted - Let a reply reach the review, asking first when it
 * would destroy the file.
 * @f:        the file window the edit is for.
 * @filetext: the file as it stands.
 * @reply:    the cleaned reply, spliced into place already.
 *
 * A reply that is prose, blank or half a file used to be diffed like any other,
 * and a single Enter then replaced the file with it.  Such a reply now stops at
 * the editor's own question box, which names both line counts; answering No or
 * Esc leaves buffer and disk exactly as they were.  A reply of a normal size
 * reaches the review untouched, so ordinary edits are no slower.
 *
 * Return: 1 to go on to the review, 0 when the user declined.
 */
static int ai_edit_reply_trusted(FENSTER *f, const char *filetext, const char *reply)
{
 char question[160];
 int answer;

 if (!ai_reply_would_destroy_file(filetext, reply))
  return 1;
 ai_reply_confirm_question(question, sizeof question,
                           ai_text_line_count(reply),
                           ai_text_line_count(filetext));
 if (!ai_question_may_open()) {
  /* The message box starts on Yes and has no unarmed state: with the user typing
     it is not asked, and nothing is destroyed. */
  wpe_ai_trace("question not asked: keys were typed");
  ai_pane(f, "[AI] not asked: you were typing - the file is left as it is", AI_ROLE_MACHINERY, 0);
  return 0;
 }
 g_ai_question_asked = 1;
 answer = e_message(1, question, f);   /* the message box enters the screen owner itself */
 ai_question_acted();                  /* his answer is the act the next question follows */
 return answer == 'Y';
}

/**
 * ai_edit_report_discarded - Say that the review ended with nothing applied.
 * @f:          the file window the edit was for.
 * @naccepted:  how many hunks had been accepted before the cancel.
 *
 * Cancelling drops the hunks already accepted as well, which is invisible unless
 * it is said: the pane names the count so the user knows what to redo rather
 * than assuming those hunks landed.
 */
static void ai_edit_report_discarded(FENSTER *f, int naccepted)
{
 char msg[80];

 if (naccepted <= 0) {
  ai_pane(f, "[AI edit] discarded", AI_ROLE_MACHINERY, 0);
  wpe_ai_trace("edit discarded");
  return;
 }
 snprintf(msg, sizeof msg, "[AI edit] discarded (%d accepted %s dropped)",
          naccepted, naccepted == 1 ? "hunk" : "hunks");
 ai_pane(f, msg, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("edit discarded (%d accepted dropped)", naccepted);
}

/**
 * ai_edit_show_applied - Repaint the edited window with the accepted change in view.
 * @f: the window the edit landed in.
 *
 * The apply ran from the fd loop with the focus on the pane, so the window is
 * redrawn here the way a completion's is; e_cursor keeps the first accepted
 * hunk, where the review left the cursor, inside the view, and e_zlsplt
 * repaints the status row's line and column, which only the key loop would
 * otherwise do.
 */
static void ai_edit_show_applied(FENSTER *f)
{
 e_schirm(f, 1);
 e_cursor(f, 1);
 e_zlsplt(f);
 e_refresh();
}

/**
 * ai_report_cut_reply - Tell the user a single-turn reply stopped at the limit.
 * @op: the finished Edit or Complete task; @who: the pane's prefix.
 *
 * What the user benefits from: half a file never reaches the review or the
 * buffer, and the line says why nothing happened so they can ask for a smaller
 * change or enlarge the window.  Frees @op.
 */
static void ai_report_cut_reply(ai_async_op *op, const char *who)
{
 char line[AI_CUT_LINE_MAX];
 WPE_FMT_SHOWN(line, "%s the reply was cut (%s) - nothing applied", who,
               op->usage.reason);
 ai_pane(op->f, line, AI_ROLE_ERROR, 0);
 wpe_ai_trace("%s cut (not applied)", op->kind ? op->kind : "edit");
 ai_op_free(op);
}

/* Stream done: reconstruct the file, review the diff, apply.  Runs from the fd
 * callback but only after ai_op_detach() has removed the AI fds. */
static void ai_edit_done(ai_async_op *op)
{
 FENSTER *f = op->f;
 char *clean;
 wpe_ai_seg *segs;
 int nseg, has_change = 0, i;
 char *now;

 ai_op_detach(op);                        /* leave the loop before going modal */
 if (!e_window_is_open(op->cn, f)) {       /* the file window was closed meanwhile */
  wpe_ai_trace("edit target gone");
  ai_op_free(op);
  return;
 }
 if (ai_op_target_changed(op)) {
  ai_op_drop_stale(op, "[AI edit]");
  return;
 }
 /* The backend reported a failure (e.g. the claude CLI is not logged in); its
    message is a diagnostic, not new file content.  Show it and apply NOTHING --
    an error must never overwrite the buffer. */
 if (op->had_error) {
  char l[360];
  snprintf(l, sizeof l, "[AI edit] backend error: %.320s",
           ai_op_backend_error_text(op, "the backend did not return a result"));
  ai_pane(f, l, AI_ROLE_ERROR, 1);
  wpe_ai_trace("edit error (not applied)");
  ai_op_free(op);
  return;
 }
 if (wpe_ai_usage_is_cut(&op->usage)) {
  ai_report_cut_reply(op, "[AI edit]");
  return;
 }
 if (op->acc_len == 0) {
  ai_pane(f, "[AI edit] no response", AI_ROLE_ERROR, 0);
  ai_op_free(op);
  return;
 }
 clean = ai_edit_file_from_reply(f, op->acc);
 if (!clean) { ai_op_free(op); return; }

 /* A block or window edit returns only the modified region; splice it back
    into the current file at those lines so the diff below shows just that hunk
    and the proven whole-file apply path is reused. */
 if (op->sel_y0 >= 0) {
  int y0 = op->sel_y0, y1 = op->sel_y1, last = e_window_text(f)->mxlines - 1;
  char *full;
  if (y0 > last) y0 = last;
  if (y1 > last) y1 = last;
  full = ai_splice_lines(f, y0, y1, clean);
  if (full) { free(clean); clean = full; }
 }

 /* Diff against the complete file, never the capped copy sent to the model:
    the lines beyond the cap must not surface as a phantom deletion hunk. */
 now = ai_full_file_text(f);
 /* A reply that would leave almost nothing of the file is questioned before the
    diff opens, so one keystroke cannot replace the file with a refusal. */
 if (!ai_edit_reply_trusted(f, now ? now : "", clean)) {
  ai_pane(f, "[AI edit] reply declined (nothing changed)", AI_ROLE_MACHINERY, 0);
  wpe_ai_trace("edit reply declined");
  free(now);
  free(clean);
  ai_op_free(op);
  return;
 }
 nseg = wpe_ai_diff_reply_segments(now ? now : "", clean, &segs);
 free(now);
 for (i = 0; i < nseg; i++) if (segs[i].is_change) { has_change = 1; break; }
 if (nseg == WPE_AI_DIFF_NO_MEMORY) {
  ai_diff_say_nomem(f);
 } else if (!has_change) {
  ai_pane(f, "[AI edit] no change", AI_ROLE_MACHINERY, 0);
  wpe_ai_trace("edit no-change");
 } else {
  int nacc = 0, ntot = 0;
  char *result;
  /* The reply is complete and the box now waits for the user: say so, or a
     trace stops at "edit stream" and a review left open reads as a hang. */
  wpe_ai_trace("edit review %d change(s), reply %zu bytes",
               ai_hunk_count_changes(segs, nseg), op->acc_len);
  result = ai_hunk_apply(f, segs, nseg, NULL, &nacc, &ntot);
  if (result) {
   char msg[80];
   e_ai_apply_text(f, result);
   if (ntot > 1)
    snprintf(msg, sizeof msg, "[AI edit] applied %d of %d hunks - Ctrl-U to undo", nacc, ntot);
   else
    snprintf(msg, sizeof msg, "[AI edit] applied - Ctrl-U to undo");
   ai_pane(f, msg, AI_ROLE_MACHINERY, 0);
   wpe_ai_trace("edit applied %d/%d", nacc, ntot);
   free(result);
   if (op->save_id >= 0) e_switch_window(op->save_id, f);
   ai_edit_show_applied(f);
  } else {
   ai_edit_report_discarded(f, nacc);
  }
 }
 wpe_ai_segs_free(segs, nseg);
 free(clean);
 ai_op_free(op);
}

/**
 * ai_edit_deliver - The Edit done path: review and apply, then the queue.
 * @op: the finished Edit task.
 *
 * Run at once when the reply lands with the editor idle, or later from the
 * key loop when it landed behind a dialog; either way the queued follow-up
 * request (if any) starts only after the review has ended.
 */
static void ai_edit_deliver(ai_async_op *op)
{
 ai_edit_done(op);
 ai_queue_run();                    /* start the next queued request, if any */
}

/* fd-loop callback for the background Edit stream. */
static void ai_edit_fd_cb(int fd, void *data)
{
 ai_async_op *op = data;
 int done = 0;
 (void)fd;
 if (wpe_ai_stream_pump(op->st, ai_op_collect, op, &done) < 0) {
  FENSTER *f = op->f;
  ECNT *cn = op->cn;
  char line[AI_OP_FAILURE_LINE_MAX];
  ai_op_failure_line(op->st, "[AI edit]", line, sizeof line);
  ai_op_detach(op);
  if (e_window_is_open(cn, f)) ai_pane(f, line, AI_ROLE_ERROR, 0);
  ai_op_free(op);
  ai_queue_run();
  return;
 }
 if (done) {
  ai_op_capture_failure(op);                /* before the stream goes */
  ai_op_capture_usage(op);
  ai_op_reply_complete(op, AI_REPLY_EDIT);
  return;
 }
 ai_stream_watch(op->fd, op->st, ai_edit_fd_cb, op);
}

/* ---- generic multi-turn driver (Agent, Plan) -------------------------------
 * Each turn is an async stream.  When it completes, op->process() decides the
 * next move (continue with a tool result, or stop); the driver then either
 * starts the next turn or calls op->finish() to wrap up.  All from the fd
 * callback, at the top-level idle point -- the editor stays interactive across
 * every turn. */
static void ai_conv_finish(ai_async_op *op);
static void ai_conv_fd_cb(int fd, void *data);
static void ai_conv_after_process(ai_async_op *op, int r);

/* What process() answers when its tool's result comes later, from the loop
   (a web page): the task waits with nothing in flight but that page. */
#define AI_PROCESS_WAITS 2

/* ---- the window budget: fold the oldest steps, move up, or say no ----------
 * A local model forgets the start of a prompt longer than its window without
 * saying so.  Before every turn the conversation is measured against the
 * window less the room for the answer; past WPE_AI_FOLD_PERCENT of it the
 * oldest exchanges are folded into one ledger message, and a task whose
 * launch messages alone do not fit is moved to the larger-window fallback
 * model or refused. */

/* Room for the pane lines of a fold and of a refusal. */
#define AI_FOLD_LINE_MAX   200
#define AI_REFUSE_LINE_MAX 640
#define AI_REFUSE_ADVICE_MAX 200   /* the fallback sentence of the refusal */
/* Tokens in a "k", as the pane reads window sizes. */
#define AI_TOKENS_PER_K    1024

static char *ai_plan_state_text(void);

/**
 * ai_ml_drop_range - Remove the messages [@from, @to) of a conversation.
 * @m: the conversation.
 */
static void ai_ml_drop_range(struct ai_mlist *m, int from, int to)
{
 int i;
 for (i = from; i < to; i++) { free(m->role[i]); free(m->content[i]); }
 memmove(m->role + from, m->role + to, (size_t)(m->n - to) * sizeof *m->role);
 memmove(m->content + from, m->content + to, (size_t)(m->n - to) * sizeof *m->content);
 m->n -= to - from;
}

/**
 * ai_ml_insert - Put a message at index @at, the later ones moving down.
 * @m: the conversation; @role, @content: the message.
 */
static void ai_ml_insert(struct ai_mlist *m, int at, const char *role, const char *content)
{
 char *r, *c;
 ai_ml_add(m, role, content);                    /* appended, then moved into place */
 r = m->role[m->n - 1];
 c = m->content[m->n - 1];
 memmove(m->role + at + 1, m->role + at, (size_t)(m->n - 1 - at) * sizeof *m->role);
 memmove(m->content + at + 1, m->content + at, (size_t)(m->n - 1 - at) * sizeof *m->content);
 m->role[at] = r;
 m->content[at] = c;
}

/**
 * ai_budget_room - The tokens one answer of this run may take.
 * @op: the multi-turn task.  Return: what a cut reply raised it to, else AIMaxOutputTokens.
 */
static int ai_budget_room(const ai_async_op *op)
{
 return op->max_output > 0 ? op->max_output : e_ai_max_output;
}

/**
 * ai_budget_bytes_for - The bytes a conversation to @model may weigh.
 * @room: the tokens an answer may take; @model: the model, NULL for the
 * configured one.
 *
 * Return: the window less the answer room and the margin, in bytes; 0 when
 * the window is not known (a hosted backend with no AIContextTokens), which
 * means there is no budget to keep.
 */
static size_t ai_budget_bytes_for(int room, const char *model)
{
 if (!wpe_ai_window_known())
  return 0;
 return wpe_ai_bytes_for_tokens(wpe_ai_input_tokens(wpe_ai_window_of_model(model), room));
}

/**
 * ai_budget_place_ledger - Put the ledger's message right after the launch messages.
 * @op: the task.
 *
 * Made once, then replaced in place at every fold, so the messages before it
 * (system, prior turns, goal) stay the same bytes from one turn to the next
 * and the server keeps them cached.
 * Return: 0, or -1 when memory ran out.
 */
static int ai_budget_place_ledger(ai_async_op *op)
{
 char *plan = op->ledger.plan_seen ? ai_plan_state_text() : NULL;
 char *text = wpe_ai_ledger_text(&op->ledger, plan);
 free(plan);
 if (!text)
  return -1;
 if (op->ledger_at < 0) {
  ai_ml_insert(&op->ml, op->anchor_n, "user", text);
  op->ledger_at = op->anchor_n;
 } else {
  free(op->ml.content[op->ledger_at]);
  op->ml.content[op->ledger_at] = text;
  return 0;
 }
 free(text);
 return 0;
}

/**
 * ai_budget_say_fold - Tell the user and the trace that older steps were folded.
 * @op: the task; @msgs: the messages taken out, in @steps exchanges;
 * @before: the conversation's bytes before.
 */
static void ai_budget_say_fold(ai_async_op *op, int msgs, int steps, size_t before)
{
 char line[AI_FOLD_LINE_MAX], now[16], win[16];
 size_t after = ai_ml_bytes(&op->ml);
 op->folds++;
 wpe_ai_trace("agent fold dropped=%d kept=%d est_before=%ld est_after=%ld",
              msgs, op->ml.n, wpe_ai_tokens_for_bytes(before),
              wpe_ai_tokens_for_bytes(after));
 if (!e_window_is_open(op->cn, op->f))
  return;
 wpe_ai_tokens_short((int)wpe_ai_tokens_for_bytes(before), now, sizeof now);
 wpe_ai_tokens_short(wpe_ai_window_of_model(op->model), win, sizeof win);
 WPE_FMT_SHOWN(line, "[agent] context folded: %d steps summarised (ctx %s/%s)", steps, now, win);
 ai_pane(op->f, line, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_budget_exchanges - Where each exchange of the run begins.
 * @op: the task; @nx: set to how many exchanges there are; @lead: set to the
 * index of the first one (everything before it is a launch message or the ledger).
 *
 * An exchange is a reply of the model and the messages that came back for it
 * up to the next reply: one tool result in the agent, none or one in a
 * Multi-file edit that only proposed.  Counting by position would pair a
 * call with the wrong result.
 * Return: a malloc'd array of @nx + 1 message indexes, the last being the end
 * of the conversation; NULL out of memory.
 */
static int *ai_budget_exchanges(const ai_async_op *op, int *nx, int *lead)
{
 int i, k = 0, first = op->anchor_n + (op->ledger_at >= 0 ? 1 : 0), *start;
 while (first < op->ml.n && strcmp(op->ml.role[first], "assistant"))
  first++;
 start = malloc((size_t)(op->ml.n - first + 2) * sizeof *start);
 if (!start)
  return NULL;
 for (i = first; i < op->ml.n; i++)
  if (!strcmp(op->ml.role[i], "assistant"))
   start[k++] = i;
 start[k] = op->ml.n;
 *nx = k;
 *lead = first;
 return start;
}

/**
 * ai_budget_exchange_sizes - The bytes of each exchange and of everything before them.
 * @op: the task; @start, @nx, @lead: from ai_budget_exchanges; @other: set to
 * the bytes before the first exchange.
 * Return: a malloc'd array of @nx sizes, NULL out of memory.
 */
static size_t *ai_budget_exchange_sizes(const ai_async_op *op, const int *start, int nx,
                                        int lead, size_t *other)
{
 size_t *sz = malloc((size_t)(nx ? nx : 1) * sizeof *sz);
 int i, k;
 if (!sz)
  return NULL;
 *other = 0;
 for (i = 0; i < lead; i++)
  *other += strlen(op->ml.content[i]);
 for (k = 0; k < nx; k++) {
  sz[k] = 0;
  for (i = start[k]; i < start[k + 1]; i++)
   sz[k] += strlen(op->ml.content[i]);
 }
 return sz;
}

/**
 * ai_budget_plan_fold - How many of the oldest exchanges a fold down to @limit would take.
 * @op: the task; @limit: the bytes the conversation must come down to;
 * @start_out: where to put the exchanges' starts (malloc'd, the caller frees), or NULL;
 * @lead_out: set to the index of the first exchange; @bound_out: set to the
 * room the ledger may take.
 *
 * Changes nothing, so a caller can ask whether a fold would free anything
 * before it commits to one (Alt-A L offers a retry only when it would).
 * Return: the exchanges to fold, 0 when none can be.
 */
static int ai_budget_plan_fold(const ai_async_op *op, size_t limit, int **start_out, int *lead_out,
                               size_t *bound_out)
{
 size_t *sizes, other, bound = wpe_ai_ledger_bound(limit), held = 0;
 int *start, nx = 0, lead = 0, drop = 0;
 if (op->ledger_at >= 0)
  held = strlen(op->ml.content[op->ledger_at]);
 start = ai_budget_exchanges(op, &nx, &lead);
 sizes = start ? ai_budget_exchange_sizes(op, start, nx, lead, &other) : NULL;
 if (sizes)
  drop = wpe_ai_fold_plan(sizes, nx, other, limit, bound > held ? bound - held : 0);
 free(sizes);
 if (start_out)
  *start_out = start;
 else
  free(start);
 *lead_out = lead;
 *bound_out = bound;
 return drop;
}

/**
 * ai_budget_fold - Fold the oldest exchanges into the ledger.
 * @op: the task; @limit: the bytes the conversation must come down to.
 *
 * What the user gets: a task that reads many files goes on past the window
 * instead of the model quietly forgetting how it began.  The launch messages
 * and the newest exchanges stay as they are; the folded ones leave a line
 * each in the ledger (what was asked, how big the answer was, which files
 * were written).
 */
static void ai_budget_fold(ai_async_op *op, size_t limit)
{
 size_t before = ai_ml_bytes(&op->ml), bound;
 int *start, lead, drop, k;
 drop = ai_budget_plan_fold(op, limit, &start, &lead, &bound);
 if (drop > 0) {
  for (k = 0; k < drop; k++)
   if (wpe_ai_ledger_add(&op->ledger, op->ml.content[start[k]],
                         start[k] + 1 < start[k + 1] ? op->ml.content[start[k] + 1] : NULL,
                         bound) != 0) {
    drop = 0;                           /* out of memory: nothing was folded */
    break;
   }
 }
 if (drop > 0) {
  int msgs = start[drop] - lead;
  ai_ml_drop_range(&op->ml, lead, start[drop]);
  (void)ai_budget_place_ledger(op);
  ai_budget_say_fold(op, msgs, drop, before);
 }
 free(start);
}

/**
 * ai_refuse_advice - Say what the user can really do about a task that does not fit.
 * @op: the refused task; @out, @size: the sentence's buffer.
 *
 * What the user gets: the way out that applies now. With no AIModelFallback
 * set it says to set one; with one set it says why the task did not move
 * to it (its window was never read, or is no larger), and a task already on
 * the fallback is told that model's window is too small as well.
 */
static void ai_refuse_advice(const ai_async_op *op, char *out, size_t size)
{
 const char *fb = e_ai_model_fallback;
 char win[16];
 if (op->model) {
  wpe_fmt_shown(out, size, "AIModelFallback (%.60s) was tried and its window is too small as well",
                op->model);
  return;
 }
 if (!fb || !*fb || (e_ai_model && !strcmp(fb, e_ai_model))) {
  wpe_fmt_shown(out, size, "set AIModelFallback to a model with a larger window");
  return;
 }
 if (!wpe_ai_window_measured(fb)) {
  wpe_fmt_shown(out, size, "AIModelFallback (%.60s) is set but the server did not tell its window, "
                "so the task cannot move to it: check the model name", fb);
  return;
 }
 wpe_ai_tokens_short(wpe_ai_window_of_model(fb), win, sizeof win);
 wpe_fmt_shown(out, size, "AIModelFallback (%.60s) is set but its window (%s) is no larger: "
               "choose a model with more room", fb, win);
}

/**
 * ai_budget_refuse - End a task that does not fit the window, in words that say what to do.
 * @op: the task; @need: the bytes the next turn needs; @have: the bytes the window allows.
 *
 * What the user gets: a line that names the numbers and the ways out that
 * apply (a larger window, a shorter task, and what the fallback model
 * setting can or cannot do now), and nothing is sent to a model that would
 * have cut the start of the task.
 */
static void ai_budget_refuse(ai_async_op *op, size_t need, size_t have)
{
 char line[AI_REFUSE_LINE_MAX], win[16], advice[AI_REFUSE_ADVICE_MAX];
 wpe_ai_tokens_short(wpe_ai_window_of_model(op->model), win, sizeof win);
 wpe_ai_trace("agent refuse reason=window need=%ld have=%ld", wpe_ai_tokens_for_bytes(need),
              wpe_ai_tokens_for_bytes(have));
 if (e_window_is_open(op->cn, op->f)) {
  ai_refuse_advice(op, advice, sizeof advice);
  WPE_FMT_SHOWN(line, "[AI] this task does not fit the model's window (ctx %s): the next "
                "request needs about %ldk tokens and %ldk are free. Raise AIContextTokens, "
                "shorten the task or the project instructions; %s", win,
                wpe_ai_tokens_for_bytes(need) / AI_TOKENS_PER_K,
                wpe_ai_tokens_for_bytes(have) / AI_TOKENS_PER_K, advice);
  ai_pane(op->f, line, AI_ROLE_ERROR, 0);
 }
 if (!op->run_start)
  op->run_start = time(NULL);        /* a run that never sent a turn still says how it ended */
 op->end_reason = AI_END_WINDOW;
 ai_conv_end(op);
}

/**
 * ai_budget_move_up - Start the task on the AIModelFallback model when its window is larger.
 * @op: the task; @need: the bytes the next turn needs.
 * Return: 1 when the task now runs on the fallback model, 0 when there is none that fits.
 */
static int ai_budget_move_up(ai_async_op *op, size_t need)
{
 const char *fb = e_ai_model_fallback;
 char line[AI_FOLD_LINE_MAX], was[16], now[16];
 if (op->model || !fb || !*fb || (e_ai_model && !strcmp(fb, e_ai_model)))
  return 0;
 if (!wpe_ai_window_measured(fb))
  return 0;                        /* a window nobody asked the server for is no promise */
 if (ai_budget_bytes_for(ai_budget_room(op), fb) < need)
  return 0;
 wpe_ai_tokens_short(wpe_ai_window_of_model(NULL), was, sizeof was);
 wpe_ai_tokens_short(wpe_ai_window_of_model(fb), now, sizeof now);
 op->model = strdup(fb);
 if (!op->model)
  return 0;
 wpe_ai_trace("agent fallback model=%s window=%d", fb, wpe_ai_window_of_model(fb));
 if (e_window_is_open(op->cn, op->f)) {
  WPE_FMT_SHOWN(line, "[agent] the task does not fit this model's window (%s): using %s (%s)",
                was, fb, now);
  ai_pane(op->f, line, AI_ROLE_MACHINERY, 0);
 }
 return 1;
}

/**
 * ai_budget_make_room - Keep the next turn's request inside the window.
 * @op: the multi-turn task, about to send a turn.
 *
 * Folds the oldest steps past WPE_AI_FOLD_PERCENT of the budget; when even
 * the launch messages and the last exchange do not fit, moves the task to
 * the fallback model or ends it.
 * Return: 1 when the turn may be sent, 0 when the task ended (@op is freed).
 */
static int ai_budget_make_room(ai_async_op *op)
{
 size_t budget, need;
 wpe_ai_cpt_use_model(ai_op_model_name(op));     /* the budget and the gauge speak for this model */
 budget = ai_budget_bytes_for(ai_budget_room(op), op->model);
 if (!wpe_ai_window_known())
  return 1;                          /* no window to keep; a budget of 0 in a known one refuses below */
 if (ai_ml_bytes(&op->ml) > budget / 100 * WPE_AI_FOLD_PERCENT)
  ai_budget_fold(op, budget / 100 * WPE_AI_FOLD_PERCENT);
 need = ai_ml_bytes(&op->ml);
 if (need <= budget || ai_budget_move_up(op, need))
  return 1;
 ai_budget_refuse(op, need, budget);
 return 0;
}

/**
 * ai_op_request_mode - What kind of request each turn of @op is.
 * @op: the multi-turn task.
 *
 * A multi-file plan is laid out in prose first, so its turns are plan
 * requests (a model that can think does, under AIThink auto); every other
 * multi-turn task is a tool turn.
 * Return: WPE_AI_REQ_PLAN or WPE_AI_REQ_TOOL.
 */
static int ai_op_request_mode(const ai_async_op *op)
{
 if (op->kind && !strcmp(op->kind, AI_KIND_PLAN))
  return WPE_AI_REQ_PLAN;
 return WPE_AI_REQ_TOOL;
}

static void ai_conv_next_turn(ai_async_op *op)
{
 wpe_ai_msg *msgs;
 wpe_ai_req req;
 char err[320];
 int i, n;

 if (!ai_budget_make_room(op))
  return;
 n = op->ml.n;
 msgs = malloc((n ? n : 1) * sizeof *msgs);
 if (!msgs) { ai_conv_end(op); return; }
 for (i = 0; i < n; i++) { msgs[i].role = op->ml.role[i]; msgs[i].content = op->ml.content[i]; }
 req.model = op->model; req.msgs = msgs; req.nmsgs = n;
 req.mode = ai_op_request_mode(op);
 req.max_output = op->max_output;
 err[0] = '\0';
 if (!op->run_start)
  op->run_start = time(NULL);
 op->turn_start_ms = ai_now_ms();
 /* Opening the stream can wait in the loop (a CLI backend's containment
  * probe), and the heartbeat fires meanwhile: the task's waiting line is
  * bound and its clock started before that, so the task the heartbeat sees
  * is whole. */
 op->start = time(NULL);
 op->paused = 0;
 op->spin = ai_spin_begin(op->f, op->label);
 op->st = wpe_ai_stream_start(&req, err, sizeof err);
 free(msgs);
 if (!op->st) {
  ai_spin_end(&op->spin, op->cn);   /* the error line takes the waiting line's place */
  if (e_window_is_open(op->cn, op->f)) {
   char l[360]; snprintf(l, sizeof l, "%s: %s", op->label, err[0] ? err : "stream failed");
   ai_pane(op->f, l, AI_ROLE_ERROR, 0);
  }
  op->end_reason = AI_END_ERROR;
  ai_conv_end(op);
  return;
 }
 op->fd = wpe_ai_stream_fd(op->st);
 op->acc_len = 0;
 if (op->acc) op->acc[0] = '\0';
 free(op->err_msg);
 op->err_msg = NULL;
 ai_stream_watch(op->fd, op->st, ai_conv_fd_cb, op);
}

/* ----- the choices of a long wait: keep waiting, retry shorter, the policy -- */

/* Room for the line that says a turn is sent again shorter, and for a size ("27k"). */
#define AI_STALL_LINE_MAX 200
#define AI_STALL_SIZE_MAX 16

/**
 * ai_live_key_label - The key of an assistant action as the key table spells it.
 * @action: WPE_ACT_AI_*; @buf, @n: room for the label.
 *
 * The prefix and the letter both come from the table, so a rebinding changes
 * what the notice tells the user to press.
 * Return: @buf, or NULL when the table names no key for the action.
 */
static const char *ai_live_key_label(int action, char *buf, size_t n)
{
 const char *prefix = wpe_binding_key_name(WPE_ACT_AI_PREFIX, ai_menu_style());
 int letter = wpe_binding_first_code((WpeAction)action, ai_menu_style(), WPE_CTX_PREFIX_AI);
 if (!prefix || letter <= 0)
  return NULL;
 wpe_fmt_shown(buf, n, "%s %c", prefix, letter);
 return buf;
}

/**
 * ai_live_kind_can_fold - Does this kind of task build a conversation the editor can fold?
 * @op: the task.
 *
 * The agent and the multi-file plan do; chat, Edit and Complete send one
 * request that is not the editor's to shorten.
 */
static int ai_live_kind_can_fold(const ai_async_op *op)
{
 if (!op->kind)
  return 0;
 return !strcmp(op->kind, AI_KIND_AGENT) || !strcmp(op->kind, AI_KIND_PLAN);
}

/**
 * ai_live_fold_would_shrink - Would folding one more step make the request smaller?
 * @op: the task.
 *
 * Asks the fold's own plan (the newest exchange and the launch messages are
 * never folded), so Alt-A L is offered only when it can do something.
 */
static int ai_live_fold_would_shrink(const ai_async_op *op)
{
 size_t bound, bytes = ai_ml_bytes(&op->ml);
 int lead;
 if (bytes == 0)
  return 0;
 return ai_budget_plan_fold(op, bytes - 1, NULL, &lead, &bound) > 0;
}

/**
 * ai_live_retry_state - Is a retry with less context open to this task, and why not?
 * @op: the task.
 *
 * Return: WPE_AI_LIVE_RETRY_*: never (chat, Edit, a command-line backend),
 * spent (the run used every retry it may), later (nothing in flight, a box
 * is open, a stop is asked, or nothing is left to fold), or now.
 */
static int ai_live_retry_state(ai_async_op *op)
{
 if (!ai_live_kind_can_fold(op) || op->live.phase == WPE_AI_LIVE_PHASE_PROCESS)
  return WPE_AI_LIVE_RETRY_NEVER;
 if (op->stall_retries >= WPE_AI_STALL_RETRIES_RUN)
  return WPE_AI_LIVE_RETRY_SPENT;
 if (!ai_op_stream(op) || op->paused || op->stop_asked || !ai_live_fold_would_shrink(op))
  return WPE_AI_LIVE_RETRY_LATER;
 return WPE_AI_LIVE_RETRY_NOW;
}

#ifdef WPE_AI_AGENT_HOST
static int  host_live_notice_stands(void);
static void host_live_keep_waiting(void);
#else
#define host_live_notice_stands() 0
#define host_live_keep_waiting() ((void)0)
#endif

/**
 * ai_live_task_notice_stands - Does a notice stand for the running assistant task?
 *
 * The task's own wait (a model's server or a command-line backend), not the
 * hosted engine's, which has its own clock.
 */
static int ai_live_task_notice_stands(void)
{
 return g_ai_op && wpe_ai_live_notice_stands(&g_ai_op->live);
}

/**
 * ai_live_keep_offered - Does the Alt-A menu offer Keep waiting?
 *
 * While a notice stands for the running task, whatever its kind, or for a
 * hosted engine's turn.
 */
static int ai_live_keep_offered(void)
{
 return ai_live_task_notice_stands() || host_live_notice_stands();
}

/**
 * ai_live_retry_offered - Does the Alt-A menu offer Retry with less context?
 *
 * While a notice stands for a task whose turn can be sent again shorter.
 */
static int ai_live_retry_offered(void)
{
 return ai_live_task_notice_stands() && ai_live_retry_state(g_ai_op) == WPE_AI_LIVE_RETRY_NOW;
}

/**
 * ai_live_keep_waiting - Put the notice away for one more notice time.
 * @op: the task; @by: who chose, "key" or "policy" (for the trace).
 */
static void ai_live_keep_waiting(ai_async_op *op, const char *by)
{
 wpe_ai_live_keep_waiting(&op->live);
 wpe_ai_trace("agent wait keep=%d by=%s", op->live.kept, by);
}

/**
 * ai_live_retry_shorter - Send the held turn again with less context.
 * @op: the multi-turn task whose stream is silent; @by: "key" or "policy".
 *
 * What the user gets: a turn that a slow server holds is given up and sent
 * again with the oldest step folded into the ledger, so the model reads a
 * shorter prompt.  The launch messages and the newest exchange stay as they
 * were.  It is not a step of the run (the step limit counts tool calls) and
 * not a cancel (the run goes on), and it has its own bound, so a server that
 * stays slow ends the run instead of being asked for ever.
 */
static void ai_live_retry_shorter(ai_async_op *op, const char *by)
{
 char was[AI_STALL_SIZE_MAX], now[AI_STALL_SIZE_MAX], line[AI_STALL_LINE_MAX];
 size_t before = ai_ml_bytes(&op->ml);
 long est_before = wpe_ai_tokens_for_bytes(before), est_after;
 op->stall_retries++;
 ai_op_stream_close(op);
 ai_live_forget(op);                  /* the notice described the stream just closed: no key of it is on offer now */
 ai_spin_end(&op->spin, op->cn);
 ai_budget_fold(op, before - 1);
 est_after = wpe_ai_tokens_for_bytes(ai_ml_bytes(&op->ml));
 wpe_ai_trace("agent stall retry=%d est_before=%ld est_after=%ld by=%s", op->stall_retries,
              est_before, est_after, by);
 if (e_window_is_open(op->cn, op->f)) {
  wpe_ai_tokens_short((int)est_before, was, sizeof was);
  wpe_ai_tokens_short((int)est_after, now, sizeof now);
  WPE_FMT_SHOWN(line, "[agent] retrying with a shorter context (%s -> %s tokens)", was, now);
  ai_pane(op->f, line, AI_ROLE_MACHINERY, 0);
 }
 ai_conv_next_turn(op);
}

/**
 * ai_live_end_by_policy - End the request that AIStallPolicy gives up on.
 * @op: the task; @st: its stream; @in: this heartbeat's facts.
 *
 * The stream ends through the path every failed stream takes, as a stall,
 * with a line that names the key.
 */
static void ai_live_end_by_policy(ai_async_op *op, wpe_ai_stream *st, const wpe_ai_live_in *in,
                                  int policy)
{
 char peer[AI_LIVE_PEER_MAX], why[AI_LIVE_WHY_MAX];
 wpe_ai_stream_peer(st, peer, sizeof peer);
 wpe_ai_live_policy_stop_text(policy, peer, in->silence_ms / AI_LIVE_MS_PER_S,
                              op->stall_retries, why, sizeof why);
 wpe_ai_stream_abandon_stalled(st, why);
 wpe_fd_dispatch(wpe_ai_stream_fd(st));
}

/**
 * ai_live_policy_still_stalled - Is the task the policy chose for still waiting on its notice?
 * @op: the task the heartbeat chose for, or NULL.
 *
 * Between the heartbeat's choice and the key loop's turn the answer can come,
 * the run can end, or the user can press the key of the notice.  Then nothing
 * is left to do and the turn work must do nothing.
 * Return: 1 when @op is the running task and its notice still stands.
 */
static int ai_live_policy_still_stalled(ai_async_op *op)
{
 return op && g_ai_op == op && wpe_ai_live_notice_stands(&op->live);
}

/**
 * ai_live_policy_act_now - What AIStallPolicy says to do about @op with what the stream says now.
 * @op: the task; @in: the stream's facts now; @p: receives what the policy was told.
 *
 * The one place the policy is asked, at the heartbeat and again at the key
 * loop's turn.
 * Return: WPE_AI_LIVE_ACT_*.
 */
static int ai_live_policy_act_now(ai_async_op *op, const wpe_ai_live_in *in,
                                  wpe_ai_live_policy_in *p)
{
 memset(p, 0, sizeof *p);
 p->policy = e_ai_stall_policy;
 p->phase = in->phase;
 p->verdict = op->live.found.verdict;
 p->retry = ai_live_retry_state(op);
 p->silence_ms = in->silence_ms;
 p->expected_ms = in->expected_ms;
 return wpe_ai_live_policy_act(p);
}

/**
 * ai_live_policy_do_at_turn - Do what the policy says now, between two keys.
 * @data: the generation of the task the heartbeat chose for, not its address.
 *
 * What the user gets: the policy's keep or retry is done with the editor idle
 * and not from inside the heartbeat's timer.  It is decided again here from
 * what the server says now (a model that began loading since the heartbeat
 * is waited for, not retried), and a run that ended or was answered in the
 * meantime, even one that has a new run at the same address, is left alone.
 */
static void ai_live_policy_do_at_turn(void *data)
{
 ai_async_op *op = ai_op_of_gen((unsigned long)(uintptr_t)data);
 wpe_ai_stream *st;
 wpe_ai_live_policy_in p;
 wpe_ai_live_in in;

 if (!ai_live_policy_still_stalled(op))
  return;
 st = ai_op_stream(op);
 if (!st)
  return;
 ai_live_read_stream(st, &in);
 switch (ai_live_policy_act_now(op, &in, &p)) {
 case WPE_AI_LIVE_ACT_KEEP:
  wpe_ai_trace("agent policy at turn keep");
  ai_live_keep_waiting(op, "policy");
  break;
 case WPE_AI_LIVE_ACT_RETRY:
  wpe_ai_trace("agent policy at turn retry");
  ai_live_retry_shorter(op, "policy");
  break;
 case WPE_AI_LIVE_ACT_END:
  wpe_ai_trace("agent policy at turn end");
  ai_live_end_by_policy(op, st, &in, p.policy);
  break;
 default:
  break;
 }
}

/**
 * ai_live_apply_policy - Do what AIStallPolicy says at a notice nobody answered.
 * @op: the task; @st: its stream; @in: this heartbeat's facts.
 *
 * What the user gets: a run nobody watches (an unattended session, a test
 * driver) is not left on a stalled server for ever and is not cut short
 * while the server is only slow; the person at the keys keeps the choice
 * when the policy is "ask".  Keeping and retrying are asked for the key
 * loop's turn: the heartbeat is a callback and does not change the task's
 * stream or open its pane itself.
 * Return: 1 when the stream is no longer the one the tick holds (ended),
 * 0 when the wait goes on, also while a keep or a retry waits for the turn.
 */
static int ai_live_apply_policy(ai_async_op *op, wpe_ai_stream *st, const wpe_ai_live_in *in)
{
 wpe_ai_live_policy_in p;
 void *gen = (void *)(uintptr_t)op->gen;
 switch (ai_live_policy_act_now(op, in, &p)) {
 case WPE_AI_LIVE_ACT_KEEP:
  wpe_paint_at_turn(ai_live_policy_do_at_turn, gen, "the assistant keeps waiting");
  return 0;
 case WPE_AI_LIVE_ACT_RETRY:
  wpe_paint_at_turn(ai_live_policy_do_at_turn, gen, "the assistant retries with less context");
  return 0;
 case WPE_AI_LIVE_ACT_END:
  ai_live_end_by_policy(op, st, in, p.policy);
  return 1;
 default:
  return 0;
 }
}

/* What the bar says when a key of the notice is pressed after the notice is gone. */
#define AI_NO_NOTICE_LINE " AI: nothing is waiting for a choice"
#define AI_NO_QUESTION_LINE " AI: no question is waiting for you"
#define AI_QUESTION_IN_TEXT_LINE " AI: the question opens when you are back in a text window"

/**
 * e_ai_menu_keep_waiting - Alt-A W: keep waiting for the model.
 * @f: the current window.
 *
 * The row is in the menu only while a notice stands.  Pressed, it puts the
 * notice away for one more notice time; the request is not touched.
 */
static int e_ai_menu_keep_waiting(FENSTER *f)
{
 if (!ai_live_keep_offered()) {
  wpe_ai_flash(f, AI_NO_NOTICE_LINE);
  return 0;
 }
 if (ai_live_task_notice_stands())
  ai_live_keep_waiting(g_ai_op, "key");
 else
  host_live_keep_waiting();
 return 0;
}

/**
 * e_ai_menu_retry_shorter - Alt-A L: send the held turn again with less context.
 * @f: the current window.
 *
 * The row is in the menu only while a notice stands for a run that can be
 * sent again shorter.
 */
static int e_ai_menu_retry_shorter(FENSTER *f)
{
 if (!ai_live_retry_offered()) {
  wpe_ai_flash(f, AI_NO_NOTICE_LINE);
  return 0;
 }
 ai_live_retry_shorter(g_ai_op, "key");
 return 0;
}

/**
 * ai_question_waits - Does a question of the running task wait for the user?
 * Return: 1 while it does.
 */
static int ai_question_waits(void)
{
 return g_ai_op && g_ai_waiting_gen == g_ai_op->gen && g_ai_op->ready;
}

/**
 * e_ai_menu_open_question - Alt-A O: open the question that waits.
 * @f: the current window.
 *
 * The row is in the menu only while a question waits.  The key that opens it
 * is never its answer: it is the user's act, and the question opens at the
 * key loop's turn, whole, with nothing typed since in front of it.
 */
static int e_ai_menu_open_question(FENSTER *f)
{
 void *gen;

 if (!ai_question_waits()) {
  wpe_ai_flash(f, AI_NO_QUESTION_LINE);
  return 0;
 }
 gen = (void *)(uintptr_t)g_ai_op->gen;
 ai_question_unwait();
 ai_question_acted();
 g_ai_key_gen = g_ai_op->gen;
 wpe_paint_at_turn(ai_reply_turn, gen, "the assistant's question");
 if (!ai_screen_idle())            /* the File Manager or a list is on top: it waits for a text window */
  wpe_ai_flash(f, AI_QUESTION_IN_TEXT_LINE);
 return 0;
}

/**
 * ai_conv_report_backend_error - Tell the user a turn failed, with the reason.
 * @op: the task whose turn the backend answered with an error.
 *
 * The line "[agent] working: backend error: <reason>" used to end in "no
 * result" whatever the server had said, because the message lived in the
 * stream that was already freed; the reason is read from the op now.
 */
static void ai_conv_report_backend_error(ai_async_op *op)
{
 char l[360];
 if (!e_window_is_open(op->cn, op->f)) return;
 snprintf(l, sizeof l, "%s: backend error: %.300s", op->label,
          ai_op_backend_error_text(op, "no result"));
 ai_pane(op->f, l, AI_ROLE_ERROR, 0);
}

/**
 * ai_conv_room_to_ask_again - The room a cut turn may be asked again with.
 * @op: the run whose reply the output limit cut.
 *
 * A turn asks again at most WPE_AI_CUT_RETRIES_TURN times and a run at most
 * WPE_AI_CUT_RETRIES_RUN, and never past WPE_AI_OUTPUT_MAX, so a task too
 * large for the window ends instead of looping on a model that always runs
 * out of room.
 * Return: the tokens to ask with, 0 when the run must stop.
 */
static int ai_conv_room_to_ask_again(const ai_async_op *op)
{
 if (op->cut_turn >= WPE_AI_CUT_RETRIES_TURN)
  return 0;
 if (op->cut_run >= WPE_AI_CUT_RETRIES_RUN)
  return 0;
 return wpe_ai_output_room_after_cut(op->max_output);
}

/**
 * ai_conv_ask_cut_turn_again - Send the turn again with more room to answer.
 * @op: the run; @room: tokens the new request may answer in.
 *
 * The user benefits because a file the model could not finish in 4096 tokens
 * is asked for again in 8192 without a word from them, and the half they
 * would have got is never written.  The cut reply never joined the
 * conversation, so the model sees the same request.  The room stays raised
 * for the rest of the run.
 */
static void ai_conv_ask_cut_turn_again(ai_async_op *op, int room)
{
 char line[AI_CUT_LINE_MAX];
 op->cut_turn++;
 op->cut_run++;
 op->max_output = room;
 wpe_ai_trace("agent cut reason=%s retry=%d num_predict=%d", op->usage.reason,
              op->cut_turn, room);
 if (e_window_is_open(op->cn, op->f)) {
  WPE_FMT_SHOWN(line, "[agent] the reply was cut (%s) - retrying with more output room",
                op->usage.reason);
  ai_pane(op->f, line, AI_ROLE_MACHINERY, 0);
 }
 ai_conv_next_turn(op);
}

/**
 * ai_conv_end_on_cut - End a run whose reply was cut again and again.
 * @op: the run.
 *
 * What the user gets is the reason in words they can act on: the task does
 * not fit one answer in this window, so they split it or enlarge the window.
 * Nothing from the cut reply was applied; the review still opens for what
 * earlier turns wrote.
 */
static void ai_conv_end_on_cut(ai_async_op *op)
{
 wpe_ai_trace("agent cut reason=%s retry=none (stopped)", op->usage.reason);
 if (e_window_is_open(op->cn, op->f))
  ai_pane(op->f, "[AI] the reply was cut again - the task is too large for this window",
          AI_ROLE_ERROR, 0);
 op->end_reason = AI_END_CUT;
 ai_conv_end(op);
}

/**
 * ai_conv_on_cut - A turn's reply stopped at the output limit: never act on it.
 * @op: the run.
 *
 * Runs before the reply joins the conversation, so a half-written file or a
 * tool line without its end is neither applied nor remembered.
 */
static void ai_conv_on_cut(ai_async_op *op)
{
 int room = ai_conv_room_to_ask_again(op);
 if (room > 0)
  ai_conv_ask_cut_turn_again(op, room);
 else
  ai_conv_end_on_cut(op);
}

/**
 * ai_conv_on_exceeded - The server said the prompt did not fit: fold and ask again once.
 * @op: the run whose turn the server refused for its size.
 *
 * What the user gets: a window the editor estimated too generously costs a
 * fold and a resend, not the task.  The conversation is halved by folding
 * the oldest steps; if nothing can be folded, or the server says it again
 * for the smaller request, the run ends with the window sentence and the
 * ways out.
 */
static void ai_conv_on_exceeded(ai_async_op *op)
{
 size_t before = ai_ml_bytes(&op->ml);
 int folds = op->folds;
 op->exceeded++;
 wpe_ai_trace("agent exceeded n=%d bytes=%zu", op->exceeded, before);
 if (op->exceeded == 1)
  ai_budget_fold(op, before / 2);
 if (op->exceeded > 1 || op->folds == folds) {
  ai_budget_refuse(op, before, before / 2);
  return;
 }
 ai_conv_next_turn(op);
}

/* A turn's reply is complete: hand it to process(), then continue or finish. */
static void ai_conv_on_reply(ai_async_op *op)
{
 int r;
 if (wpe_ai_wait_depth() > 0)       /* the task is the caller of a wait: a step of it cannot run under one */
  wpe_ai_trace("task step under a kept wait");
 op->paused = 1;                    /* no spinner while process() may go modal   */
 ai_spin_end(&op->spin, op->cn);    /* what process() writes takes the line's place */
 ai_op_stream_close(op);            /* leave the loop before any modal review    */
 ai_op_note_turn(op);               /* before the reply joins the conversation   */
 /* A backend failure (e.g. the claude CLI not logged in) is not a turn to act
    on: do NOT feed it to process(), which could run a tool call or apply an
    edit parsed from an error string.  Report and stop. */
 if (op->had_error && ai_op_said_context_exceeded(op)) {
  ai_conv_on_exceeded(op);
  return;
 }
 if (op->had_error) {
  ai_conv_report_backend_error(op);
  wpe_ai_trace("conv error (stopped)");
  op->end_reason = AI_END_ERROR;
  ai_conv_end(op);
  return;
 }
 op->exceeded = 0;                  /* an answer of any kind: "twice in a row" starts again */
 if (wpe_ai_usage_is_cut(&op->usage)) {
  ai_conv_on_cut(op);
  return;
 }
 op->cut_turn = 0;                  /* a whole reply: the next turn may ask again */
 ai_ml_add(&op->ml, "assistant", op->acc ? op->acc : "");
 r = op->process ? op->process(op, op->acc ? op->acc : "") : 1;
 if (r == AI_PROCESS_WAITS)
  return;                           /* a tool's page comes later, from the loop */
 ai_conv_after_process(op, r);
}

/**
 * ai_conv_end_if_stop_asked - End the task when a step of it asked to be stopped.
 * @op: the multi-turn task, or the chat, whose step is over.
 *
 * What the user gets: Esc (or the tool limit) in the box of a checkpoint a write needed ends the run the way
 * Esc on a run does ("[AI] cancelled"); nothing more is asked of the model.  The one place that cancels for
 * a step, called when no frame of the step is left on the stack.
 * Return: 1 when the task was cancelled and freed (the caller must not touch @op), else 0.
 */
static int ai_conv_end_if_stop_asked(ai_async_op *op)
{
 if (!op->stop_asked) return 0;
 wpe_ai_cancel();
 return 1;
}

/**
 * ai_conv_after_process - A turn's tool has its result: go on or wrap up.
 * @op: the multi-turn task; @r: what process() said (0 = keep going).
 *
 * Shared by a tool that answered at once and by a page that came later, so
 * the step limit counts both the same way.
 */
static void ai_conv_after_process(ai_async_op *op, int r)
{
 if (ai_conv_end_if_stop_asked(op)) return;
 op->iter++;
 if (r == 0)
  op->tool_calls++;
 if (r != 0 || op->iter >= op->max_iter) {
  if (op->iter >= op->max_iter && r == 0) {
   op->end_reason = AI_END_STEP_LIMIT;
   if (e_window_is_open(op->cn, op->f))
    ai_pane(op->f, "[AI] reached the step limit - Alt-A g to continue the task",
            AI_ROLE_MACHINERY, 0);
  }
  ai_conv_end(op);
  return;
 }
 ai_conv_next_turn(op);             /* keep going */
}

/**
 * ai_conv_failure_reason - The end reason for a run whose stream failed.
 * @st: the failed stream, still open.
 *
 * A reply that AIStallLimit ended reads `stall` in the trace, so a user or an
 * unattended runner tells a silent server from a broken connection.
 * Return: AI_END_STALL or AI_END_TRANSPORT.
 */
static const char *ai_conv_failure_reason(const wpe_ai_stream *st)
{
 if (wpe_ai_stream_stalled(st))
  return AI_END_STALL;
 return AI_END_TRANSPORT;
}

static void ai_conv_fd_cb(int fd, void *data)
{
 ai_async_op *op = data;
 int done = 0;
 (void)fd;
 if (wpe_ai_stream_pump(op->st, ai_op_collect, op, &done) < 0) {
  FENSTER *f = op->f;
  ECNT *cn = op->cn;
  char line[AI_OP_FAILURE_LINE_MAX];
  const char *reason = ai_conv_failure_reason(op->st);
  ai_op_failure_line(op->st, "[AI]", line, sizeof line);
  ai_op_stream_close(op);
  ai_spin_end(&op->spin, cn);       /* the error line takes the waiting line's place */
  if (e_window_is_open(cn, f)) ai_pane(f, line, AI_ROLE_ERROR, 0);
  op->transport_failed = 1;         /* the run stops on this line, no follow-up */
  wpe_ai_trace("conv transport error (stopped)");
  op->end_reason = reason;
  ai_conv_end(op);
  return;
 }
 if (done) {
  ai_op_capture_failure(op);        /* before stream_close */
  ai_op_capture_usage(op);
  ai_op_reply_complete(op, AI_REPLY_CONV);
  return;
 }
 ai_stream_watch(op->fd, op->st, ai_conv_fd_cb, op);
}

static void ai_conv_finish(ai_async_op *op)
{
 ai_op_trace_end(op, op->end_reason ? op->end_reason : AI_END_DONE);
 ai_op_stream_close(op);
 ai_spin_end(&op->spin, op->cn);    /* nothing waits any more: finish() writes here */
 ai_hb_release();                   /* stop the heartbeat before finish() modals */
 if (g_ai_op == op) {
  g_ai_op = NULL;
  wpe_closed_reason_over(WPE_CLOSED_ASSISTANT);   /* the window is free again */
 }
 g_ai_bg_win = NULL;
 if (op->finish && e_window_is_open(op->cn, op->f))
  op->finish(op);
 ai_op_free(op);
 ai_queue_run();                    /* start the next queued request, if any */
}

/* Launch a multi-turn op: op->ml is seeded, process()/finish()/max_iter set. */
static void ai_conv_start(ai_async_op *op, const char *label)
{
 op->label = label;
 op->anchor_n = op->ml.n;           /* what was composed so far is never folded */
 op->ledger_at = -1;
 wpe_ai_task_begins();
 ai_op_make_current(op);
 g_ai_bg_win = op->f;
 ai_hb_acquire(ai_op_tick);
 ai_conv_next_turn(op);
 /* keep editing the file while the agent/plan works in the background pane */
 if (g_ai_op == op && op->save_id >= 0)
  e_switch_window(op->save_id, op->cn->f[op->cn->mxedt]);
}

/**
 * ai_edit_launch - Send an Edit instruction and leave the editor live.
 * @f: the file window the change belongs to; @instr: what the user asked for.
 *
 * Split from the prompt so the same launch serves Alt-A e and a request that
 * was queued behind a running task: the user types the instruction once, and
 * it starts here either immediately or when the queue reaches it.
 */
static void ai_edit_launch(FENSTER *f, const char *instr)
{
 char err[320], line[360];
 char *cur, *user;
 static const char sys_file[] =
   "You are a precise code editor. Apply the user's instruction to the file "
   "below and return ONLY the complete modified file content - no markdown "
   "fences, no commentary, no explanation.";
 static const char sys_sel[] =
   "You are a precise code editor. The user selected a region of a file. Apply "
   "the instruction to the SELECTED REGION below and return ONLY the modified "
   "region, keeping its indentation - no markdown fences, no commentary, and do "
   "NOT include the rest of the file.";
 static const char sys_window[] =
   "You are a precise code editor. The file is too large to send whole, so you "
   "see only a window of consecutive lines around the cursor; the header gives "
   "their position in the file. Apply the instruction to the WINDOW below and "
   "return ONLY the modified window, keeping its indentation - no markdown "
   "fences, no commentary, and do NOT include the rest of the file.";
 const char *sys;
 char hdr[80];
 wpe_ai_msg msgs[2];
 wpe_ai_req req;
 ECNT *cn = f->ed;
 int save_id = -1, wi;
 int sy0 = -1, sy1 = -1;
 enum ai_edit_scope scope;
 ai_async_op *op;

 /* Pick the scope now, not when the instruction was typed: a queued request
    sends the block that is marked when it actually starts. */
 scope = ai_edit_scope_pick(f, &sy0, &sy1);
 /* Remember the edited window so focus returns to it after the pane work. */
 for (wi = 1; wi <= cn->mxedt; wi++)
  if (cn->f[wi] == f) { save_id = cn->edt[wi]; break; }
 if (ai_task_ready(f, ai_edit_launch, instr, &ai_ready_words_task) != AI_READY_NOW)
  return;

 /* The text for the model: whole file, marked block, or the window around the
    cursor on a file over the cap.  The reply is diffed and applied against the
    full buffer in ai_edit_done, never against this prompt text. */
 if (scope == AI_SCOPE_FILE)       { cur = ai_current_file_text(f);   sys = sys_file;   }
 else if (scope == AI_SCOPE_BLOCK) { cur = ai_lines_text(f, sy0, sy1); sys = sys_sel;    }
 else                              { cur = ai_lines_text(f, sy0, sy1); sys = sys_window; }
 ai_edit_scope_header(scope, sy0, sy1, e_window_text(f)->mxlines, hdr, sizeof hdr);
 if (scope == AI_SCOPE_WINDOW) ai_edit_announce_window(f, sy0, sy1);
 { char diag[1700], ow[1400]; ai_diag_block(diag, sizeof diag);
   wpe_ai_open_windows_block(f, ow, sizeof ow);
   size_t n = strlen(instr) + (cur ? strlen(cur) : 0) + strlen(diag) + strlen(ow) + sizeof hdr + 64;
   user = malloc(n);
   if (user) snprintf(user, n, "%s%s\n%s\n%s\n%s",
                      instr, diag, ow, hdr, cur ? cur : ""); }
 msgs[0].role = "system"; msgs[0].content = sys;
 msgs[1].role = "user";   msgs[1].content = user ? user : instr;
 req.model = NULL; req.msgs = msgs; req.nmsgs = 2;
 req.mode = WPE_AI_REQ_EDIT;
 req.max_output = 0;

 wpe_ai_trace("edit instr=%s", instr);
 err[0] = '\0';
 op = calloc(1, sizeof *op);
 if (!op) { free(user); free(cur); return; }
 op->st = wpe_ai_stream_start(&req, err, sizeof err);
 free(user);
 free(cur);
 if (!op->st) {
  snprintf(line, sizeof line, "[AI edit] %s", err[0] ? err : "could not start");
  ai_pane(f, line, AI_ROLE_ERROR, 1);
  free(op);
  return;
 }
 /* Register the stream on the shared fd-loop and RETURN -- the editor stays
    interactive; ai_edit_fd_cb finishes (diff + apply) when the reply lands. */
 op->f = f; op->cn = cn; op->save_id = save_id;
 op->kind = AI_KIND_EDIT;
 op->sent_text = ai_full_file_text(f);
 op->sel_y0 = sy0;                  /* -1 for a whole-file edit, else the lines sent */
 op->sel_y1 = sy1;
 op->fd = wpe_ai_stream_fd(op->st);
 op->start = time(NULL);
 op->spin = ai_spin_begin(f, ai_edit_spin_label(scope));
 ai_op_make_current(op);
 g_ai_bg_win = f;
 ai_hb_acquire(ai_op_tick);
 if (ai_stream_watch(op->fd, op->st, ai_edit_fd_cb, op) < 0)
  return;
 /* Hand focus back to the file so the user watches the change land there and
    can cancel with Esc; the pane spins in the background (its paints leave the
    caret here).  Its text is held until the reply is spliced in. */
 if (save_id >= 0)
  e_switch_window(save_id, cn->f[cn->mxedt]);
 wpe_ai_report_window_locked(f);
 wpe_ai_trace("edit stream fd=%d (async) sel=%d..%d", op->fd, op->sel_y0, op->sel_y1);
}

/* The one pane line for an editing action asked from a window that is not a
   file: the AI pane itself, Messages, a read-only viewer.  Edit, Complete and
   Multi-file all say it, so the user learns one sentence. */
#define AI_NO_FILE_LINE \
 "[AI] no file here - Edit, Complete and Multi-file work on a file window"

/**
 * ai_refuse_non_file_window - Stop an editing action asked from a non-file window.
 * @f: the window Alt-A e, c or f was pressed in.
 *
 * What the user gains: the assistant never diffs or overwrites its own pane,
 * the Messages window or a read-only viewer.  After a chat reply or a cancelled
 * task the focus rests on the pane, and the next Alt-A e used to open its
 * prompt there, diff the transcript and let "y" replace it with the file.  Now
 * nothing is sent, no prompt opens, and the pane says AI_NO_FILE_LINE; the
 * transcript is untouched.  The same question gates the three actions, through
 * wpe_ai_window_is_editable_file.
 *
 * Return: 1 when the action must stop (the pane has been told), 0 to go on.
 */
static int ai_refuse_non_file_window(FENSTER *f)
{
 if (wpe_ai_window_is_editable_file(f))
  return 0;
 ai_pane(f, AI_NO_FILE_LINE, AI_ROLE_MACHINERY, 1);
 wpe_ai_trace("edit refused: not a file window (%s)", f && f->datnam ? f->datnam : "?");
 return 1;
}

/**
 * e_ai_edit - Change the current file by instruction (Alt-A e).
 * @f: the file window.  Return: 0, the editor-action convention.
 *
 * Asks for the instruction first and only then looks at what is running, so a
 * second request can be typed while the first is still generating: it is
 * queued and starts by itself when that one ends.  A window that is not a file
 * is refused before the prompt opens (ai_refuse_non_file_window).
 */
static int e_ai_edit(FENSTER *f)
{
 static char instr[AI_PROMPT_BUF];
 int sy0 = -1, sy1 = -1;
 int have_sel;

 if (ai_refuse_non_file_window(f))
  return 0;
 have_sel = (ai_edit_scope_pick(f, &sy0, &sy1) == AI_SCOPE_BLOCK);
 instr[0] = '\0';
 if (!e_ai_prompt1(instr, have_sel ? "AI edit instruction (selection)"
                                   : "AI edit instruction", f) || !instr[0])
  return 0;
 if (wpe_ai_busy()) {
  ai_enqueue(f, ai_edit_launch, instr);
  return 0;
 }
 ai_edit_launch(f, instr);
 return 0;
}

/* ================= inline completion at the cursor (Alt-A c) ============= */

/* Payload for a completion op: the file text on each side of the cursor, kept so
   the reply can be spliced back in exactly where it was requested. */
typedef struct { char *before, *after; } ai_complete_ud;

static void ai_complete_ud_free(void *ud)
{
 ai_complete_ud *c = ud;
 if (!c) return;
 free(c->before); free(c->after); free(c);
}

/* The completion review is one hunk by nature: the box says what it is instead
   of numbering it, and lists the keys that make sense for a single hunk (the
   same keys the Edit review reads: y/Enter take it, n, q and Esc leave it). */
static const ai_review_caption ai_complete_caption = {
 " Proposed completion ",
 " y insert  n / q / Esc discard  PgUp/PgDn "
};

/* A completion review has at most three segments: the lines above the cursor
   line, the cursor line itself (the hunk), the lines below it. */
#define AI_COMPLETE_SEGS_MAX 3

/**
 * ai_copy_span - A malloc'd, NUL-terminated copy of the first @len bytes of @s.
 */
static char *ai_copy_span(const char *s, size_t len)
{
 char *out = malloc(len + 1);
 if (!out) return NULL;
 memcpy(out, s, len);
 out[len] = '\0';
 return out;
}

/**
 * ai_cursor_line_start - Where the cursor line begins inside the text before the cursor.
 * @before: the file up to the cursor.  Return: the line's first byte.
 */
static const char *ai_cursor_line_start(const char *before)
{
 const char *nl = strrchr(before, '\n');
 if (!nl) return before;
 return nl + 1;
}

/**
 * ai_cursor_line_end - Where the cursor line ends inside the text after the cursor.
 * @after: the file from the cursor on.  Return: its '\n', or the end of the text.
 */
static const char *ai_cursor_line_end(const char *after)
{
 const char *nl = strchr(after, '\n');
 if (!nl) return after + strlen(after);
 return nl;
}

/**
 * ai_lines_below_cursor - The text that follows the cursor line.
 * @line_end: where the cursor line ends (ai_cursor_line_end).
 * Return: the first byte after the line break, or "" when the cursor line is
 * the last.
 */
static const char *ai_lines_below_cursor(const char *line_end)
{
 if (*line_end == '\n') return line_end + 1;
 return line_end;
}

/**
 * ai_cursor_line_with - The cursor line with @insert placed at the cursor.
 * @prefix/@plen: the line up to the cursor; @insert: the text at the cursor,
 * "" for the line as it is; @suffix/@slen: the line from the cursor on.
 *
 * Newline-terminated, so a suggestion with line breaks of its own splits into
 * exactly the lines the file will have once it is in.  Return: malloc'd text,
 * or NULL.
 */
static char *ai_cursor_line_with(const char *prefix, size_t plen, const char *insert,
                                 const char *suffix, size_t slen)
{
 size_t ilen = strlen(insert);
 char *out = malloc(plen + ilen + slen + 2);
 if (!out) return NULL;
 memcpy(out, prefix, plen);
 memcpy(out + plen, insert, ilen);
 memcpy(out + plen + ilen, suffix, slen);
 out[plen + ilen + slen] = '\n';
 out[plen + ilen + slen + 1] = '\0';
 return out;
}

/**
 * ai_segs_add_context - Append the lines of @text as a kept-lines segment.
 * @segs/@n: the segment array and its count.
 *
 * Nothing is appended for empty text, so a completion on the first or last
 * line has no empty context segment above or below it.
 * Return: 0, or WPE_AI_DIFF_NO_MEMORY when the lines could not be held, so the
 * completion is not offered with the text above or below it missing.
 */
static int ai_segs_add_context(wpe_ai_seg *segs, int *n, const char *text)
{
 wpe_ai_seg *seg = &segs[*n];
 memset(seg, 0, sizeof *seg);
 seg->is_change = 0;
 seg->an = wpe_ai_split_lines(text, &seg->a);
 if (seg->an > 0) {
  (*n)++;
  return 0;
 }
 wpe_ai_free_lines(seg->a, 0);
 seg->a = NULL;
 if (seg->an < 0) return WPE_AI_DIFF_NO_MEMORY;
 seg->an = 0;
 return 0;
}

/**
 * ai_segs_add_change - Append the hunk in which @old_text becomes @new_text.
 * @segs/@n: the segment array and its count.
 * Return: 0, or WPE_AI_DIFF_NO_MEMORY when either side could not be held (nothing appended).
 */
static int ai_segs_add_change(wpe_ai_seg *segs, int *n, const char *old_text,
                              const char *new_text)
{
 wpe_ai_seg *seg = &segs[*n];
 memset(seg, 0, sizeof *seg);
 seg->is_change = 1;
 seg->an = wpe_ai_split_lines(old_text, &seg->a);
 seg->bn = wpe_ai_split_lines(new_text, &seg->b);
 if (seg->an < 0 || seg->bn < 0) {
  wpe_ai_free_lines(seg->a, seg->an);
  wpe_ai_free_lines(seg->b, seg->bn);
  memset(seg, 0, sizeof *seg);
  return WPE_AI_DIFF_NO_MEMORY;
 }
 (*n)++;
 return 0;
}

/**
 * ai_complete_segments_fill - Put the context above, the hunk and the context below in @segs.
 * Return: 0, or WPE_AI_DIFF_NO_MEMORY when any part could not be held.
 */
static int ai_complete_segments_fill(wpe_ai_seg *segs, int *n, const char *above, const char *old_line,
                                     const char *new_lines, const char *below)
{
 if (ai_segs_add_context(segs, n, above) != 0) return WPE_AI_DIFF_NO_MEMORY;
 if (ai_segs_add_change(segs, n, old_line, new_lines) != 0) return WPE_AI_DIFF_NO_MEMORY;
 return ai_segs_add_context(segs, n, below);
}

/**
 * ai_complete_segments - Lay a completion out as one reviewable hunk.
 * @c:     the file before and after the cursor, captured when the request left.
 * @clean: the suggestion, fences removed.
 * @out:   receives the segments (free with wpe_ai_segs_free).
 *
 * The hunk is the cursor line as it is against the lines it becomes with the
 * suggestion spliced in at the cursor; everything above and below is kept as
 * context.  The review box then shows the completion in place, with the line
 * numbers of the real file, and the accept path rebuilds the file from the very
 * segments the user looked at: no second splice, so what was shown is what
 * lands.  Return: the segment count, 0 when out of memory.
 */
static int ai_complete_segments(const ai_complete_ud *c, const char *clean,
                                wpe_ai_seg **out)
{
 const char *prefix = ai_cursor_line_start(c->before);
 const char *line_end = ai_cursor_line_end(c->after);
 const char *below = ai_lines_below_cursor(line_end);
 size_t above_len = (size_t)(prefix - c->before);
 size_t slen = (size_t)(line_end - c->after);
 char *above = ai_copy_span(c->before, above_len);
 char *old_line = ai_cursor_line_with(prefix, strlen(prefix), "", c->after, slen);
 char *new_lines = ai_cursor_line_with(prefix, strlen(prefix), clean, c->after, slen);
 wpe_ai_seg *segs = calloc(AI_COMPLETE_SEGS_MAX, sizeof *segs);
 int n = 0;

 *out = NULL;
 if (above && old_line && new_lines && segs &&
     ai_complete_segments_fill(segs, &n, above, old_line, new_lines, below) == 0) {
  *out = segs;
 } else {
  wpe_ai_segs_free(segs, n);
  n = 0;
 }
 free(above);
 free(old_line);
 free(new_lines);
 return n;
}

/**
 * ai_complete_report_discarded - Say that the completion was left out.
 * @f: the window the completion was for.
 *
 * The user pressed n, q or Esc on the box; the pane records it so the quiet
 * screen is not mistaken for a reply that never came.
 */
static void ai_complete_report_discarded(FENSTER *f)
{
 ai_pane(f, "[AI complete] discarded", AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("complete discarded");
}

/**
 * ai_complete_insert - Put the accepted completion into the file.
 * @f: the window; @op: the finished task; @newtext: the file with the
 * completion in, as rebuilt from the reviewed hunk.
 *
 * Goes through the proven whole-file path, so the insertion is one Ctrl-U undo
 * step and never a partial write, and the pane says so.
 */
static void ai_complete_insert(FENSTER *f, ai_async_op *op, const char *newtext)
{
 e_ai_apply_text(f, newtext);
 ai_pane(f, "[AI] completed at cursor - Ctrl-U to undo", AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("complete applied");
 if (op->save_id >= 0) e_switch_window(op->save_id, f);
 e_schirm(f, 1);          /* repaint the file window: the apply ran from the */
 e_cursor(f, 1);          /* fd-loop with focus on the pane, so force a redraw */
 e_refresh();
}

/**
 * ai_complete_review - Show the completion in the review box and act on the answer.
 * @f: the window; @op: the finished task; @segs/@nseg: the completion as one hunk.
 *
 * The user sees the suggestion at its place, in the same box, colours and keys
 * as an Edit hunk, and the file changes only on y or Enter; n, q and Esc leave
 * it as it was.
 */
static void ai_complete_review(FENSTER *f, ai_async_op *op, wpe_ai_seg *segs, int nseg)
{
 char *result = ai_hunk_apply(f, segs, nseg, &ai_complete_caption, NULL, NULL);
 if (!result) {
  ai_complete_report_discarded(f);
  return;
 }
 ai_complete_insert(f, op, result);
 free(result);
}

/**
 * ai_complete_ended_on_cut - Drop a completion whose reply stopped at the limit.
 * @op: the finished Complete task.
 *
 * The user gets a line saying nothing was inserted, instead of the first half
 * of a suggestion in the review box.  Frees @op when it returns 1.
 * Return: 1 when the reply was cut and @op is gone, 0 when it is whole.
 */
static int ai_complete_ended_on_cut(ai_async_op *op)
{
 if (!wpe_ai_usage_is_cut(&op->usage))
  return 0;
 ai_report_cut_reply(op, "[AI complete]");
 return 1;
}

/**
 * ai_complete_done - A completion has arrived: review it, then insert or drop it.
 * @op: the finished Complete task.
 *
 * Cleans the reply of fences only, lays it out as the one hunk the cursor line
 * becomes, and opens the review box.  A backend error or an empty suggestion
 * changes nothing and says so.
 */
static void ai_complete_done(ai_async_op *op)
{
 FENSTER *f = op->f;
 ai_complete_ud *c = op->ud;
 char *clean;
 wpe_ai_seg *segs = NULL;
 int nseg;

 ai_op_detach(op);
 if (!e_window_is_open(op->cn, f)) { ai_op_free(op); return; }
 if (ai_op_target_changed(op)) { ai_op_drop_stale(op, "[AI complete]"); return; }
 if (op->had_error) { ai_pane(f, "[AI complete] backend error", AI_ROLE_ERROR, 1); ai_op_free(op); return; }
 if (ai_complete_ended_on_cut(op)) return;
 if (op->acc_len == 0) { ai_pane(f, "[AI complete] no suggestion", AI_ROLE_MACHINERY, 0); ai_op_free(op); return; }
 clean = ai_completion_text(op->acc);
 if (!clean || !c) { free(clean); ai_op_free(op); return; }
 if (!*clean) {
  ai_pane(f, "[AI complete] no suggestion", AI_ROLE_MACHINERY, 0);
  free(clean);
  ai_op_free(op);
  return;
 }
 nseg = ai_complete_segments(c, clean, &segs);
 if (nseg > 0)
  ai_complete_review(f, op, segs, nseg);
 wpe_ai_segs_free(segs, nseg);
 free(clean);
 ai_op_free(op);
}

/**
 * ai_complete_deliver - The Complete done path: review and insert, then the queue.
 * @op: the finished Complete task.
 *
 * Run at once when the reply lands with the editor idle, or later from the
 * key loop when it landed behind a dialog, so the review box never opens over
 * a dialog and a key typed into the dialog is never read as its answer.
 */
static void ai_complete_deliver(ai_async_op *op)
{
 ai_complete_done(op);
 ai_queue_run();
}

static void ai_complete_fd_cb(int fd, void *data)
{
 ai_async_op *op = data;
 int done = 0;
 (void)fd;
 if (wpe_ai_stream_pump(op->st, ai_op_collect, op, &done) < 0) {
  FENSTER *f = op->f; ECNT *cn = op->cn;
  char line[AI_OP_FAILURE_LINE_MAX];
  ai_op_failure_line(op->st, "[AI complete]", line, sizeof line);
  ai_op_detach(op);
  if (e_window_is_open(cn, f)) ai_pane(f, line, AI_ROLE_ERROR, 0);
  ai_op_free(op); ai_queue_run(); return;
 }
 if (done) {
  ai_op_capture_failure(op);
  ai_op_capture_usage(op);
  ai_op_reply_complete(op, AI_REPLY_COMPLETE);
  return;
 }
 ai_stream_watch(op->fd, op->st, ai_complete_fd_cb, op);
}

/**
 * e_ai_complete - Fill in code at the cursor (Alt-A c).
 * Sends the code around the cursor to the model; when the reply arrives the
 * suggestion is shown at its place in the review box, and y or Enter inserts
 * it exactly at the cursor as one undo step (Ctrl-U reverts) -- a local,
 * low-ceremony alternative to chat/edit for "finish this line/block".  The
 * editor stays interactive while the model works.
 */
static void ai_launch_complete(FENSTER *f, const char *goal);

/* How much of the text before and after the cursor the prompt carries.  The
   whole file is split for the splice, but a completion only needs the code
   around the cursor, and the rest is prompt the user pays for. */
#define AI_COMPLETE_BEFORE_MAX 2000
#define AI_COMPLETE_AFTER_MAX   800

/**
 * ai_cursor_byte_offset - Where the cursor is in the file's text, in bytes.
 * @b: the buffer.
 *
 * The completion is spliced back as before + suggestion + after, so the split
 * has to land exactly where the caret is, counting one byte per line for the
 * newline the buffer does not store. Every index is clamped, because a caret
 * past the end of its line or a line past the end of the buffer are both
 * states the editor allows and neither may read outside the text.
 * Return: the offset, never past the end of @b's text.
 */
static size_t ai_cursor_byte_offset(BUFFER *b)
{
 size_t off = 0;
 int y = b->b.y, x = b->b.x, i, ll;

 if (y < 0) y = 0;
 if (y > b->mxlines - 1) y = b->mxlines - 1;
 for (i = 0; i < y && i < b->mxlines; i++)
  off += ai_line_bytes(b, i);
 ll = wpe_row_len(b, y);
 if (ll < 0) ll = 0;
 if (x > ll) x = ll;
 if (x < 0) x = 0;
 return (off + (size_t)x);
}

/**
 * ai_split_text_at - Cut @text in two at @off.
 * @text: the file's text; @off: where to cut, clamped to the text's length;
 * @before/@after: the two halves, both malloc'd, on success.
 *
 * Return: 0, or -1 with nothing allocated when the memory was not there.
 */
static int ai_split_text_at(const char *text, size_t off, char **before, char **after)
{
 size_t len = strlen(text);

 if (off > len) off = len;
 *before = malloc(off + 1);
 *after = strdup(text + off);
 if (!*before || !*after) {
  free(*before); free(*after);
  *before = *after = NULL;
  return (-1);
 }
 memcpy(*before, text, off);
 (*before)[off] = '\0';
 return (0);
}

/**
 * ai_complete_prompt - The user message a completion asks the model.
 * @before/@after: the file's text either side of the caret.
 *
 * The caret is marked rather than described, and only the code around it is
 * sent: a whole file would cost the user tokens for text the completion does
 * not read.
 * Return: the malloc'd message, or NULL.
 */
static char *ai_complete_prompt(const char *before, const char *after)
{
 size_t bl = strlen(before);
 const char *tail = bl > AI_COMPLETE_BEFORE_MAX
                      ? before + (bl - AI_COMPLETE_BEFORE_MAX) : before;
 size_t n = strlen(tail) + AI_COMPLETE_AFTER_MAX + 100;
 char *user = malloc(n);

 if (!user) return NULL;
 snprintf(user, n, "%s<CURSOR>%.*s", tail, AI_COMPLETE_AFTER_MAX, after);
 return user;
}

static int e_ai_complete(FENSTER *f)
{
 char err[320], line[360];
 char *text, *before, *after, *user = NULL;
 ai_complete_ud *ud;
 ai_async_op *op;
 ai_question_acted();                 /* he asked for the completion: that is his act */
 BUFFER *b = e_window_text(f);
 ECNT *cn = f->ed;
 int save_id = -1, wi;
 size_t off;
 static const char sys[] =
   "You are a code completion engine. Complete the code at the <CURSOR> marker. "
   "Return ONLY the text to insert at the cursor -- no markdown fences, no "
   "commentary, and do not repeat the surrounding code.";
 wpe_ai_msg msgs[2];
 wpe_ai_req req;

 if (ai_refuse_non_file_window(f)) return 0;
 if (wpe_ai_busy()) { ai_enqueue(f, ai_launch_complete, ""); return 0; }
 if (ai_task_ready(f, ai_launch_complete, "", &ai_ready_words_task) != AI_READY_NOW)
  return 0;

 /* Split the COMPLETE file at the cursor: the reply is spliced back as
    before + suggestion + after, so a capped copy here would drop the tail.
    Only the prompt below is trimmed to the context around the cursor. */
 text = ai_full_file_text(f);
 if (!text) return 0;
 off = ai_cursor_byte_offset(b);
 if (ai_split_text_at(text, off, &before, &after)) {
  free(text);
  return 0;
 }
 free(text);

 user = ai_complete_prompt(before, after);
 if (!user) { free(before); free(after); return 0; }

 msgs[0].role = "system"; msgs[0].content = sys;
 msgs[1].role = "user";   msgs[1].content = user;
 req.model = NULL; req.msgs = msgs; req.nmsgs = 2;
 req.mode = WPE_AI_REQ_COMPLETE;
 req.max_output = 0;

 for (wi = 1; wi <= cn->mxedt; wi++) if (cn->f[wi] == f) { save_id = cn->edt[wi]; break; }

 op = calloc(1, sizeof *op);
 ud = calloc(1, sizeof *ud);
 if (!op || !ud) { free(op); free(ud); free(before); free(after); free(user); return 0; }
 ud->before = before; ud->after = after;
 op->st = wpe_ai_stream_start(&req, err, sizeof err);
 free(user);
 if (!op->st) {
  snprintf(line, sizeof line, "[AI complete] %s", err[0] ? err : "could not start");
  ai_pane(f, line, AI_ROLE_ERROR, 1);
  ai_complete_ud_free(ud); free(op);
  return 0;
 }
 op->f = f; op->cn = cn; op->save_id = save_id;
 op->kind = AI_KIND_COMPLETE;
 op->sent_text = ai_full_file_text(f);
 op->sel_y0 = op->sel_y1 = -1;
 op->ud = ud; op->free_ud = ai_complete_ud_free;
 op->fd = wpe_ai_stream_fd(op->st);
 op->start = time(NULL);
 op->spin = ai_spin_begin(f, "[AI] completing");
 ai_op_make_current(op);
 g_ai_bg_win = f;
 ai_hb_acquire(ai_op_tick);
 if (ai_stream_watch(op->fd, op->st, ai_complete_fd_cb, op) < 0)
  return 0;
 if (save_id >= 0) e_switch_window(save_id, cn->f[cn->mxedt]);
 wpe_ai_report_window_locked(f);
 wpe_ai_trace("complete stream fd=%d off=%zu", op->fd, off);
 return 0;
}

/**
 * ai_launch_complete - Queue hook: run the completion now that nothing else is.
 * @f: the window the user asked to complete in; @goal: unused, Complete takes
 * no instruction.
 *
 * What the user gains: Alt-A c pressed during another task is not lost; the
 * suggestion arrives at the cursor as soon as the running task is done.
 */
static void ai_launch_complete(FENSTER *f, const char *goal)
{
 (void)goal;
 e_ai_complete(f);
}

/* ======================= model picker =================================== */

/* ---- a picker a field of the AI settings dialog opens --------------------
 * A list a field opens drops down from that field, as a history or a combo
 * list does: below it, its text at the field's value column, above it when the
 * rows below cannot hold the list, and never over the field itself.  The cell
 * to drop from is read off the dialog the picker already floats over, so a
 * resize that moves the dialog moves the picker with it, and the waiting box,
 * the list and the reason box of one picker share one anchor: the box does not
 * jump when the server's answer comes. */

/* A picker no dialog field opened: it keeps the placement rule it always had. */
#define AI_PICKER_NO_FIELD 0

/* The open AI settings dialog, shared with e_ai_options below so a picker can
   anchor at the field of the dialog it floats over. */
static W_OPTSTR *g_ai_opt_dlg;

/**
 * ai_picker_field_cell - The screen cell of the dialog field a picker opens from.
 * @key: the key that opens the picker from that field's button.
 * @x: @y: receive the cell.
 *
 * What the user gains: the list belongs to the field it came from, so the eye
 * stays on the field instead of hunting a box that landed over the dialog's
 * title.
 *
 * Return: 1 when the settings dialog is open and has a button for @key; 0 when
 * the picker came from somewhere else.
 */
static int ai_picker_field_cell(int key, int *x, int *y)
{
 W_OPTSTR *o = g_ai_opt_dlg;
 int i;

 if (!o || key == AI_PICKER_NO_FIELD) return 0;
 for (i = 0; i < o->bn; i++)
  if (o->bstr[i]->sw == key) {
   *x = o->xa + o->bstr[i]->x;
   *y = o->ya + o->bstr[i]->y;
   return 1;
  }
 return 0;
}

/**
 * ai_picker_anchor_at_field - Give a picker's box the rule that drops it from its field.
 * @box: the picker's box; @key: the dialog key that opened it.
 *
 * Return: 1 when the box is anchored at a field, 0 when the caller keeps the
 * rule it has for a picker no field opened.
 */
static int ai_picker_anchor_at_field(WpeBox *box, int key)
{
 int x, y;

 if (!ai_picker_field_cell(key, &x, &y)) return 0;
 box->place.anchor = WPE_BOX_AT_TEXT;
 box->place.x_hint = x;
 box->place.y_hint = y;
 return 1;
}

/* Rows a list no field opened keeps clear of the screen's top and bottom. */
#define AI_PICK_MARGIN_ROWS 8

/**
 * ai_picker_list_rows - How many list rows fit beside the field a picker opens from.
 * @key: the dialog key of the field, or AI_PICKER_NO_FIELD.
 * @n: the rows the list holds; @frame_rows: the box's frame rows.
 *
 * What the user gains: a long list is cut to the room below the field, or
 * above it when that is larger, and scrolls inside it, so it never covers the
 * field it came from or the dialog's title.  A list no field opened keeps the
 * screen's height less a margin.
 *
 * Return: the rows to show, at least 1.
 */
static int ai_picker_list_rows(int key, int n, int frame_rows)
{
 int x, y, below, above, room, rows = n;

 if (ai_picker_field_cell(key, &x, &y)) {
  below = MAXSLNS - WPE_BOX_STATUS_ROWS - 1 - y;
  above = y - WPE_BOX_FIRST_ROW;
  room = (below > above ? below : above) - frame_rows;
 } else
  room = MAXSLNS - AI_PICK_MARGIN_ROWS;
 if (rows > room) rows = room;
 if (rows < 1) rows = 1;
 return rows;
}

/* What a click in a picker's list means besides a row. */
#define AI_LIST_MOUSE_OUTSIDE (-1)   /* off the box, the menu bar included: closes it */
#define AI_LIST_MOUSE_NONE    (-2)   /* cut short, or on no row: nothing to do */

/**
 * ai_list_mouse - Which row of a picker's list a click chose.
 * @box: the picker's box; @top: the first row shown; @vis: the rows shown;
 * @n: the rows the list has.
 *
 * What the user gains: a click chooses the row it pressed (also when the
 * button comes up on another) and a click off the box, on the menu bar too,
 * closes the list.  The press is read before the button is held, so an answer
 * the editor serves meanwhile does not move the box under the click; both
 * pickers share this one reading, and the row is a row number, never a key.
 *
 * Return: the row's index, AI_LIST_MOUSE_OUTSIDE or AI_LIST_MOUSE_NONE.
 */
static int ai_list_mouse(const WpeBox *box, int top, int vis, int n)
{
 extern struct mouse e_mouse;
 int row = e_mouse.y - box->at.bx_top - 1;
 int inside = e_mouse.x > box->at.bx_left && e_mouse.x < box->at.bx_right &&
              e_mouse.y > box->at.bx_top && e_mouse.y < box->at.bx_bottom;

 if (!e_hold_until_release("a click in a list")) return AI_LIST_MOUSE_NONE;
 if (!inside) return AI_LIST_MOUSE_OUTSIDE;
 if (row < vis && top + row < n) return top + row;
 return AI_LIST_MOUSE_NONE;
}

/* e_ai_pick - a SCROLLABLE single-choice list in a boxed overlay.  Up/Down move
 * the selection, PgUp/PgDn page, Enter confirms, Esc cancels; the selected row is
 * highlighted.  Unlike a fixed radio group it has no length cap, so a backend
 * with many models (Ollama tags, the OpenAI catalogue) is fully browsable rather
 * than truncated at the box's height.  Returns the chosen index in labels[0..n),
 * or -1 if cancelled. */
#define AI_PICK_MAXW 44
#define AI_PICK_HINT " Up/Dn move  PgUp/PgDn page  Enter ok  Esc cancel "
#define AI_PICK_SIDE_COLS 4
#define AI_PICK_TOP_ROW 2
#define AI_PICK_FRAME_ROWS 2

/* The list picker's own state; the layout owner places and draws its box. */
typedef struct {
 FENSTER           *f;
 const char        *title;
 const char *const *labels;
 int                n, sel, top, vis, maxw;
 int                paths;       /* the rows are folders: cut to keep their end */
 int                field_key;   /* the settings dialog key it was opened from */
 WpeBox             box;
} ai_pick_box;

static int ai_pick_widest(const ai_pick_box *s);   /* defined below */

/**
 * ai_pick_refresh - Say what size and rule the list picker asks for on this screen.
 * @box: the picker's box.
 *
 * The rows shown follow the screen's height and the width its longest label,
 * so after a resize the owner lays the same list out again at its new size.
 * A picker a field of the settings dialog opened drops down from that field;
 * one a menu opened keeps its place at the top of the screen.
 */
static void ai_pick_refresh(WpeBox *box)
{
 ai_pick_box *s = box->self;
 int boxw;

 s->maxw = ai_pick_widest(s);          /* as wide as the screen now lets the labels be */
 boxw = s->maxw + AI_PICK_SIDE_COLS;
 if (boxw > MAXSCOL - AI_PICK_SIDE_COLS) boxw = MAXSCOL - AI_PICK_SIDE_COLS;
 s->vis = ai_picker_list_rows(s->field_key, s->n, AI_PICK_FRAME_ROWS);
 box->place.w = boxw + 1;
 box->place.h = s->vis + AI_PICK_FRAME_ROWS;
 if (ai_picker_anchor_at_field(box, s->field_key)) return;
 box->place.anchor = WPE_BOX_TOP_CENTRED;
 box->place.y_hint = AI_PICK_TOP_ROW;
}

/**
 * ai_pick_keep_selection_shown - Scroll the list so the selection is in view.
 * @s: the picker.
 */
static void ai_pick_keep_selection_shown(ai_pick_box *s)
{
 if (s->sel < s->top) s->top = s->sel;
 if (s->sel >= s->top + s->vis) s->top = s->sel - s->vis + 1;
 if (s->top > s->n - s->vis) s->top = s->n - s->vis;
 if (s->top < 0) s->top = 0;
}

/**
 * ai_row_dup - One row of a list: a blank, then @text made exactly @cells
 * cells wide.
 * @paths: @text is a folder, cut so that its end tells it from the others;
 * @keep_tail: the trailing folders that must be told apart (wpe_fit_path).
 *
 * What the user gets: a name above ASCII is cut where a character ends and
 * in the cells it takes, the cut is marked, a folder keeps its last names
 * and the row is as wide as the box so the highlight covers it whole.  A cut
 * by bytes took a character in two and a folder's end off.
 * Return: the row, malloc'd; NULL when memory is short.
 */
static char *ai_row_dup(const char *text, int cells, int paths, int keep_tail)
{
 size_t room = WPE_FIT_SIZE(cells > 0 ? cells : 0);
 char *row = malloc(room + (size_t)(cells > 0 ? cells : 0) + 2);
 WpeFit fit;
 size_t at;

 if (!row)
  return NULL;
 row[0] = ' ';
 if (cells <= 0) {
  row[1] = '\0';
  return row;
 }
 if (paths)
  fit = wpe_fit_path(row + 1, room, text, cells, keep_tail);
 else
  fit = wpe_fit_start(row + 1, room, text, cells);
 at = 1 + strlen(row + 1);
 while (fit.cells < cells) {
  row[at++] = ' ';
  fit.cells++;
 }
 row[at] = '\0';
 return row;
}

/**
 * ai_pick_keep_tail - How many trailing folders of row @row tell it from
 * every other row of a folder picker (at least one).
 */
static int ai_pick_keep_tail(const ai_pick_box *s, int row)
{
 int i, apart, keep = 1;

 for (i = 0; i < s->n; i++) {
  if (i == row || !s->labels[i] || !s->labels[row])
   continue;
  apart = wpe_fit_tail_apart(s->labels[row], s->labels[i]);
  if (apart > keep)
   keep = apart;
 }
 return keep;
}

/**
 * ai_pick_draw - Draw the list picker: frame, rows, the chosen one lit, hint.
 * @box: the picker's box, placed by the owner.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn ai_pick_draw(WpeBox *box)
{
 ai_pick_box *s = box->self;
 int left = box->at.bx_left, boxw = box->at.bx_right - left;
 int j, hl, hx;
 ai_pick_keep_selection_shown(s);
 if (wpe_box_frame(box, (char *)s->title, s->f->fb->nr.fb, s->f->fb->nt.fb,
                   s->f->fb->ne.fb) != 0)
  return WPE_BOX_NO_MEMORY;
 for (j = 0; j < s->vis; j++) {
  int row = s->top + j, attr;
  char *line;
  if (row >= s->n) break;
  attr = s->f->fb->nt.fb;
  if (row == s->sel) attr = s->f->fb->fz.fb;      /* highlight the choice */
  line = ai_row_dup(s->labels[row] ? s->labels[row] : "", boxw - 3, s->paths,
                    ai_pick_keep_tail(s, row));
  if (!line) return WPE_BOX_NO_MEMORY;
  e_pr_str(left + 1, box->at.bx_top + 1 + j, line, attr, 0, 0, 0, 0);
  free(line);
 }
 hl = (int)strlen(AI_PICK_HINT);
 hx = left + (boxw - hl) / 2;
 if (hx < left + 1) hx = left + 1;
 e_pr_str(hx, box->at.bx_bottom, AI_PICK_HINT, s->f->fb->nr.fb, 0, 0, 0, 0);
 e_refresh();
 return WPE_BOX_DRAWN;
}

/**
 * ai_pick_widest - The widest of the labels, the title and the hint.
 * @s: the picker.  Return: that width, the labels cut at AI_PICK_MAXW.
 */
static int ai_pick_widest(const ai_pick_box *s)
{
 int i, maxw = 0, cap = AI_PICK_MAXW;
 if (s->paths)
  cap = MAXSCOL - AI_PICK_SIDE_COLS;       /* a folder shows whole when the screen can */
 for (i = 0; i < s->n; i++)
  if (s->labels[i] && wpe_fit_cells(s->labels[i]) > maxw) maxw = wpe_fit_cells(s->labels[i]);
 if (maxw > cap) maxw = cap;
 if (maxw < wpe_fit_cells(s->title)) maxw = wpe_fit_cells(s->title);
 if (maxw < wpe_fit_cells(AI_PICK_HINT)) maxw = wpe_fit_cells(AI_PICK_HINT);
 return maxw;
}

/**
 * ai_pick_move - Act on a movement key and draw the list again where it is.
 * @s: the picker; @c: CUP, CDO, BUP, BDO or a wheel step.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn ai_pick_move(ai_pick_box *s, int c)
{
 if (c == CUP) { if (s->sel > 0) s->sel--; }
 else if (c == CDO) { if (s->sel < s->n - 1) s->sel++; }
 else if (c == BUP) { s->sel -= s->vis; if (s->sel < 0) s->sel = 0; }
 else if (c == BDO) { s->sel += s->vis; if (s->sel > s->n - 1) s->sel = s->n - 1; }
 else if (c == WPE_SCROLL_UP) { s->sel -= WPE_WHEEL_LINES; if (s->sel < 0) s->sel = 0; }
 else if (c == WPE_SCROLL_DOWN) { s->sel += WPE_WHEEL_LINES; if (s->sel > s->n - 1) s->sel = s->n - 1; }
 if (s->box.pic) e_close_view((PIC *)s->box.pic, 1);
 s->box.pic = NULL;
 return wpe_box_redraw(&s->box);
}

/**
 * e_ai_pick - Run the scrollable list picker, dropping it from a field when it has one.
 * @f: the window whose colours the box takes; @title: the frame's caption;
 * @labels, @n: the rows; @cur: the row to mark first; @field_key: the settings
 * dialog key whose field opened the picker, or AI_PICKER_NO_FIELD; @paths:
 * the rows are folders, shown whole when the screen can and else by their end.
 *
 * What the user gains: a list a dialog field opened reads as that field's own
 * list, beside it, instead of a box somewhere else on the screen.
 *
 * Return: the chosen index in labels[0..n), or -1 when it was cancelled.
 */
static int e_ai_pick(FENSTER *f, const char *title, const char *const *labels,
                     int n, int cur, int field_key, int paths)
{
 ai_pick_box s;
 int ret = -1;

 if (n <= 0) return -1;
 memset(&s, 0, sizeof s);
 s.f = f; s.title = title; s.labels = labels; s.n = n;
 s.paths = paths;
 s.field_key = field_key;
 s.sel = (cur >= 0 && cur < n) ? cur : 0;
 s.maxw = ai_pick_widest(&s);
 s.box.what = "the list picker";   /* the box owns the screen until it closes */
 s.box.self = &s;
 s.box.refresh = ai_pick_refresh;
 s.box.draw = ai_pick_draw;
 if (wpe_box_open(&s.box) != WPE_BOX_DRAWN) return -1;
 fk_cursor(0);
 for (;;) {
  int c = wpe_paint_modal_getch();
  if (c == -1) {                       /* a click */
   int row = ai_list_mouse(&s.box, s.top, s.vis, s.n);
   if (row == AI_LIST_MOUSE_OUTSIDE) break;
   if (row >= 0) { ret = row; break; }
   continue;
  }
  if (c == CUP || c == CDO || c == BUP || c == BDO ||
      c == WPE_SCROLL_UP || c == WPE_SCROLL_DOWN) {
   if (ai_pick_move(&s, c) != WPE_BOX_DRAWN) break;
   continue;
  }
  if (c == 13 || c == '\r' || c == '\n') { ret = s.sel; break; }
  if (c == WPE_ESC) break;
 }
 if (s.box.pic) e_close_view((PIC *)s.box.pic, 1);
 s.box.pic = NULL;
 wpe_box_close(&s.box);
 fk_cursor(1);
 e_cursor(f, 0);
 return ret;
}

/* Choose a model for the current backend from the scrollable picker.  When
   `announce` is set the choice is echoed into the pane; the Options dialog, its
   only caller (no Alt-A menu row lists models), passes 0 and refreshes its own
   Model button instead, so it is not disturbed. */
/**
 * ai_listing_goes_online - Does listing this backend's models ask a server?
 * @backend: a WPE_AI_* backend.
 *
 * Return: 1 for Ollama and OpenAI-compatible, whose lists come from the endpoint.
 */
static int ai_listing_goes_online(int backend)
{
 return backend == WPE_AI_OLLAMA || backend == WPE_AI_OPENAI;
}

/**
 * ai_listing_wait_line - Say where the models are being listed from.
 * @line: @size: receives the waiting line.
 *
 * The listing waits for the server, so the user sees which host:port it asks
 * and that Esc abandons it, instead of a dialog that does not react.
 */
static void ai_listing_wait_line(char *line, size_t size)
{
 char host[256], path[512], at[AI_UI_PEER_MAX];
 int port = 0, https = 0;
 const char *url = e_ai_endpoint ? e_ai_endpoint : "";
 if (wpe_http_parse_url(url, host, sizeof host, &port, &https, path, sizeof path)) {
  snprintf(line, size, " listing models ... (Esc cancels) ");
  return;
 }
 wpe_http_hostport(at, sizeof at, host, port);
 snprintf(line, size, " listing models from %.40s ... (Esc cancels) ", at);
}

/**
 * ai_listing_report - Show why the listing produced no model, over the dialog.
 * @f: the window whose colours the box takes; @why: the reason.
 *
 * The Options dialog covers the pane, so a reason written there was hidden
 * under it; a message box over the dialog is read at once and closes back
 * to the intact dialog.  The reason is wrapped over the box's lines, never
 * cut at its edge, so the step it ends with (use https://, start the
 * server) is read whole.
 */
static void ai_listing_report(FENSTER *f, const char *why)
{
 static char msg[AI_LISTING_LINE_MAX];
 snprintf(msg, sizeof msg, "%s", why);
 e_message(0, msg, f);
}

/**
 * ai_listing_say - Put the reason a listing gave no model into the AI pane.
 * @f: the window the pane belongs to; @why: the reason.
 *
 * What the user gains: the reason box closes on any key and is gone, while the
 * pane keeps the line, so the server that was asked and the step that follows
 * can still be read once the settings dialog is closed again.  A session with
 * no pane open gets nothing written, no pane opened and no focus taken: the
 * pane is never opened under a dialog.
 */
static void ai_listing_say(FENSTER *f, const char *why)
{
 char line[AI_LISTING_LINE_MAX];

 if (!ai_pane_existing(f->ed)) return;
 WPE_FMT_SHOWN(line, "[AI] %s", why);
 ai_pane(f, line, AI_ROLE_ERROR, 0);
}

/* ---- the Model picker: the list fills in while the user waits in it -------
 * The picker opens at once with the listing's waiting line in its box, and
 * reads its keys from the editor's own key loop, which serves the listing's
 * socket meanwhile; the listing's continuation fills the box and repaints it
 * (nothing else paints under a modal box).  Keys typed while it lists are
 * kept: Up, Down, PgUp and PgDn move the selection as soon as the list is
 * there, Enter says the list has not come yet, Esc gives the listing up. */

/* Where the picker stands. */
enum { AI_MP_LISTING = 0, AI_MP_LISTED, AI_MP_FAILED };

/* What the picker's loop does with the key it read. */
enum { AI_MP_GO_ON = 0, AI_MP_CHOSEN, AI_MP_CLOSED, AI_MP_CANCELLED };

/* The reason box: the cells one of its text rows may use, the most rows it
   shows, the blank cells it keeps at each side of the text, and the column its
   text starts in (the frame's own, then one blank).  The rows are no wider
   than the columns right of the field, so the box starts where the waiting box
   did; a resize breaks the reason again for the new screen. */
#define AI_MP_FAILED_COLS      60
#define AI_MP_FAILED_ROWS_MAX  10
#define AI_MP_FAILED_SIDE       2
#define AI_MP_FAILED_TEXT_COL   2
#define AI_MP_FAILED_ROW_BYTES (AI_MP_FAILED_COLS * E_UTF8_MAX_BYTES + 1)

/* A reason broken into the rows the box shows. */
typedef struct {
 char reason_row[AI_MP_FAILED_ROWS_MAX][AI_MP_FAILED_ROW_BYTES];
 int  rows;
 int  cols;                    /* the longest row: the box is as wide as it */
} ai_mp_reason;

typedef struct {
 FENSTER        *f;
 wpe_ai_listing *listing;                 /* out while state is AI_MP_LISTING */
 int             state;
 char          **names;                   /* the models, as many as the reply held */
 int             n;
 int             sel, top, vis;
 int             moves;                   /* rows typed ahead (Up -1, Down +1) */
 int             pages;                   /* pages typed ahead (PgUp, PgDn)    */
 int             enter_early;             /* Enter came before the list        */
 char            title[AI_LISTING_LINE_MAX];
 char            why[AI_LISTING_LINE_MAX];
 ai_mp_reason    reason;                  /* why, broken into the box's rows   */
 WpeBox          box;                     /* the box the layout owner places   */
} ai_model_picker;

#define AI_MP_HINT       " Up/Dn move  PgUp/PgDn page  Enter ok  Esc cancel "
#define AI_MP_EARLY_LINE " the list has not come yet (Esc cancels) "
#define AI_MP_CLOSE_HINT " any key closes "
#define AI_MP_LIST_FRAME_ROWS    2   /* the list box's top and bottom frame rows */
#define AI_MP_SIDE_COLS          4

/**
 * ai_mp_close_box - Take the picker's box off the screen.
 * @p: the picker.
 */
static void ai_mp_close_box(ai_model_picker *p)
{
 if (!p->box.pic) return;
 e_close_view((PIC *)p->box.pic, 1);
 p->box.pic = NULL;
}

/**
 * ai_mp_waiting_draw - Draw the box while the list is awaited: where it is asked.
 * @p: the picker, placed by the owner.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn ai_mp_waiting_draw(ai_model_picker *p)
{
 char line[AI_LISTING_LINE_MAX];
 WpeBox *box = &p->box;
 ai_listing_wait_line(line, sizeof line);
 if (wpe_box_frame(box, "Model", p->f->fb->nr.fb, p->f->fb->nt.fb,
                   p->f->fb->ne.fb) != 0)
  return WPE_BOX_NO_MEMORY;
 e_pr_str(box->at.bx_left + 1, box->at.bx_top + 1, line, p->f->fb->nt.fb,
          0, 0, 0, 0);
 if (p->enter_early)
  e_pr_str(box->at.bx_left + 1, box->at.bx_bottom, AI_MP_EARLY_LINE,
           p->f->fb->nr.fb, 0, 0, 0, 0);
 return WPE_BOX_DRAWN;
}

/**
 * ai_mp_row_cols - The screen columns a reason row takes.
 * @row: the row's text.
 */
static int ai_mp_row_cols(const char *row)
{
 int col = 0, i = 0, cols;

 while (row[i]) {
  i += ai_pane_glyph_cols(row + i, col, &cols);
  col += cols;
 }
 return col;
}

/**
 * ai_mp_reason_wrap - Break the reason into the rows the reason box shows.
 * @out: the rows; @why: the reason.
 *
 * What the user gains: the whole reason is read, at whatever length it comes
 * and whatever its script, and on a narrow screen too: the rows are broken by
 * screen columns on whole characters, as the pane breaks its own lines, and the
 * box is no wider than the screen leaves it.
 */
static void ai_mp_reason_wrap(ai_mp_reason *out, const char *why)
{
 const char *p = why ? why : "";
 int width = MAXSCOL - AI_MP_FAILED_SIDE - AI_LISTING_BOX_FRAME;
 int rows = 0, cols = 0, field_x, field_y;

 if (ai_picker_field_cell(AltM, &field_x, &field_y))
  width = MAXSCOL - field_x - AI_MP_FAILED_SIDE - AI_LISTING_BOX_FRAME + 1;
 if (width > AI_MP_FAILED_COLS) width = AI_MP_FAILED_COLS;
 if (width < 1) width = 1;
 while (*p != '\0' && rows < AI_MP_FAILED_ROWS_MAX) {
  int cut, len, row_cols;
  ai_wrap_cut(p, width, AI_MP_FAILED_ROW_BYTES - 1, &cut);
  len = cut;
  while (len > 0 && p[len - 1] == ' ') len--;      /* the break space is not shown */
  WPE_FMT_SHOWN(out->reason_row[rows], "%.*s", len, p);
  row_cols = ai_mp_row_cols(out->reason_row[rows]);
  if (row_cols > cols) cols = row_cols;
  p += cut;
  rows++;
 }
 out->rows = rows;
 out->cols = cols;
}

/**
 * ai_mp_reason_box_width - How wide the reason box is.
 * @p: a picker whose listing gave no model.
 *
 * As wide as its longest row, and never narrower than the key row it carries
 * on its bottom border.
 */
static int ai_mp_reason_box_width(const ai_model_picker *p)
{
 int cols = p->reason.cols;
 int least = (int)strlen(AI_MP_CLOSE_HINT) - AI_MP_FAILED_SIDE;
 if (cols < least) cols = least;
 return cols + AI_MP_FAILED_SIDE + AI_LISTING_BOX_FRAME;
}

/**
 * ai_mp_failed_draw - Draw the box when the listing gave no model: why.
 * @p: the picker, placed by the owner.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 *
 * The reason is shown over as many rows as it needs, so the step it ends with
 * is read whole; a screen that left the box less room shows the rows that fit.
 */
static WpeBoxDrawn ai_mp_failed_draw(ai_model_picker *p)
{
 WpeBox *box = &p->box;
 int w = box->at.bx_right - box->at.bx_left + 1;
 int hl = (int)strlen(AI_MP_CLOSE_HINT);
 int room = box->at.bx_bottom - box->at.bx_top - 1;
 int i;

 if (wpe_box_frame(box, "Model", p->f->fb->nr.fb, p->f->fb->nt.fb,
                   p->f->fb->ne.fb) != 0)
  return WPE_BOX_NO_MEMORY;
 for (i = 0; i < p->reason.rows && i < room; i++)
  e_pr_str(box->at.bx_left + AI_MP_FAILED_TEXT_COL, box->at.bx_top + 1 + i,
           p->reason.reason_row[i], p->f->fb->nt.fb, 0, 0, 0, 0);
 e_pr_str(box->at.bx_left + (w - hl) / 2, box->at.bx_bottom, AI_MP_CLOSE_HINT,
          p->f->fb->nr.fb, 0, 0, 0, 0);
 return WPE_BOX_DRAWN;
}

/**
 * ai_mp_box_width - How wide the list box is, for its longest row.
 * @p: a picker with its list.
 */
static int ai_mp_box_width(const ai_model_picker *p)
{
 int i, maxw = 0;
 for (i = 0; i < p->n; i++)
  if (wpe_fit_cells(p->names[i]) > maxw) maxw = wpe_fit_cells(p->names[i]);
 if (maxw > AI_PICK_MAXW) maxw = AI_PICK_MAXW;
 if (maxw < wpe_fit_cells(p->title)) maxw = wpe_fit_cells(p->title);
 if (maxw < wpe_fit_cells(AI_MP_HINT)) maxw = wpe_fit_cells(AI_MP_HINT);
 if (maxw + AI_MP_SIDE_COLS > MAXSCOL - AI_MP_SIDE_COLS)
  return MAXSCOL - AI_MP_SIDE_COLS;
 return maxw + AI_MP_SIDE_COLS;
}

/**
 * ai_mp_keep_selection_shown - Scroll the list so the selection is in view.
 * @p: a picker with its list.
 */
static void ai_mp_keep_selection_shown(ai_model_picker *p)
{
 if (p->sel < p->top) p->top = p->sel;
 if (p->sel >= p->top + p->vis) p->top = p->sel - p->vis + 1;
 if (p->top > p->n - p->vis) p->top = p->n - p->vis;
 if (p->top < 0) p->top = 0;
}

/**
 * ai_mp_rows_shown - How many list rows the screen as it is now can hold.
 * @p: a picker with its list.
 *
 * Worked out on every placement, so a screen that has become shorter
 * shows fewer rows and the selection stays in view.
 */
static void ai_mp_rows_shown(ai_model_picker *p)
{
 p->vis = ai_picker_list_rows(AltM, p->n, AI_MP_LIST_FRAME_ROWS);
}

/**
 * ai_mp_list_draw - Draw the list, the selection highlighted.
 * @p: a picker with its list, placed by the owner.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 */
static WpeBoxDrawn ai_mp_list_draw(ai_model_picker *p)
{
 WpeBox *box = &p->box;
 int boxw = box->at.bx_right - box->at.bx_left, j, hl, hx;
 ai_mp_keep_selection_shown(p);
 if (wpe_box_frame(box, p->title, p->f->fb->nr.fb, p->f->fb->nt.fb,
                   p->f->fb->ne.fb) != 0)
  return WPE_BOX_NO_MEMORY;
 for (j = 0; j < p->vis && p->top + j < p->n; j++) {
  int row = p->top + j, attr = p->f->fb->nt.fb;
  char *line;
  if (row == p->sel) attr = p->f->fb->fz.fb;          /* highlight the choice */
  line = ai_row_dup(p->names[row], boxw - 3, 0, 1);
  if (!line) return WPE_BOX_NO_MEMORY;
  e_pr_str(box->at.bx_left + 1, box->at.bx_top + 1 + j, line, attr, 0, 0, 0, 0);
  free(line);
 }
 hl = (int)strlen(AI_MP_HINT);
 hx = box->at.bx_left + (boxw - hl) / 2;
 if (hx < box->at.bx_left + 1) hx = box->at.bx_left + 1;
 e_pr_str(hx, box->at.bx_bottom, AI_MP_HINT, p->f->fb->nr.fb, 0, 0, 0, 0);
 return WPE_BOX_DRAWN;
}

/**
 * ai_mp_draw - Draw the picker as it stands now, whatever its state.
 * @box: the picker's box; its state is the picker.
 * Return: WPE_BOX_DRAWN, or WPE_BOX_NO_MEMORY.
 *
 * The one draw hook: the owner calls it at the first placement, after a
 * resize and when the picker's own state changes.
 */
static WpeBoxDrawn ai_mp_draw(WpeBox *box)
{
 ai_model_picker *p = box->self;
 if (p->state == AI_MP_LISTING) return ai_mp_waiting_draw(p);
 if (p->state == AI_MP_LISTED) return ai_mp_list_draw(p);
 return ai_mp_failed_draw(p);
}

/**
 * ai_mp_refresh - Say what size and rule the picker's state asks for.
 * @box: the picker's box.
 *
 * All three states of one picker share the Model field's anchor, so the box
 * does not jump when the server's answer comes: it waits, lists and says why
 * in the same place.  The owner calls this before every placement, so the
 * same rule serves a change of state and a change of screen.
 */
static void ai_mp_refresh(WpeBox *box)
{
 ai_model_picker *p = box->self;
 char line[AI_LISTING_LINE_MAX];

 if (p->state == AI_MP_LISTING) {
  ai_listing_wait_line(line, sizeof line);
  box->place.w = (int)strlen(line) + AI_LISTING_BOX_FRAME;
  box->place.h = AI_LISTING_BOX_ROWS;
 } else if (p->state == AI_MP_FAILED) {
  ai_mp_reason_wrap(&p->reason, p->why);
  box->place.w = ai_mp_reason_box_width(p);
  box->place.h = p->reason.rows + AI_MP_LIST_FRAME_ROWS;
 } else {
  ai_mp_rows_shown(p);
  box->place.w = ai_mp_box_width(p) + 1;
  box->place.h = p->vis + AI_MP_LIST_FRAME_ROWS;
 }
 if (!ai_picker_anchor_at_field(box, AltM))
  box->place.anchor = WPE_BOX_CENTRED_SCREEN;
}

/**
 * ai_mp_paint - Show the picker as it stands now.
 * @p: the picker.
 *
 * Called by the picker's own loop after each key and by the listing's
 * continuation when the list or its failure comes, so the box changes the
 * moment the answer arrives, without a key.
 */
static void ai_mp_paint(ai_model_picker *p)
{
 if (p->box.open == WPE_BOX_CLOSED) return;
 ai_mp_close_box(p);
 if (wpe_box_replace(&p->box) != WPE_BOX_DRAWN)
  wpe_ui_trace("model picker: no memory for its background");
 e_refresh();
}

/**
 * ai_mp_clamp - Keep the selection on a row of the list.
 * @p: a picker with its list.
 */
static void ai_mp_clamp(ai_model_picker *p)
{
 if (p->sel > p->n - 1) p->sel = p->n - 1;
 if (p->sel < 0) p->sel = 0;
}

/**
 * ai_mp_take_names - The list came: keep it, mark the model in use, and apply
 * what was typed ahead.
 * @p: the picker; @names, @n: the models (copied).
 */
static void ai_mp_take_names(ai_model_picker *p, char **names, int n)
{
 int i;
 p->n = 0;
 p->names = calloc((size_t)(n > 0 ? n : 1), sizeof *p->names);
 for (i = 0; p->names && i < n; i++) {
  p->names[p->n] = strdup(names[i]);
  if (p->names[p->n]) p->n++;
 }
 p->sel = 0;
 for (i = 0; i < p->n; i++)                       /* pre-mark the model in use */
  if (e_ai_model && !strcmp(e_ai_model, p->names[i])) { p->sel = i; break; }
 ai_mp_rows_shown(p);
 p->sel += p->moves + p->pages * p->vis;
 ai_mp_clamp(p);
 /* Name the source for the HTTP backends: both read the single AIEndpoint, so
    OpenAI-compatible lists whatever that URL serves.  Left on the Ollama default
    (localhost:11434, which also answers /v1/models) it returns Ollama's models --
    spelling out the endpoint makes that visible instead of surprising. */
 if (ai_listing_goes_online(e_ai_backend))
  snprintf(p->title, sizeof p->title, "Model (%d) at %.300s", p->n,
           e_ai_endpoint ? e_ai_endpoint : "?");
 else
  snprintf(p->title, sizeof p->title, "Model (%d available)", p->n);
 if (p->n > 0) p->state = AI_MP_LISTED;
}

/**
 * ai_mp_keep_reason - Keep why the listing gave no model.
 * @p: the picker; @why: the listing's own reason, NULL or "" when the server
 * answered with an empty list.
 *
 * What the user gains: a refusal or an unreachable server keeps its own words,
 * so "HTTP 401 from host:port" is never turned into "no models" and the user
 * is not sent to install a model instead of fixing the key.  An answer that
 * simply listed nothing names the server that was asked and, for a local
 * Ollama, the command that puts a model on it.
 */
static void ai_mp_keep_reason(ai_model_picker *p, const char *why)
{
 const char *at = (e_ai_endpoint && *e_ai_endpoint) ? e_ai_endpoint : "?";

 if (why && why[0])
  WPE_FMT_SHOWN(p->why, "%s", why);
 else if (e_ai_backend == WPE_AI_OLLAMA)
  WPE_FMT_SHOWN(p->why, "Ollama at %s has no models.  Install one with: "
                        "ollama pull <name>", at);
 else if (e_ai_backend == WPE_AI_OPENAI)
  WPE_FMT_SHOWN(p->why, "%s lists no models", at);
 else
  WPE_FMT_SHOWN(p->why, "no models found");
}

/**
 * ai_mp_listed - The listing answered while the picker waits in its loop.
 * @n, @names, @why: the answer; @ud: the picker.
 */
static void ai_mp_listed(int n, char **names, const char *why, void *ud)
{
 ai_model_picker *p = ud;
 p->listing = NULL;
 if (n > 0)
  ai_mp_take_names(p, names, n);
 if (p->state != AI_MP_LISTED && n > 0)
  why = "out of memory";
 if (p->state != AI_MP_LISTED) {
  ai_mp_keep_reason(p, why);
  p->state = AI_MP_FAILED;
 }
 ai_mp_paint(p);
}

/**
 * ai_mp_key_listing - A key typed while the list is awaited.
 * @p: the picker; @c: the key.  Return: AI_MP_*.
 */
static int ai_mp_key_listing(ai_model_picker *p, int c)
{
 if (c == WPE_ESC) return AI_MP_CANCELLED;
 if (c == CUP) p->moves--;
 else if (c == CDO) p->moves++;
 else if (c == BUP) p->pages--;
 else if (c == BDO) p->pages++;
 else if (c == WPE_CR || c == '\n') p->enter_early = 1;
 return AI_MP_GO_ON;
}

/**
 * ai_mp_key_listed - A key typed in the list.
 * @p: the picker; @c: the key.  Return: AI_MP_*.
 */
static int ai_mp_key_listed(ai_model_picker *p, int c)
{
 if (c == WPE_ESC) return AI_MP_CLOSED;
 if (c == WPE_CR || c == '\n') return AI_MP_CHOSEN;
 if (c == CUP) p->sel--;
 else if (c == CDO) p->sel++;
 else if (c == BUP) p->sel -= p->vis;
 else if (c == BDO) p->sel += p->vis;
 else if (c == WPE_SCROLL_UP) p->sel -= WPE_WHEEL_LINES;
 else if (c == WPE_SCROLL_DOWN) p->sel += WPE_WHEEL_LINES;
 ai_mp_clamp(p);
 return AI_MP_GO_ON;
}

/**
 * ai_mp_click - A click while the picker shows its box.
 * @p: the picker.  Return: AI_MP_*.
 *
 * In the list a click chooses the row under it and a click off the box closes
 * the list; while the list is awaited or says why it is empty the click is
 * read to its end and only the closing box reacts.
 */
static int ai_mp_click(ai_model_picker *p)
{
 int state = p->state;                 /* as the click found it, before it is held */
 int row = ai_list_mouse(&p->box, p->top, p->vis, p->n);

 if (state == AI_MP_FAILED) return AI_MP_CLOSED;
 if (state != AI_MP_LISTED) return AI_MP_GO_ON;
 if (row == AI_LIST_MOUSE_OUTSIDE) return AI_MP_CLOSED;
 if (row < 0) return AI_MP_GO_ON;
 p->sel = row;
 return AI_MP_CHOSEN;
}

/**
 * ai_mp_key - Act on one key in whatever state the picker is.
 * @p: the picker; @c: the key.  Return: AI_MP_*.
 */
static int ai_mp_key(ai_model_picker *p, int c)
{
 if (c == WPE_RESIZE) return AI_MP_GO_ON;      /* the owner has laid the box out again */
 if (c == -1) return ai_mp_click(p);
 if (p->state == AI_MP_LISTING) return ai_mp_key_listing(p, c);
 if (p->state == AI_MP_LISTED) return ai_mp_key_listed(p, c);
 return AI_MP_CLOSED;                          /* the reason box: any key closes */
}

/**
 * ai_mp_run - The picker's key loop, until a choice, a close or a cancel.
 * @p: the picker, already painted.  Return: AI_MP_CHOSEN, _CLOSED or _CANCELLED.
 *
 * The keys come from the editor's key loop, which serves the listing's
 * socket and timer while it waits for the next key.
 */
static int ai_mp_run(ai_model_picker *p)
{
 int how;
 fk_cursor(0);
 for (;;) {
  how = ai_mp_key(p, wpe_paint_modal_getch());
  if (how != AI_MP_GO_ON) break;
  ai_mp_paint(p);
 }
 ai_mp_close_box(p);
 wpe_box_close(&p->box);
 fk_cursor(1);
 e_cursor(p->f, 0);
 return how;
}

/**
 * ai_mp_open - Open the picker's box through the layout owner.
 * @p: the picker, filled or waiting for its listing.
 * Return: 0 when the box is open, -1 when there was no memory for it.
 *
 * The owner enters the screen owner's stack, so other painters wait and a
 * resize lays the box out again at the new size.
 */
static int ai_mp_open(ai_model_picker *p)
{
 memset(&p->box, 0, sizeof p->box);
 p->box.what = "the model picker";
 p->box.self = p;
 p->box.refresh = ai_mp_refresh;
 p->box.draw = ai_mp_draw;
 if (wpe_box_open(&p->box) != WPE_BOX_DRAWN) return -1;
 e_refresh();
 return 0;
}

/**
 * ai_mp_start - Fill the picker at once, or start the listing it waits for.
 * @p: the picker; @why, @whysz: the reason when no picker can open.
 * Return: 0 when the picker can open, -1 with the reason.
 */
static int ai_mp_start(ai_model_picker *p, char *why, size_t whysz)
{
 char *names[WPE_AI_MODELS_MAX];
 int n = wpe_ai_list_models_now(e_ai_backend, names, WPE_AI_MODELS_MAX), i;
 if (n != WPE_AI_LIST_ONLINE) {
  if (n <= 0) { snprintf(why, whysz, "no models found"); return -1; }
  ai_mp_take_names(p, names, n);
  for (i = 0; i < n; i++) free(names[i]);
  if (p->state != AI_MP_LISTED) {          /* no memory for the names */
   (void)wpe_fmt_shown(why, whysz, "out of memory");
   return -1;
  }
  return 0;
 }
 why[0] = '\0';
 p->listing = wpe_ai_list_models_start(e_ai_backend, ai_mp_listed, p, why, whysz);
 if (!p->listing) return -1;
 p->state = AI_MP_LISTING;
 return 0;
}

/**
 * ai_mp_free - Let go of the picker, giving up a listing still out.
 * @p: the picker.
 */
static void ai_mp_free(ai_model_picker *p)
{
 int i;
 wpe_ai_list_models_cancel(p->listing);
 p->listing = NULL;
 for (i = 0; i < p->n; i++) free(p->names[i]);
 free(p->names);
 p->names = NULL;
 p->n = 0;
}

/**
 * ai_mp_apply - The user chose a model: it is the session's from now on.
 * @f: the window; @name: the model; @announce: echo it into the pane.
 */
static void ai_mp_apply(FENSTER *f, const char *name, int announce)
{
 char line[220];
 free(e_ai_model);
 e_ai_model = strdup(name);
 if (announce) {
  snprintf(line, sizeof line, "[AI] model = %s", name);
  ai_pane(f, line, AI_ROLE_MACHINERY, 1);
 }
 wpe_ai_trace("model set %s", name);
}

static int e_ai_pick_model_apply(FENSTER *f, int announce)
{
 ai_model_picker p;
 char why[AI_LISTING_LINE_MAX];
 int how;
 memset(&p, 0, sizeof p);
 p.f = f;
 if (ai_mp_start(&p, why, sizeof why) < 0) {
  ai_listing_report(f, why[0] ? why : "no models found");
  ai_mp_free(&p);
  return 0;
 }
 if (ai_mp_open(&p) < 0) {
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
  ai_mp_free(&p);
  return 0;
 }
 how = ai_mp_run(&p);
 if (how == AI_MP_CHOSEN)
  ai_mp_apply(f, p.names[p.sel], announce);
 if (p.state == AI_MP_FAILED)
  ai_listing_say(f, p.why);
 ai_mp_free(&p);
 if (how == AI_MP_CANCELLED)
  ai_listing_report(f, "listing cancelled");
 return 0;
}

/* The Model button's caption (fixed width so an in-place refresh always
   overwrites the previous, possibly longer, name), shared with the button's
   action so the picker can float OVER the dialog and update the caption
   without tearing the dialog down. */
#define AI_OPT_MLABELW 24
/* A caption of AI_OPT_MLABELW cells, each of which can be a letter with its
   marks, and its blank fill. */
#define AI_OPT_LABEL_ROOM (WPE_FIT_SIZE(AI_OPT_MLABELW) + AI_OPT_MLABELW)
static char       g_ai_opt_mlabel[AI_OPT_LABEL_ROOM];

/**
 * ai_opt_fit_caption - Write @text as a button caption of exactly
 * AI_OPT_MLABELW cells.
 * @out: AI_OPT_LABEL_ROOM bytes; @text: the model's or the provider's name.
 *
 * What the user gets: a name in accented or wide letters shows all the cells
 * the caption has and not fewer, and one that is too long is cut between
 * letters and ends in "...", where a cut by bytes took a letter in two.
 */
static void ai_opt_fit_caption(char *out, const char *text)
{
 WpeFit fit = wpe_fit_start(out, WPE_FIT_SIZE(AI_OPT_MLABELW), text,
                            AI_OPT_MLABELW);
 size_t at = strlen(out);

 while (fit.cells < AI_OPT_MLABELW) {
  out[at++] = ' ';
  fit.cells++;
 }
 out[at] = '\0';
}
/* Backend order of the settings dialog's Backend radio (index -> backend id),
   shared with the Model button's action so it can list the models of the
   backend currently SELECTED in the radio, before Ok has applied it. */
static const int  g_ai_bk_order[4] =
 { WPE_AI_CLAUDECLI, WPE_AI_OLLAMA, WPE_AI_OPENAI, WPE_AI_CLAUDE };
#define AI_OPT_BACKEND_ROWS   4     /* rows of the Backend radio, g_ai_bk_order */
#define AI_OPT_NO_BACKEND_ROW (-1)  /* the radio marks no row: the session's backend has none */

/**
 * ai_opt_backend_row - The Backend radio row of @backend.
 * @backend: a WPE_AI_* backend.
 *
 * A session can run on a backend the radio does not list (the test backend,
 * one set by the environment).  The dialog then marks no row, so the user
 * sees that none of the listed backends is in use, and nothing is picked for
 * them.
 *
 * Return: the row, or AI_OPT_NO_BACKEND_ROW when the radio has none for it.
 */
static int ai_opt_backend_row(int backend)
{
 int i;
 for (i = 0; i < AI_OPT_BACKEND_ROWS; i++)
  if (g_ai_bk_order[i] == backend) return i;
 return AI_OPT_NO_BACKEND_ROW;
}

/**
 * ai_opt_backend_from_radio - The backend Ok applies, from the radio's mark.
 * @row: the row the Backend radio marks.
 *
 * What the user gains: Ok changes the backend only when the user marked a
 * row.  A user who opens the dialog to change the permission level keeps the
 * backend and the model the conversation was using.
 *
 * Return: the marked row's backend, or the session's backend when no row is marked.
 */
static int ai_opt_backend_from_radio(int row)
{
 if (row >= 0 && row < AI_OPT_BACKEND_ROWS) return g_ai_bk_order[row];
 return e_ai_backend;
}

static void ai_opt_mlabel(void)
{
 ai_opt_fit_caption(g_ai_opt_mlabel,
                    (e_ai_model && *e_ai_model) ? e_ai_model : "(backend default)");
}

/* The Provider button's caption: the active profile name, or a hint to pick one. */
static char g_ai_opt_plabel[AI_OPT_LABEL_ROOM];
static void ai_opt_plabel(void)
{
 ai_opt_fit_caption(g_ai_opt_plabel,
                    (e_ai_provider && *e_ai_provider) ? e_ai_provider : "(none - pick/save)");
}

/* Apply an endpoint URL typed in the settings dialog's Endpoint field (trimmed);
 * a blank field falls back to the local Ollama default so the HTTP backends
 * always have a reachable URL.  Shared by the Ok handler and the Model button so
 * Alt-M lists from a freshly typed URL. */
static void ai_set_endpoint(const char *text)
{
 char buf[512];
 const char *s = text ? text : "";
 size_t n;
 while (*s == ' ' || *s == '\t') s++;
 snprintf(buf, sizeof buf, "%s", s);
 n = strlen(buf);
 while (n && (buf[n - 1] == ' ' || buf[n - 1] == '\t')) buf[--n] = '\0';
 free(e_ai_endpoint);
 e_ai_endpoint = strdup(buf[0] ? buf : "http://localhost:11434");
}

/* Apply a CA file path typed in the settings dialog's CA file field (trimmed);
 * a blank field means the system CA store only.  Shared by the Ok handler and
 * the provider operations so a self-signed bridge works before Ok. */
static void ai_set_cafile(const char *text)
{
 const char *ca = text ? text : "";
 while (*ca == ' ' || *ca == '\t') ca++;
 free(e_ai_cafile);
 e_ai_cafile = (*ca) ? strdup(ca) : NULL;
}

/* Adopt an API key typed in the dialog's key field (trimmed) as the session key,
 * so it is used immediately by Alt-M without waiting for Ok.  A blank field
 * leaves the current key untouched (the field is never pre-filled with the
 * secret).  Returns 1 if a new key was set. */
static int ai_set_typed_key(const char *text)
{
 char buf[600];
 const char *s = text ? text : "";
 size_t n;
 while (*s == ' ' || *s == '\t') s++;
 snprintf(buf, sizeof buf, "%s", s);
 n = strlen(buf);
 while (n && (buf[n - 1] == ' ' || buf[n - 1] == '\t')) buf[--n] = '\0';
 if (!buf[0]) return 0;
 free(e_ai_key);
 e_ai_key = strdup(buf);
 return 1;
}

/* The write-string fields' indices in the dialog (in the order added), so the
 * Model button and Ok handler read the same fields. */
#define AI_OPT_ENDPOINT_WSTR 0
#define AI_OPT_CAFILE_WSTR   1
#define AI_OPT_KEY_WSTR      2

/**
 * ai_opt_commit_connection_fields - Make the Connection fields the session's values.
 * @o: the open AI settings dialog (NULL: nothing to commit)
 *
 * What the user sees in Endpoint, CA file and API key is what every provider
 * operation works with: the Model listing (Alt-M), a provider switch or
 * "Save current as..." (Alt-V), and Ok all commit the fields first, so a URL
 * or a key typed but not yet confirmed is never silently replaced by an older
 * value.  Returns 1 when the key field carried a key (so the caller can
 * persist it to the right key file), 0 otherwise.
 */
static int ai_opt_commit_connection_fields(W_OPTSTR *o)
{
 int key_typed = 0;
 if (!o) return 0;
 if (o->wn > AI_OPT_ENDPOINT_WSTR)
  ai_set_endpoint(o->wstr[AI_OPT_ENDPOINT_WSTR]->txt);
 if (o->wn > AI_OPT_CAFILE_WSTR)
  ai_set_cafile(o->wstr[AI_OPT_CAFILE_WSTR]->txt);
 if (o->wn > AI_OPT_KEY_WSTR)
  key_typed = ai_set_typed_key(o->wstr[AI_OPT_KEY_WSTR]->txt);
 return key_typed;
}

/* Model button action.  The scrollable picker (e_ai_pick) saves the screen it
   covers and restores it on close, so it floats OVER the settings dialog and
   leaves it in place -- no blink to the editor, no re-centre.  Rewrite the Model
   caption in the live dialog and return 0 so the option engine keeps it open. */
static int e_ai_opt_pick_model(FENSTER *f)
{
 int i;

 /* List the models of the backend SELECTED in the radio right now, not the one
    a previous Ok applied: the radio changes e_ai_backend only on Ok, so without
    this Alt-M would offer the old backend's models (e.g. Claude's after picking
    Ollama).  Sync the global from the live radio first (resetting the model, as
    a backend switch does), so one Alt-M shows the right list. */
 if (g_ai_opt_dlg && g_ai_opt_dlg->pn > 0) {
  int be = ai_opt_backend_from_radio(g_ai_opt_dlg->pstr[0]->num);
  if (be != e_ai_backend) {
   e_ai_backend = be;
   free(e_ai_model);
   e_ai_model = NULL;
  }
 }
 /* List from the URL, CA file and key the user just typed, not the ones a
    previous Ok saved -- so Alt-M works before Ok, also against an authenticated
    endpoint (Groq, a Lumo bridge, ...) or a self-signed HTTPS bridge. */
 ai_opt_commit_connection_fields(g_ai_opt_dlg);
 /* Switching the Backend radio to Ollama leaves the shared endpoint field on the
    previous (OpenAI) URL; Ollama serves /api/... at the host root, so an
    OpenAI-style base would 404.  Fall back to the local Ollama server and show
    that in the field. */
 if (e_ai_backend == WPE_AI_OLLAMA) {
  const char *fix = wpe_ai_ollama_endpoint_fixup(e_ai_endpoint);
  if (fix) {
   free(e_ai_endpoint); e_ai_endpoint = strdup(fix);
   if (g_ai_opt_dlg && g_ai_opt_dlg->wn > AI_OPT_ENDPOINT_WSTR) {
    W_O_WRSTR *w = g_ai_opt_dlg->wstr[AI_OPT_ENDPOINT_WSTR];
    snprintf(w->txt, (size_t)w->wmx + 1, "%s", fix);
   }
  }
 }
 e_ai_pick_model_apply(f, 0);                    /* announce=0: do not raise the pane */
 ai_opt_mlabel();
 if (g_ai_opt_dlg)
  for (i = 0; i < g_ai_opt_dlg->bn; i++)
   if (g_ai_opt_dlg->bstr[i]->sw == AltM) {
    e_opt_set_button_header(g_ai_opt_dlg->bstr[i], g_ai_opt_mlabel);
    break;
   }
 fk_cursor(0);                                   /* keep the dialog's caret hidden */
 return -1;             /* keep the dialog open and repaint it under the closed picker */
}

/* Refresh the live dialog widgets from the e_ai_* globals after a provider
 * profile is loaded: the Backend radio, the Endpoint field, and the Model and
 * Provider button captions.  The Ok read still reads the widgets, so keeping them
 * in sync means the loaded profile is exactly what Ok saves. */
static void ai_opt_sync_widgets(void)
{
 int i;
 if (!g_ai_opt_dlg) return;
 if (g_ai_opt_dlg->pn > 0)
  for (i = 0; i < 4; i++)
   if (g_ai_bk_order[i] == e_ai_backend) { g_ai_opt_dlg->pstr[0]->num = i; break; }
 if (g_ai_opt_dlg->wn > AI_OPT_ENDPOINT_WSTR) {
  W_O_WRSTR *w = g_ai_opt_dlg->wstr[AI_OPT_ENDPOINT_WSTR];
  snprintf(w->txt, (size_t)w->wmx + 1, "%s", e_ai_endpoint ? e_ai_endpoint : "");
 }
 if (g_ai_opt_dlg->wn > AI_OPT_CAFILE_WSTR) {
  W_O_WRSTR *w = g_ai_opt_dlg->wstr[AI_OPT_CAFILE_WSTR];
  snprintf(w->txt, (size_t)w->wmx + 1, "%s", e_ai_cafile ? e_ai_cafile : "");
 }
 if (g_ai_opt_dlg->wn > AI_OPT_KEY_WSTR) {       /* show the loaded provider's key */
  W_O_WRSTR *w = g_ai_opt_dlg->wstr[AI_OPT_KEY_WSTR];
  char *k = wpe_ai_read_openai_key_file(e_ai_provider);
  snprintf(w->txt, (size_t)w->wmx + 1, "%s", k ? k : "");
  free(k);
 }
 ai_opt_mlabel();
 ai_opt_plabel();
 for (i = 0; i < g_ai_opt_dlg->bn; i++) {
  if (g_ai_opt_dlg->bstr[i]->sw == AltM)
   e_opt_set_button_header(g_ai_opt_dlg->bstr[i], g_ai_opt_mlabel);
  else if (g_ai_opt_dlg->bstr[i]->sw == AltV)
   e_opt_set_button_header(g_ai_opt_dlg->bstr[i], g_ai_opt_plabel);
 }
}

/**
 * ai_opt_save_key - Keep a key typed in the settings, and say when it is not kept.
 * @provider: the profile the key belongs to (NULL or "" for the generic one);
 * @key: the key typed.
 *
 * The key stays in use for this session either way.  When the file cannot be
 * made (no home folder, a link or another user's file at its name) a box says
 * which file and why, so a key that will not survive the session is never a
 * surprise at the next start.
 */
static void ai_opt_save_key(const char *provider, const char *key)
{
 WpeWriteOutcome o;

 if (wpe_ai_write_openai_key(provider, key, &o) == 0 || !WpeEditor)
  return;
 wpe_write_say(WpeEditor->f[WpeEditor->mxedt], &o, WPE_WRITE_THEN_NOTHING_MORE);
}

/**
 * ai_opt_switch_provider - Make a saved profile the active one.
 * @p: the picked profile
 * @key_typed: the key field carried a key for the profile being left
 *
 * A key typed for the current profile is written to that profile's key file
 * BEFORE the field reloads with the picked profile's own key, so switching
 * never silently drops a key entered but not yet confirmed with Ok.  The
 * backend becomes OpenAI-compatible and the profile's endpoint, model, CA file
 * and name are applied, so its model list and its key file are the ones used.
 */
static void ai_opt_switch_provider(const struct wpe_ai_provider *p, int key_typed)
{
 if (key_typed)
  ai_opt_save_key(e_ai_provider, e_ai_key);
 e_ai_backend = WPE_AI_OPENAI;
 free(e_ai_endpoint); e_ai_endpoint = strdup(p->endpoint);
 free(e_ai_model);    e_ai_model    = strdup((p->model && *p->model) ? p->model : "");
 free(e_ai_cafile);   e_ai_cafile   = (p->cafile && *p->cafile) ? strdup(p->cafile) : NULL;
 free(e_ai_provider); e_ai_provider = strdup(p->name);
}

/**
 * ai_strip_blanks - Drop the blanks around a typed name, in place.
 */
static void ai_strip_blanks(char *s)
{
 char *first = s;
 size_t n;
 while (*first == ' ' || *first == '\t') first++;
 memmove(s, first, strlen(first) + 1);
 n = strlen(s);
 while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
}

/**
 * ai_opt_refuse_provider_name - Say why a typed provider name cannot be saved.
 *
 * Shown instead of silently dropping the name, so the user knows what to
 * retype: the length limit, and that '|' (the field separator of the
 * AIProvider line in xwperc) and '/' (a path separator in the key file's name)
 * cannot be part of a name.
 */
static void ai_opt_refuse_provider_name(FENSTER *f)
{
 static char msg[96];
 snprintf(msg, sizeof msg, "Provider name: up to %d characters, without '|' or '/'",
          WPE_AI_PROVIDER_NAME_MAX);
 e_error(msg, 0, f->fb);
}

/**
 * ai_opt_save_provider_as - Store the Connection fields as a new named profile.
 *
 * Asks for a name and saves the endpoint, model and CA file the dialog shows
 * under it, making it the active profile; the session key (typed in the field
 * or set by Alt-M) goes to that name's own key file, so the profile is
 * complete on the next launch and the key field keeps showing it.  A name
 * that cannot be stored is refused with a message and nothing changes.
 */
static void ai_opt_save_provider_as(FENSTER *f)
{
 char name[E_ARG_FIELD_MAX + 1] = "";
 /* field sw must differ from the dialog's confirm key (AltO) or Ok is shadowed */
 if (!e_add_arguments(name, sizeof name, "Save provider as", f, 0, AltN, NULL))
  return;
 ai_strip_blanks(name);
 if (!name[0])
  return;
 if (!wpe_ai_provider_name_usable(name)) {
  ai_opt_refuse_provider_name(f);
  return;
 }
 wpe_ai_provider_set(name, e_ai_endpoint ? e_ai_endpoint : "", e_ai_model, e_ai_cafile);
 free(e_ai_provider); e_ai_provider = strdup(name);
 if (e_ai_key && *e_ai_key)
  ai_opt_save_key(name, e_ai_key);
}

/* Provider button (Alt-V): pick a saved OpenAI-compatible provider profile, or
 * save the current endpoint/model/CA as a new named one.  Either operation
 * works with what the Connection fields show (committed first), so a typed
 * URL or key is part of it.  Returns -1 to repaint the dialog in place. */
static int e_ai_opt_pick_provider(FENSTER *f)
{
 int np = wpe_ai_provider_count();
 const char **labels = calloc((size_t)np + 1, sizeof *labels);
 int i, sel, key_typed;
 if (!labels) {
  e_error(e_msg[ERR_LOWMEM], 1, f->fb);
  fk_cursor(0);
  return -1;
 }
 for (i = 0; i < np; i++)
  labels[i] = wpe_ai_provider_get(i)->name;
 labels[np] = "[ + Save current as... ]";
 sel = e_ai_pick(f, "AI providers", labels, np + 1, 0, AltV, 0);
 free(labels);
 if (sel < 0) { fk_cursor(0); return -1; }
 key_typed = ai_opt_commit_connection_fields(g_ai_opt_dlg);
 if (sel < np)
  ai_opt_switch_provider(wpe_ai_provider_get(sel), key_typed);
 else
  ai_opt_save_provider_as(f);
 ai_opt_sync_widgets();
 fk_cursor(0);
 return -1;
}

/* Advanced AI settings (the "Advanced..." button in the AI dialog): the less
 * common knobs -- the fallback model, the post-edit hook, (host builds) the
 * agent-host command, and the hosts an engine may reach -- kept in their own dialog so the main one stays within a
 * 24-line terminal.  Each is also a plain xwperc key; this is discoverability.
 * Returns -1 whichever way it closes: the sub-dialog's own close repaints the
 * desktop under the main dialog, so the engine must paint the main box again
 * in place (its pending edits intact), as it does after a picker. */
/* The room the Allowed hosts field has, and which of the dialog's fields it is (after the model
   fallback, the hook and, in a host build, the host command). */
#define AI_OPT_HOSTS_MAX 511
#ifdef WPE_AI_AGENT_HOST
# define AI_ADV_HOSTS_WSTR 3
# define AI_ADV_HOST_READ_WSTR  4      /* the folders the host command reads (AIHostRead) */
# define AI_ADV_HOST_WRITE_WSTR 5      /* and the folders it writes (AIHostWrite) */
# define AI_ADV_HEIGHT 19
#else
# define AI_ADV_HOSTS_WSTR 2
# define AI_ADV_HEIGHT 15
#endif
/**
 * ai_adv_take_text - The text of one field of the Advanced dialog, leading blanks off.
 * @o: the dialog; @which: the field's number.  Return: the text, "" for none.
 */
static const char *ai_adv_take_text(const W_OPTSTR *o, int which)
{
 const char *v = o->wstr[which]->txt;

 while (v && (*v == ' ' || *v == '\t'))
  v++;
 return v ? v : "";
}

#ifdef WPE_AI_AGENT_HOST
/**
 * ai_adv_add_folder_field - One field of folders in the Advanced dialog, opened with what the file kept.
 * @o: the dialog; @y: its row; @key: the key that reaches it; @header: its label; @kept: the kept text or NULL.
 *
 * What the user gets: the field shows the folders already saved, and an empty field when there are none.
 */
static void ai_adv_add_folder_field(W_OPTSTR *o, int y, int key, char *header, const char *kept)
{
 if (kept)
  e_add_wrstr(3, y, 27, y, 38, AI_OPT_HOSTS_MAX, -1, key, header, (char *)kept, NULL, o);
 else
  e_add_wrstr(3, y, 27, y, 38, AI_OPT_HOSTS_MAX, -1, key, header, "", NULL, o);
}

/**
 * ai_adv_add_host_folders - The two fields of the folders the user's hosted command may use.
 * @o: the dialog.
 *
 * What the user gets: Host reads lists folders the command may read, Host writes folders it may read and
 * change, both beside the workspace; the command starts with an empty home, so this is where a
 * script or a data folder it needs is named.  Colon separated, as the keys are.
 */
static void ai_adv_add_host_folders(W_OPTSTR *o)
{
 ai_adv_add_folder_field(o, 10, AltR, "Host reads (Alt-R):", wpe_contain_host_read_file());     /* wstr[AI_ADV_HOST_READ_WSTR] */
 ai_adv_add_folder_field(o, 12, AltT, "Host writes (Alt-T):", wpe_contain_host_write_file());   /* wstr[AI_ADV_HOST_WRITE_WSTR] */
}

/** ai_adv_apply_host_folders - Keep what the two host-folder fields say. */
static void ai_adv_apply_host_folders(const W_OPTSTR *o)
{
 wpe_contain_host_read_set(ai_adv_take_text(o, AI_ADV_HOST_READ_WSTR));
 wpe_contain_host_write_set(ai_adv_take_text(o, AI_ADV_HOST_WRITE_WSTR));
}
#endif

/**
 * ai_adv_add_help_lines - The lines under the Advanced dialog's fields that say what each is for.
 * @o: the dialog.  They follow the last field, so the host build's two extra fields push them down.
 */
static void ai_adv_add_help_lines(W_OPTSTR *o)
{
#ifdef WPE_AI_AGENT_HOST
 const int first = 14;
#else
 const int first = 10;
#endif

 e_add_txtstr(3, first, "Fallback: a model retried once when the primary fails a turn.", o);
 e_add_txtstr(3, first + 1, "Edit hook: a command run on a file after an AI edit (clang-format).", o);
 e_add_txtstr(3, first + 2, "Allowed hosts: names the engine may reach, port 443 only, no wildcard.", o);
#ifdef WPE_AI_AGENT_HOST
 e_add_txtstr(3, first + 3, "Host reads, writes: folders (colon separated) the command may use.", o);
#endif
}

static int e_ai_opt_advanced(FENSTER *f)
{
 W_OPTSTR *o = e_init_opt_kst(f);
 /* Wide enough for the longest help line below (67 cells at column 3 --
    the engine draws a line only when it fits inside the frame) and for the
    23-cell field labels to end before their fields start.  Still inside an
    80-column terminal. */
 int ret, w = 72, h = AI_ADV_HEIGHT;
 const char *v;
 if (!o) return 0;
 o->xa = (MAXSCOL - w) / 2; if (o->xa < 1) o->xa = 1; o->xe = o->xa + w;
 o->ya = (MAXSLNS - h) / 2; if (o->ya < 1) o->ya = 1; o->ye = o->ya + h;
 o->bgsw = 0; o->crsw = AltO;
 o->name = "Advanced AI settings";
 e_add_wrstr(3, 2, 27, 2, 38, 255, -1, AltM, "Model fallback (Alt-M):",
             e_ai_model_fallback ? e_ai_model_fallback : "", NULL, o);   /* wstr[0] */
 e_add_wrstr(3, 4, 27, 4, 38, 511, -1, AltH, "Edit hook (Alt-H):",
             e_ai_edit_hook ? e_ai_edit_hook : "", NULL, o);             /* wstr[1] */
#ifdef WPE_AI_AGENT_HOST
 e_add_wrstr(3, 6, 27, 6, 38, 511, -1, AltD, "Host command (Alt-D):",
             e_ai_host_command ? e_ai_host_command : "", NULL, o);       /* wstr[2] */
#endif
 e_add_wrstr(3, 8, 27, 8, 38, AI_OPT_HOSTS_MAX, -1, AltL, "Allowed hosts (Alt-L):",
             wpe_contain_egress_hosts_file() ? wpe_contain_egress_hosts_file() : "", NULL, o);   /* wstr[AI_ADV_HOSTS_WSTR] */
#ifdef WPE_AI_AGENT_HOST
 ai_adv_add_host_folders(o);
#endif
 ai_adv_add_help_lines(o);
 e_add_bttstr(24, AI_ADV_HEIGHT - 1, 1, AltO, "  Ok  ", NULL, o);
 e_add_bttstr(40, AI_ADV_HEIGHT - 1, -1, WPE_ESC, "Cancel", NULL, o);
 ret = e_opt_kst(o);
 if (ret == WPE_ESC) { freeostr(o); return -1; }
 v = o->wstr[0]->txt; while (v && (*v == ' ' || *v == '\t')) v++;
 free(e_ai_model_fallback); e_ai_model_fallback = (v && *v) ? strdup(v) : NULL;
 v = o->wstr[1]->txt; while (v && (*v == ' ' || *v == '\t')) v++;
 free(e_ai_edit_hook); e_ai_edit_hook = (v && *v) ? strdup(v) : NULL;
#ifdef WPE_AI_AGENT_HOST
 v = o->wstr[2]->txt; while (v && (*v == ' ' || *v == '\t')) v++;
 free(e_ai_host_command); e_ai_host_command = (v && *v) ? strdup(v) : NULL;
#endif
 v = o->wstr[AI_ADV_HOSTS_WSTR]->txt; while (v && (*v == ' ' || *v == '\t')) v++;
 wpe_contain_egress_hosts_set(v);
#ifdef WPE_AI_AGENT_HOST
 ai_adv_apply_host_folders(o);
#endif
 e_save_opt(f);
 freeostr(o);
 return -1;
}

/* The session values the AI dialog opened with.  Compared with the values Ok
 * applied, they tell which keys the USER changed: only those replace an
 * XWPE_AI_* override in xwperc (wpe_ai_cfg_user_changed); the others keep the
 * file's own value, so a one-session override never becomes configuration. */
struct ai_opt_opened {
 int   backend, policy, agent_engine;
 char *endpoint, *model, *cafile;
};

/**
 * ai_opt_opened_take - Remember the values shown when the dialog opens.
 */
static void ai_opt_opened_take(struct ai_opt_opened *was)
{
 was->backend      = e_ai_backend;
 was->policy       = e_ai_policy;
 was->agent_engine = e_ai_agent_engine;
 was->endpoint     = strdup(e_ai_endpoint ? e_ai_endpoint : "");
 was->model        = strdup(e_ai_model ? e_ai_model : "");
 was->cafile       = strdup(e_ai_cafile ? e_ai_cafile : "");
}

/**
 * ai_opt_opened_drop - Release what ai_opt_opened_take kept.
 */
static void ai_opt_opened_drop(struct ai_opt_opened *was)
{
 free(was->endpoint);
 free(was->model);
 free(was->cafile);
}

/**
 * ai_str_changed - True when a session string no longer reads as it did.
 */
static int ai_str_changed(const char *was, const char *now)
{
 return strcmp(was ? was : "", now ? now : "") != 0;
}

/**
 * ai_opt_report_user_changes - Tell the config layer which keys Ok changed.
 *
 * Called once Ok has applied every field, right before the options are saved.
 * A key whose value differs from the one the dialog opened with was changed by
 * the user (typed, picked with Alt-M or Alt-V, or reset by a backend switch),
 * so it is what the user wants in xwperc even when an XWPE_AI_* variable was
 * overriding it; a key left alone keeps the file's own value.
 */
static void ai_opt_report_user_changes(const struct ai_opt_opened *was)
{
 if (was->backend != e_ai_backend)
  wpe_ai_cfg_user_changed(WPE_AI_CFG_BACKEND);
 if (was->policy != e_ai_policy)
  wpe_ai_cfg_user_changed(WPE_AI_CFG_POLICY);
 if (was->agent_engine != e_ai_agent_engine)
  wpe_ai_cfg_user_changed(WPE_AI_CFG_AGENT_ENGINE);
 if (ai_str_changed(was->endpoint, e_ai_endpoint))
  wpe_ai_cfg_user_changed(WPE_AI_CFG_ENDPOINT);
 if (ai_str_changed(was->model, e_ai_model))
  wpe_ai_cfg_user_changed(WPE_AI_CFG_MODEL);
 if (ai_str_changed(was->cafile, e_ai_cafile))
  wpe_ai_cfg_user_changed(WPE_AI_CFG_CAFILE);
}

/* The box that gives commands names on the open network: beside the web box, one row below it. */
#define AI_OPT_LOOKUPS_X     36
#define AI_OPT_LOOKUPS_Y     3
#define AI_OPT_LOOKUPS_LABEL "Names in commands"
#define AI_OPT_LOOKUPS_LABEL_ENV "Names in commands (env)"
/* What the pane says when the box changed the setting: when it holds. */
#define AI_OPT_LOOKUPS_NOTE_MAX 260
#define AI_OPT_LOOKUPS_ENV_NOTE_FMT \
  "[AI] names in commands: XWPE_AI_CONTAIN_LOOKUPS decides this session (%s); the setting saved is %s, and holds when the variable is gone."
#define AI_OPT_LOOKUPS_NOTE_FMT \
  "[AI] names in commands: %s from the next command on; an engine that is running keeps its network until its next start."
/* The switches of the dialog in the order they are added (the Ok read takes this one by its number). */
#define AI_OPT_SSTR_LOOKUPS  2

/* The AI settings box: wide enough for the line under the Containment radio,
   and as tall as the rows it holds, so it still fits a 24-line terminal with
   Ok and Cancel on screen (one row more with the Agent engine radio). */
#define AI_OPT_WIDTH        72
#define AI_OPT_HEIGHT       20
#define AI_OPT_HEIGHT_AGENT 21
/* The Containment radio: its three choices in the order the row shows them
   (the strictest first), the mode each one is, and the radio numbers the dialog
   engine needs (every radio of the dialog has its own non-zero number). */
#define AI_OPT_CONTAIN_CHOICES 3
#define AI_OPT_CONTAIN_SW      4400
#define AI_OPT_CONTAIN_LABEL_X 3
#define AI_OPT_CONTAIN_FIRST_X 17          /* the first radio, after "Containment:" */
#define AI_OPT_CONTAIN_FIRST_X_ENV 23      /* ... after "Containment (env):" */
#define AI_OPT_CONTAIN_STEP_X  14          /* "( ) Standard" and a gap */
#define AI_OPT_CONTAIN_PROBE_MAX CONTAIN_PROBE_DIALOG_MAX   /* the line under the radio: what fits the dialog */
#define AI_OPT_CONTAIN_LABEL      "Containment:"
#define AI_OPT_CONTAIN_LABEL_ENV  "Containment (env):"
static const char *const ai_opt_contain_label[AI_OPT_CONTAIN_CHOICES] = { "Strict", "Standard", "Off" };
static const int ai_opt_contain_mode[AI_OPT_CONTAIN_CHOICES] =
 { WPE_CONTAIN_MODE_STRICT, WPE_CONTAIN_MODE_STANDARD, WPE_CONTAIN_MODE_OFF };

/**
 * ai_opt_contain_row - The Containment radio row of a mode.
 * @mode: WPE_CONTAIN_MODE_*.
 * Return: 0 Strict, 1 Standard, 2 Off; Standard for a number that is none of them.
 */
static int ai_opt_contain_row(int mode)
{
 int i;

 for (i = 0; i < AI_OPT_CONTAIN_CHOICES; i++)
  if (ai_opt_contain_mode[i] == mode)
   return i;
 return 1;
}

/**
 * ai_opt_contain_from_radio - The mode Ok applies, from the radio's mark.
 * @row: the number the radio group holds.
 * Return: the mode of that row; Standard for a number outside the three, so a
 * damaged mark never turns the containment off.
 */
static int ai_opt_contain_from_radio(int row)
{
 if (row < 0 || row >= AI_OPT_CONTAIN_CHOICES)
  return WPE_CONTAIN_MODE_STANDARD;
 return ai_opt_contain_mode[row];
}

/**
 * ai_opt_contain_env_set - Does the environment choose the mode this session?
 */
static int ai_opt_contain_env_set(void)
{
 const char *e = getenv(WPE_CONTAIN_ENV_MODE);

 return e && *e;
}

static W_OPTSTR *g_ai_opt_probe_dlg;       /* the open dialog whose sandbox line waits for the probe, or NULL */
static int       g_ai_opt_probe_line;      /* that line's number among the dialog's words */

/**
 * ai_opt_probe_arrived - The probe beside the editor ended: write the sandbox line of the open dialog.
 * @data: unused.
 *
 * What the user gets: the line that said "checking the sandbox..." says what the machine
 * can hold as soon as it is known, while he is still in the dialog and whatever he is doing.
 */
static void ai_opt_probe_arrived(void *data)
{
 char probe[AI_OPT_CONTAIN_PROBE_MAX];

 (void)data;
 if (!g_ai_opt_probe_dlg)
  return;
 wpe_contain_probe_line(probe, sizeof probe);
 e_opt_text_set(g_ai_opt_probe_dlg, g_ai_opt_probe_line, probe);
 wpe_ai_trace("options sandbox line written");
}

/**
 * ai_opt_probe_dialog_ends - The dialog closed: the probe has no line to write on any more.
 */
static void ai_opt_probe_dialog_ends(void)
{
 g_ai_opt_probe_dlg = NULL;
}

/**
 * ai_opt_contain_add - Put the Containment radio and the line under it in the dialog.
 * @o: the dialog; @y: the radio's row; @group: the radio group's number
 * (the groups count in the order they are added).
 *
 * The user chooses Strict (a command or engine the system cannot hold does
 * not start), Standard (held as far as the system allows, and what is missing
 * is said once) or Off (only the environment whitelist and the limits).  The
 * radio shows the mode in force, so a session started with XWPE_AI_CONTAIN
 * reads it here, and the label says the environment chose it.  The line under
 * the radio says what this machine can hold, so the choice is made knowing it.
 */
static void ai_opt_contain_add(W_OPTSTR *o, int y, int group)
{
 char probe[AI_OPT_CONTAIN_PROBE_MAX];
 int env = ai_opt_contain_env_set();
 int x = env ? AI_OPT_CONTAIN_FIRST_X_ENV : AI_OPT_CONTAIN_FIRST_X;
 int i;

 e_add_txtstr(AI_OPT_CONTAIN_LABEL_X, y, env ? AI_OPT_CONTAIN_LABEL_ENV : AI_OPT_CONTAIN_LABEL, o);
 for (i = 0; i < AI_OPT_CONTAIN_CHOICES; i++)
  e_add_pswstr(group, x + i * AI_OPT_CONTAIN_STEP_X, y, i, AI_OPT_CONTAIN_SW + i,
               (i == AI_OPT_CONTAIN_CHOICES - 1) ? ai_opt_contain_row(wpe_contain_mode()) : 0,
               (char *)ai_opt_contain_label[i], o);
 g_ai_opt_probe_dlg = o;
 g_ai_opt_probe_line = o->tn;
 if (wpe_contain_probe_line_now(probe, sizeof probe, ai_opt_probe_arrived, NULL))
  ai_opt_probe_dialog_ends();             /* the answer was there: nothing will be written later */
 else
  wpe_ai_trace("options sandbox line waits for the probe");
 e_add_txtstr(AI_OPT_CONTAIN_LABEL_X, y + 1, probe, o);
}

/**
 * ai_opt_contain_apply - Keep the mode the user chose in the radio.
 * @chosen: the radio's number; @opened: the mode the dialog opened with.
 *
 * Only a mode the user changed replaces the one in the config file, so a
 * session started with XWPE_AI_CONTAIN never turns that value into
 * configuration by pressing Ok, and Ok on an untouched radio changes nothing.
 */
static void ai_opt_contain_apply(int chosen, int opened)
{
 int mode = ai_opt_contain_from_radio(chosen);

 if (mode == opened)
  return;
 wpe_contain_mode_set(mode);
 wpe_ai_trace("options containment=%s", wpe_contain_mode_name(mode));
}

/** ai_opt_lookups_env_set - Does the environment choose whether names are looked up this session? */
static int ai_opt_lookups_env_set(void)
{
 const char *e = getenv(WPE_CONTAIN_ENV_LOOKUPS);

 return e && e[strspn(e, " \t")];
}

/** ai_opt_lookups_label - The box's label: it says when the environment decides this session. */
static const char *ai_opt_lookups_label(void)
{
 if (ai_opt_lookups_env_set())
  return AI_OPT_LOOKUPS_LABEL_ENV;
 return AI_OPT_LOOKUPS_LABEL;
}

/**
 * ai_opt_lookups_apply - Keep the choice the user made in the "Names in commands" box.
 * @chosen: the box (non-zero is ticked); @opened: what the dialog opened with.
 *
 * Only a box the user changed replaces the file's choice, so a session started with
 * XWPE_AI_CONTAIN_LOOKUPS never turns that value into configuration by pressing Ok.  The choice is
 * read again at every command, so it holds from the next one.
 */
static void ai_opt_lookups_apply(FENSTER *f, int chosen, int opened)
{
 int on = chosen != 0;
 char line[AI_OPT_LOOKUPS_NOTE_MAX];

 if (on == opened)
  return;
 wpe_contain_lookups_set(on);
 wpe_ai_trace("options lookups=%s", wpe_contain_lookups_name(on));
 if (ai_opt_lookups_env_set())
  WPE_FMT_SHOWN(line, AI_OPT_LOOKUPS_ENV_NOTE_FMT, wpe_contain_lookups_name(wpe_contain_lookups()),
                wpe_contain_lookups_name(on));
 else
  WPE_FMT_SHOWN(line, AI_OPT_LOOKUPS_NOTE_FMT, wpe_contain_lookups_name(on));
 ai_pane(f, line, AI_ROLE_MACHINERY, 1);
}

/* Options -> AI...: the settings home.  Enable checkbox, Backend radio, a Model
 * radio populated live from the selected backend, and a Policy radio -- all
 * marking the current choice.  Applies to the running session; Save Options
 * persists it (like the Editor dialog).  Changing the backend re-lists its
 * models on the next open. */
int e_ai_options(FENSTER *f)
{
 static const char *bklab[4] = { "Claude CLI (login)", "Ollama (local)   ",
                                 "OpenAI-compatible", "Claude API (key) " };
 static const char *pol[3] = { "Ask each action ", "Auto-accept edits", "Auto (skip asks)" };
 W_OPTSTR *o;
 struct ai_opt_opened opened;
 int i, bcur, edopt_before, ret, new_be, contain_opened, contain_group, lookups_opened;

 /* The dialog shows the CURRENT model on a button; the (unbounded) model list
    lives in a scrollable picker floated over the dialog by the Model button, so
    the dialog itself stays a fixed size.  The Model button syncs the backend
    from the radio before listing, so a backend switch relists there and the
    dialog never needs to reopen -- Ok applies every field and saves ONCE, so the
    choice the user confirmed with Ok is exactly the one that persists. */
 o = e_init_opt_kst(f);
 if (!o) return 0;
 g_ai_opt_dlg = o;                              /* the Model button's fkt refreshes it */
 ai_opt_opened_take(&opened);
 contain_opened = wpe_contain_mode();
 lookups_opened = wpe_contain_lookups() ? 1 : 0;
 bcur = ai_opt_backend_row(e_ai_backend);
 ai_opt_mlabel();
 ai_opt_plabel();

 /* Lay the dialog out in labelled SECTIONS with blank rows between them, so the
    grown set of fields reads as groups.  Backend and Permission (short radios)
    sit side by side to save height; the Connection fields are full width because
    URLs are long, and run top-to-bottom in the order you fill them -- Provider,
    Endpoint, CA file, API key, then Model (picked last, once the rest is set).
    Kept within ~22 rows so it fits a 24-line terminal.  e_opt_kst centres it. */
 { int w = AI_OPT_WIDTH, h = AI_OPT_HEIGHT;
#ifdef WPE_AI_AGENT_HOST
   h = AI_OPT_HEIGHT_AGENT;             /* one more row: the Agent engine */
#endif
   o->xa = (MAXSCOL - w) / 2; if (o->xa < 1) o->xa = 1;
   o->xe = o->xa + w;
   o->ya = (MAXSLNS - h) / 2; if (o->ya < 1) o->ya = 1;
   o->ye = o->ya + h; }
 o->bgsw = 0; o->crsw = AltO;
 o->name = "AI settings";

 /* The box shows the EFFECTIVE state (XWPE_AI_ENABLE=1 keeps the assistant on
    whatever the saved bit says), so it never contradicts what Alt-A does; Ok
    writes the saved bit from the box. */
 e_add_sswstr(3, 2, 0, AltE, wpe_ai_enabled() ? 1 : 0, "Enable AI assistant", o);
 /* The web switch sits beside the assistant's own, on the row a user reads
    first: it decides whether anything leaves this machine, which is not a
    setting to hide behind the Advanced button.  Ticked = the web is on for
    this session, the effective state every other field shows, so the box
    never contradicts what the assistant will actually do; whether Ok writes
    it is the config layer's business, not the box's, and the Ok read below
    says why clearing an unanswered box leaves it unanswered. */
 e_add_sswstr(36, 2, 0, AltW,
              wpe_ai_web_state() == WPE_AI_WEB_ON ? 1 : 0, "Web access", o);
 /* Under the web box, on the row that was blank: whether a command on the open network can look a
    name up through this machine's resolver.  It shows the state in force, always, also while web
    access is off (it has no effect until it is on), so the dialog never says what is not true. */
 e_add_sswstr(AI_OPT_LOOKUPS_X, AI_OPT_LOOKUPS_Y, 0, AltN, lookups_opened, (char *)ai_opt_lookups_label(), o);

 /* --- Backend (left) + Permission (right), side by side.  Every radio needs a
        UNIQUE non-zero sw (sw==0 means "no field", unreachable).  Add order sets
        the group index, so backend (0) precedes permission (1) precedes agent. */
 e_add_txtstr(3, 4, "Backend:", o);
 e_add_txtstr(36, 4, "Permission:", o);
 for (i = 0; i < 4; i++)
  e_add_pswstr(0, 5, 5 + i, i, 4000 + i, (i == 3) ? bcur : 0, (char *)bklab[i], o);
 for (i = 0; i < 3; i++)
  e_add_pswstr(1, 38, 5 + i, i, 4200 + i, (i == 2) ? e_ai_policy : 0, (char *)pol[i], o);

 /* Model sits with Backend/Permission as a general choice -- every backend but
    Claude CLI uses it -- NOT inside the Connection block below, which is the
    HTTP-only (Ollama / OpenAI-compatible) endpoint/CA/key that Provider switches
    among saved profiles. */
 e_add_txtstr(3, 9, "Model (Alt-M):", o);
 e_add_bttstr(20, 9, 0, AltM, g_ai_opt_mlabel, e_ai_opt_pick_model, o);

 /* Say plainly that the Connection block is for the HTTP backends only, so a
    populated Endpoint/CA does not look "mixed" when Claude CLI/API (which ignore
    them) is the selected backend. */
 e_add_txtstr(3, 10, "Connection - Ollama / OpenAI-compatible backends ONLY:", o);
 e_add_txtstr(5, 11, "Provider (Alt-V):", o);
 e_add_bttstr(22, 11, 0, AltV, g_ai_opt_plabel, e_ai_opt_pick_provider, o);
 e_add_wrstr(5, 12, 22, 12, 40, 255, -1, AltU, "Endpoint (Alt-U):",
             e_ai_endpoint ? e_ai_endpoint : "", NULL, o);   /* wstr[0] */
 e_add_wrstr(5, 13, 22, 13, 40, 511, -1, AltC, "CA file (Alt-C):",
             e_ai_cafile ? e_ai_cafile : "", NULL, o);        /* wstr[1] */
 { char *k = wpe_ai_read_openai_key_file(e_ai_provider);      /* show the saved key */
   e_add_wrstr(5, 14, 22, 14, 40, 255, -1, AltK, "API key (Alt-K):",
               k ? k : "", NULL, o);                          /* wstr[2] */
   free(k); }
 e_add_bttstr(5, 15, 0, AltA, "Advanced (Alt-A)...", e_ai_opt_advanced, o);

#ifdef WPE_AI_AGENT_HOST
 /* --- Agent engine: the editor's own tool loop, or the Claude Code CLI. */
 e_add_txtstr(3, 16, "Agent (Alt-A g):", o);
 e_add_pswstr(2, 20, 16, 0, 4300, 0, "Built-in", o);
 e_add_pswstr(2, 35, 16, 1, 4301, e_ai_agent_engine, "Claude Code", o);
 contain_group = 3;                     /* after Backend, Permission and Agent */
 ai_opt_contain_add(o, 17, contain_group);
 e_add_txtstr(3, 19, "Tab/arrows move  Space selects  Alt-U/C/K/M/V edit", o);
 e_add_bttstr(24, 20, 1, AltO, "  Ok  ", NULL, o);
 e_add_bttstr(40, 20, -1, WPE_ESC, "Cancel", NULL, o);
#else
 contain_group = 2;                     /* after Backend and Permission */
 ai_opt_contain_add(o, 16, contain_group);
 e_add_txtstr(3, 18, "Tab/arrows move  Space selects  Alt-U/C/K/M/V edit", o);
 e_add_bttstr(24, 19, 1, AltO, "  Ok  ", NULL, o);
 e_add_bttstr(40, 19, -1, WPE_ESC, "Cancel", NULL, o);
#endif

 edopt_before = f->ed->edopt;
 ret = e_opt_kst(o);
 ai_opt_probe_dialog_ends();
 if (ret == WPE_ESC) {
  ai_opt_opened_drop(&opened);
  g_ai_opt_dlg = NULL;
  freeostr(o);
  return 0;
 }

 /* Ok read: apply EVERY field, then save once.  (A Model pick happens in place:
    the Model button floats the picker over the dialog and never returns here.) */
 {
  int was_on = (f->ed->edopt & ED_AI_ENABLE) != 0;

  f->ed->edopt = (f->ed->edopt & ~ED_AI_ENABLE) | (o->sstr[0]->num ? ED_AI_ENABLE : 0);
  if (was_on != (o->sstr[0]->num != 0))
   e_opt_ai_bit_clicked(f->ed);     /* his own click: it goes into his own file */
 }
 /* Ticking the box turns the web on and answers the switch for good.  Clearing
    it turns the web off only when it was on: a user who opens the dialog and
    presses Ok without touching an unanswered box has not refused the web, so
    the first-use notice still gets its one chance to ask. */
 if (o->sstr[1]->num) {
  if (wpe_ai_web_state() != WPE_AI_WEB_ON)
   wpe_ai_cfg_user_changed(WPE_AI_CFG_WEB);  /* the user chose it; it is config now */
  e_ai_web = WPE_AI_WEB_ON;
 } else if (wpe_ai_web_state() == WPE_AI_WEB_ON) {
  wpe_ai_cfg_user_changed(WPE_AI_CFG_WEB);
  e_ai_web = WPE_AI_WEB_OFF;
 }
 ai_opt_lookups_apply(f, o->sstr[AI_OPT_SSTR_LOOKUPS]->num, lookups_opened);
 e_ai_policy  = (o->pstr[1]->num >= 0 && o->pstr[1]->num < 3) ? o->pstr[1]->num : 0;
 ai_opt_contain_apply(o->pstr[contain_group]->num, contain_opened);
 new_be = ai_opt_backend_from_radio(o->pstr[0]->num);
 if (ai_opt_commit_connection_fields(o))
  /* Persist a newly typed key to the active provider's file (or the generic
     one), so it survives the session; e_ai_key holds it meanwhile. */
  ai_opt_save_key(e_ai_provider, e_ai_key);
#ifdef WPE_AI_AGENT_HOST
 e_ai_agent_engine = (o->pstr[2]->num == 1) ? WPE_AI_ENGINE_CLAUDE_HOST
                                            : WPE_AI_ENGINE_BUILTIN;
#endif
 if (f->ed->edopt != edopt_before) {
  e_switch_blst(f->ed); e_refresh_editor_bars(f->ed); e_repaint_desk(f);
 }
 if (new_be != e_ai_backend) {
  /* Model names are backend-specific, so a backend switch drops the old model;
     the new backend then auto-picks one (or the user reopens and Alt-M's it). */
  e_ai_backend = new_be;
  free(e_ai_model); e_ai_model = NULL;
 }
 if (e_ai_backend == WPE_AI_OLLAMA) {
  /* Keep Ollama on a root endpoint: a leftover OpenAI-style base (from the shared
     field) would send /api/... under /v1 and fail. */
  const char *fix = wpe_ai_ollama_endpoint_fixup(e_ai_endpoint);
  if (fix) { free(e_ai_endpoint); e_ai_endpoint = strdup(fix); }
 }
 ai_opt_report_user_changes(&opened);
 ai_opt_opened_drop(&opened);

 wpe_ai_trace("options backend=%s model=%s policy=%s enable=%d",
              wpe_ai_backend_name(e_ai_backend), e_ai_model ? e_ai_model : "-",
              wpe_ai_policy_name(e_ai_policy), (f->ed->edopt & ED_AI_ENABLE) ? 1 : 0);
 e_save_opt(f);              /* Ok persists the working mode -- no separate save */
 g_ai_opt_dlg = NULL;
 freeostr(o);
 return 0;
}

int e_ai_agent(FENSTER *f);         /* defined in the Agent section below */
#ifdef WPE_AI_AGENT_HOST
int e_ai_host(FENSTER *f);          /* the Claude Code agent engine, below */
#endif
static int e_ai_plan(FENSTER *f);   /* defined in the PLAN section below  */
static void e_ai_cycle_policy(FENSTER *f);  /* defined below e_ai_ui_key    */

/* ======================= first-use consent ============================= */

/* The marker's name in the configuration folder, and its content. */
#define AI_CONSENT_LEAF "ai_consented"
#define AI_CONSENT_TEXT "1\n"

/**
 * ai_consent_named - The marker file the user named, if he did.
 * Return: XWPE_AI_CONSENT_FILE's value, or NULL when it is unset or empty.
 */
static const char *ai_consent_named(void)
{
 const char *e = getenv("XWPE_AI_CONSENT_FILE");
 return (e && *e) ? e : NULL;
}

/**
 * ai_consent_path - Path of the "first-use notice accepted" marker file.
 * @buf: destination; @n: its size.  Overridable with XWPE_AI_CONSENT_FILE.
 * Return: buf, or NULL when the editor has no configuration folder.
 *
 * What the user gets: the notice is skipped only for a marker the user's own
 * configuration folder holds.  With no home folder known there is none, so
 * the notice is shown, and a marker file committed in the folder the editor
 * was started in never counts as consent.
 */
static const char *ai_consent_path(char *buf, size_t n)
{
 const char *e = ai_consent_named();
 char dir[WPE_PATH_SIZE];
 if (e) {
  snprintf(buf, n, "%s", e);
  return buf;
 }
 if (wpe_config_dir(dir, sizeof dir) != 0) return NULL;
 if (wpe_path_join(buf, n, dir, AI_CONSENT_LEAF) != 0) return NULL;
 return buf;
}

/**
 * ai_consent_given - Whether the first-use notice has been accepted.
 *
 * An explicit XWPE_AI_CONSENTED wins (for tests); otherwise the marker file;
 * otherwise a dev/CI force-enable (XWPE_AI_ENABLE) implies it, so scripted and
 * test runs are never blocked on the prompt.
 */
static int ai_consent_given(void)
{
 char buf[WPE_PATH_SIZE];
 const char *e = getenv("XWPE_AI_CONSENTED");
 const char *marker;
 if (e) return *e == '1';
 marker = ai_consent_path(buf, sizeof buf);
 if (marker && access(marker, F_OK) == 0) return 1;
 return getenv("XWPE_AI_ENABLE") ? 1 : 0;
}

/**
 * ai_consent_write_named - Write the marker to the file the user named.
 * @path: XWPE_AI_CONSENT_FILE's value.
 *
 * The user chose this name for the test or the script that set it, so it is
 * written as named, as a redirect in a shell is.
 */
static void ai_consent_write_named(const char *path)
{
 FILE *fp = fopen(path, "w");
 if (fp) { fputs(AI_CONSENT_TEXT, fp); fclose(fp); }
}

/**
 * ai_consent_remember - Persist that the first-use notice was accepted.
 *
 * The marker is a new file in the user's own configuration folder, readable
 * by you alone, and is never written through a link.  With no configuration
 * folder nothing is kept, and the notice comes back at the next start.
 */
static void ai_consent_remember(void)
{
 const char *named = ai_consent_named();
 WpeWriteOutcome o;
 if (named) {
  ai_consent_write_named(named);
  return;
 }
 if (wpe_write_own_bytes(WPE_OWN_CONFIG, NULL, AI_CONSENT_LEAF, AI_CONSENT_TEXT,
                         strlen(AI_CONSENT_TEXT), &o) != 0)
  wpe_ai_trace("consent not kept: %s", o.path);
}

/* Shared with the AI action menu below (defined next to e_ai_menu_items):
   whether a letter is an AI menu shortcut, so the consent gate can accept a
   habitual "Alt-A a" as both the go-ahead and the action to run. */
static int ai_menu_has_key(int key);
static int ai_menu_dispatch_key(FENSTER *f, int key);

/**
 * ai_consent_gate - Show the one-time first-use notice before any AI action.
 * @f:        the current window (the notice renders in the AI pane).
 * @pass_key: out; set to the menu letter the user typed (e.g. 'a') when they
 *            answered the notice with a habitual shortcut, else left 0.
 * Return: 1 to proceed (choice remembered), 0 if the user declined.
 *
 * States the trust model up front -- local by default, opt-in, every edit
 * previewed and revertible -- so enabling the assistant is an informed choice.
 * Only the final prompt line is drawn in the attention colour; the notice
 * itself is plain text, so the panel does not look like an error.  Pressing a
 * menu shortcut (a Ask, e Edit, g Agent, s Settings...) counts as the
 * go-ahead AND is reported back so the caller runs that action straight away --
 * so the very first "Alt-A a" reaches Ask instead of appearing to hang.  That
 * holds when the letter is pressed after the notice is shown: a letter typed
 * before it is dropped, as every key typed ahead of a question is.
 */
static int ai_consent_gate(FENSTER *f, int *pass_key)
{
 WpeAsk ask = WPE_ASK("consent");
 if (pass_key) *pass_key = 0;
 if (ai_consent_given()) return 1;
 ai_pane(f, "AI assistant -- first use.  It runs LOCALLY by default (Ollama on",
         AI_ROLE_MACHINERY, 1);
 ai_pane(f, "localhost): nothing leaves your machine unless you point it at a",
         AI_ROLE_MACHINERY, 1);
 ai_pane(f, "remote backend.  It is opt-in, every edit is previewed, and one",
         AI_ROLE_MACHINERY, 1);
 ai_pane(f, "Ctrl-U reverts it.", AI_ROLE_MACHINERY, 1);
 ai_pane(f, "After enabling, Alt-A opens a menu: a Ask  e Edit  g Agent  s Settings.",
         AI_ROLE_MACHINERY, 1);
 ai_pane_attn(f, "Enter / y = enable and continue      n / Esc = not now");
 wpe_ai_question_opens_by_key(f);     /* he pressed Alt-A: he waits for it */
 ai_pane_ask_settle(f, &ask);
 for (;;) {
  int c = wpe_ai_question_key(&ask);
  if (c == WPE_ESC || e_toupper(c) == 'N') {
   ai_pane(f, "[AI] not enabled - press Alt-A again when you want it", AI_ROLE_MACHINERY, 0);
   return 0;
  }
  if (e_toupper(c) == 'Y' || c == 13 || c == '\r' || c == '\n') {
   ai_consent_remember();
   return 1;
  }
  if (ai_menu_has_key(c)) {          /* habitual Alt-A <letter>: enable + do it */
   ai_consent_remember();
   if (pass_key) *pass_key = c;
   return 1;
  }
  /* Any other key just leaves the notice up until the user chooses. */
 }
}

/**
 * ai_say_journal_replay - Look at what an editor that ended in the middle of
 * a command left, and tell the user at once.
 * @f: the window whose pane the lines go to.
 *
 * What the user gets: after a kill or a crash while the assistant's command
 * ran, the first time the assistant is opened the editor does the check the
 * dead one never did, and each line it says (what was set aside, or that the
 * workspace could not be checked) is in the pane before anything else runs.
 */
static void ai_say_journal_replay(FENSTER *f)
{
 char *notes, *line, *save = NULL;

 wpe_ai_contain_places_register();
 wpe_ai_apply_replay_workspace(f);       /* an apply left by an editor in another folder is kept for that folder */
 wpe_contain_journals_replay();
 notes = wpe_contain_notes_take();
 if (!notes)
  return;
 for (line = strtok_r(notes, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
  ai_pane(f, line, AI_ROLE_ERROR, 1);
  wpe_ai_trace("agent watch: %s", line);
 }
 free(notes);
}

/* ======================= Alt-A prefix dispatch ========================== */
int e_ai_ui_key(FENSTER *f)
{
 if (!wpe_ai_enabled()) {
  ai_pane(f, AI_OFF_LINE, AI_ROLE_MACHINERY, 1);
  return 0;
 }
 ai_say_journal_replay(f);
 /* Alt-A no longer cancels a running task (that surprised users): Esc cancels
    it, and a second action is QUEUED to run after the current one.  Alt-A just
    opens the menu, even while a task runs. */
 /* First use: state the trust model and get an explicit go-ahead once.  If the
    user answered the notice with a menu shortcut, run that action directly. */
 {
  int pass = 0;
  if (!ai_consent_gate(f, &pass))
   return 0;
  if (pass && ai_menu_dispatch_key(f, pass))
   return 0;
 }
 /* Alt-A shows the action menu straight away -- the way Alt-F shows the File
    menu -- instead of an invisible "press another key" prefix.  The menu takes
    the item's letter as a shortcut (a=Ask e=Edit f=multi-File g=Agent b=Build
    y=policY n=New s=Settings), so a quick Alt-A a still jumps straight to Ask;
    pausing just leaves the menu on screen to pick from. */
 return e_ai_menu(f);
}

/* ======================= Agent mode ==================================== */

/* Turns the agent may take.  Each file read/list/grep and each edit/command is
   one turn, so a real task ("look at the project, then improve/build it") spends
   several just investigating.  AIAgentMaxSteps (default WPE_AI_STEPS_DEFAULT)
   leaves room to look around AND act while still bounding a runaway; a plan
   gets a few more for laying out and ticking its checklist. */
#define AI_PLAN_EXTRA_STEPS 4

/* What the model reads for a read_file of a path that is not there. */
#define AI_TOOL_NO_FILE_RESULT "(file not found)"
/* What the model reads when the place a read was judged for is no longer the
   place the name leads to. */
#define AI_TOOL_READ_MOVED_RESULT "TOOL ERROR: the file's place changed while it was being judged; nothing was read"

/* Test-only hook, without effect in a user's session: with the step's seam
   armed (we_testseam.h), the file or folder named by XWPE_TEST_SWAP_DIR is
   replaced by a link to XWPE_TEST_SWAP_TO at the step the seam names, as a
   program racing the editor would do: after the place was looked at and
   before it is judged (ai-swap-after-look), or after a read was judged and
   before it is made (ai-read-swap-after-gate). */
#define AI_TEST_SWAP_AFTER_LOOK WPE_TEST_FAULT_AI_SWAP_AFTER_LOOK
#define AI_TEST_SWAP_AFTER_READ_GATE WPE_TEST_FAULT_AI_READ_SWAP_AFTER_GATE
#define AI_TEST_SWAP_DIR_ENV    "XWPE_TEST_SWAP_DIR"
#define AI_TEST_SWAP_TO_ENV     "XWPE_TEST_SWAP_TO"
#define AI_TEST_SWAP_ASIDE      ".orig"

/**
 * wpe_ai_test_swap_at - Put a link where a file or folder was, when the test asks at this step.
 * @step: the seam of the step the editor is at.
 *
 * Does nothing unless a test run armed @step and the two swap variables are
 * set.
 */
void wpe_ai_test_swap_at(WpeTestFault step)
{
 const char *dir = getenv(AI_TEST_SWAP_DIR_ENV);
 const char *to = getenv(AI_TEST_SWAP_TO_ENV);
 char aside[WPE_PATH_RESOLVED_MAX];
 if (wpe_test_fault_count(step) == 0 || !dir || !to) return;
 if (WPE_FMT_WHOLE(aside, "%s%s", dir, AI_TEST_SWAP_ASIDE) != WPE_FMT_OK) return;
 if (rename(dir, aside) != 0) return;
 if (symlink(to, dir) != 0) rename(aside, dir);
}

/**
 * ai_read_refusal_result - What the model reads when a file could not be read.
 * @path: the file; @o: the read owner's refusal; @missing: what the model
 * reads when the file is not there.
 *
 * A missing file is a result, not an error, so the run goes on.  Any other
 * refusal (a pipe, a device, a folder, a link, no permission) is a tool error
 * with the owner's sentence, so the model asks for another file instead of
 * retrying this one.
 * Return: the malloc'd result, NULL out of memory.
 */
static char *ai_read_refusal_result(const char *path, const WpeReadOutcome *o, const char *missing)
{
 char sentence[WPE_AI_REFUSAL_LINE_MAX];
 if (wpe_read_outcome_missing(o)) return strdup(missing);
 (void)wpe_read_say(sentence, sizeof sentence, WPE_AI_READ_WHAT, path, o);
 return ai_tool_error_alloc(sentence);
}

/**
 * ai_read_place - Resolve a path a model named, once, for the gate and for the read.
 * @path: the path as the model wrote it; @real/@sz: receive the resolved place.
 * Return: @real when the path could be followed, else @path (the gate then
 * judges the name as written and the read answers "not found").
 *
 * What the user gets: the scope check and the read are about the same place.
 * A name resolved twice can answer twice differently, a link retargeted
 * between the two would read a place nobody judged; a place resolved once
 * and judged as it is cannot.  (A folder on the way swapped after the
 * resolve is accepted until the walk owner lands: see ai_read_place_unmoved.)
 */
static const char *ai_read_place(const char *path, char *real, size_t sz)
{
 if (wpe_path_resolve_for_read(path, real, sz) != 0) return path;
 return real;
}

/**
 * ai_read_place_unmoved - Does the judge still rule on exactly this place?
 * @f: the window the pane belongs to; @real: the resolved place.
 * Return: 1 when the judge's own resolve of @real led nowhere else (no link
 * was put on its way since), 0 otherwise.
 *
 * The window between this check and the read that follows it is accepted
 * until the walk owner lands (the read then goes below the folder it holds);
 * the check closes the window the gate leaves, not that one.
 */
static int ai_read_place_unmoved(FENSTER *f, const char *real)
{
 char landed[WPE_PATH_RESOLVED_MAX];
 (void)wpe_ai_scope_judge(f, real, WPE_SCOPE_READ, landed, sizeof landed);
 return landed[0] == '\0';
}

/* What the model reads from the line-reading tools when it asked for something they cannot give. */
#define AI_READ_PATH_TOO_LONG "that path is too long"
#define AI_READ_FILES_TITLE_FMT "==> %s <==\n"
#define AI_READ_FILES_MORE_NOTE "(only the first 16 files were read; ask for the others in another read_files)"
#define AI_READ_RESULT_USAGE \
  "read_result needs the number of a cut result: read_result <n> or read_result <n>:<from>-<to>"
#define AI_READ_RESULT_NONE_FMT "this run has no kept result number %ld (it has kept %ld)"
#define AI_READ_DECIMAL 10

/**
 * ai_read_file_text - The text of a file the model named, behind the scope gate and the read owner.
 * @f: the window the pane belongs to; @path: the file, as the model named it;
 * @len/@complete: receive the bytes read and whether that is the whole file;
 * @failed: receives what the model reads when the file could not be read.
 *
 * A file outside the workspace goes through the scope gate first
 * (ai_scope_read_gate), at every dial.  A missing file is a result, not an
 * error, so the run goes on.
 * The name is resolved once and the gate, the check that the place did not
 * move and the read all use that place; the window between that check and the
 * read is accepted until the walk owner lands (design: the read then goes
 * below a folder it holds).
 * Return: the malloc'd text, or NULL with @failed set (itself NULL out of memory).
 */
static char *ai_read_file_text(FENSTER *f, const char *path, size_t *len, int *complete,
                               char **failed)
{
 char *out, real[WPE_PATH_SIZE];
 WpeReadOutcome o;
 const char *place = ai_read_place(path, real, sizeof real);
 *failed = NULL;
 if (!ai_scope_read_gate(f, AI_TOOL_READ_FILE, place, &out)) {
  *failed = out;
  return NULL;
 }
 wpe_ai_test_swap_at(AI_TEST_SWAP_AFTER_READ_GATE);
 if (place == path) {
  *failed = strdup(AI_TOOL_NO_FILE_RESULT);
  return NULL;
 }
 if (!ai_read_place_unmoved(f, real)) {
  *failed = strdup(AI_TOOL_READ_MOVED_RESULT);
  return NULL;
 }
 out = wpe_path_read_judged(real, WPE_AI_READ_SCAN_MAX, WPE_READ_CUT, len, &o);
 if (!out) {
  *failed = ai_read_refusal_result(real, &o, AI_TOOL_NO_FILE_RESULT);
  return NULL;
 }
 *complete = !o.cut;
 return out;
}

/**
 * ai_read_file_lines - A window of numbered lines of a file, for the model.
 * @f: the window the pane belongs to; @arg: "<path>" or "<path>:<from>-<to>";
 * @byte_cap: the most bytes of lines to give.
 *
 * The model asks for lines 201-260 of a long file instead of the file, and a
 * read with no range gives the first WPE_AI_READ_LINES lines with a note that
 * names the file's line count and the next range to ask for, so the start is
 * never taken for the whole and nothing is guessed.
 * Return: the malloc'd result, or NULL out of memory.
 */
static char *ai_read_file_lines(FENSTER *f, const char *arg, size_t byte_cap)
{
 char file[WPE_PATH_SIZE], *text, *failed, *out, *more;
 WpeToolRange range;
 size_t len = 0;
 int complete = 1;
 if (wpe_toolread_split(arg, file, sizeof file, &range) != 0)
  return ai_tool_error_alloc(AI_READ_PATH_TOO_LONG);
 text = ai_read_file_text(f, file, &len, &complete, &failed);
 if (!text) return failed;
 more = wpe_fmt_dup("%s %s", AI_TOOL_READ_FILE, file);
 if (!more) {
  free(text);
  return NULL;
 }
 out = wpe_toolread_format(text, len, complete, &range, WPE_AI_READ_LINES, byte_cap, more);
 free(more);
 free(text);
 return out;
}

/**
 * ai_read_join - Add one text to the end of a result being put together.
 * @all/@len: the result and its length; @text: what to add.
 * Return: 1 when added, 0 when memory ran out (the result is unchanged).
 */
static int ai_read_join(char **all, size_t *len, const char *text)
{
 size_t n = strlen(text);
 char *bigger = realloc(*all, *len + n + 1);
 if (!bigger) return 0;
 memcpy(bigger + *len, text, n + 1);
 *all = bigger;
 *len += n;
 return 1;
}

/**
 * ai_read_files_count - How many files a read_files argument names.
 * @arg: the blank-separated paths.
 * Return: the number of words.
 */
static int ai_read_files_count(const char *arg)
{
 char word[WPE_PATH_SIZE];
 const char *rest = arg;
 int n = 0;
 while (wpe_toolread_word(rest, word, sizeof word, &rest) == 0) n++;
 return n;
}

/**
 * ai_read_files - Read several small files in one turn, each with its own share of the window.
 * @f: the window the pane belongs to; @arg: the paths, separated by blanks
 * (each may carry a ":<from>-<to>" range).
 *
 * A model that wants three small files spends one turn, not three, and no
 * file can use up the others' room: each gets an equal share of the bytes of
 * one read and its own closing note.
 * Return: the malloc'd result, or NULL out of memory.
 */
static char *ai_read_files(FENSTER *f, const char *arg)
{
 char word[WPE_PATH_SIZE], *all = strdup(""), *one, *title;
 const char *rest = arg;
 size_t len = 0, share;
 int count = ai_read_files_count(arg), at = 0;
 if (!all) return NULL;
 if (count == 0) {
  free(all);
  return ai_tool_error_alloc(AI_READ_PATH_TOO_LONG);   /* every word was longer than a path */
 }
 if (count > WPE_AI_READ_FILES_MAX) count = WPE_AI_READ_FILES_MAX;
 share = WPE_AI_READ_BYTES_MAX / (size_t)count;
 while (at < count && wpe_toolread_word(rest, word, sizeof word, &rest) == 0) {
  one = ai_read_file_lines(f, word, share);
  title = wpe_fmt_dup(AI_READ_FILES_TITLE_FMT, word);
  if (!one || !title || !ai_read_join(&all, &len, title) || !ai_read_join(&all, &len, one)
      || !ai_read_join(&all, &len, "\n")) {
   free(one);
   free(title);
   free(all);
   return NULL;
  }
  free(one);
  free(title);
  at++;
 }
 if (ai_read_files_count(rest) > 0)
  (void)ai_read_join(&all, &len, AI_READ_FILES_MORE_NOTE);
 return all;
}

/**
 * ai_read_result - Read a window of a long result this run kept, by its number.
 * @arg: "<n>" or "<n>:<from>-<to>".
 *
 * The note on a cut command output names the number; this gives the model the
 * part that was left out, as numbered lines, with no path to name and so no
 * way to read anything the run did not keep itself.
 * Return: the malloc'd result, or NULL out of memory.
 */
static char *ai_read_result(const char *arg)
{
 char word[AI_TOOL_SENTENCE_MAX], sentence[AI_TOOL_SENTENCE_MAX], *text, *more, *out, *end;
 WpeToolRange range;
 size_t len = 0;
 long n;
 if (wpe_toolread_split(arg, word, sizeof word, &range) != 0) return ai_tool_error_alloc(AI_READ_RESULT_USAGE);
 n = strtol(word, &end, AI_READ_DECIMAL);
 if (*end != '\0' || end == word) return ai_tool_error_alloc(AI_READ_RESULT_USAGE);
 text = wpe_ai_spill_read(n, &len);
 if (!text) {
  (void)WPE_FMT_SHOWN(sentence, AI_READ_RESULT_NONE_FMT, n, wpe_ai_spill_count());
  return ai_tool_error_alloc(sentence);
 }
 more = wpe_fmt_dup("%s %ld", AI_TOOL_READ_RESULT, n);
 if (!more) {
  free(text);
  return NULL;
 }
 out = wpe_toolread_format(text, len, 1, &range, WPE_AI_READ_LINES, WPE_AI_READ_BYTES_MAX, more);
 free(more);
 free(text);
 return out;
}

/**
 * ai_tool_run_read - Run read_file, read_files or read_result for the chat and the agent.
 * @f: the window the pane belongs to; @tool/@arg: the request.
 *
 * The one place the three line-reading tools are run from, whichever loop
 * asked, so a window of a file reads the same in a chat investigation and in
 * an agent run, and a read sent with no argument is answered the same way.
 * Return: the malloc'd result, or NULL out of memory.
 */
static char *ai_tool_run_read(FENSTER *f, const char *tool, const char *arg)
{
 char *refused = ai_tool_missing_argument(tool, arg);
 char *got;
 if (refused) return refused;
 if (!strcmp(tool, AI_TOOL_READ_RESULT)) return ai_read_result(arg);
 if (!strcmp(tool, AI_TOOL_READ_FILES)) got = ai_read_files(f, arg);
 else got = ai_read_file_lines(f, arg, WPE_AI_READ_BYTES_MAX);
 if (got && strncmp(got, AI_TOOL_ERROR_HEAD, strlen(AI_TOOL_ERROR_HEAD)) != 0) ai_taint_note_file(arg);
 return got;
}

/* Room for a pane line that names a tool and its argument. */
#define AI_AGENT_PANE_LINE_MAX 640

/**
 * ai_dial_passes - Does the permission dial let this tool run without asking?
 * @is_run: 1 for a command or a web tool, 0 for a write.
 *
 * auto passes everything, edits passes writes but asks for commands, ask
 * passes nothing.  The dial is read live, so Alt-A y during a run changes the
 * answer for the next tool.
 * Return: 1 when the tool runs unasked.
 */
static int ai_dial_passes(int is_run)
{
 if (e_ai_policy == WPE_AI_POLICY_AUTO) return 1;
 if (e_ai_policy == WPE_AI_POLICY_EDITS && !is_run) return 1;
 return 0;
}

/**
 * ai_agent_note_auto_approved - Say in the pane that the dial passed a tool.
 * @f: the window the pane belongs to; @what: the tool and its argument.
 *
 * Names the dial position, so a user who sees a command run without a
 * question knows which setting allowed it.
 */
static void ai_agent_note_auto_approved(FENSTER *f, const char *what)
{
 char line[AI_AGENT_PANE_LINE_MAX];
 snprintf(line, sizeof line, "[agent] auto-approved (%s): %s",
          wpe_ai_policy_name(e_ai_policy), what);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("agent auto-approve %s", what);
}

/* What a refused request is called in the sentence that says why. */
#define AI_NOUN_COMMAND "command"
#define AI_NOUN_URL     "URL"
#define AI_NOUN_QUERY   "query"
#define AI_NOUN_WRITE   "write"
#define AI_NOUN_REQUEST "request"

/* The words an approval question is made of. */
#define AI_APPROVAL_LEAD "APPROVE?  "
#define AI_APPROVAL_KEYS "y = allow    n / Esc = deny"

/* What is said when the question itself could not be built. */
#define AI_APPROVAL_NO_MEMORY "out of memory: the question could not be built; it was not run"

/**
 * ai_approval_text - The text an approval question shows, whole.
 * @what: the tool and its argument as the model sent them.
 *
 * What the user reads is what would run: every control byte and every
 * character that hides or reorders text is written out, so a command cannot
 * clear the pane, overwrite its own words or end the line early.  Nothing is
 * cut.
 * Return: the malloc'd text, or NULL out of memory.
 */
static char *ai_approval_text(const char *what)
{
 size_t need = wpe_startcmd_printable(what, NULL, 0);
 char *shown = malloc(need + 1);
 if (shown) (void) wpe_startcmd_printable(what, shown, need + 1);
 return shown;
}

/**
 * ai_approval_rows_text - The text of an approval question made of several rows, one per field.
 * @rows: the rows as the caller built them; @n: how many.
 *
 * What the user reads is what would run, as in ai_approval_text: each row is written out on its own,
 * so a control byte in a value cannot end its row early or start a row of its own, and the rows are
 * then joined by the one real newline the text holds.
 * Return: the malloc'd text, or NULL out of memory.
 */
static char *ai_approval_rows_text(const char *const *rows, int n)
{
 WpeFmtText t;
 int i;
 wpe_fmt_begin_heap(&t);
 for (i = 0; i < n; i++) {
  char *one = ai_approval_text(rows[i]);
  if (!one) {
   free(wpe_fmt_end_heap(&t, NULL));
   return NULL;
  }
  if (i > 0) wpe_fmt_add(&t, "\n");
  wpe_fmt_add(&t, "%s", one);
  free(one);
 }
 return wpe_fmt_end_heap(&t, NULL);
}

/**
 * ai_wrapped_rows - How many pane rows a line takes at a width.
 * @width: the columns a row may use; @text: the line.
 *
 * Counted by the wrapper the pane writes with, so the count and the rows
 * the user sees are the same.
 * Return: the rows, at least 1.
 */
static int ai_wrapped_rows(int width, int max_bytes, const char *text)
{
 const char *p = text;
 int rows = 1, cut;
 while (ai_wrap_cut(p, width, max_bytes, &cut)) {
  rows++;
  p += cut;
 }
 return rows;
}

/* How far back from the newest row the question's first row is looked for. */
#define AI_APPROVAL_LOOKBACK_ROWS 400

/**
 * ai_approval_room - Rows the pane can show a question on, once it is written.
 * @wf: the pane.
 *
 * The rows the pane shows, less the rows it keeps empty under its newest
 * line, or the chat's input rows in the chat.
 */
static int ai_approval_room(FENSTER *wf)
{
 int room = ai_pane_view_rows(wf);
 if (g_ai_chat_focus) return room - g_ai_input_rows;
 return room - e_messages_bottom_margin(room);
}

/**
 * ai_approval_fits_pane - Can the pane show this question whole?
 * @f: the window the pane belongs to; @shown: the question's text, as
 * ai_approval_text made it.
 *
 * The pane cannot scroll while the editor waits for y or n, so a question
 * whose first row would be above the top of the pane, or that needs a longer
 * line than the pane's attention line holds, is one the user cannot read to
 * its end.  The test counts the rows the question and the keys line will
 * take at the pane's width now, against the rows the pane shows (less the
 * rows the pane keeps empty under its newest line, or the chat's input rows).
 * Return: 1 when the whole question is in view once it is written.
 */
static int ai_approval_fits_pane(FENSTER *f, const char *shown)
{
 FENSTER *wf = ai_pane_win(f);
 char *question;
 int rows, room;
 if (!wf) return 0;
 if (strlen(shown) + strlen(AI_ATTN_MARK AI_APPROVAL_LEAD) >= AI_PANE_ATTN_MAX) return 0;
 question = wpe_fmt_dup(AI_ATTN_MARK AI_APPROVAL_LEAD "%s", shown);
 if (!question) return 0;
 rows = ai_wrapped_rows(ai_pane_width(wf), ai_pane_row_bytes(wf), question) +
        ai_wrapped_rows(ai_pane_width(wf), ai_pane_row_bytes(wf), AI_ATTN_MARK AI_APPROVAL_KEYS);
 free(question);
 room = ai_approval_room(wf);
 wpe_ai_trace("approval fit rows=%d room=%d", rows, room);
 return rows <= room;
}

/**
 * ai_approval_first_row - The pane row where the question on screen starts.
 * @wf: the pane.
 *
 * Looks back from the newest transcript row for the row the approval
 * marked as the head of its question when it wrote it.  The row is known
 * by where it was written, never by its text: a command may hold any text,
 * including the words that open a question.
 * Return: the row, or -1 when the question is not in the transcript.
 */
static int ai_approval_first_row(FENSTER *wf)
{
 int y, end = ai_pane_last_transcript_row(wf) + 1;
 for (y = end - 1; y >= 0 && y >= end - AI_APPROVAL_LOOKBACK_ROWS; y--) {
  if (y < g_ai_roles_n && (g_ai_roles[y] & AI_ROW_QUESTION)) return y;
 }
 return -1;
}

/**
 * ai_approval_in_view - Is the whole question on the screen right now?
 * @f: the window the pane belongs to.
 *
 * Measured on the rows the pane holds, not on what the question was
 * expected to take: a line written under the keys line (the note that keys
 * typed ahead were ignored), a pane made narrower or shorter while the
 * question waits, or a view held where the user scrolled all push the
 * question's first row out of sight, and a y then approves text nobody can
 * read.
 * The test reads where the pane's view really is (its top row and its height)
 * and does not assume the view follows the newest line: a pane made
 * narrower and wider again can be left past the end, with the question
 * above its top.  The pane keeps its view on the newest line itself
 * (ai_pane_pull_up_past_end); this reading is the backstop that refuses the
 * question when any other change leaves the view somewhere else.
 * Return: 1 when every row of the question and its keys line is in view.
 */
static int ai_approval_in_view(FENSTER *f)
{
 FENSTER *wf = ai_pane_win(f);
 int first, top, bottom;
 if (!wf || ai_pane_keeps_browsed_view()) return 0;
 first = ai_approval_first_row(wf);
 if (first < 0) return 0;
 top = e_window_screen(wf)->c.y;
 bottom = top + ai_pane_view_rows(wf) - 1;
 return first >= top && ai_pane_last_transcript_row(wf) <= bottom;
}

/**
 * ai_approval_after_resize - Is the question still whole after the screen changed?
 * @f: the window the pane belongs to.
 *
 * The pane is laid out again at its new width before the rows are counted,
 * so the answer is about the rows the user now sees.
 * Return: 1 when the whole question is still in view.
 */
static int ai_approval_after_resize(FENSTER *f)
{
 FENSTER *wf = ai_pane_win(f);
 if (wf) {
  ai_pane_reflow(wf);
  ai_pane_show(wf);
 }
 return ai_approval_in_view(f);
}

/**
 * ai_agent_read_yes_no - Wait for the user's answer to an approval question.
 * @f: the window the pane belongs to; @ask: the question.
 *
 * y or Enter allows; n or Esc denies; any other key is ignored, so a stray
 * keystroke cannot approve a command by accident.  Only a key pressed after
 * the question was shown counts: what was typed before it is dropped.  A y
 * counts only while the whole question is in view; when a resize or the
 * view took part of it away, the question ends (AI_ANSWER_LOST) and the
 * caller says why.
 * Return: AI_ANSWER_YES, AI_ANSWER_NO, or AI_ANSWER_LOST.
 */
static int ai_agent_read_yes_no(FENSTER *f, WpeAsk *ask)
{
 wpe_ai_question_opens(f);
 for (;;) {
  int c = wpe_ai_question_key(ask);
  if (c == WPE_RESIZE) {
   if (!ai_approval_after_resize(f)) return AI_ANSWER_LOST;
   continue;
  }
  if (c == WPE_ESC || e_toupper(c) == 'N') return AI_ANSWER_NO;
  if (e_toupper(c) == 'Y' || c == WPE_CR || c == WPE_WR) {
   if (!wpe_ai_question_may_answer(c))
    continue;                      /* inside the second: "Press y again", still armed */
   return ai_approval_in_view(f) ? AI_ANSWER_YES : AI_ANSWER_LOST;
  }
  wpe_ai_question_not_mine(c);     /* none of its keys: he is typing */
 }
}

/**
 * ai_approval_refuse - Say that nothing was asked and nothing will run.
 * @f: the window the pane belongs to; @sentence: why, for the pane and the model.
 * @refusal: receives the malloc'd "TOOL ERROR: ..." the model reads, or NULL.
 *
 * What the user gets: the pane says in one line that the question was not
 * put and the tool did not run, instead of a question that hides part of
 * what a y would allow.  The trace has the same line.
 */
static void ai_approval_refuse(FENSTER *f, const char *sentence, char **refusal)
{
 char *line = wpe_fmt_dup("[agent] %s", sentence);
 ai_pane(f, line ? line : sentence, AI_ROLE_ERROR, 1);
 free(line);
 wpe_ai_trace("agent approval refused: %s", sentence);
 if (refusal) *refusal = ai_tool_error_alloc(sentence);
}

/**
 * ai_approval_too_big - Refuse a question the pane cannot show whole.
 * @f: the window the pane belongs to; @what: the tool and its argument;
 * @noun: what the request is called (command, URL, query, write);
 * @refusal: as in ai_approval_refuse.
 *
 * The sentence names the size, so the user and the model both know the
 * request was too long to be approved, and tells the model to ask again
 * with a shorter one.
 */
static void ai_approval_too_big(FENSTER *f, const char *what, const char *noun, char **refusal)
{
 char *sentence = wpe_fmt_dup("the %s is %zu bytes, more than the question can show; "
                              "it was not run; ask again with a shorter %s",
                              noun, strlen(what), noun);
 ai_approval_refuse(f, sentence ? sentence : AI_APPROVAL_NO_MEMORY, refusal);
 free(sentence);
}

/**
 * ai_approval_put_question - Write the question and its keys line to the pane.
 * @f: the window the pane belongs to; @shown: the question's text.
 *
 * A pane held where the user scrolled is released first and pinned to its
 * newest line, as a typed key does, so the question is where the user looks.
 * Return: 1 when written, 0 out of memory.
 */
static int ai_approval_put_question(FENSTER *f, const char *shown)
{
 char *line = wpe_fmt_dup(AI_APPROVAL_LEAD "%s", shown);
 if (!line) return 0;
 ai_pane_release_browsed_view();
 g_ai_question_head_next = 1;
 ai_pane_attn(f, line);
 free(line);
 ai_pane_attn(f, AI_APPROVAL_KEYS);
 return 1;
}

/* The approval box: its title names what is asked and its size, its key row says what the keys
   do, and the key row while the end of the text has not been on the screen says how many lines
   remain (the box owner writes that part).  Only y allows; Enter is gated like y. */
#define AI_APPROVAL_BOX_TITLE_FMT " Allow this %s? (%zu bytes) "
#define AI_APPROVAL_BOX_HINT      " y allow  n / Esc deny  PgUp PgDn "
#define AI_APPROVAL_BOX_FREE_HINT " n / Esc deny  PgUp "
#define AI_APPROVAL_BOX_KEYS      "YN"
#define AI_APPROVAL_BOX_YES       'Y'      /* the one letter that allows; Enter allows too, once open */
#define AI_APPROVAL_BOX_FREE_KEYS "N"
#define AI_APPROVAL_BOX_WHAT      "approve"

/**
 * ai_approval_box_rows - Put the question's text into the rows of the approval box.
 * @shown: the text as ai_approval_text or ai_approval_rows_text made it.
 *
 * Each line of the text is one source line of the box (a question made of one text has only one,
 * since ai_approval_text writes its newlines out), so the box counts a line as shown only when
 * every row it wraps to has been on the screen: a y typed before the last row is no answer.
 * Return: the rows, or NULL out of memory.
 */
static WpeBoxRows *ai_approval_box_rows(const char *shown)
{
 WpeBoxRows *rows = wpe_box_rows_new();
 const char *line = shown;
 int section;
 if (!rows) return NULL;
 section = wpe_box_section(rows, NULL);
 if (section < 0) {
  wpe_box_rows_free(rows);
  return NULL;
 }
 for (;;) {
  const char *end = strchr(line, '\n');
  size_t len = end ? (size_t)(end - line) : strlen(line);
  if (wpe_box_line(rows, section, line, len, WPE_BOX_ATTR_DEFAULT) != 0) {
   wpe_box_rows_free(rows);
   return NULL;
  }
  if (!end) return rows;
  line = end + 1;
 }
}

/**
 * ai_approval_box_ask - Show the whole text in the box and read the answer.
 * @f: the window the pane belongs to; @shown: the text; @what/@noun: the request and what it is
 * called, for the title.
 *
 * The user pages through a command that does not fit the pane, with the count of its bytes in
 * the title, and the box takes y only after its last row has been on the screen (and a resize
 * keeps what was seen), so the answer covers every byte that was read.  n, Esc and a click on
 * the close glyph deny at any page.
 * Return: AI_ANSWER_YES, AI_ANSWER_NO, or AI_ANSWER_LOST out of memory.
 */
static int ai_approval_box_ask(FENSTER *f, const char *shown, const char *what, const char *noun)
{
 WpeBoxAsk spec = { AI_APPROVAL_BOX_WHAT, AI_APPROVAL_BOX_HINT, AI_APPROVAL_BOX_FREE_HINT,
                    AI_APPROVAL_BOX_KEYS, AI_APPROVAL_BOX_FREE_KEYS, 0, 0, WPE_BOX_ALL, 0 };
 WpeBoxRows *rows = ai_approval_box_rows(shown);
 char *title;
 int key;
 if (!rows) return AI_ANSWER_LOST;
 title = wpe_fmt_dup(AI_APPROVAL_BOX_TITLE_FMT, noun, strlen(what));
 if (!title) {
  wpe_box_rows_free(rows);
  return AI_ANSWER_LOST;
 }
 key = wpe_ai_box_ask(f, rows, title, &spec);
 free(title);
 wpe_box_rows_free(rows);
 if (key == WPE_AI_BOX_NOT_SHOWN) return AI_ANSWER_LOST;
 if (key == AI_APPROVAL_BOX_YES || key == AI_BOX_ENTER) return AI_ANSWER_YES;
 return AI_ANSWER_NO;
}

/**
 * ai_approval_box - Ask in the box a question the pane cannot show whole, and say the answer.
 * @f: the window the pane belongs to; @shown: the text; @what/@noun: as in ai_approval_box_ask.
 *
 * The pane keeps the record line (written by the caller) and gets one line with the answer, so
 * the transcript tells afterwards what was allowed.
 * Return: AI_ANSWER_YES, AI_ANSWER_NO, or AI_ANSWER_LOST.
 */
static int ai_approval_box(FENSTER *f, const char *shown, const char *what, const char *noun)
{
 int answer = ai_approval_box_ask(f, shown, what, noun);
 if (answer == AI_ANSWER_YES) {
  char *line = wpe_fmt_dup("[agent] allowed after reading all %zu bytes of the %s", strlen(what), noun);
  if (line) ai_pane(f, line, AI_ROLE_MACHINERY, 0);
  free(line);
  wpe_ai_trace("approval box allowed bytes=%zu", strlen(what));
 }
 return answer;
}

/**
 * ai_approval_ask_in_box - Ask a question in the paging box, free its text, and say what the answer was.
 * @f: the window the pane belongs to; @shown: the malloc'd text of the question, freed here;
 * @what: the request, whose length the title counts; @noun: what it is called;
 * @refusal: as in ai_agent_approve.
 *
 * The one place a question too long for the pane, or made of several rows, is put to the user, so the
 * two ways in end the same way: a box that could not be put up is told to the model, not taken for a no.
 * Return: 1 when the user allowed it.
 */
static int ai_approval_ask_in_box(FENSTER *f, char *shown, const char *what, const char *noun, char **refusal)
{
 int answer;
 wpe_ai_mock_hold("approve");
 answer = ai_approval_box(f, shown, what, noun);
 free(shown);
 if (answer == AI_ANSWER_LOST) ai_approval_refuse(f, AI_APPROVAL_NO_MEMORY, refusal);
 return answer == AI_ANSWER_YES;
}

/**
 * ai_agent_approve_fields - Let the dial or the user decide a request that has several fields.
 * @f: the window the pane belongs to; @what: the tool and its main argument, for the pane line of an
 * approval the dial gives; @rows/@nrows: one row per field, "name: value"; @is_run, @noun, @refusal:
 * as in ai_agent_approve.
 *
 * What the user gets: a command that is to run in the background, with a timeout, or a tool the
 * editor has no name for, is asked with every field it carries, one on each row of the paging box
 * that takes y only after its last row was on the screen, so the answer covers the whole request and
 * not its main field.  The dial passes it exactly as it passes any other command.
 * Return: 1 when approved.
 */
static int ai_agent_approve_fields(FENSTER *f, const char *what, const char *const *rows, int nrows,
                                   int is_run, const char *noun, char **refusal)
{
 char *shown;
 if (refusal) *refusal = NULL;
 if (ai_dial_passes(is_run)) {
  ai_agent_note_auto_approved(f, what);
  return 1;
 }
 shown = ai_approval_rows_text(rows, nrows);
 if (!shown) {
  ai_approval_refuse(f, AI_APPROVAL_NO_MEMORY, refusal);
  return 0;
 }
 return ai_approval_ask_in_box(f, shown, shown, noun, refusal);
}

/**
 * ai_agent_approve - Let the dial or the user decide a command or a write.
 * @f: the window the pane belongs to; @what: the tool and its argument, for
 * the pane; @is_run: 1 for a command or a web tool, 0 for a write;
 * @noun: what the request is called in a sentence (command, URL, query,
 * write).
 * @refusal: when not NULL, receives NULL, or the malloc'd result the model
 * reads when the question was not put at all, or ended unanswered.
 *
 * A tool the dial passes is noted and runs; otherwise the pane asks, with the
 * keys spelled out, and the editor waits for the answer.  A y approves only
 * what the user was shown: a request the pane cannot show whole is asked in
 * the paging box (ai_approval_box), which takes y only after its last row
 * was on the screen; when a line written after a pane question (keys typed
 * ahead were ignored) pushes its start out of view, or a resize does so
 * while it waits, nothing is allowed and nothing runs, and the pane and the
 * model are told why.
 * Return: 1 when approved.
 */
static int ai_approval_ask_text(FENSTER *f, const char *what, const char *noun, char **refusal);

static int ai_agent_approve(FENSTER *f, const char *what, int is_run, const char *noun,
                            char **refusal)
{
 if (refusal) *refusal = NULL;
 if (ai_dial_passes(is_run)) {
  ai_agent_note_auto_approved(f, what);
  return 1;
 }
 return ai_approval_ask_text(f, what, noun, refusal);
}

/**
 * ai_approval_ask_text - Put @what to the user as a question and wait for the answer, whatever the dial says.
 * @f, @noun, @refusal: as in ai_agent_approve; @what: the question's words, shown whole.
 *
 * The one place a question is put: the dial's approval asks through it, and so does the question that
 * follows text the assistant read (ai_taint_gate), which no dial position passes.
 * Return: 1 when the user allowed it.
 */
static int ai_approval_ask_text(FENSTER *f, const char *what, const char *noun, char **refusal)
{
 char *shown;
 enum ai_answer answer;
 WpeAsk ask = WPE_ASK("approve");
 shown = ai_approval_text(what);
 if (!shown) {
  ai_approval_refuse(f, AI_APPROVAL_NO_MEMORY, refusal);
  return 0;
 }
 if (!ai_approval_fits_pane(f, shown))
  return ai_approval_ask_in_box(f, shown, what, noun, refusal);
 wpe_ai_mock_hold("approve");
 if (!ai_approval_put_question(f, shown)) {
  free(shown);
  ai_approval_refuse(f, AI_APPROVAL_NO_MEMORY, refusal);
  return 0;
 }
 free(shown);
 ai_pane_ask_settle(f, &ask);
 answer = AI_ANSWER_LOST;
 if (ai_approval_in_view(f)) answer = ai_agent_read_yes_no(f, &ask);
 if (answer == AI_ANSWER_LOST) {
  ai_approval_too_big(f, what, noun, refusal);
  return 0;
 }
 return answer == AI_ANSWER_YES;
}

/* Room for a pane line that quotes a tool argument after its words.  These
   lines are shown, not acted on; the argument itself is held whole by the
   tool line's owner (we_ai_toolcall.c). */
#define AI_AGENT_SHOWN_ARG_MAX 1100
#define AI_AGENT_ARG_LINE_MAX (AI_AGENT_SHOWN_ARG_MAX + 32)

/**
 * ai_agent_deny - Record a refused tool everywhere it is read: model, pane, trace.
 * @f: the window the pane belongs to; @tool: the tool the user refused;
 * @arg: its argument (a command, a URL or query, a path).
 *
 * A denial used to reach the model alone, so the pane showed the request and
 * then nothing, and a user who pressed n could not tell whether the key was
 * taken.  The pane now says "[agent] denied: <tool> <arg>" and the trace has
 * the same line; the one function serves the command, the two web tools and
 * the writes, so the three records cannot drift apart.
 * Return: the malloc'd result the model reads.
 */
static char *ai_agent_deny(FENSTER *f, const char *tool, const char *arg)
{
 char line[AI_AGENT_ARG_LINE_MAX];
 snprintf(line, sizeof line, "[agent] denied: %s %s", tool, arg);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("agent deny %s %s", tool, arg);
 return strdup(AI_TOOL_DENIED_RESULT);
}

/**
 * ai_agent_not_approved - The result of a tool the approval did not allow.
 * @f: the window the pane belongs to; @tool/@arg: the request;
 * @refusal: what ai_agent_approve handed back, or NULL when the user said no.
 *
 * An answer of n is recorded as a denial.  A question that was never put
 * because the pane could not show it whole already said so in the pane and
 * gives the model that sentence, not "denied by user": nobody denied it.
 * Return: the malloc'd result the model reads.
 */
static char *ai_agent_not_approved(FENSTER *f, const char *tool, const char *arg, char *refusal)
{
 if (refusal) return refusal;
 return ai_agent_deny(f, tool, arg);
}

/* ---- one scope for every read the assistant makes -------------------------
 * The assistant's reach is the workspace.  A read of a file or folder outside
 * it (and outside the folders the user already allowed) asks, whatever the
 * dial: under auto a read plus a web fetch is a way to send a file out, so the
 * dial decides how much is asked about work inside the scope and never widens
 * it.  The judge is wpe_ai_scope_judge; every read tool of every loop (chat,
 * agent, plan) goes through ai_scope_read_gate, so one loop cannot be fixed
 * and another left behind. */

/* What the model reads when the user refused a read beyond the workspace. */
#define AI_SCOPE_REFUSED_FMT AI_TOOL_ERROR_HEAD "the user did not allow reading %s, outside the workspace"
/* The read box: its title, the keys it lists and the keys it takes. */
#define AI_SCOPE_BOX_TITLE " Allow this read? "
#define AI_SCOPE_BOX_HINT  " y once  f this folder  n / Esc no "
#define AI_SCOPE_BOX_KEYS  "YFN"
/* The same box when the folder cannot be opened for the session. */
#define AI_SCOPE_BOX_HINT_ONCE " y once  n / Esc no "
#define AI_SCOPE_BOX_KEYS_ONCE "YN"
/* y and f grant a read, so they wait for the path rows to be shown; n and Esc never do. */
#define AI_SCOPE_BOX_FREE_KEYS "N"
#define AI_SCOPE_BOX_FREE_HINT " n / Esc no "
/* A read box has at most the mark row, the place row and the folder row. */
#define AI_SCOPE_BOX_ROWS  3
/* Room for the text of one box row. */
#define AI_SCOPE_ROW_MAX   (AI_LANDING_PLACE_MAX + 200)

/* What the user answered to the read box. */
enum ai_scope_answer {
 AI_SCOPE_NO = 0,
 AI_SCOPE_ONCE,                 /* this read only                               */
 AI_SCOPE_FOLDER                /* this folder, until the session ends          */
};

/**
 * ai_scope_read_target - The place a read tool is about to look at.
 * @tool: read_file, apply_patch, list_dir, grep, grep_in or glob; @arg: the
 * model's argument; @word/@sz: room for the path grep_in names.
 *
 * read_file, apply_patch and list_dir name their path (apply_patch reads the
 * file before it edits it), and grep_in names its path as its first word, so
 * a search of a folder outside the workspace asks before it looks.  grep and
 * glob take only a pattern and search from the editor's working directory, so
 * that directory is the place a search reads.
 * Return: the path to judge, never NULL.
 */
static const char *ai_scope_read_target(const char *tool, const char *arg, char *word, size_t sz)
{
 const char *rest;
 if (!strcmp(tool, AI_TOOL_GREP_IN)) {
  if (wpe_toolread_word(arg, word, sz, &rest) == 0) return word;
  return AI_TOOL_LIST_DIR_DEFAULT;
 }
 if (!strcmp(tool, AI_TOOL_READ_FILE) || !strcmp(tool, AI_TOOL_APPLY_PATCH)) return arg;
 if (!strcmp(tool, AI_TOOL_LIST_DIR) && arg[0]) return arg;
 return AI_TOOL_LIST_DIR_DEFAULT;
}

/**
 * ai_scope_row - Put one finished row in the read box rows.
 * @rt/@ra/@n: the rows, their colours and their count, advanced by one;
 * @text: the row, in memory the rows then own (NULL when there was no memory); @attr: its colour.
 *
 * The row holds the whole path, however long: the box wraps it, nothing is cut here.
 */
static void ai_scope_row(char **rt, int *ra, int *n, char *text, int attr)
{
 if (!text) return;
 if (*n >= AI_SCOPE_BOX_ROWS) { free(text); return; }
 rt[*n] = text;
 ra[*n] = attr;
 (*n)++;
}

/**
 * ai_scope_read_box - Ask whether the assistant may read beyond the workspace.
 * @f: the window the pane belongs to; @path: what it asked to read, as it
 * named it; @folder: what "this folder" would grant.
 *
 * The first row says what is asked and marks it in the colour of a deletion,
 * as the write box does; the place the path really leads to comes on its own
 * row when a link makes it differ from the text, so the user judges the
 * place and not the name; the last row says what the second answer grants.
 * Enter is the narrowest yes, this read only.  When the folder cannot be
 * granted (the root of the disk, which would hold everything, or a path that
 * cannot be followed) the box offers only this read and no.
 * Return: AI_SCOPE_ONCE, AI_SCOPE_FOLDER or AI_SCOPE_NO.
 */
static enum ai_scope_answer ai_scope_read_box(FENSTER *f, const char *path, const char *folder)
{
 char *rt[AI_SCOPE_BOX_ROWS], *clause = ai_landing_clause(f, path);
 int ra[AI_SCOPE_BOX_ROWS], n = 0, key, i, red = f->fb->db.fb;
 int grantable = wpe_ai_scope_can_grant(folder);
 ai_scope_row(rt, ra, &n, wpe_fmt_dup("%s Read %s: %s", AI_PLAN_OUTSIDE_MARK, AI_PLAN_OUTSIDE_WORD, path), red);
 if (clause)
  ai_scope_row(rt, ra, &n, wpe_fmt_dup("  %s", clause + 1), red);   /* the clause starts with a space */
 free(clause);
 if (grantable) {
  ai_scope_row(rt, ra, &n, wpe_fmt_dup("  this folder: %s", folder), f->fb->nt.fb);
  key = ai_diff_box_show(f, rt, ra, n, AI_SCOPE_BOX_TITLE, AI_SCOPE_BOX_HINT, AI_SCOPE_BOX_FREE_HINT,
                         AI_SCOPE_BOX_KEYS, AI_SCOPE_BOX_FREE_KEYS, -1);
 } else
  key = ai_diff_box_show(f, rt, ra, n, AI_SCOPE_BOX_TITLE, AI_SCOPE_BOX_HINT_ONCE, AI_SCOPE_BOX_FREE_HINT,
                         AI_SCOPE_BOX_KEYS_ONCE, AI_SCOPE_BOX_FREE_KEYS, -1);
 for (i = 0; i < n; i++) free(rt[i]);
 if (key == 'F' && grantable) return AI_SCOPE_FOLDER;
 if (key == 'Y' || key == 13) return AI_SCOPE_ONCE;
 return AI_SCOPE_NO;
}

/**
 * ai_scope_note_allowed - Record in the pane and the trace what the user allowed.
 * @f: the window the pane belongs to; @tool/@path: the read; @answer: the
 * answer; @folder: the folder granted when the answer was AI_SCOPE_FOLDER.
 *
 * The box warned before the choice; this line is the record after it, so a
 * user reading the pane later knows which read went beyond the tree and which
 * folder stays open until the session ends.
 */
static void ai_scope_note_allowed(FENSTER *f, const char *tool, const char *path,
                                  enum ai_scope_answer answer, const char *folder)
{
 char line[AI_SCOPE_ROW_MAX];
 if (answer == AI_SCOPE_FOLDER)
  snprintf(line, sizeof line, "[agent] reading %s is allowed for this session", folder);
 else
  snprintf(line, sizeof line, "[agent] %s %s, %s", tool, path, AI_PLAN_OUTSIDE_WORD);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("agent read outside workspace %s %s -> %s", tool, path,
              answer == AI_SCOPE_FOLDER ? "folder" : "once");
}

/**
 * ai_scope_refuse - The result a read gets when the user said no.
 * @f: the window the pane belongs to; @tool/@path: the read.
 *
 * The pane and the trace record the denial as for any refused tool; the model
 * reads why, so it asks the user for the folder instead of retrying.
 * Return: the malloc'd result.
 */
static char *ai_scope_refuse(FENSTER *f, const char *tool, const char *path)
{
 char *result = malloc(AI_SCOPE_ROW_MAX + AI_LANDING_PLACE_MAX);
 free(ai_agent_deny(f, tool, path));
 if (!result) return NULL;
 snprintf(result, AI_SCOPE_ROW_MAX + AI_LANDING_PLACE_MAX, AI_SCOPE_REFUSED_FMT, path);
 return result;
}

/* What asking about a read came to.  Every caller runs with its window alive
   (the loops stop a run whose window closed before its next tool), so a box can
   always be drawn and answered. */
enum ai_scope_verdict {
 AI_SCOPE_INSIDE_SCOPE,         /* inside the workspace or a granted folder: nothing was asked */
 AI_SCOPE_USER_ALLOWED,         /* outside, and the user said yes                              */
 AI_SCOPE_USER_REFUSED          /* outside, and the user said no                               */
};

/**
 * ai_scope_ask_read - Judge a read and, when it is outside the scope, ask the user.
 * @f: the window the pane belongs to; @tool: the tool, for the lines it leaves;
 * @path: what it wants to read, as it named it; @folder/@sz: receive the folder
 * "this folder" would open.
 *
 * The one conversation about a read beyond the workspace, shared by the
 * editor's own tools and by the hosted engine's, so both ask the same
 * question in the same words and keep the same grants.  A path inside the
 * workspace, below an include directory from the user's own options (a
 * folder's IncludePath is not one), below a root the user wrote into xwperc or below a folder allowed in this
 * session is not asked about, at any dial.  Any other path asks with the read
 * box, at any dial: "this read only" lets it through, "this folder" lets it
 * through and keeps the folder open for the session (the status shows it and
 * withdraws it), and "no" refuses it.
 * Return: an ai_scope_verdict.
 */
static enum ai_scope_verdict ai_scope_ask_read(FENSTER *f, const char *tool, const char *path,
                                               char *folder, size_t sz)
{
 enum ai_scope_answer answer;
 folder[0] = '\0';
 if (wpe_ai_scope_judge(f, path, WPE_SCOPE_READ, NULL, 0) != WPE_SCOPE_OUTSIDE)
  return AI_SCOPE_INSIDE_SCOPE;
 wpe_ai_scope_folder_of(path, folder, sz);
 answer = ai_scope_read_box(f, path, folder);
 if (answer == AI_SCOPE_NO) return AI_SCOPE_USER_REFUSED;
 if (answer == AI_SCOPE_FOLDER && wpe_ai_scope_grant(folder) != 0)
  answer = AI_SCOPE_ONCE;                       /* the list is full: this read only */
 ai_scope_note_allowed(f, tool, path, answer, folder);
 return AI_SCOPE_USER_ALLOWED;
}

/**
 * ai_scope_read_gate - Let a read tool reach only what the user's scope allows.
 * @f: the window the pane belongs to; @tool: read_file, apply_patch, list_dir,
 * grep or glob; @arg: the model's argument, as it wrote it; @refusal:
 * receives what the model reads when the read may not run.
 *
 * A refused read gives the model an error that names the path and says it is
 * outside the workspace, so it asks the user instead of retrying.  The answer
 * is the return value, not the refusal text: when memory runs out the refusal
 * is NULL and the read still does not run, so a "no" the user gave is never
 * lost to an allocation.
 * Return: 1 when the read may run (@refusal is NULL), 0 when it may not
 * (@refusal is the malloc'd result, or NULL out of memory).
 */
static int ai_scope_read_gate(FENSTER *f, const char *tool, const char *arg, char **refusal)
{
 char folder[AI_LANDING_PLACE_MAX], word[WPE_PATH_SIZE];
 const char *path = ai_scope_read_target(tool, arg, word, sizeof word);
 enum ai_scope_verdict verdict = ai_scope_ask_read(f, tool, path, folder, sizeof folder);
 *refusal = NULL;
 if (verdict != AI_SCOPE_USER_REFUSED) return 1;
 *refusal = ai_scope_refuse(f, tool, path);
 return 0;
}

/* What the model reads when a search left links alone, and the reason. */
#define AI_SCOPE_SKIPPED_FMT "(%s%d link%s leading outside the folder searched %s not followed)"

/**
 * ai_scope_skipped_note - Say how many links a search did not follow.
 * @f: the window the pane belongs to; @tool/@arg: the read tool.
 *
 * A search that stays inside its start does not follow a link that leads out
 * of it.  Saying how many were left alone keeps an empty or short result from
 * being read as "nothing there".
 * Return: the malloc'd note, or NULL when no link leads out.
 */
static char *ai_scope_skipped_note(const char *tool, const char *arg)
{
 char word[WPE_PATH_SIZE];
 const char *path = ai_scope_read_target(tool, arg, word, sizeof word);
 int depth = strcmp(tool, AI_TOOL_LIST_DIR) ? WPE_SCAN_ALL_LEVELS : WPE_SCAN_ONE_LEVEL;
 int truncated, n = wpe_ai_scope_count_skipped_links(path, depth, &truncated);
 char *note;
 if (n <= 0) return NULL;
 note = malloc(AI_SCOPE_ROW_MAX);
 if (!note) return NULL;
 snprintf(note, AI_SCOPE_ROW_MAX, AI_SCOPE_SKIPPED_FMT, truncated ? "at least " : "", n,
          n == 1 ? "" : "s", n == 1 ? "was" : "were");
 return note;
}

/* What the model reads when a write could not be made, up to the sentence. */
#define AI_TOOL_WRITE_FAILED_HEAD "(write failed"

/**
 * ai_agent_report_write_failed - Record a write that could not be made: model, pane, trace.
 * @f: the window the pane belongs to; @path: the file the agent named;
 * @sentence: the write owner's sentence for the failure, or "" when it has none.
 *
 * "(write failed)" used to reach the model alone: the pane's last word was
 * "auto-approved", so a user whose agent wrote into a directory that does not
 * exist believed the file was there.  The pane now gives the owner's sentence
 * (why, and whether the file is as it was) and then "[agent] write failed:
 * <path>" as the last word, and the model reads the same sentence in its
 * result, so it can act on the reason; the trace has the same fact.
 * Return: the malloc'd result the model reads.
 */
static char *ai_agent_report_write_failed(FENSTER *f, const char *path, const char *sentence)
{
 char line[AI_AGENT_ARG_LINE_MAX], *result;
 size_t room = strlen(AI_TOOL_WRITE_FAILED_HEAD) + strlen(sentence) + 8;
 snprintf(line, sizeof line, "[agent] write failed: %s", path);
 if (sentence[0]) ai_pane(f, sentence, AI_ROLE_ERROR, 0);
 ai_pane(f, line, AI_ROLE_ERROR, 0);
 wpe_ai_trace("agent write failed %s", path);
 result = malloc(room);
 if (!result) return NULL;
 if (sentence[0]) snprintf(result, room, "%s: %s)", AI_TOOL_WRITE_FAILED_HEAD, sentence);
 else snprintf(result, room, "%s)", AI_TOOL_WRITE_FAILED_HEAD);
 return result;
}

/**
 * ai_agent_report_write_unlooked - Record a write whose place could not even be found.
 * @f: the window the pane belongs to; @path: the file the agent named; @err:
 * the errno of the look (a path that loops, a name that is too long).
 * Return: the malloc'd result the model reads.
 */
static char *ai_agent_report_write_unlooked(FENSTER *f, const char *path, int err)
{
 char sentence[AI_AGENT_ARG_LINE_MAX + 128];
 snprintf(sentence, sizeof sentence, "Cannot write %s: %s.  Nothing was written.", path,
          strerror(err));
 return ai_agent_report_write_failed(f, path, sentence);
}

/**
 * ai_agent_write_failed_sentence - The write owner's words for a write that failed.
 * @o: the outcome; @sentence/@sz: receives them.
 *
 * The same sentence the editor shows for its own Save, without the "your text
 * is still in the window" the assistant has no window text to keep.
 */
static void ai_agent_write_failed_sentence(const WpeWriteOutcome *o, char *sentence, size_t sz)
{
 wpe_write_sentence(sentence, sz, o, WPE_WRITE_THEN_NOTHING_MORE);
}

/* How a successful write's result opens: the one source for the result the
   model reads and for the loop detector's test of a write that worked. */
#define AI_TOOL_WRITTEN_HEAD "(written"

/**
 * ai_agent_written_result - The result the model reads after a write that worked.
 * @f: the window the pane belongs to; @o: the outcome of the write.
 * Return: the malloc'd result: "(written)", or, when the file could not keep
 * something (a setgid bit, the .bak), "(written, but the setgid bit was not
 * kept: Operation not permitted)"; the pane says it too, so the user and the
 * model learn of a lost bit at once.
 */
static char *ai_agent_written_result(FENSTER *f, const WpeWriteOutcome *o)
{
 char clause[WPE_WRITE_SENTENCE_MAX], sentence[WPE_WRITE_SENTENCE_MAX], result[WPE_WRITE_SENTENCE_MAX + 32];
 if (wpe_write_written_clause(clause, sizeof clause, o) == 0) return strdup(AI_TOOL_WRITTEN_HEAD ")");
 wpe_write_sentence(sentence, sizeof sentence, o, WPE_WRITE_THEN_NOTHING_MORE);
 if (sentence[0]) ai_pane(f, sentence, AI_ROLE_ERROR, 0);
 snprintf(result, sizeof result, AI_TOOL_WRITTEN_HEAD ", but %s)", clause);
 return strdup(result);
}

/**
 * ai_agent_show_running - Say in the pane that a tool is running, before it does.
 * @f: the window the pane belongs to; @tool: the tool about to run.
 *
 * The editor reads no keys while a command or a web tool runs, and the working
 * spinner is stopped for the turn, so without this line the pane froze on the
 * tool's request and nothing said an answer would follow.  The line is painted
 * and flushed to the terminal before the blocking call starts, so it is on
 * screen for the whole run.
 */
static void ai_agent_show_running(FENSTER *f, const char *tool)
{
 char line[160];
 snprintf(line, sizeof line, "[agent] running %s ... (result follows)", tool);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_agent_show_git_running - Say in the pane that a command is git work, on
 * the command's own line, before it starts.
 * @f: the window the pane belongs to; @cmd: the command without its mark.
 *
 * The user sees `[git]` where the command is, so git that may write the
 * repository is never a surprise; the sandbox's hooks and config stay read-only.
 */
static void ai_agent_show_git_running(FENSTER *f, const char *cmd)
{
 char line[AI_AGENT_ARG_LINE_MAX];

 WPE_FMT_SHOWN(line, "[agent] running run_command [git] %s", cmd);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 wpe_ai_flash(f, "git writable");
 wpe_ai_trace("agent git writable: %s", cmd);
}

/**
 * ai_agent_report_timeout - Tell the user a tool was ended at its time limit.
 * @f: the window the pane belongs to; @tool: the tool that ran too long;
 * @result: the timeout result the model gets, traced so a test can read it.
 *
 * The pane names the limit (AIToolTimeout) so the user knows why the command
 * stopped and which key to raise for a command that legitimately needs longer.
 */
static void ai_agent_report_timeout(FENSTER *f, const char *tool, const char *result)
{
 char line[200];
 snprintf(line, sizeof line, "[agent] %s timed out after %d s (AIToolTimeout) "
          "and was ended", tool, e_ai_tool_timeout);
 ai_pane(f, line, AI_ROLE_ERROR, 0);
 wpe_ai_trace("agent tool timed out: %s", result);
}

/* The exit status of a command that did what it was asked. */
#define AI_TOOL_STATUS_OK 0
/* The room of the failure line: the head, the status and the first words. */
#define AI_TOOL_FAILED_LINE_MAX 240

/* What counts as no words on a line of output: spaces, tabs, a CRLF's CR. */
#define AI_OUTPUT_BLANKS " \t\r"

/**
 * ai_agent_first_line - The first line with words of a command's output, for one pane line.
 * @out/@sz: where it goes, "" when the command printed no words;
 * @output: the command's own output, before any note is added (may be NULL).
 *
 * A compiler or test runner that starts with an empty line or a line of
 * spaces still shows the user its first real words, without the spaces or a
 * CRLF's CR around them.
 */
static void ai_agent_first_line(char *out, size_t sz, const char *output)
{
 const char *p = output ? output : "";
 size_t n;

 p += strspn(p, AI_OUTPUT_BLANKS "\n");
 n = strcspn(p, "\n");
 while (n > 0 && strchr(AI_OUTPUT_BLANKS, p[n - 1]))
  n--;
 wpe_fmt_shown(out, sz, "%.*s", (int)n, p);
}

/**
 * ai_agent_report_failed - Tell the user a tool's command failed, with its status.
 * @f: the window the pane belongs to; @tool: the tool that ran;
 * @status: its exit status, not AI_TOOL_STATUS_OK;
 * @first: its first words (ai_agent_first_line), "" when it printed none.
 *
 * The model reads the output, but the pane showed only the request: a model
 * that answers as if the command worked left the user with a run that looked
 * done and a review saying nothing changed.  Now the status and the command's
 * first words ("rm: not found" for a program the sandbox does not show) are
 * on screen whatever the model says, as for a failed post-edit hook; a
 * command that printed nothing gets its status alone.
 */
static void ai_agent_report_failed(FENSTER *f, const char *tool, int status, const char *first)
{
 char line[AI_TOOL_FAILED_LINE_MAX];

 if (*first)
  WPE_FMT_SHOWN(line, "[agent] %s failed, exit status %d: %s", tool, status, first);
 else
  WPE_FMT_SHOWN(line, "[agent] %s failed, exit status %d", tool, status);
 ai_pane(f, line, AI_ROLE_ERROR, 0);
 wpe_ai_trace("agent tool failed status=%d", status);
}

/* Persist the current settings (the working mode) so choices stick across
 * sessions without a manual "Save Options".  e_save_opt writes the active config
 * -- the same file the option dialog saves to. */
static void ai_persist_settings(FENSTER *f) { e_opt_save_unasked(f); }

/* One-shot flash message on the bottom status line: it takes the whole bar row
 * (which is otherwise full of key hints) and the next keystroke restores it.  A
 * quick confirmation that opens neither the pane nor a modal box. */
static int g_ai_flash_active = 0;

/* The bar's first column and the room a flash leaves at the right edge. */
#define AI_FLASH_COL    1
#define AI_FLASH_MARGIN 2

/**
 * wpe_ai_flash - Show a one-line confirmation on the bar, until the next key.
 * @f: the window whose colours the bar takes; @msg: the words.
 *
 * The user gets a quick acknowledgement (a setting changed, a step taken)
 * without a box to dismiss: the next keystroke brings the key hints back.
 */
void wpe_ai_flash(FENSTER *f, const char *msg)
{
 char buf[MAXSCOL + 1];
 int n;
 if (!f || !f->fb) return;
 n = (int)strlen(msg);
 if (n > MAXSCOL - AI_FLASH_MARGIN) n = MAXSCOL - AI_FLASH_MARGIN;
 memcpy(buf, msg, (size_t)n); buf[n] = '\0';
 e_blk(MAXSCOL, 0, MAXSLNS - 1, f->fb->mt.fb);                 /* clear the bar row */
 e_pr_str(AI_FLASH_COL, MAXSLNS - 1, buf, f->fb->ms.fb, -1, -1, f->fb->ms.fb, f->fb->mt.fb);
 e_refresh();
 g_ai_flash_active = 1;
}

/**
 * wpe_ai_flash_clear - Put the key hints back after a flash.
 * @f: the window whose bar was flashed.
 *
 * Called on the next keystroke, so the confirmation never outstays the
 * moment it was for.
 * Return: 1 when a flash was showing and the bar was redrawn, 0 otherwise.
 */
int wpe_ai_flash_clear(FENSTER *f)
{
 if (!g_ai_flash_active) return 0;
 g_ai_flash_active = 0;
 if (f && f->fb) { e_pr_uul(f->fb); e_refresh(); }             /* redraw the key hints */
 return 1;
}

/* Mark the bar as flashed by a caller that painted the row itself (e.g. a
 * multi-colour flash), so the next keystroke restores the key hints just like a
 * plain wpe_ai_flash would. */
static void wpe_ai_flash_mark(void) { g_ai_flash_active = 1; }

/* The dial's three positions in cycling order, each with the words the bar
   shows for it; ask follows auto. */
#define AI_POLICY_COUNT 3
static const char *ai_policy_word[AI_POLICY_COUNT] = { "ask", "edits", "auto" };
static const char *ai_policy_desc[AI_POLICY_COUNT] = {
  "ask before each edit and command",
  "auto-accept edits, ask before commands",
  "run edits and commands unattended"
};
/* The bar's layout: the label, one blank after it, two blanks between the
   positions, one before the description. */
#define AI_POLICY_BAR_LABEL "Permissions:"
#define AI_POLICY_LABEL_GAP 1
#define AI_POLICY_WORD_GAP  2
#define AI_POLICY_DESC_GAP  1
#define AI_POLICY_SEG_MAX   64

/**
 * ai_policy_advance - Turn the dial one position: ask -> edits -> auto -> ask.
 */
static void ai_policy_advance(void)
{
 e_ai_policy = (e_ai_policy + 1) % AI_POLICY_COUNT;
}

/**
 * ai_policy_bar_words - Paint the three positions on the bar, the active one highlighted.
 * @col: where the first word goes; @act: the active position; @base/@hi:
 * the bar's normal and highlight colours.
 *
 * All three are shown so the user sees where the dial stands among its
 * positions and watches the highlight move as Alt-A y cycles.
 * Return: the column after the last word.
 */
static int ai_policy_bar_words(int col, int act, int base, int hi)
{
 char seg[AI_POLICY_SEG_MAX];
 int i, c;
 for (i = 0; i < AI_POLICY_COUNT; i++) {
  if (i == act) c = hi;
  else c = base;
  snprintf(seg, sizeof seg, "%s", ai_policy_word[i]);
  e_pr_str(col, MAXSLNS - 1, seg, c, -1, -1, c, base);
  col += (int)strlen(ai_policy_word[i]) + AI_POLICY_WORD_GAP;
 }
 return col;
}

/**
 * ai_policy_flash_bar - Show the dial's new position on the bar until the next key.
 * @f: the window whose colours the bar takes.
 *
 * The whole bar row is taken for "Permissions: ask  edits  auto -- <what the
 * active one does>", a confirmation that opens neither the pane nor a box.
 */
static void ai_policy_flash_bar(FENSTER *f)
{
 char seg[AI_POLICY_SEG_MAX];
 int col, act = e_ai_policy;
 int base = f->fb->mt.fb;                               /* bar normal             */
 int hi   = f->fb->ms.fb;                               /* bar shortcut highlight */
 e_blk(MAXSCOL, 0, MAXSLNS - 1, base);                  /* take the whole bar row */
 col = AI_FLASH_COL;
 e_pr_str(col, MAXSLNS - 1, AI_POLICY_BAR_LABEL, base, -1, -1, base, base);
 col += (int)strlen(AI_POLICY_BAR_LABEL) + AI_POLICY_LABEL_GAP;
 col = ai_policy_bar_words(col, act, base, hi);
 snprintf(seg, sizeof seg, "-- %s", ai_policy_desc[act]);
 e_pr_str(col + AI_POLICY_DESC_GAP, MAXSLNS - 1, seg, base, -1, -1, base, base);
 e_refresh();
 wpe_ai_flash_mark();                                   /* next key restores the bar */
}

/**
 * e_ai_cycle_policy - Alt-A y: turn the permission dial and confirm it on the bar.
 * @f: the window the key was pressed in.
 *
 * The new position is shown at once with what it means, and saved, so the
 * choice holds for the next session without a visit to the options.
 */
static void e_ai_cycle_policy(FENSTER *f)
{
 if (!f || !f->fb) return;
 ai_policy_advance();
 ai_policy_flash_bar(f);
 ai_persist_settings(f);
 wpe_ai_trace("policy set %s", wpe_ai_policy_name(e_ai_policy));
}

/* ---------------- agent plan / live TODO list (Messages window) ------------ */

/* The checklist: at most this many steps, each cut to this many bytes. */
#define AI_PLAN_MAX      32
#define AI_PLAN_TASK_MAX 200
static char g_ai_plan[AI_PLAN_MAX][AI_PLAN_TASK_MAX];  /* the tasks the agent laid out */
static int  g_ai_plan_done[AI_PLAN_MAX];              /* per-task: completed?         */
static int  g_ai_plan_n;
/* Room for a checklist row and for the pane's progress line. */
#define AI_PLAN_ROW_MAX  260
#define AI_PLAN_NOTE_MAX 280
/* e_d_p_message's last argument: repaint every window after the row, or only
   the Messages window.  Neither empties the window; the checklist takes its
   own previous drawing out before it draws again (ai_plan_erase_drawn). */
#define AI_PLAN_REPAINT_ALL 1
#define AI_PLAN_APPEND      0
#define AI_PLAN_HEADER "=== Agent plan:"
#define AI_PLAN_STEP_LEAD "  ["
#define AI_PLAN_NO_STEPS "  (no steps given)"
/* The word for a step the agent reported without naming it. */
#define AI_PLAN_STEP_WORD "(step)"

/**
 * ai_plan_done_count - How many of the plan's steps are ticked.
 * Return: the count, for the "n/m done" the user watches.
 */
static int ai_plan_done_count(void)
{
 int i, ndone = 0;
 for (i = 0; i < g_ai_plan_n; i++) if (g_ai_plan_done[i]) ndone++;
 return ndone;
}

/**
 * ai_plan_tick - The mark a step shows in the checklist.
 * @done: whether the step is finished.
 * Return: 'x' for a finished step, a blank for a pending one.
 */
static char ai_plan_tick(int done)
{
 if (done) return 'x';
 return ' ';
}

/**
 * ai_plan_state_text - The checklist as the model reads it after a fold.
 *
 * One line per step, "[x]" for finished and "[ ]" for pending, so a fold that
 * dropped the plan's own message does not lose where the task stands.
 * Return: a malloc'd text, NULL when there are no steps or memory ran out.
 */
static char *ai_plan_state_text(void)
{
 char *text = NULL, *grown, *row;
 size_t len = 0, add;
 int i;
 for (i = 0; i < g_ai_plan_n; i++) {
  row = wpe_fmt_dup("  [%c] %s\n", ai_plan_tick(g_ai_plan_done[i]), g_ai_plan[i]);
  add = row ? strlen(row) : 0;
  grown = row ? realloc(text, len + add + 1) : NULL;
  if (!grown) { free(row); free(text); return NULL; }
  text = grown;
  memcpy(text + len, row, add + 1);
  len += add;
  free(row);
 }
 return text;
}

/**
 * ai_messages_open_buffer - The Messages window's text, when the window is open.
 * @f: any window of the editor.
 *
 * The checklist lives in that window, and redrawing it in place means taking
 * rows out of that text rather than adding to it, so the drawing code needs
 * the buffer and not only a way to append a row.  Opening the window is left
 * to e_d_p_message, which is what has always opened it, so the layout the
 * user sees does not depend on who wrote the first row.
 * Return: the buffer, NULL when no Messages window is open.
 */
static FENSTER *ai_messages_window(FENSTER *f)
{
 ECNT *cn = f->ed;
 int i;
 for (i = cn->mxedt; i > 0; i--)
  if (e_window_pane(cn->f[i]) == WPE_PANE_MESSAGES) return cn->f[i];
 return NULL;
}

static BUFFER *ai_messages_open_buffer(FENSTER *f)
{
 FENSTER *m = ai_messages_window(f);
 return m ? e_window_text(m) : NULL;
}

/* A run has started and has not yet written to Messages: its first row empties
   the window first.  Set by ai_messages_start_run, spent by
   wpe_ai_messages_run_output_begins. */
static int g_ai_messages_run_fresh = 0;

/**
 * ai_messages_empty_for_run - Empty the Messages window for the run's own rows.
 * @f: any window of the editor.
 *
 * What the user gains: the Messages window holds one run, its checklist and
 * then its review, the way it holds the last compile after F9.  Runs used to
 * pile up, the previous review's rows sitting above the new checklist, and
 * the list Alt-T steps is the last run's anyway.  Emptied with the call the
 * compile uses, so the window reads the same after either; nothing is done
 * when the window is not open, since the first row written will open it.  The
 * checklist is found by its own wording each time it is drawn, so an emptied
 * window holds nothing of the previous drawing to erase.  The waiting lines of
 * a build or a debugger that still waits stay: the window is emptied through
 * the owner of those lines.
 */
static void ai_messages_empty_for_run(FENSTER *f)
{
 FENSTER *m = ai_messages_window(f);
 if (!m) return;
 if (wpe_wait_messages_clear(e_window_text(m)) == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(e_window_text(m), "the run's rows");
 else
  e_line_make_hard_empty(e_window_text(m), 0);  /* the one row a compile leaves */
 e_buffer_cursor_set(e_window_text(m), 0, 0);
 e_messages_scroll_to_bottom(m);
 e_rep_win_tree(f->ed);
}

/**
 * ai_messages_start_run - Mark a new run, so its first Messages row starts the window afresh.
 * @f: any window of the editor (unused today; the mark is per editor).
 *
 * The window is not emptied here but at the run's first row (a plan, the
 * review), because a compile always writes into the window it empties and a
 * run may write nothing: under ask, with no plan and no review, emptying at
 * the start would take the last compile's rows away and put nothing in their
 * place.  A run that writes nothing leaves Messages as it found it.
 */
static void ai_messages_start_run(FENSTER *f)
{
 (void)f;
 g_ai_messages_run_fresh = 1;
}

/**
 * wpe_ai_messages_run_output_begins - The run is about to write its first Messages row.
 * @f: any window of the editor.
 *
 * Called by whoever writes the run's rows (the plan checklist, the changeset
 * review) before the first of them; empties the window once per run, the
 * first time only, so the checklist's redraws and the review that follows it
 * stay in the same window.
 */
void wpe_ai_messages_run_output_begins(FENSTER *f)
{
 if (!g_ai_messages_run_fresh) return;
 g_ai_messages_run_fresh = 0;
 ai_messages_empty_for_run(f);
}

/**
 * ai_plan_held_line_is_ours - Is this line, kept behind a box, one the
 * checklist drew?
 * @line: a kept line.
 * Return: 1 for the header, a step or the no-steps line: the same wording
 * ai_plan_row_is_ours reads in a row of Messages.
 */
static int ai_plan_held_line_is_ours(const char *line)
{
 return !strncmp(line, AI_PLAN_HEADER, strlen(AI_PLAN_HEADER))
     || !strncmp(line, AI_PLAN_STEP_LEAD, strlen(AI_PLAN_STEP_LEAD))
     || !strncmp(line, AI_PLAN_NO_STEPS, strlen(AI_PLAN_NO_STEPS));
}

/**
 * ai_plan_row_is_ours - Is this Messages row one the checklist drew?
 * @b: the Messages window's text; @row: the row to look at; @first: whether it
 * is the first row of the drawing, the header.
 * Return: 1 when the row reads as the header, a step or the no-steps line.
 */
static int ai_plan_row_is_ours(BUFFER *b, int row, int first)
{
 if (!wpe_row_stored(b, row)) return 0;
 if (first)
  return !strncmp(wpe_row_text(b, row, 0), AI_PLAN_HEADER, strlen(AI_PLAN_HEADER));
 return !strncmp(wpe_row_text(b, row, 0), AI_PLAN_STEP_LEAD, strlen(AI_PLAN_STEP_LEAD))
     || !strncmp(wpe_row_text(b, row, 0), AI_PLAN_NO_STEPS, strlen(AI_PLAN_NO_STEPS));
}

/**
 * ai_plan_row_continues - Does this row go on from a checklist row above it?
 * @b: the Messages window's text; @row: the row to look at.
 * Return: 1 when the row above does not end its line, so this one is the rest
 * of a step too long for the window.
 */
static int ai_plan_row_continues(BUFFER *b, int row)
{
 return row > 0 && !wpe_row_ends_line(b, row - 1);
}

/**
 * ai_plan_find_drawn - Find the checklist drawn last time in the Messages window.
 * @b: the Messages window's text; @first: receives the row of its header.
 * Return: how many rows the drawing takes (the header, its steps, and the rest
 * of a step the window wrapped), 0 when none is drawn.
 *
 * It is found by its own wording above the waiting lines of a build or a
 * debugger, never by a row number noted when it was drawn: a step that wraps
 * takes more rows than steps, and a line kept behind a box lands after the
 * note was made, so a number would point at somebody else's rows.
 */
static int ai_plan_find_drawn(BUFFER *b, int *first)
{
 int end = b->mxlines - wpe_wait_foot_rows(b);
 int y, n;

 for (y = end - 1; y >= 0; y--)
  if (ai_plan_row_is_ours(b, y, 1)) break;
 if (y < 0) return 0;
 *first = y;
 n = 1;
 while (y + n < end && (ai_plan_row_is_ours(b, y + n, 0) || ai_plan_row_continues(b, y + n)))
  n++;
 return n;
}

/**
 * ai_plan_erase_drawn - Take the checklist drawn last time out of the Messages window.
 * @b: the Messages window's text.
 *
 * What the user gains: one checklist that changes as steps finish, instead of
 * a new copy under the old one at every tick, which left the window reading
 * "0/3", "1/3" and "2/3" at once and pushed anything above it off the screen.
 * Exactly the rows of the previous drawing are removed, each of them reading
 * as the checklist's own, so what a compiler or the review wrote above or
 * below the checklist stays where it is; when the window was emptied in
 * between, nothing is removed and the checklist is drawn again at the end.
 */
static void ai_plan_erase_drawn(BUFFER *b)
{
 int first, rows = ai_plan_find_drawn(b, &first);
 if (rows <= 0) return;
 if (e_buffer_delete_lines(b, first, rows, E_BUFFER_STEP_NEW) == E_BUFFER_NOMEM)
  wpe_buffer_say_nomem(b, "the checklist's rows");
}

/**
 * ai_plan_show - Draw the plan as a live checklist in the Messages window.
 *
 * A long agent run is far more legible with a dockable to-do list than a
 * scrolling pane log: the plan sits in the Messages window and is redrawn in
 * place each time a step completes, so its status -- "3/7 done", "[x]" per
 * finished task -- updates live instead of scrolling away.  A new plan in the
 * same run replaces the checklist the same way.
 */
static void ai_plan_show(FENSTER *f)
{
 char line[AI_PLAN_ROW_MAX];
 BUFFER *b;
 int i;
 wpe_ai_messages_run_output_begins(f);  /* the run's first Messages rows */
 b = ai_messages_open_buffer(f);
 if (b) ai_plan_erase_drawn(b);
 wpe_pmsg_drop(ai_plan_held_line_is_ours);  /* an older copy still behind a box */
 snprintf(line, sizeof line, "%s %d/%d done ===", AI_PLAN_HEADER, ai_plan_done_count(), g_ai_plan_n);
 e_d_p_message(line, f, AI_PLAN_REPAINT_ALL);
 for (i = 0; i < g_ai_plan_n; i++) {
  snprintf(line, sizeof line, "  [%c] %s", ai_plan_tick(g_ai_plan_done[i]), g_ai_plan[i]);
  e_d_p_message(line, f, AI_PLAN_APPEND);
 }
 if (g_ai_plan_n == 0) e_d_p_message("  (no steps given)", f, AI_PLAN_APPEND);
}

/**
 * ai_todo_line_len - How much of a plan line is the task: up to its newline or the end marker.
 * @p: the line's start; @nl: its newline, NULL on the last line; @stop: the
 * "@@END" line, NULL when the body has none.
 * Return: the task's length in bytes.
 */
static int ai_todo_line_len(const char *p, const char *nl, const char *stop)
{
 int len;
 if (nl) len = (int)(nl - p);
 else len = (int)strlen(p);
 if (stop && (!nl || nl > stop)) len = (int)(stop - p);
 return len;
}

/**
 * ai_todo_is_bullet - Is this byte list decoration rather than the task's words?
 * @c: a byte at the start of a plan line.
 * Return: 1 for a blank, a tab, a dash or a star.
 */
static int ai_todo_is_bullet(char c)
{
 return c == ' ' || c == '\t' || c == '-' || c == '*';
}

/**
 * ai_todo_strip_bullet - Skip a plan line's bullet and indentation.
 * @p: the line's start; @len: its length, reduced by what was skipped.
 *
 * "- build it" and "  * build it" both become "build it", so the checklist
 * reads as the user would write it whatever list style the model chose.
 * Return: where the task's words start.
 */
static const char *ai_todo_strip_bullet(const char *p, int *len)
{
 while (*len && ai_todo_is_bullet(*p)) { p++; (*len)--; }
 return p;
}

/**
 * ai_todo_add - Append one pending step to the checklist, cut to the step's room.
 * @p: the task's words; @len: how many bytes of them.
 */
static void ai_todo_add(const char *p, int len)
{
 int k = len;
 if (k > AI_PLAN_TASK_MAX - 1) k = AI_PLAN_TASK_MAX - 1;
 memcpy(g_ai_plan[g_ai_plan_n], p, (size_t)k);
 g_ai_plan[g_ai_plan_n][k] = '\0';
 g_ai_plan_done[g_ai_plan_n] = 0;
 g_ai_plan_n++;
}

/**
 * ai_tool_body_end - Where a tool body's "@@END" line starts.
 * @body: the text after the TOOL line.
 *
 * The marker may open the body, which is how a model says the body is empty,
 * or follow a newline further down.  One reader for both, so an empty plan is
 * an empty checklist and not a step that reads "@@END".
 * Return: @body itself when the body opens with the marker, the newline
 * before the marker line otherwise, NULL when the body has no marker.
 */
static const char *ai_tool_body_end(const char *body)
{
 if (!strncmp(body, AI_TOOL_BODY_END_WORD, strlen(AI_TOOL_BODY_END_WORD))) return body;
 return strstr(body, AI_TOOL_BODY_END_LINE);
}

/**
 * ai_todo_load - Load the agent's plan body (task lines up to @@END) into the
 * checklist, all pending, and show it before the agent acts so the user can
 * course-correct.
 */
static void ai_todo_load(FENSTER *f, const char *body)
{
 const char *p = body, *stop = ai_tool_body_end(body);
 g_ai_plan_n = 0;
 while (p && *p && (!stop || p < stop) && g_ai_plan_n < AI_PLAN_MAX) {
  const char *nl = strchr(p, '\n');
  int len = ai_todo_line_len(p, nl, stop);
  p = ai_todo_strip_bullet(p, &len);
  if (len > 0) ai_todo_add(p, len);
  if (!nl) break;
  p = nl + 1;
 }
 ai_plan_show(f);
}

/**
 * ai_plan_progress - Note a finished step in the pane, with the running count.
 * @f: the window the pane belongs to; @task: the step's words, may be empty.
 *
 * The Messages window may be hidden behind the file, so the pane carries a
 * compact "[plan] 3/7 done  ok: <step>" the user sees during the run.
 */
static void ai_plan_progress(FENSTER *f, const char *task)
{
 char line[AI_PLAN_NOTE_MAX];
 const char *shown = AI_PLAN_STEP_WORD;
 if (task && *task) shown = task;
 snprintf(line, sizeof line, "[plan] %d/%d done  ok: %.200s",
          ai_plan_done_count(), g_ai_plan_n, shown);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);            /* visible progress in the pane during the run */
}

/**
 * ai_plan_mark_done - Tick off a finished step and redraw the checklist.
 * Match the reported text to a pending task (substring either way); fall back to
 * the earliest pending task, since an agent usually finishes them in order.
 */
static void ai_plan_mark_done(FENSTER *f, const char *arg)
{
 int i, first_pending = -1;
 for (i = 0; i < g_ai_plan_n; i++) {
  if (g_ai_plan_done[i]) continue;
  if (first_pending < 0) first_pending = i;
  if (arg && *arg && (strstr(g_ai_plan[i], arg) || strstr(arg, g_ai_plan[i]))) {
   g_ai_plan_done[i] = 1;
   ai_plan_show(f);                          /* update the Messages-window list */
   ai_plan_progress(f, g_ai_plan[i]);        /* and a compact pane line         */
   return;
  }
 }
 if (first_pending >= 0) {
  g_ai_plan_done[first_pending] = 1;
  ai_plan_show(f);
  ai_plan_progress(f, arg);
 }
}

/**
 * ai_agent_report_undo_hint - Tell the user how far Ctrl-U reaches after a write.
 * @f: the window the pane belongs to; @path: the file, as the agent named it.
 *
 * The agent's text is already on disk, so Ctrl-U in the file window restores
 * the buffer only; the file keeps the agent's version until the user saves or
 * reverts it in the changeset review.  Said once per write so nobody expects
 * Ctrl-U to have undone the write on disk.
 */
static void ai_agent_report_undo_hint(FENSTER *f, const char *path)
{
 char line[720];
 snprintf(line, sizeof line, "[agent] wrote %s - Ctrl-U to undo (buffer only)", path);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_agent_show_written - Bring a written file into its window as one change.
 * @op: the agent task; @f: the window the pane belongs to; @path: the file,
 * as the agent named it; @result: what the model reads, malloc'd.
 *
 * With no hook the open window reloads as one undo step and the pane says
 * what Ctrl-U will do, so a write reads as one change the user can take back
 * with one key, and that key takes back nothing the user typed before the
 * write.  With a post-edit hook the hook runs on the loop first, the editor
 * takes keys meanwhile, and the reload, the reformatting and the hint come
 * from its continuation in the same one step; the model's result is held
 * until then.  A file that is not open is only written and run through the
 * hook.
 * Return: 1 when the hook runs and took @result (the step waits), 0 when
 * the file is shown and the caller answers the model.
 */
static int ai_agent_show_written(ai_async_op *op, FENSTER *f, const char *path, char *result)
{
 FENSTER *w;
 BUFFER *b;
 int shown;

 if (ai_hook_begin_write(op, f, path, result))
  return 1;
 w = wpe_ai_open_window(f, path);
 if (w == NULL) return 0;
 b = e_window_text(w);
 e_buffer_step_begin(b);
 shown = wpe_ai_reload_open_window(f, path);
 e_buffer_step_end(b);
 if (shown) ai_agent_report_undo_hint(f, path);
 return 0;
}

/**
 * ai_agent_confirm_write - Show the agent's write as a diff and take a y/n.
 * @f: the window the pane belongs to; @path: the file, as the agent named it;
 * @content: the text the agent wants in it; @mark: AI_WRITE_MARK_OUTSIDE or
 * AI_WRITE_MARK_PROTECTED or AI_WRITE_MARK_OWN_PLACE for the box's mark,
 * AI_WRITE_MARK_NONE for none;
 * @warn: AI_WRITE_WARN_* bits for what else the box says; @links: how many
 * names the file has, for AI_WRITE_WARN_LINKED (else 0).
 *
 * The user sees what would change before it lands, instead of approving a
 * blind "write x (N bytes)", and the trace records the answer either way.
 * Return: 1 to allow, 0 to deny.
 */
static int ai_agent_confirm_write(FENSTER *f, const char *path, const char *content, int mark,
                                  unsigned warn, unsigned long links)
{
 char *old = ai_slurp_file(path);
 int old_unknown = (old == NULL);       /* not there yet, or there and unreadable */
 int allow = ai_diff_confirm_write(f, AI_WRITE_BOX_VERB, path, old ? old : "", content, mark, warn, links,
                                   old_unknown) == AI_ANSWER_YES;
 wpe_ai_trace("agent write confirm %s -> %s", path, allow ? "allow" : "deny");
 free(old);
 return allow;
}

/**
 * ai_agent_approve_write - Let the dial decide a write inside the workspace.
 * @f: the window the pane belongs to; @path: the file; @content: its new text.
 *
 * Under edits and auto the write is auto-approved and the pane says so; under
 * ask the user sees the diff box.  Only for a file inside the workspace: a
 * write beyond it never reaches this function.
 * Return: 1 to allow, 0 to deny.
 */
static int ai_agent_approve_write(FENSTER *f, const char *path, const char *content)
{
 char *what;
 int allowed;
 if (e_ai_policy == WPE_AI_POLICY_ASK) return ai_agent_confirm_write(f, path, content, AI_WRITE_MARK_NONE, 0, 0);
 what = wpe_fmt_dup("write %s (%zu bytes)", path, strlen(content));
 if (!what) return 0;
 allowed = ai_agent_approve(f, what, 0, AI_NOUN_WRITE, NULL);
 free(what);
 return allowed;
}

/**
 * ai_agent_ask_outside_write - Ask about a write outside the workspace, whatever the dial.
 * @f: the window the pane belongs to; @path: the file, as the agent named it;
 * @content: its new text.
 *
 * An unattended run (edits or auto) may rewrite the project freely because
 * the checkpoint and the review cover it; a file beyond the working tree is
 * covered by neither, so the user is asked every time and the box says why.
 * Return: 1 to allow, 0 to deny.
 */
static int ai_agent_ask_outside_write(FENSTER *f, const char *path, const char *content)
{
 wpe_ai_trace("agent write outside workspace %s", path);
 return ai_agent_confirm_write(f, path, content, AI_WRITE_MARK_OUTSIDE, 0, 0);
}

/**
 * ai_agent_ask_own_place_write - Ask about a write into a folder of the editor's own, whatever the dial.
 * @f: the window the pane belongs to; @path: the file, as the agent named it;
 * @content: its new text.
 *
 * The state folder holds the sessions, the checkpoint's copies and the
 * user's approved start commands; the review does not list a change there,
 * so under edits and auto too the user sees the diff in the marked box, with
 * the reason, and decides.
 * Return: 1 to allow, 0 to deny.
 */
static int ai_agent_ask_own_place_write(FENSTER *f, const char *path, const char *content)
{
 wpe_ai_trace("agent write own place %s", path);
 return ai_agent_confirm_write(f, path, content, AI_WRITE_MARK_OWN_PLACE, 0, 0);
}

/**
 * ai_agent_ask_protected_write - Ask about a write to a file that runs code, whatever the dial.
 * @f: the window the pane belongs to; @path: the file, as the agent named it;
 * @content: its new text.
 *
 * A git hook, git's config, a start-folder xwperc, the project instructions
 * or the hosted engine's project settings sit inside the workspace, but what
 * is written there is run or obeyed later by git, the editor or the engine,
 * outside anything the review shows.  So under edits and auto too the user
 * sees the diff in the marked box, with the reason, and decides.
 * Return: 1 to allow, 0 to deny.
 */
static int ai_agent_ask_protected_write(FENSTER *f, const char *path, const char *content)
{
 wpe_ai_trace("agent write protected %s", path);
 return ai_agent_confirm_write(f, path, content, AI_WRITE_MARK_PROTECTED, 0, 0);
}

/**
 * ai_write_has_many_names - Does the file the look saw have more than one name?
 * @look: what wpe_path_look_write saw at the place.
 * Return: 1 for an existing regular file with a link count above one.
 */
static int ai_write_has_many_names(const WpeWriteExpect *look)
{
 return look->judged && look->exists && look->regular && look->nlink > 1;
}

/**
 * ai_linked_yes_recalls - Did the user already allow this run to write this file with this many names?
 * @op: the running agent task; @look: what the look saw.
 * Return: 1 when the judge proves the same file, with the same number of
 * names, was allowed earlier in this run (a file that only has the same
 * inode number is asked about again).
 */
static int ai_linked_yes_recalls(const ai_async_op *op, const WpeWriteExpect *look)
{
 int i;
 for (i = 0; i < op->linked_yes_n; i++) {
  const ai_linked_yes *y = &op->linked_yes[i];
  if (y->nlink == look->nlink && wpe_seen_judge(&y->seen, &look->seen) == WPE_SEEN_SAME) return 1;
 }
 return 0;
}

/**
 * ai_linked_yes_remember - Keep the user's "yes" for a file with several names, for this run.
 * @op: the running agent task; @look: what the look saw.
 *
 * The next write to the same file with the same number of names does not
 * ask again.  When the table is full the answer is not kept and the next
 * write asks, which is the safe side.
 */
static void ai_linked_yes_remember(ai_async_op *op, const WpeWriteExpect *look)
{
 ai_linked_yes *y;
 if (op->linked_yes_n >= AI_LINKED_YES_MAX) return;
 y = &op->linked_yes[op->linked_yes_n++];
 y->seen = look->seen;
 y->nlink = look->nlink;
}

/**
 * ai_linked_yes_refresh - Move the user's remembered "yes" onto the file as the write left it.
 * @op: the running agent task; @look: what the look saw before the write;
 * @written: the record the write owner took of the file after the write.
 *
 * A write changes the file's status time, and on a system with no birth time
 * a record kept from before it can no longer be proven the same file, so the
 * second write of the run would ask again about a file the user already
 * allowed.  The entry the write was made under is replaced by the record of
 * the file as the write left it; a write that made another file leaves every
 * entry alone.
 */
static void ai_linked_yes_refresh(ai_async_op *op, const WpeWriteExpect *look,
                                  const WpeFileIdentity *written)
{
 int i;
 if (!wpe_seen_known(written)) return;
 for (i = 0; i < op->linked_yes_n; i++) {
  ai_linked_yes *y = &op->linked_yes[i];
  if (y->nlink == look->nlink && wpe_seen_judge(&y->seen, &look->seen) == WPE_SEEN_SAME)
   y->seen = *written;
 }
}

/**
 * ai_agent_names_need_asking - Must the user be asked about the names of this file?
 * @op: the running agent task; @look: what the look saw.
 * Return: 1 when the file has several names and the user has not allowed
 * this one, with this many names, earlier in the run.
 */
static int ai_agent_names_need_asking(const ai_async_op *op, const WpeWriteExpect *look)
{
 return ai_write_has_many_names(look) && !ai_linked_yes_recalls(op, look);
}

/**
 * ai_agent_ask_linked_write - Ask about a write to a file that has several names, whatever the dial.
 * @op: the running agent task; @path: the file, as the agent named it;
 * @content: its new text; @look: what the look saw there.
 *
 * Writing changes the file itself, so every other name of it changes too,
 * and one of them may lie outside the workspace.  The box says how many names
 * the file has, at every dial, auto included.  A "yes" is kept for the rest
 * of the run for this file with this number of names; a name added after it
 * asks again.  Only "y" allows.
 * Return: 1 to allow, 0 to deny.
 */
static int ai_agent_ask_linked_write(ai_async_op *op, const char *path, const char *content,
                                     const WpeWriteExpect *look)
{
 int allow;
 wpe_ai_trace("agent write linked %s names=%lu", path, (unsigned long)look->nlink);
 allow = ai_agent_confirm_write(op->f, path, content, AI_WRITE_MARK_NONE, AI_WRITE_WARN_LINKED,
                                (unsigned long)look->nlink);
 if (allow) ai_linked_yes_remember(op, look);
 return allow;
}

/**
 * ai_agent_ask_replaced_write - Ask about a write into the file that took an open window's name.
 * @f: the window the pane belongs to; @path: the file, as the agent named it;
 * @content: its new text; @unsure: the write owner could not tell whether the
 * file is another one or the one the window read, touched since.
 *
 * The window read one file and the name now leads to another plain file of
 * the user's, put there by a program that saves by renaming, or to a file
 * that may be that one changed.  As for the editor's own Save, the user is
 * asked, and the box says "replaced" only when it is known and "changed or
 * replaced" when it is not; a "yes" writes the text into the file now there
 * as a copy (no special bit) and the window follows it.  Only "y" allows.
 * Return: 1 to allow, 0 to deny.
 */
static int ai_agent_ask_replaced_write(FENSTER *f, const char *path, const char *content,
                                       int unsure)
{
 unsigned warn = unsure ? AI_WRITE_WARN_CHANGED : AI_WRITE_WARN_REPLACED;
 wpe_ai_trace("agent write replaced %s", path);
 return ai_agent_confirm_write(f, path, content, AI_WRITE_MARK_NONE, warn, 0);
}

/**
 * ai_write_warn_of_window - The box warning that says what became of the window's file.
 * @window: what wpe_ai_window_file_state found.
 * Return: AI_WRITE_WARN_REPLACED, AI_WRITE_WARN_CHANGED or 0.
 */
static unsigned ai_write_warn_of_window(WpeAiWindowFile window)
{
 if (window == WPE_AI_WINDOW_FILE_REPLACED) return AI_WRITE_WARN_REPLACED;
 if (window == WPE_AI_WINDOW_FILE_CHANGED) return AI_WRITE_WARN_CHANGED;
 return 0;
}

/**
 * ai_agent_where_mark - The box mark for where a write lands.
 * @where: the scope's answer.
 * Return: AI_WRITE_MARK_OUTSIDE, AI_WRITE_MARK_PROTECTED,
 * AI_WRITE_MARK_OWN_PLACE or AI_WRITE_MARK_NONE.
 */
static int ai_agent_where_mark(int where)
{
 if (where == WPE_SCOPE_OUTSIDE) return AI_WRITE_MARK_OUTSIDE;
 if (where == WPE_SCOPE_PROTECTED) return AI_WRITE_MARK_PROTECTED;
 if (where == WPE_SCOPE_OWN_PLACE) return AI_WRITE_MARK_OWN_PLACE;
 return AI_WRITE_MARK_NONE;
}

/**
 * ai_write_box_warn - The warnings a write's box carries for the file it lands in.
 * @window: what became of the file under an open window; @names: 1 when the
 * file has several names and the user is to be told.
 * Return: the AI_WRITE_WARN_* bits, 0 for a plain file.
 *
 * What the user gets: the one rule for which warnings a write's box shows,
 * the same for the editor's own write and for a hosted engine's.
 */
static unsigned ai_write_box_warn(WpeAiWindowFile window, int names)
{
 unsigned warn = ai_write_warn_of_window(window);
 if (names) warn |= AI_WRITE_WARN_LINKED;
 return warn;
}

/**
 * ai_agent_ask_one_box - Under ask, show the write, its mark and its warnings in one box.
 * @op: the running agent task; @where: the scope's answer; @path: the file;
 * @content: its new text; @look: what the look saw; @window: what became of
 * the file under an open window (replaced, or changed or replaced).
 *
 * What the user gets: one box, not two.  The diff of the write carries what
 * the file is (beyond the workspace, one that runs code), that it has several
 * names, and that it was replaced under its window, in rows of their own with
 * the full path, and only "y" allows when there is a warning: Enter does not.
 * A yes for a file with several names is kept for the run as for the other
 * dials.
 * Return: 1 to allow, 0 to deny.
 */
static int ai_agent_ask_one_box(ai_async_op *op, int where, const char *path, const char *content,
                                const WpeWriteExpect *look, WpeAiWindowFile window)
{
 int allow, names = ai_agent_names_need_asking(op, look);
 unsigned warn = ai_write_box_warn(window, names);
 if (where == WPE_SCOPE_OUTSIDE) wpe_ai_trace("agent write outside workspace %s", path);
 if (where == WPE_SCOPE_PROTECTED) wpe_ai_trace("agent write protected %s", path);
 if (where == WPE_SCOPE_OWN_PLACE) wpe_ai_trace("agent write own place %s", path);
 if (names) wpe_ai_trace("agent write linked %s names=%lu", path, (unsigned long)look->nlink);
 if (window != WPE_AI_WINDOW_FILE_UNCHANGED)
  wpe_ai_trace("agent write replaced %s", path);
 allow = ai_agent_confirm_write(op->f, path, content, ai_agent_where_mark(where), warn,
                                (unsigned long)look->nlink);
 if (allow && names) ai_linked_yes_remember(op, look);
 return allow;
}

/**
 * ai_agent_decide_write - Ask or let the dial decide a write, by where it lands.
 * @op: the running agent task; @where: the scope's answer for the write;
 * @path: the file; @content: its new text; @look: what the look saw there;
 * @window: what became of the file under an open window.
 *
 * Under ask the diff box is the one box: it carries the mark and the
 * warnings (ai_agent_ask_one_box).  Under edits and auto, where there is no
 * diff box, a file beyond the workspace and a protected file ask, and so does
 * a file with several names, unless the user already allowed this one in this
 * run, each in a box of its own; a file both outside and with several names
 * asks both.  A replaced file is asked about after the write found it
 * (ai_agent_write_asking).
 * Return: 1 to allow, 0 to deny.
 */
static int ai_agent_decide_write(ai_async_op *op, int where, const char *path, const char *content,
                                 const WpeWriteExpect *look, WpeAiWindowFile window)
{
 FENSTER *f = op->f;
 int names;
 if (e_ai_policy == WPE_AI_POLICY_ASK)
  return ai_agent_ask_one_box(op, where, path, content, look, window);
 names = ai_agent_names_need_asking(op, look);
 if (where == WPE_SCOPE_OUTSIDE)
  return ai_agent_ask_outside_write(f, path, content) &&
         (!names || ai_agent_ask_linked_write(op, path, content, look));
 if (where == WPE_SCOPE_PROTECTED)
  return ai_agent_ask_protected_write(f, path, content) &&
         (!names || ai_agent_ask_linked_write(op, path, content, look));
 if (where == WPE_SCOPE_OWN_PLACE)
  return ai_agent_ask_own_place_write(f, path, content) &&
         (!names || ai_agent_ask_linked_write(op, path, content, look));
 if (names) return ai_agent_ask_linked_write(op, path, content, look);
 return ai_agent_approve_write(f, path, content);
}

/**
 * ai_agent_report_outside - Record in the pane that a written file lies outside the workspace.
 * @f: the window the pane belongs to; @path: the file, as the agent named it.
 *
 * The box warned before the choice; this line is the record after it, so a
 * user reading the pane later knows which file to look for beyond the tree,
 * and the trace keeps the same fact.
 */
static void ai_agent_report_outside(FENSTER *f, const char *path)
{
 char *clause = ai_landing_clause(f, path);
 char *line = wpe_fmt_dup("[agent] wrote %s, %s%s", path, AI_PLAN_OUTSIDE_WORD, clause ? clause : "");

 if (line) ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 free(line);
 free(clause);
 wpe_ai_trace("agent wrote outside workspace %s", path);
}

/* The pane line for a checkpoint, at launch and before a write that needs one. */
#define AI_AGENT_CHECKPOINT_LINE \
  "[agent] checkpoint taken - changes are listed at the end; r restores what it holds a copy of"
/* The pane line when the checkpoint was refused: the cost, under the cause. */
#define AI_AGENT_NO_CHECKPOINT_LINE \
  "[AI] no checkpoint: this run cannot be reverted from the review"

/**
 * ai_say_checkpoint_state - Tell the user whether this run has a safety net.
 * @f: the window whose pane shows the line.
 *
 * Called right after the checkpoint was asked for.  When it holds, the pane
 * promises the review and the revert; when it was refused, the layer that
 * refused has already said why (a folder that could not be made, a copy that
 * could not be saved), and this adds what that costs, in the error colour: the
 * edits this run makes cannot be undone through the review.  The user can
 * still stop the run or lower the dial before the first write.  Both the
 * built-in loop and the hosted session say it through here, so the two read
 * the same.
 */
static void ai_say_checkpoint_state(FENSTER *f)
{
 if (wpe_ai_checkpoint_active())
  ai_pane(f, AI_AGENT_CHECKPOINT_LINE, AI_ROLE_MACHINERY, 0);
 else
  wpe_ai_pane_error(f, AI_AGENT_NO_CHECKPOINT_LINE);
}

/* What a stop of the checkpoint says, and what the task that asked for it was not allowed to do. */
#define AI_CK_STOPPED_LINE   "[agent] stopped while the checkpoint was taken"
#define AI_CK_LATE_LINE      "[agent] the checkpoint was not taken: git did not answer in time"
#define AI_CK_TAIL_LAUNCH    "; nothing was started"
#define AI_CK_TAIL_WRITE     "; the file was not written"
#define AI_CK_TAIL_HOST      "; the session was not started"
#define AI_CK_SENTENCE_MAX   192
#define AI_CK_WINDOW_GONE    (-100)   /* the checkpoint was taken (or not) and the window it belongs to closed meanwhile */
/* What the model reads for a write that was not made because the checkpoint it needs was stopped. */
#define AI_TOOL_CK_STOPPED_RESULT "(not written: the run was stopped while its checkpoint was taken)"
/* The same, for a write whose file was being checked against the checkpoint when the user pressed Esc. */
#define AI_TOOL_DOOR_STOPPED_RESULT "(not written: the run was stopped while the file was checked against the checkpoint)"

/**
 * ai_checkpoint_take - Take the checkpoint for a task, whichever engine asks.
 * @cn/@f: the editor's window list and the window the task belongs to; both are kept by the caller from
 * before the wait, because a callback that runs during it may close the window.
 * Return: WPE_AI_CK_*, or AI_CK_WINDOW_GONE when the window is not there after the wait.
 */
static int ai_checkpoint_take(ECNT *cn, FENSTER *f)
{
 char **scope;
 int nsc = wpe_ai_scope_files(f, e_project_is_open(), 1, &scope);
 int how = wpe_ai_checkpoint_create(f, scope, nsc);

 wpe_ai_free_list(scope, nsc);
 if (!e_window_is_open(cn, f)) return AI_CK_WINDOW_GONE;
 return how;
}

/**
 * ai_checkpoint_sentence - The words for a checkpoint that was stopped, and what was not done because of it.
 * @how: WPE_AI_CK_STOPPED or WPE_AI_CK_LATE; @tail: AI_CK_TAIL_*; @out: receives the sentence, empty when the
 * editor is ending (nothing is said then).
 *
 * What the user gets: after Esc "[agent] stopped while the checkpoint was taken; nothing was started"; after
 * the tool limit "[agent] the checkpoint was not taken: git did not answer in time; nothing was started".
 */
static void ai_checkpoint_sentence(int how, const char *tail, char *out, size_t sz)
{
 const char *first = how == WPE_AI_CK_LATE ? AI_CK_LATE_LINE : AI_CK_STOPPED_LINE;

 if (wpe_end_requested()) {
  (void)wpe_fmt_shown(out, sz, "%s", "");
  return;
 }
 (void)wpe_fmt_shown(out, sz, "%s%s", first, tail);
}

/**
 * ai_checkpoint_say_stop - Put the stop's sentence in the pane and the trace.
 * @f: the window whose pane shows it; @how: WPE_AI_CK_*; @sentence: from ai_checkpoint_sentence.
 */
static void ai_checkpoint_say_stop(FENSTER *f, int how, const char *sentence)
{
 if (!sentence[0]) return;
 wpe_ai_trace("checkpoint refusal: %s", sentence);
 ai_pane(f, sentence, how == WPE_AI_CK_LATE ? AI_ROLE_ERROR : AI_ROLE_MACHINERY, 0);
}

/**
 * ai_agent_ensure_checkpoint - Take this run's checkpoint if the dial now calls for one.
 * @op: the running agent task; @tail: AI_CK_TAIL_*, what the caller does not do when it is stopped.
 * Return: 1 when the task may go on, 0 after Esc or the tool limit, or when the window closed meanwhile.
 * The sentence for a stop is said here; the caller frees nothing for it (see ai_agent_launch_stopped and
 * ai_conv_end_if_stop_asked).
 *
 * A run that may write without asking (dial at edits or auto) is covered by a
 * checkpoint, so the review at the end can show and revert what it wrote.  The
 * launch takes it when the dial is already raised; the dial is read live at
 * each approval and Alt-A y can raise it while a turn is out, so the write path
 * asks the same question again and takes the checkpoint before the first write
 * that follows.  Under ask every write is approved in its own box and nothing
 * is taken; a run never takes two.
 *
 * The pane promises the revert only when the checkpoint is there to keep it,
 * read through the same wpe_ai_checkpoint_active() the review at the end is
 * gated on: a checkpoint that could not save a before image is not taken, and
 * announcing a revert that could restore nothing is the lie the failure report
 * in the pane exists to prevent.  When it was refused the pane says what that
 * costs (ai_say_checkpoint_state).
 */
static int ai_agent_ensure_checkpoint(ai_async_op *op, const char *tail)
{
 char sentence[AI_CK_SENTENCE_MAX];
 int how;
 if (e_ai_policy == WPE_AI_POLICY_ASK) return 1;
 if (op->checkpointed) return 1;
 how = ai_checkpoint_take(op->cn, op->f);
 if (how == AI_CK_WINDOW_GONE) {
  wpe_ai_trace("checkpoint refusal: the window is gone");
  return 0;
 }
 if (how == WPE_AI_CK_STOPPED || how == WPE_AI_CK_LATE) {
  ai_checkpoint_sentence(how, tail, sentence, sizeof sentence);
  ai_checkpoint_say_stop(op->f, how, sentence);
  return 0;                         /* a run does not go on without the checkpoint it asked for; op->checkpointed stays 0 */
 }
 op->checkpointed = 1;              /* settled, taken or not: a run tries once */
 ai_say_checkpoint_state(op->f);
 return 1;
}

/**
 * ai_test_swap_after_look - Put a link where a folder was, between the look and the judge.
 *
 * Lets a test prove that the judge rules on the place the look resolved and
 * that a link put on its way is refused, not followed.  Does nothing unless
 * the test hook is set (see wpe_ai_test_swap_at).
 */
static void ai_test_swap_after_look(void)
{
 wpe_ai_test_swap_at(AI_TEST_SWAP_AFTER_LOOK);
}

/**
 * ai_agent_judge_look - Rule on the place the look resolved, never on the name again.
 * @f: the window the pane belongs to; @real: the place wpe_path_look_write
 * resolved; @where: receives the scope's answer for it.
 * Return: 1 when the judge ruled on exactly @real, 0 when the judge's own
 * resolve of it led somewhere else (a link was put on the way in between).
 *
 * What the user gets: the box is about the place the write will go to.  The
 * judge is given the place the look resolved, which has no link left in it,
 * and not the model's name, so the name is resolved once.  Were the judge to
 * resolve it differently the write is refused with nothing asked.  (Choosing
 * this over comparing afterwards: a name resolved twice can answer twice
 * differently, a place judged as it is cannot.)
 */
static int ai_agent_judge_look(FENSTER *f, const char *real, int *where)
{
 char landed[WPE_PATH_RESOLVED_MAX];
 *where = wpe_ai_scope_judge(f, real, WPE_SCOPE_WRITE, landed, sizeof landed);
 return landed[0] == '\0';
}

/**
 * ai_agent_report_write_moved - Record a write refused because its place changed while it was judged.
 * @f: the window the pane belongs to; @path: the file the agent named.
 * Return: the malloc'd result the model reads.
 */
static char *ai_agent_report_write_moved(FENSTER *f, const char *path)
{
 char sentence[AI_AGENT_ARG_LINE_MAX + 128];
 snprintf(sentence, sizeof sentence, "Cannot write %s: a link was put on its way while it was "
          "checked.  Nothing was written.", path);
 return ai_agent_report_write_failed(f, path, sentence);
}

/**
 * ai_agent_report_write_changed - Record a write refused because the file changed while it was checked.
 * @f: the window the pane belongs to; @path: the file the agent named.
 * Return: the malloc'd result the model reads.
 */
static char *ai_agent_report_write_changed(FENSTER *f, const char *path)
{
 char sentence[AI_AGENT_ARG_LINE_MAX + 128];
 snprintf(sentence, sizeof sentence, "Cannot write %s: the file changed while it was checked.  "
          "Nothing was written.", path);
 return ai_agent_report_write_failed(f, path, sentence);
}

/* How ai_agent_write_asking ended. */
#define AI_WRITE_PUT      0    /* the file holds the text                    */
#define AI_WRITE_REFUSED  1    /* the owner refused or the write failed      */
#define AI_WRITE_DECLINED 2    /* the user said no to the replaced question  */
#define AI_WRITE_CHANGED  3    /* the file changed after the check that skipped the box */
#define AI_WRITE_STOPPED  4    /* the user stopped the check of the file against the checkpoint: nothing written */

/**
 * ai_agent_write_asking - Write the text, asking the replaced question when the owner says to.
 * @f: the window the pane belongs to; @path: the file, as the agent named it;
 * @real: the place the look resolved; @content: the new text; @look: what
 * the look saw; @asked_in_box: the user already said yes to a replaced file
 * in the diff box (under ask), so no second question; @o: receives the
 * outcome of the last pass; @box_skipped: no box was shown because the check
 * said the owner would refuse the replacement.  When the owner then asks
 * after all, the file changed in between and nothing is asked: the other
 * questions (outside, protected, names) were skipped with the box, so the
 * result is AI_WRITE_CHANGED and nothing is written.
 * Return: AI_WRITE_PUT, AI_WRITE_REFUSED (@o says why), AI_WRITE_DECLINED,
 * AI_WRITE_CHANGED or AI_WRITE_STOPPED (Esc at the check against the checkpoint).
 *
 * What the user gets: a file replaced on disk under an open window is not
 * written behind the user's back and not refused out of hand; the user is
 * asked, as for Save, after nothing has been touched.  A yes writes the text
 * into the file now there, and only into that file.
 */
static int ai_agent_write_asking(FENSTER *f, const char *path, const char *real,
                                 const char *content, const WpeWriteExpect *look, int asked_in_box,
                                 int box_skipped, WpeWriteOutcome *o)
{
 WpeFileIdentity asked;
 int rc = wpe_ai_write_judged_file(f, real, content, look, NULL, o);
 if (rc == WPE_AI_WRITE_STOPPED) return AI_WRITE_STOPPED;
 if (rc == 0) return AI_WRITE_PUT;
 if (!o->ask_overwrite) return AI_WRITE_REFUSED;
 if (box_skipped) return AI_WRITE_CHANGED;
 asked = o->asked;
 if (!asked_in_box && !ai_agent_ask_replaced_write(f, path, content, o->unsure))
  return AI_WRITE_DECLINED;
 rc = wpe_ai_write_judged_file(f, real, content, look, &asked, o);
 if (rc == WPE_AI_WRITE_STOPPED) return AI_WRITE_STOPPED;
 if (rc == 0) return AI_WRITE_PUT;
 return AI_WRITE_REFUSED;
}

/**
 * ai_agent_write_stopped - The result of a write whose checkpoint was stopped: nothing is written, the run ends.
 * @op: the running task; @result: what the model reads (AI_TOOL_CK_STOPPED_RESULT or AI_TOOL_DOOR_STOPPED_RESULT).
 *
 * The task is cancelled by its driver once this step is over (ai_conv_end_if_stop_asked), never from inside
 * the step: the step's frames are still on the stack and the task's memory must not go under them.
 * Return: the malloc'd result the model would read.
 */
static char *ai_agent_write_stopped(ai_async_op *op, const char *result)
{
 op->stop_asked = 1;
 wpe_ai_trace("agent step stopped");
 return strdup(result);
}

/* What the model reads when the signed copy of its text could not be made. */
#define AI_WRITE_SIGN_NO_MEMORY "out of memory: the file was not written"

/**
 * ai_agent_sign_content - Put the file's byte order mark before the model's text.
 * @f: the window the pane belongs to; @real/@look: the place the look
 * resolved and what it saw there; @contentp: the malloc'd text, replaced by
 * its signed copy when the file has the mark (wpe_ai_signed_write_text).
 *
 * What the user gets: the box under ask, the write and its review all hold
 * the same bytes, so a mark the model dropped is neither shown as removed
 * nor removed.
 * Return: 0, or -1 when memory ran out (the text is left as it was).
 */
static int ai_agent_sign_content(FENSTER *f, const char *real, const WpeWriteExpect *look,
                                 char **contentp)
{
 char *made;

 if (wpe_ai_signed_write_text(f, real, look, *contentp, &made) != 0) return -1;
 if (!made) return 0;
 free(*contentp);
 *contentp = made;
 return 0;
}

/**
 * ai_agent_commit_write - Approve and write `content` to `path`, reloading it if open.
 * @op: the running agent task (its window owns the pane); @tool: write_file or
 * apply_patch, for the deny line; @path: the file, as the agent named it;
 * @contentp: its new text, malloc'd by the caller, which frees what it holds
 * after (NULL when the model sent none); a file with a byte order mark gets
 * the signed copy in its place (ai_agent_sign_content).
 *
 * Shared by write_file and apply_patch so both go through the same review: a
 * file inside the workspace follows the permission dial (ai_agent_approve_write),
 * a file outside it always asks with the marked box (ai_agent_ask_outside_write)
 * and is reported as outside once written, and a file inside it that runs
 * code (.git, xwperc, the project instructions, the engine's settings) always
 * asks too (ai_agent_ask_protected_write).  Before the dial is consulted the
 * run's checkpoint is taken if the dial now calls for one and none exists yet
 * (ai_agent_ensure_checkpoint), so a dial raised mid-run still ends in a
 * review.  A refusal is recorded by ai_agent_deny, as for a command.  Runs the
 * post-edit hook after a successful write, within the write's undo step.
 * The place is looked at once, before the question, and the write goes to
 * that place and into the file that was seen there (wpe_path_look_write,
 * wpe_ai_write_judged_file): the write is a Save, and the sentence the write
 * owner says, for a failure or for a bit that was not kept, reaches the pane
 * and the model's result.  The scope judge rules on that same place
 * (ai_agent_judge_look), never on the model's name a second time.  A file
 * with several names asks at every dial (ai_agent_decide_write), and a file
 * replaced under an open window asks as Save does (ai_agent_write_asking).
 * @waits: set to 1 when the post-edit hook runs on the loop and holds the
 * result, 0 otherwise.
 * Returns a malloc'd TOOL RESULT, NULL when *@waits is 1 (the hook's
 * continuation hands the model its result).
 */
static char *ai_agent_commit_write(ai_async_op *op, const char *tool, const char *path,
                                   char **contentp, int *waits)
{
 char *content = *contentp;
 FENSTER *f = op->f;
 char real[WPE_PATH_RESOLVED_MAX], sentence[WPE_WRITE_SENTENCE_MAX], *result;
 WpeWriteExpect look;
 WpeWriteOutcome o;
 int where, allow, looked, look_err, put, replaced, refused, boxed;
 WpeAiWindowFile window = WPE_AI_WINDOW_FILE_UNCHANGED;
 *waits = 0;
 if (!content) return strdup("(no content)");
 if (!ai_agent_ensure_checkpoint(op, AI_CK_TAIL_WRITE)) return ai_agent_write_stopped(op, AI_TOOL_CK_STOPPED_RESULT);
 looked = wpe_path_look_write(path, real, sizeof real, &look);
 look_err = errno;
 ai_test_swap_after_look();
 if (looked == 0 && !ai_agent_judge_look(f, real, &where))
  return ai_agent_report_write_moved(f, path);
 if (looked != 0) where = wpe_ai_scope_judge(f, path, WPE_SCOPE_WRITE, NULL, 0);
 if (looked == 0) window = wpe_ai_window_file_state(f, real, &look);
 if (looked == 0 && ai_agent_sign_content(f, real, &look, contentp) != 0)
  return ai_tool_error_alloc(AI_WRITE_SIGN_NO_MEMORY);
 content = *contentp;
 replaced = window != WPE_AI_WINDOW_FILE_UNCHANGED;
 refused = replaced && !wpe_write_replacement_may_be_asked(real);
 if (refused) window = WPE_AI_WINDOW_FILE_UNCHANGED;   /* a refused replacement is never asked about */
 replaced = replaced && !refused;
 boxed = replaced && e_ai_policy == WPE_AI_POLICY_ASK;     /* the diff box asked it */
 if (refused && e_ai_policy == WPE_AI_POLICY_ASK) allow = 1;   /* no box: the owner's sentence follows */
 else allow = ai_agent_decide_write(op, where, path, content, &look, window);
 if (!allow) return ai_agent_deny(f, tool, path);
 if (looked != 0) return ai_agent_report_write_unlooked(f, path, look_err);
 put = ai_agent_write_asking(f, path, real, content, &look, boxed,
                             refused && e_ai_policy == WPE_AI_POLICY_ASK, &o);
 if (put == AI_WRITE_DECLINED) return ai_agent_deny(f, tool, path);
 if (put == AI_WRITE_CHANGED) return ai_agent_report_write_changed(f, path);
 if (put == AI_WRITE_STOPPED) return ai_agent_write_stopped(op, AI_TOOL_DOOR_STOPPED_RESULT);
 if (put != AI_WRITE_PUT) {
  if (wpe_ai_write_refused_words(real, &o, sentence, sizeof sentence) <= 0)
   ai_agent_write_failed_sentence(&o, sentence, sizeof sentence);
  return ai_agent_report_write_failed(f, path, sentence);
 }
 ai_linked_yes_refresh(op, &look, &o.written);
 result = ai_agent_written_result(f, &o);
 if (where == WPE_SCOPE_OUTSIDE) ai_agent_report_outside(f, path);
 *waits = ai_agent_show_written(op, f, path, result);
 if (*waits) return NULL;
 return result;
}

/**
 * ai_tool_body_content - The file content a write_file body carries.
 * @firstnl: the newline that ends the "TOOL write_file <path>" line.
 *
 * Every body line up to the "@@END" line is content, each with its newline,
 * the last one included: "hello" followed by a newline and the marker is the
 * six bytes "hello\n", so a text file the agent writes ends with a newline as
 * one saved by the editor does.  The cut used to stop before that newline,
 * and every agent-written file lacked its final newline unless the model left
 * a blank line before the marker.  CR bytes are kept, so CRLF content lands
 * verbatim.  A body that is only the marker is empty content; a body with no
 * marker is taken whole.
 * Return: the malloc'd content, NULL out of memory.
 */
static char *ai_tool_body_content(const char *firstnl)
{
 const char *body = firstnl + 1;
 const char *endm;
 size_t len;
 char *content;
 if (!strncmp(body, AI_TOOL_BODY_END_WORD, strlen(AI_TOOL_BODY_END_WORD)))
  len = 0;
 else {
  endm = strstr(body, AI_TOOL_BODY_END_LINE);
  if (endm) len = (size_t)(endm + 1 - body);       /* through the final newline */
  else len = strlen(body);
 }
 content = malloc(len + 1);
 if (!content) return NULL;
 memcpy(content, body, len);
 content[len] = '\0';
 return content;
}

/* The three marker lines of a SEARCH/REPLACE block. */
#define AI_SR_SEARCH  "<<<<<<< SEARCH"
#define AI_SR_DIVIDER "======="
#define AI_SR_REPLACE ">>>>>>> REPLACE"
/* How much of a SEARCH text the file does not hold the error quotes. */
#define AI_SR_SNIP_MAX 80
/* The reason when a copy of a block's text could not be made. */
#define AI_SR_NO_MEMORY "out of memory"

/* What ai_sr_parse_block found at the point it was given. */
enum ai_sr_parse { AI_SR_NO_MORE = 0, AI_SR_BLOCK = 1, AI_SR_MALFORMED = -1 };

/* One parsed block: its two texts as spans of the patch body, and where the
   next block may start. */
struct ai_sr_block {
 const char *search;
 size_t      sl;
 const char *replace;
 size_t      rl;
 const char *next;
};

/**
 * ai_sr_after_marker - The text that follows a marker line.
 * @marker: where the marker was found; @word: the marker's text.
 * Return: the byte after the marker and its newline, when it has one.
 */
static const char *ai_sr_after_marker(const char *marker, const char *word)
{
 const char *p = marker + strlen(word);
 if (*p == '\n') p++;
 return p;
}

/**
 * ai_sr_span_end - Where a block's text ends before the marker that closes it.
 * @start: the text's start; @marker: the closing marker.
 * Return: the marker, or the newline before it when the text has one, so the
 * line break that ends the block is not part of what is matched.
 */
static const char *ai_sr_span_end(const char *start, const char *marker)
{
 if (marker > start && marker[-1] == '\n') return marker - 1;
 return marker;
}

/**
 * ai_sr_malformed - Record why a block could not be read.
 * @err/@errn: where the reason goes; @why: the reason.
 * Return: AI_SR_MALFORMED, so the caller hands it back in one line.
 */
static enum ai_sr_parse ai_sr_malformed(char *err, size_t errn, const char *why)
{
 snprintf(err, errn, "%s", why);
 return AI_SR_MALFORMED;
}

/**
 * ai_sr_parse_block - Read the next SEARCH/REPLACE block of a patch body.
 * @p: where to look from; @stop: the "@@END" line, NULL when the body has
 * none; @b: receives the block; @err/@errn: the reason when it is malformed.
 *
 * A block cut short (no divider, no REPLACE line) is named for what it lacks,
 * so the model's retry can fix the block instead of guessing.
 * Return: AI_SR_BLOCK with @b filled, AI_SR_NO_MORE past the last block,
 * AI_SR_MALFORMED with @err set.
 */
static enum ai_sr_parse ai_sr_parse_block(const char *p, const char *stop,
                                          struct ai_sr_block *b, char *err, size_t errn)
{
 const char *sb = strstr(p, AI_SR_SEARCH), *mid, *re, *rend;
 if (!sb || (stop && sb >= stop)) return AI_SR_NO_MORE;
 sb = ai_sr_after_marker(sb, AI_SR_SEARCH);
 mid = strstr(sb, AI_SR_DIVIDER);
 if (!mid) return ai_sr_malformed(err, errn, "block missing the ======= divider");
 re = ai_sr_after_marker(mid, AI_SR_DIVIDER);
 rend = strstr(re, AI_SR_REPLACE);
 if (!rend) return ai_sr_malformed(err, errn, "block missing >>>>>>> REPLACE");
 b->search  = sb;
 b->sl      = (size_t)(ai_sr_span_end(sb, mid) - sb);
 b->replace = re;
 b->rl      = (size_t)(ai_sr_span_end(re, rend) - re);
 b->next    = rend + strlen(AI_SR_REPLACE);
 return AI_SR_BLOCK;
}

/**
 * ai_span_dup - A NUL-terminated copy of @len bytes of @s.
 * Return: the malloc'd copy, NULL out of memory.
 */
static char *ai_span_dup(const char *s, size_t len)
{
 char *out = malloc(len + 1);
 if (!out) return NULL;
 memcpy(out, s, len);
 out[len] = '\0';
 return out;
}

/**
 * ai_sr_missing - Record that the file does not hold a block's SEARCH text.
 * @search: the text; @sl: its length; @err/@errn: where the reason goes.
 *
 * The reason quotes the text's first line, cut short, so the model sees which
 * block missed and the user reading the pane sees what it looked for.
 * Return: NULL, so the caller hands back "no new text" in one line.
 */
static char *ai_sr_missing(const char *search, size_t sl, char *err, size_t errn)
{
 char snip[AI_SR_SNIP_MAX], *nlp;
 size_t k = sl;
 if (k > sizeof snip - 1) k = sizeof snip - 1;
 memcpy(snip, search, k);
 snip[k] = '\0';
 nlp = strchr(snip, '\n');
 if (nlp) *nlp = '\0';
 snprintf(err, errn, "SEARCH text not found: \"%s\"", snip);
 return NULL;
}

/**
 * ai_sr_splice - The file's text with one hit replaced.
 * @cur: the text; @hit: where the SEARCH text stands in it; @sl: its length;
 * @replace/@rl: the new text and its length.
 * Return: the malloc'd new text, NULL out of memory.
 */
static char *ai_sr_splice(const char *cur, const char *hit, size_t sl,
                          const char *replace, size_t rl)
{
 size_t pre = (size_t)(hit - cur), post = strlen(hit + sl);
 char *nc = malloc(pre + rl + post + 1);
 if (!nc) return NULL;
 memcpy(nc, cur, pre);
 memcpy(nc + pre, replace, rl);
 memcpy(nc + pre + rl, hit + sl, post);
 nc[pre + rl + post] = '\0';
 return nc;
}

/**
 * ai_sr_replace_first - Replace the first occurrence of a block's SEARCH text.
 * @cur: the file's text; @search/@replace: the block's texts, NUL-terminated;
 * @b: the block, for the lengths; @err/@errn: the reason on failure.
 *
 * An empty SEARCH text matches nothing, so a block that forgot its text is
 * an error and not an insertion at the file's start.
 * Return: the malloc'd new text, NULL with @err set.
 */
static char *ai_sr_replace_first(const char *cur, const char *search, const char *replace,
                                 const struct ai_sr_block *b, char *err, size_t errn)
{
 const char *hit = NULL;
 char *nc;
 if (b->sl) hit = strstr(cur, search);
 if (!hit) return ai_sr_missing(search, b->sl, err, errn);
 nc = ai_sr_splice(cur, hit, b->sl, replace, b->rl);
 if (!nc) snprintf(err, errn, "%s", AI_SR_NO_MEMORY);
 return nc;
}

/**
 * ai_sr_apply_block - Apply one parsed block to the file's text.
 * @cur: the text; @b: the block; @err/@errn: the reason on failure.
 * Return: the malloc'd new text, NULL with @err set.
 */
static char *ai_sr_apply_block(const char *cur, const struct ai_sr_block *b,
                               char *err, size_t errn)
{
 char *search = ai_span_dup(b->search, b->sl);
 char *replace = ai_span_dup(b->replace, b->rl);
 char *nc = NULL;
 if (search && replace) nc = ai_sr_replace_first(cur, search, replace, b, err, errn);
 else snprintf(err, errn, "%s", AI_SR_NO_MEMORY);
 free(search);
 free(replace);
 return nc;
}

/**
 * ai_sr_fail - Give up on a patch: drop the text so far and record the reason.
 * @cur: the text built so far, freed; @err/@errn: where the reason goes;
 * @why: the reason, or NULL when a helper already wrote it.
 * Return: 0, the patch's failure, so the caller hands it back in one line.
 */
static int ai_sr_fail(char *cur, char *err, size_t errn, const char *why)
{
 if (why) snprintf(err, errn, "%s", why);
 free(cur);
 return 0;
}

/**
 * ai_apply_search_replace - Apply SEARCH/REPLACE blocks to a file's text.
 * @old:  the current file content.
 * @body: the patch text after the TOOL line, up to a "@@END" line.
 * @out:  set to the malloc'd new content on success.
 * @err:  filled with a reason on failure.
 * Return: 1 on success, 0 on failure (unmatched search, malformed, no block).
 *
 * Each block is
 *     <<<<<<< SEARCH
 *     <exact lines to replace>
 *     =======
 *     <new lines>
 *     >>>>>>> REPLACE
 * and its SEARCH text must occur verbatim (the first match is replaced), so an
 * edit is precise and self-checking -- a mismatch returns an error the agent
 * loop hands back as "TOOL ERROR" for the model to retry, instead of silently
 * rewriting the wrong place.
 */
static int ai_apply_search_replace(const char *old, const char *body,
                                   char **out, char *err, size_t errn)
{
 const char *base = "";
 const char *p = body;
 const char *stop = strstr(body, AI_TOOL_BODY_END_LINE);
 struct ai_sr_block b;
 enum ai_sr_parse got;
 char *cur, *nc;
 int blocks = 0;

 if (old) base = old;
 cur = strdup(base);
 if (!cur) return ai_sr_fail(cur, err, errn, AI_SR_NO_MEMORY);
 for (;;) {
  got = ai_sr_parse_block(p, stop, &b, err, errn);
  if (got == AI_SR_NO_MORE) break;
  if (got == AI_SR_MALFORMED) return ai_sr_fail(cur, err, errn, NULL);
  nc = ai_sr_apply_block(cur, &b, err, errn);
  if (!nc) return ai_sr_fail(cur, err, errn, NULL);
  free(cur);
  cur = nc;
  p = b.next;
  blocks++;
 }
 if (!blocks) return ai_sr_fail(cur, err, errn, "no SEARCH/REPLACE block found");
 *out = cur;
 return 1;
}

/* The most text a fetched page becomes: enough to summarise, not enough to
   flood a model's window; the note that ends a page cut there. */
#define AI_HTML_TEXT_CAP 12000
#define AI_HTML_CUT_MARK "\n...(truncated)"
/* The opening tags whose whole body is dropped, and how far into either the
   scan for its closing tag starts (past "<style", the shorter). */
#define AI_HTML_SCRIPT_OPEN     "<script"
#define AI_HTML_SCRIPT_OPEN_LEN (sizeof AI_HTML_SCRIPT_OPEN - 1)
#define AI_HTML_STYLE_OPEN      "<style"
#define AI_HTML_STYLE_OPEN_LEN  (sizeof AI_HTML_STYLE_OPEN - 1)
#define AI_HTML_SCRIPT_CLOSE    "</script"
#define AI_HTML_STYLE_CLOSE     "</style"
/* The offsets, after '<', of the letters that tell script from style. */
#define AI_HTML_TAG_LETTER_1 1
#define AI_HTML_TAG_LETTER_3 3

/**
 * ai_html_skip_tag - Step past one tag.
 * @html: the page; @i: at the tag's '<'.
 * Return: the index after its '>', or the page's end.
 */
static size_t ai_html_skip_tag(const char *html, size_t i)
{
 while (html[i] && html[i] != '>') i++;
 if (html[i]) i++;
 return i;
}

/**
 * ai_html_is_script_or_style - Does a <script> or <style> element open here?
 * @html: the page; @i: at a '<'.
 * Return: 1 when it does, whatever the letters' case.
 */
static int ai_html_is_script_or_style(const char *html, size_t i)
{
 if (!strncasecmp(html + i, AI_HTML_SCRIPT_OPEN, AI_HTML_SCRIPT_OPEN_LEN)) return 1;
 if (!strncasecmp(html + i, AI_HTML_STYLE_OPEN, AI_HTML_STYLE_OPEN_LEN)) return 1;
 return 0;
}

/**
 * ai_html_close_tag - The closing tag of the element opening here.
 * @html: the page; @i: at the '<' of a script or style tag.
 * Return: "</script" when the letters after '<' spell script, "</style" otherwise.
 */
static const char *ai_html_close_tag(const char *html, size_t i)
{
 int s = html[i + AI_HTML_TAG_LETTER_1] == 's' || html[i + AI_HTML_TAG_LETTER_1] == 'S';
 int r = html[i + AI_HTML_TAG_LETTER_3] == 'r' || html[i + AI_HTML_TAG_LETTER_3] == 'R';
 if (s && r) return AI_HTML_SCRIPT_CLOSE;
 return AI_HTML_STYLE_CLOSE;
}

/**
 * ai_html_skip_element - Step past a <script> or <style> element, body and all.
 * @html: the page; @i: at its '<'.
 *
 * Code and style sheets are not what the model asked to read: dropping only
 * their tags would hand it the page's scripts as text.
 * Return: the index after the closing tag's '>', or the page's end.
 */
static size_t ai_html_skip_element(const char *html, size_t i)
{
 const char *close = ai_html_close_tag(html, i);
 size_t cl = strlen(close);
 i += AI_HTML_STYLE_OPEN_LEN;
 while (html[i] && strncasecmp(html + i, close, cl)) i++;
 return ai_html_skip_tag(html, i);
}

/**
 * ai_html_add_space - Keep the words of two neighbouring tags apart.
 * @out: the text so far; @o: its length, advanced when a blank is added.
 *
 * "<td>a</td><td>b</td>" reads "a b", not "ab"; no blank is added after a
 * line break or another blank, so the text does not fill with them.
 */
static void ai_html_add_space(char *out, size_t *o)
{
 if (*o == 0) return;
 if (out[*o - 1] == '\n' || out[*o - 1] == ' ') return;
 out[(*o)++] = ' ';
}

/**
 * ai_html_skip_markup - Drop the tag or element at @i, keeping the words apart.
 * @html: the page; @i: at a '<'; @out/@o: the text so far.
 * Return: the index of the next byte to read.
 */
static size_t ai_html_skip_markup(const char *html, size_t i, char *out, size_t *o)
{
 if (ai_html_is_script_or_style(html, i)) return ai_html_skip_element(html, i);
 i = ai_html_skip_tag(html, i);
 ai_html_add_space(out, o);
 return i;
}

/**
 * ai_html_decode_entity - Turn one of the common entities into its character.
 * @html: the page; @i: the index read next, advanced past the entity when
 * one is decoded; @out/@o: the text, extended by the character.
 *
 * The seven entities a page of prose uses most are decoded so the model
 * reads "&" and "<" rather than their encodings; any other entity, and any
 * other byte, is left to be copied as it is.
 * Return: 1 when an entity was decoded, 0 when the byte at @i is not one.
 */
static int ai_html_decode_entity(const char *html, size_t *i, char *out, size_t *o)
{
 static const struct { const char *e; char c; } ent[] = {
  {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'},
  {"&#39;", '\''}, {"&apos;", '\''}, {"&nbsp;", ' '}
 };
 int k;
 if (html[*i] != '&') return 0;
 for (k = 0; k < (int)(sizeof ent / sizeof ent[0]); k++) {
  size_t el = strlen(ent[k].e);
  if (strncmp(html + *i, ent[k].e, el)) continue;
  out[(*o)++] = ent[k].c;
  *i += el;
  return 1;
 }
 return 0;
}

/**
 * ai_html_mark_cut - End a page's text with the note that it was cut.
 * @out: the text; @o: its length; @room: the buffer's size.
 *
 * The model reads that the page went on, so it asks for the part it needs
 * instead of taking the first part for the whole.
 * Return: the text's new length (unchanged when the note does not fit).
 */
static size_t ai_html_mark_cut(char *out, size_t o, size_t room)
{
 size_t ml = strlen(AI_HTML_CUT_MARK);
 if (o + ml >= room) return o;
 memcpy(out + o, AI_HTML_CUT_MARK, ml);
 return o + ml;
}

/**
 * ai_html_to_text - Reduce a fetched page to readable text for the model.
 * @html: the page's bytes.
 *
 * Drops script and style bodies and every tag, decodes the common entities
 * and caps the length, so a page reads as text, not markup, and does not
 * flood the model's window.  Not a real parser: just enough for prose.
 * Return: the malloc'd text (the caller frees), NULL out of memory.
 */
static char *ai_html_to_text(const char *html)
{
 size_t n = html ? strlen(html) : 0, o = 0, i = 0;
 char *out = malloc(n + 1);
 if (!out) return NULL;
 while (html[i] && o < AI_HTML_TEXT_CAP) {
  if (html[i] == '<') i = ai_html_skip_markup(html, i, out, &o);
  else if (!ai_html_decode_entity(html, &i, out, &o)) out[o++] = html[i++];
 }
 if (o >= AI_HTML_TEXT_CAP) o = ai_html_mark_cut(out, o, n + 1);
 out[o] = '\0';
 return out;
}

/* A percent-escape is three bytes; a byte is written only when it and the
   NUL after it fit. */
#define AI_URL_ESCAPE_LEN 3
#define AI_URL_HEX_SHIFT  4
#define AI_URL_HEX_MASK   15

/**
 * ai_url_unreserved - May this byte stand in a URL as it is?
 * @c: the byte.
 * Return: 1 for the RFC 3986 unreserved set: letters, digits, "-", "_", ".", "~".
 */
static int ai_url_unreserved(unsigned char c)
{
 if (c >= 'A' && c <= 'Z') return 1;
 if (c >= 'a' && c <= 'z') return 1;
 if (c >= '0' && c <= '9') return 1;
 return c == '-' || c == '_' || c == '.' || c == '~';
}

/**
 * ai_url_encode - Percent-encode a query for a URL.
 * @s: the query as the model wrote it; @out/@outsz: receives the encoding.
 *
 * Every byte outside the unreserved set is escaped, so a query with blanks,
 * quotes or an ampersand reaches the search engine as the query and not as
 * extra parameters.  A query too long for the room is cut at a whole escape.
 */
static void ai_url_encode(const char *s, char *out, size_t outsz)
{
 static const char hex[] = "0123456789ABCDEF";
 size_t o = 0;
 for (; s && *s && o + AI_URL_ESCAPE_LEN + 1 < outsz; s++) {
  unsigned char c = (unsigned char)*s;
  if (ai_url_unreserved(c)) {
   out[o++] = (char)c;
   continue;
  }
  out[o++] = '%';
  out[o++] = hex[c >> AI_URL_HEX_SHIFT];
  out[o++] = hex[c & AI_URL_HEX_MASK];
 }
 out[o] = '\0';
}

/* Build the search URL from the template: the first "%s" is replaced with the
 * (already-encoded) query; a template with no "%s" gets the query appended.  The
 * template is passed as DATA (a %-arg), so a stray % in it is never a format. */
static void ai_search_url_build(const char *tmpl, const char *q, char *out, size_t outsz)
{
 const char *pct = strstr(tmpl, "%s");
 if (pct)
  snprintf(out, outsz, "%.*s%s%s", (int)(pct - tmpl), tmpl, q, pct + 2);
 else
  snprintf(out, outsz, "%s%s", tmpl, q);
}

/* The most of a page the web tools read before reducing it to text. */
#define AI_WEB_FETCH_MAX 65536
/* Room a fetch's error line adds to the fetcher's reason for the head. */
#define AI_FETCH_ERROR_ROOM 20
/* Room for the fetcher's reason, and for the encoded query and the URL
   built around it. */
#define AI_FETCH_REASON_MAX 200
#define AI_URL_QUERY_MAX    1024
#define AI_URL_MAX          1400
/* Where a search goes when AISearchURL is not set: a keyless engine. */
#define AI_SEARCH_URL_DEFAULT "https://lite.duckduckgo.com/lite/?q=%s"

/**
 * ai_tool_error_alloc - The "TOOL ERROR: <reason>" result the model reads.
 * @reason: why the tool could not do what was asked.
 * Return: the malloc'd result, NULL out of memory.
 */
static char *ai_tool_error_alloc(const char *reason)
{
 size_t n = sizeof AI_TOOL_ERROR_HEAD + strlen(reason);
 char *out = malloc(n);
 if (out) snprintf(out, n, AI_TOOL_ERROR_HEAD "%s", reason);
 return out;
}

/**
 * ai_git_refusal_tag - The short reason in the trace for a refusal of git work.
 * @line: one of the WPE_CONTAIN_*_REFUSAL sentences.
 */
static const char *ai_git_refusal_tag(const char *line)
{
 if (strcmp(line, WPE_CONTAIN_PARTIAL_REFUSAL) == 0)
  return "workspace too large to check";
 if (strcmp(line, WPE_CONTAIN_REFTABLE_REFUSAL) == 0)
  return "refs in reftable";
 return "outer repository";
}

/**
 * ai_agent_tool_run_command - Run the model's command, bounded in size and time.
 * @f: the window the pane belongs to; @arg: the command line, as the model wrote it.
 *
 * The dial decides first; a refusal is recorded by ai_agent_deny.  The pane
 * says the command is running before it starts, and when it outlives
 * AIToolTimeout the command is ended (SIGTERM, then SIGKILL after the grace),
 * the pane says so and the model reads "TOOL ERROR: timed out after N s".
 * The editor takes keys while it runs, and Esc ends the command with the
 * task, so a hung command costs the user nothing they did not choose.
 * @text: receives the malloc'd result when the step answered at once.
 * Return: AI_STEP_WAITS while it runs, or AI_STEP_RESULT with the denial or
 * the note the model reads.
 */
static enum ai_tool_step ai_agent_tool_run_command(FENSTER *f, const char *arg, char **text)
{
 const char *shown = arg;      /* the command as the user is asked about it, mark included */
 enum ai_tool_step step;
 int with_git = ai_tool_git_flag(&arg);
 const char *git_refusal = with_git ? wpe_contain_git_work_refusal(NULL) : NULL;
 char *refusal;

 if (git_refusal) {
  ai_pane(f, git_refusal, AI_ROLE_ERROR, 1);
  wpe_ai_trace("agent git work refused: %s", ai_git_refusal_tag(git_refusal));
  return ai_step_result(text, strdup(git_refusal));
 }
 if (!ai_agent_approve(f, shown, 1, AI_NOUN_COMMAND, &refusal))
  return ai_step_result(text, ai_agent_not_approved(f, AI_TOOL_RUN_COMMAND, shown, refusal));
 if (with_git) {
  wpe_ai_git_identity_hand(f);
  ai_agent_show_git_running(f, arg);
 } else {
  ai_agent_show_running(f, AI_TOOL_RUN_COMMAND);
 }
 step = ai_tool_command_start(arg, 1, with_git, text);
 ai_contain_link_once(f);      /* the command's view is made: what it left out of the PATH links */
 return step;
}

/* ---- the web page or the command a tool step waits for ---------------------
 * A web tool's page is read on the editor's loop, and a tool's command runs
 * there: the tool step answers AI_STEP_WAITS, the task keeps its place, the
 * editor takes keys, and the continuation hands the model its result and
 * starts the next turn.  Esc, or the window closing, ends the task, and
 * ai_op_detach gives the page up, or ends the command, with it.  One task
 * runs at a time, so one page or one command is awaited at a time. */

/* What the model reads for a command the editor could not start. */
#define AI_TOOL_NOT_STARTED_RESULT "(could not run command)"
/* What the model reads when the check of the index before the command ran out of time, and what the pane
   says when Esc stopped that check. */
#define AI_TOOL_LOOK_LATE_RESULT "TOOL ERROR: not started: the check of the index before the command did not answer in time"
#define AI_TOOL_LOOK_STOPPED_RESULT "TOOL ERROR: not started: stopped by the user"
#define AI_TOOL_LOOK_STOPPED_LINE "[agent] stopped while the index was checked before the command; the command was not started"
/** What the pane says when Esc stopped the wait for the command the user had stopped before: not the index check. */
#define AI_TOOL_LEASE_STOPPED_LINE "[agent] stopped while waiting for the stopped command; the command was not started"

/* Who is told when the page has come: the task, and how to go on with it. */
typedef void (*ai_page_done_fn)(ai_async_op *op, char *result,
                                const char *tool, const char *arg);

static struct {
 wpe_ai_fetch   *fetch;      /* out while a tool step waits for its page      */
 wpe_ai_capture *capture;    /* running while a tool step waits for its command */
 int             report_timeout; /* run_command: the pane says when it timed out or failed */
 int             with_git;   /* run_command: the command was marked as git work */
 ai_async_op    *op;         /* the task the page is for                       */
 ai_page_done_fn done;       /* how that task goes on                          */
 char           *tool, *arg; /* the request, for the sources line of a chat    */
 const char     *failed;     /* the words for a failure with no reason         */
 char           *note;       /* a line the command's output ends with, or NULL */
} g_ai_page;

/**
 * ai_page_set_note - Name a line the running command's output will end with.
 * @note: malloc'd, taken over, or NULL for none.
 *
 * A search says how many links it did not follow; the line is added when the
 * command is done, so it follows the output it is about.
 */
static void ai_page_set_note(char *note)
{
 free(g_ai_page.note);
 g_ai_page.note = note;
}

/**
 * ai_result_end_with - Add a line to the end of a tool's result.
 * @result: the result, malloc'd, taken over; @note: the line, malloc'd, taken over.
 * Return: the result with the line after it, or the result itself when
 * memory ran out.
 */
static char *ai_result_end_with(char *result, char *note)
{
 size_t rl, nl;
 char *joined;
 if (!note) return result;
 rl = result ? strlen(result) : 0;
 nl = strlen(note);
 joined = realloc(result, rl + nl + 2);
 if (!joined) { free(note); return result; }
 if (rl && joined[rl - 1] != '\n') joined[rl++] = '\n';
 memcpy(joined + rl, note, nl + 1);
 free(note);
 return joined;
}

/**
 * ai_say_watch_notes - Put the lines the watch set aside in the task's pane and the trace.
 * @op: the task the lines belong to; @notes: the lines, one per row (not changed).
 *
 * What the user gets: the reason a command was not started (its check was stopped or ran out of time) or what
 * the check after it found is read in the pane at once, not carried to some later result.
 */
static void ai_say_watch_notes(ai_async_op *op, const char *notes)
{
 char *line, *save = NULL, *copy = strdup(notes);

 for (line = copy ? strtok_r(copy, "\n", &save) : NULL; line; line = strtok_r(NULL, "\n", &save)) {
  if (op && e_window_is_open(op->cn, op->f))
   ai_pane(op->f, line, AI_ROLE_ERROR, 1);
  wpe_ai_trace("agent watch: %s", line);
 }
 free(copy);
}

/**
 * ai_result_with_watch_notes - Tell the user and the model what the watch
 * after the command set aside.
 * @op: the task the command belongs to; @result: the result, taken over.
 *
 * The user reads each line in the pane the moment the command ends, and the
 * model reads them after its result, so a repository or a link its command
 * made is never a silent thing.
 * Return: the result, with the lines after it when there are any.
 */
static char *ai_result_with_watch_notes(ai_async_op *op, char *result)
{
 char *notes = wpe_contain_notes_take();

 if (!notes)
  return result;
 ai_say_watch_notes(op, notes);
 return ai_result_end_with(result, notes);
}

/**
 * ai_page_owner - Say which task the next web tool's page is for.
 * @op: the task; @done: how it goes on; @tool, @arg: the request.
 *
 * Set by the agent and the chat just before they run a tool, so the web
 * functions they share need not know which of the two asked.  The request is
 * kept as two copies, so the line it came from may be freed at once.
 * Return: 1 when the task is named; 0 when memory ran out for the copies, in
 * which case no task is named and the caller answers the model with
 * ai_page_no_memory instead of running the tool (the user reads a refusal,
 * not a source line that is missing or a crash on a missing name).
 */
static int ai_page_owner(ai_async_op *op, ai_page_done_fn done,
                         const char *tool, const char *arg)
{
 char *tool_copy = strdup(tool ? tool : "");
 char *arg_copy = strdup(arg ? arg : "");
 if (!tool_copy || !arg_copy) {
  free(tool_copy);
  free(arg_copy);
  ai_page_forget();
  return 0;
 }
 free(g_ai_page.tool);
 free(g_ai_page.arg);
 g_ai_page.op = op;
 g_ai_page.done = done;
 g_ai_page.tool = tool_copy;
 g_ai_page.arg = arg_copy;
 return 1;
}

/**
 * ai_page_no_memory - The result a tool is answered with when the editor
 * could not keep its request.
 *
 * The model reads one TOOL ERROR line and may send the line again; nothing
 * ran, so nothing is half done.
 * Return: the malloc'd result (NULL when even that could not be made).
 */
static char *ai_page_no_memory(void)
{
 return ai_tool_error_alloc(AI_PAGE_NO_MEMORY);
}

/**
 * ai_page_forget - The page is no longer awaited: drop what was kept for it.
 */
static void ai_page_forget(void)
{
 g_ai_page.fetch = NULL;
 g_ai_page.capture = NULL;
 g_ai_page.report_timeout = 0;
 g_ai_page.op = NULL;
 g_ai_page.done = NULL;
 free(g_ai_page.tool);
 free(g_ai_page.arg);
 g_ai_page.tool = g_ai_page.arg = NULL;
 ai_page_set_note(NULL);
}

/**
 * ai_page_drop_for - The task is ending: give its page up.
 * @op: the task being detached.
 *
 * Esc, a closed window or the task's own end: the fetch is cancelled, or the
 * command ended, so a result can never reach a task that is gone and no
 * command the task started outlives it.
 */
static void ai_page_drop_for(ai_async_op *op)
{
 if (ai_hook_drop_for_op(op)) {
  if (g_ai_page.op == op)
   ai_page_forget();
  return;
 }
 if (g_ai_page.op != op)
  return;
 if (!g_ai_page.fetch && !g_ai_page.capture)
  return;
 if (g_ai_page.fetch) {
  wpe_ai_web_fetch_cancel(g_ai_page.fetch);
  wpe_ai_trace("web page given up");
 }
 if (g_ai_page.capture)
  wpe_ai_capture_cancel(g_ai_page.capture);
 ai_page_forget();
}

/**
 * ai_tool_error_reason - The "TOOL ERROR: <reason>" result for a page that
 * did not come.
 * @why: the fetcher's reason, or NULL / ""; @failed: the words without one.
 * Return: the malloc'd result, or NULL out of memory.
 */
static char *ai_tool_error_reason(const char *why, const char *failed)
{
 size_t n;
 char *result;
 if (!why || !why[0]) why = failed;
 n = strlen(why) + AI_FETCH_ERROR_ROOM;
 result = malloc(n);
 if (result) snprintf(result, n, AI_TOOL_ERROR_HEAD "%s", why);
 return result;
}

/**
 * ai_page_fetched - The page came, or did not: give the task its result.
 * @page: the body, malloc'd, or NULL; @why: the reason when NULL; @ud: unused.
 *
 * The body is reduced to text so the model reads content, not markup; a
 * failure becomes a TOOL ERROR line the model can read and act on.
 */
static void ai_page_fetched(char *page, const char *why, void *ud)
{
 ai_async_op *op = g_ai_page.op;
 ai_page_done_fn done = g_ai_page.done;
 char *tool = g_ai_page.tool, *arg = g_ai_page.arg;
 char *result;
 (void)ud;
 if (page)
  result = ai_html_to_text(page);
 else
  result = ai_tool_error_reason(why, g_ai_page.failed);
 free(page);
 g_ai_page.tool = g_ai_page.arg = NULL;
 ai_page_forget();
 wpe_ai_trace("web page read");
 if (done && op)
  done(op, result, tool, arg);
 else
  free(result);
 free(tool);
 free(arg);
}

/* What a command is told when git tried to write the repository and the
   sandbox said no (design 1.4).  The first line names the flag; the second is
   for the places no flag opens, and says not to retry. */
#define AI_GIT_BLOCKED_FLAG \
 "[AI] blocked by the sandbox: git cannot write the repository in a command that is not marked as git work. " \
 "Run it again with with_git (start the command with [git])."
#define AI_GIT_BLOCKED_NAME \
 "[AI] blocked by the sandbox: git's config, hooks and info folders stay read-only even for git work. " \
 "Change them with the edit tool, which asks the user, and do not retry this command."

/** The words in a failed git's output that say a write into the repository was refused. */
static const char *const ai_git_blocked_words[] = {
 "Unable to create", "could not lock config file", "could not write config file", "cannot open '",
 "Read-only file system", "Device or resource busy", NULL
};
/** The folders of a git folder no flag opens: a refusal naming one gets the second line. */
static const char *const ai_git_protected_names[] = {
 ".git/config", ".git/hooks", ".git/info", ".git/modules", ".git/worktrees", ".git/commondir", NULL
};

/** ai_text_has_any - Does @text hold one of the NULL-terminated @words? */
static int ai_text_has_any(const char *text, const char *const *words)
{
 int i;

 for (i = 0; words[i]; i++)
  if (strstr(text, words[i]))
   return 1;
 return 0;
}

/**
 * ai_git_hint_line - Which line, if any, a failed command's output earns.
 * @output: what the command printed; @status: its exit status; @with_git: it was marked.
 * Return: AI_GIT_BLOCKED_NAME, AI_GIT_BLOCKED_FLAG, or NULL.
 *
 * What the user and the model get: a refusal that says what to do next
 * (the flag, or the edit tool) instead of git's bare "Read-only file system".
 * A refusal in config, hooks or info is told the second line with or
 * without the flag, so an unflagged `git config` is not sent to retry.
 */
static const char *ai_git_hint_line(const char *output, int status, int with_git)
{
 if (status == 0 || !output || !strstr(output, ".git") || !ai_text_has_any(output, ai_git_blocked_words))
  return NULL;
 if (ai_text_has_any(output, ai_git_protected_names))
  return AI_GIT_BLOCKED_NAME;
 return with_git ? NULL : AI_GIT_BLOCKED_FLAG;
}

/**
 * ai_result_with_git_hint - Add the refusal line to a command's result, and say it in the pane.
 * @op: the task; @result: the result, taken over; @status: the exit status; @with_git: the command was marked.
 * Return: the result, with the hint after it when one applies.
 */
static char *ai_result_with_git_hint(ai_async_op *op, char *result, int status, int with_git)
{
 const char *line = ai_git_hint_line(result, status, with_git);

 if (!line)
  return result;
 if (op && e_window_is_open(op->cn, op->f))
  ai_pane(op->f, line, AI_ROLE_ERROR, 0);
 wpe_ai_trace("agent git refusal: %s", line);
 return ai_result_end_with(result, strdup(line));
}

/**
 * ai_page_forget_for - The task's wait is over without an answer: drop what
 * was kept for it.
 * @op: the task; nothing is dropped when another task owns the page.
 */
static void ai_page_forget_for(ai_async_op *op)
{
 if (g_ai_page.op == op)
  ai_page_forget();
}

/**
 * ai_page_answer - A tool step that waited has its result: go on with the task.
 * @op: the task the step belongs to; @result: what the model reads, taken over.
 *
 * Used by the edit hook after an agent's write, which waits on the loop like a
 * command but is not one of the page owner's commands.  A task that is no
 * longer the page's owner is gone, and the result is dropped.
 */
static void ai_page_answer(ai_async_op *op, char *result)
{
 ai_page_done_fn done = g_ai_page.done;
 char *tool = g_ai_page.tool, *arg = g_ai_page.arg;

 if (g_ai_page.op != op || !done) {
  free(result);
  return;
 }
 g_ai_page.tool = g_ai_page.arg = NULL;
 ai_page_forget();
 done(op, result, tool, arg);
 free(tool);
 free(arg);
}

/**
 * ai_page_command_done - The command a tool step waited for is done.
 * @result: what the model reads, malloc'd; @status: its exit status;
 * @timed_out: AIToolTimeout ended it; @ud: unused.
 *
 * The pane says a run_command that ran out of time was ended, as it always
 * has, and one that failed with its status and first words; the task then
 * goes on exactly as after a tool that answered at once.
 */
static void ai_page_command_done(char *result, int status, int timed_out, void *ud)
{
 ai_async_op *op = g_ai_page.op;
 ai_page_done_fn done = g_ai_page.done;
 char *tool = g_ai_page.tool, *arg = g_ai_page.arg;
 char *note = g_ai_page.note;
 int report = g_ai_page.report_timeout;
 int with_git = g_ai_page.with_git;
 char first[AI_TOOL_FAILED_LINE_MAX];

 (void)ud;
 g_ai_page.tool = g_ai_page.arg = NULL;
 g_ai_page.note = NULL;
 ai_page_forget();
 ai_agent_first_line(first, sizeof first, result);   /* the command's words, not a note added below */
 result = ai_result_end_with(result, note);
 result = ai_result_with_git_hint(op, result, status, with_git);
 result = ai_result_with_watch_notes(op, result);
 wpe_ai_trace("tool command read status=%d", status);
 if (timed_out && report && op && e_window_is_open(op->cn, op->f))
  ai_agent_report_timeout(op->f, tool, result);
 else if (report && status != AI_TOOL_STATUS_OK && op && e_window_is_open(op->cn, op->f))
  ai_agent_report_failed(op->f, tool, status, first);
 if (done && op)
  done(op, result, tool, arg);
 else
  free(result);
 free(tool);
 free(arg);
}

/**
 * ai_tool_command_stopped - The result of a command whose check before it was stopped: it never started, the task ends.
 * @text: receives the result the model would read.  Return: AI_STEP_RESULT.
 *
 * What the user gets: Esc in the box "checking the index before the command" ends the task the way Esc on a task
 * does ("[AI] cancelled"), with one line that says the command was not started.  The task is cancelled by its
 * driver once this step is over (ai_conv_end_if_stop_asked), never from inside the step.
 */
static enum ai_tool_step ai_tool_command_stopped(char **text)
{
 g_ai_page.op->stop_asked = 1;
 wpe_ai_trace("agent step stopped");
 if (wpe_contain_start_not_made() == WPE_CONTAIN_NOT_MADE_STOPPED)
  ai_pane(g_ai_page.op->f, AI_TOOL_LEASE_STOPPED_LINE, AI_ROLE_MACHINERY, 0);
 else
  ai_pane(g_ai_page.op->f, AI_TOOL_LOOK_STOPPED_LINE, AI_ROLE_MACHINERY, 0);
 return ai_step_result(text, strdup(AI_TOOL_LOOK_STOPPED_RESULT));
}

/** What the pane says of a git command that could not start for a reason no other line gave. */
#define AI_GIT_NOT_STARTED_LINE \
 "[AI] git work was not started: another command that writes git's data is still running, or the command could not start."

/**
 * ai_tool_command_not_started - The result of a command that could not start and whose reason nothing said yet.
 * @text: receives the result.  Return: AI_STEP_RESULT.
 *
 * What the user gets: a git command that did not start because Esc, the limit or a refusal ended it has been
 * told why by that line alone; only a start that failed without a reason of its own gets the general
 * sentence about git's data being busy, once.
 */
static enum ai_tool_step ai_tool_command_not_started(char **text)
{
 if (g_ai_page.op && g_ai_page.with_git)
  ai_pane(g_ai_page.op->f, AI_GIT_NOT_STARTED_LINE, AI_ROLE_ERROR, 1);
 return ai_step_result(text, strdup(AI_TOOL_NOT_STARTED_RESULT));
}

/**
 * ai_tool_command_refused - The result of a command that could not start, from why it did not.
 * @text: receives the result.  Return: AI_STEP_RESULT.
 *
 * What the user gets: a check before the command that ran out of time tells the model so and the task goes on
 * (it may ask again); Esc in that check ends the task; any other reason is the old "could not run command".
 */
static enum ai_tool_step ai_tool_command_refused(char **text)
{
 int why = wpe_ai_capture_start_errno();
 char *notes = wpe_contain_notes_take();       /* the layer's own reason: said now, as no end will carry it */
 char refusal[WPE_CONTAIN_NOTE_MAX];

 if (notes) {
  ai_say_watch_notes(g_ai_page.op, notes);
  free(notes);
 }
 if (why == ECANCELED) return ai_tool_command_stopped(text);
 if (why == ETIMEDOUT) return ai_step_result(text, strdup(AI_TOOL_LOOK_LATE_RESULT));
 if (wpe_contain_start_refusal(refusal, sizeof refusal)) {
  ai_say_watch_notes(g_ai_page.op, refusal);      /* the key, the folder and the reason, for the user and the model */
  return ai_step_result(text, strdup(refusal));
 }
 return ai_tool_command_not_started(text);
}

/**
 * ai_tool_command_start - Start a tool's command on the loop for the task
 * ai_page_owner named.
 * @cmd: the command line; @report_timeout: the pane says when it times out
 * or ends with a status other than 0 (a search that finds nothing is not told);
 * @with_git: the command is git work, so git may write its own data.
 *
 * @text: receives the note when the command could not be started.
 * Return: AI_STEP_WAITS while it runs, or AI_STEP_RESULT with the malloc'd
 * note the model reads when it could not be started (no task to go on with,
 * no room to run it).
 */
static enum ai_tool_step ai_tool_command_start(const char *cmd, int report_timeout,
                                               int with_git, char **text)
{
 if (!g_ai_page.op)
  return ai_step_result(text, strdup(AI_TOOL_NOT_STARTED_RESULT));
 g_ai_page.report_timeout = report_timeout;
 g_ai_page.with_git = with_git;
 g_ai_page.capture = wpe_ai_capture_start_tool(cmd, e_ai_tool_timeout, with_git,
                                               ai_page_command_done, NULL);
 if (g_ai_page.capture)
  return ai_step_waits(text);
 return ai_tool_command_refused(text);
}

/**
 * ai_agent_fetch_as_text - Start reading a page for the model.
 * @url: what to fetch; @failed: the words for a failure with no reason.
 * @text: receives the TOOL ERROR result when the fetch could not begin.
 *
 * Return: AI_STEP_WAITS while the page is read on the loop, or
 * AI_STEP_RESULT with the malloc'd TOOL ERROR result.
 */
static enum ai_tool_step ai_agent_fetch_as_text(const char *url, const char *failed,
                                                char **text)
{
 char werr[AI_FETCH_REASON_MAX];
 werr[0] = '\0';
 g_ai_page.failed = failed;
 g_ai_page.fetch = wpe_ai_web_fetch_start(url, AI_WEB_FETCH_MAX, ai_page_fetched, NULL,
                                          werr, sizeof werr);
 if (g_ai_page.fetch)
  return ai_step_waits(text);
 return ai_step_result(text, ai_tool_error_reason(werr, failed));
}

/**
 * ai_search_url_template - The search URL the user configured, or the default.
 * Return: the template, with "%s" where the query goes.
 */
static const char *ai_search_url_template(void)
{
 if (e_ai_search_url && *e_ai_search_url) return e_ai_search_url;
 return AI_SEARCH_URL_DEFAULT;
}

/* The web switch's side of the two web tools, defined with the chat's below. */
static int ai_web_is_off(void);
static char *ai_agent_refuse_web(FENSTER *f, const char *tool, const char *arg);
static void ai_agent_note_search_engine(FENSTER *f, const char *surl);
static void ai_url_host(const char *url, char *out, size_t n);

/* The question that follows text the assistant read: which host, what was read before, what y allows. */
#define AI_TAINT_QUESTION_FMT \
  "contact %s after reading %s (text it read may have asked for this); " \
  "y allows this host for the rest of the run: %s %s"
/* What the pane says when the question could not be built. */
#define AI_TAINT_NO_MEMORY "out of memory: the question about reaching a host could not be built; it was not asked"

/**
 * ai_taint_gate - Before the outward leg opens after text was read: ask once per host.
 * @f: the window the pane belongs to; @tool/@arg: the web tool and its URL or query;
 * @host: the host the request reaches; @refusal: receives what the model reads when the user said no
 * (or the question could not be put), else NULL.
 *
 * What the user gets: once the assistant has read a file or a page, a fetch or search he did not type
 * asks, even at auto, naming the host and what was read before, and a y covers that host for the rest of
 * the run.  A run that read nothing, a request the user typed and a host he allowed pass untouched.
 * Return: 1 to go on, 0 when the request must not run.
 */
static int ai_taint_gate(FENSTER *f, const char *tool, const char *arg, const char *host, char **refusal)
{
 char *what;
 int ok;
 if (refusal) *refusal = NULL;
 if (!wpe_ai_taint_asks(arg, host)) return 1;
 what = wpe_fmt_dup(AI_TAINT_QUESTION_FMT, host, wpe_ai_taint_source(), tool, arg);
 if (!what) {
  ai_approval_refuse(f, AI_TAINT_NO_MEMORY, refusal);
  return 0;
 }
 wpe_ai_trace("taint asks %s after %s", host, wpe_ai_taint_source());
 ok = ai_approval_ask_text(f, what, AI_NOUN_REQUEST, refusal);
 free(what);
 if (ok) wpe_ai_taint_allow(host);
 return ok;
}

/** ai_taint_note_file - A file or a folder's text was read: from here on the outward leg asks.  @path: what was named. */
static void ai_taint_note_file(const char *path)
{
 char source[WPE_AI_TAINT_SOURCE_MAX];
 (void)WPE_FMT_SHOWN(source, "file %s", path);
 wpe_ai_taint_read(source);
}

/** ai_taint_note_web - A page of @host is about to be read: its text counts as read too. */
static void ai_taint_note_web(const char *host)
{
 char source[WPE_AI_TAINT_SOURCE_MAX];
 (void)WPE_FMT_SHOWN(source, "web %s", host);
 wpe_ai_taint_read(source);
}

/**
 * ai_agent_tool_web_fetch - Read a web page for the model.
 * @f: the window the pane belongs to; @arg: the URL.
 *
 * Network egress, so it goes through the same approval as run_command, and the
 * pane says the fetch is running while the editor waits on it (the fetch has
 * its own time limit).  This is the built-in agent's only route onto the web,
 * for models that have no web tool of their own.
 * @text: receives the refusal, the denial or the TOOL ERROR the model reads
 * when the step answered at once.
 * Return: AI_STEP_WAITS while the page is read on the loop, else AI_STEP_RESULT.
 */
static enum ai_tool_step ai_agent_tool_web_fetch(FENSTER *f, const char *arg, char **text)
{
 char *refusal, host[WPE_AI_TAINT_HOST_MAX];
 if (ai_web_is_off())
  return ai_step_result(text, ai_agent_refuse_web(f, AI_TOOL_WEB_FETCH, arg));
 ai_url_host(arg, host, sizeof host);
 if (!ai_taint_gate(f, AI_TOOL_WEB_FETCH, arg, host, &refusal))
  return ai_step_result(text, ai_agent_not_approved(f, AI_TOOL_WEB_FETCH, arg, refusal));
 if (!ai_agent_approve(f, arg, 1, AI_NOUN_URL, &refusal))
  return ai_step_result(text, ai_agent_not_approved(f, AI_TOOL_WEB_FETCH, arg, refusal));
 ai_taint_note_web(host);
 ai_agent_show_running(f, AI_TOOL_WEB_FETCH);
 return ai_agent_fetch_as_text(arg, "fetch failed", text);
}

/**
 * ai_search_url_for_query - The URL a search for @arg goes to.
 * @arg: the query as the model wrote it; @out: the URL; @n: its room.
 *
 * One place encodes the query into the configured template, so the agent's
 * search and the chat's sources line name the same address.
 */
static void ai_search_url_for_query(const char *arg, char *out, size_t n)
{
 char enc[AI_URL_QUERY_MAX];
 ai_url_encode(arg, enc, sizeof enc);
 ai_search_url_build(ai_search_url_template(), enc, out, n);
}

/**
 * ai_agent_tool_web_search - Search the web for the model.
 * @f: the window the pane belongs to; @arg: the query, as the model wrote it.
 *
 * Builds a query URL from the configurable template (AISearchURL, default a
 * keyless engine) and fetches it as text; the model reads the result links,
 * then web_fetch's the promising one.  Gated and announced like web_fetch.
 * @text: receives the refusal, the denial or the TOOL ERROR the model reads
 * when the step answered at once.
 * Return: AI_STEP_WAITS while the results page is read on the loop, else
 * AI_STEP_RESULT.
 */
static enum ai_tool_step ai_agent_tool_web_search(FENSTER *f, const char *arg, char **text)
{
 char surl[AI_URL_MAX], *refusal, host[WPE_AI_TAINT_HOST_MAX];
 if (ai_web_is_off())
  return ai_step_result(text, ai_agent_refuse_web(f, AI_TOOL_WEB_SEARCH, arg));
 ai_search_url_for_query(arg, surl, sizeof surl);
 ai_url_host(surl, host, sizeof host);
 if (!ai_taint_gate(f, AI_TOOL_WEB_SEARCH, arg, host, &refusal))
  return ai_step_result(text, ai_agent_not_approved(f, AI_TOOL_WEB_SEARCH, arg, refusal));
 if (!ai_agent_approve(f, arg, 1, AI_NOUN_QUERY, &refusal))
  return ai_step_result(text, ai_agent_not_approved(f, AI_TOOL_WEB_SEARCH, arg, refusal));
 ai_taint_note_web(host);
 ai_agent_note_search_engine(f, surl);
 ai_agent_show_running(f, AI_TOOL_WEB_SEARCH);
 return ai_agent_fetch_as_text(surl, "search failed", text);
}

/* ----- the chat's web tools, behind the web switch ------------------------
 * The chat runs the agent's two web functions as they are: the dial, the
 * approval line, the running line and the denial are the agent's.  What is
 * the chat's own is the switch's first-use notice, the refusal of a tool it
 * cannot run, and the sources line that ends an answer built from the web. */

/* The tools the chat offers the model, as the refusal names them. */
#define AI_CHAT_TOOLS_WORKSPACE "read_file, read_files, read_result, grep, grep_in, list_dir, glob"
#define AI_CHAT_TOOLS_WITH_WEB  AI_CHAT_TOOLS_WORKSPACE ", web_search, web_fetch"
/* The lead of a refused web tool's result, and the pane's reasons. */
#define AI_CHAT_REFUSED_WEB_OFF     "web access is off"
#define AI_CHAT_REFUSED_WEB_NOT_NOW "web access not enabled"
#define AI_CHAT_WHY_WEB_OFF     "web access is off (Options > AI turns it on)"
#define AI_CHAT_WHY_WEB_NOT_NOW "web access not enabled"
/* Room for a refusal's result and its pane line. */
#define AI_CHAT_REFUSAL_MAX 320
/* The line that ends an answer which read the web, and the glue between URLs. */
#define AI_SOURCES_HEAD "    sources: "
#define AI_SOURCES_SEP  ", "
/* First size of the sources buffer; it doubles when it fills. */
#define AI_SOURCES_FIRST 256
/* The notice's line that names the engine, with room for its host. */
#define AI_URL_HOST_MAX 200
/* The notice's attention line, and the pane line for "not now". */
#define AI_WEB_NOTICE_KEYS "Enter / y = enable web access      n / Esc = not now"
/* The notice's lines about the commands the assistant runs: what the switch opens for them, and what
   is in force for names (the box in Options > AI), so the line never says what was not asked for. */
#define AI_WEB_NOTICE_COMMANDS_1 "Commands the assistant runs can then reach the internet, and look names up"
#define AI_WEB_NOTICE_COMMANDS_LOOKUPS "through this machine's resolver; Options > AI turns the lookups off."
#define AI_WEB_NOTICE_COMMANDS_NO_LOOKUPS "through this machine's resolver once Options > AI turns the lookups on."
#define AI_WEB_NOT_NOW_LINE \
  "[AI] web access not enabled - the question is answered without it"

/* What the chat decided about reaching the web for this tool line. */
enum ai_web_answer { AI_WEB_ALLOWED = 0, AI_WEB_OFF, AI_WEB_NOT_NOW };

/**
 * ai_url_host - The host part of a URL, for a line that names where a request goes.
 * @url: the address; @out: the host (with its port, if any); @n: its room.
 *
 * The user reads "lite.duckduckgo.com", not a 200-byte query URL.
 */
static void ai_url_host(const char *url, char *out, size_t n)
{
 const char *p = strstr(url, "://");
 size_t l;
 if (p) p += 3; else p = url;
 l = strcspn(p, "/?#");
 if (l >= n) l = n - 1;
 memcpy(out, p, l);
 out[l] = '\0';
}

/**
 * ai_agent_note_search_engine - Name the engine a search goes to, before it goes.
 * @f: the window the pane belongs to; @surl: the query URL.
 *
 * The approval line shows the query; this line shows where it is sent, so
 * the transcript names both halves of what left the machine.
 */
static void ai_agent_note_search_engine(FENSTER *f, const char *surl)
{
 char host[AI_URL_HOST_MAX], line[AI_AGENT_PANE_LINE_MAX];
 ai_url_host(surl, host, sizeof host);
 snprintf(line, sizeof line, "[agent] search engine: %s", host);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
}

/**
 * ai_web_is_off - May the agent's web tools NOT run?
 *
 * Only an answered "on" opens the web.  The chat can ask its notice because a
 * question is waiting for an answer; an agent task runs on its own, and at the
 * `auto` dial nothing would ask, so an unanswered switch there would have let
 * the first task a user ever ran reach the network unasked.  Unanswered is
 * therefore treated as off, which is also what the manual promises, and the
 * refusal names Options > AI so the user knows where to say yes.
 * Return: 1 unless AIWeb is on.
 */
static int ai_web_is_off(void)
{
 return wpe_ai_web_state() != WPE_AI_WEB_ON;
}

/**
 * ai_agent_refuse_web - Refuse a web tool while the switch is off: model, pane, trace.
 * @f: the window the pane belongs to; @tool: the web tool; @arg: its argument.
 *
 * The pane names the switch, so a user who turned the web off in Options > AI
 * reads why the agent could not search, and the model reads an error it can
 * act on instead of a page.
 * Return: the malloc'd result the model reads.
 */
static char *ai_agent_refuse_web(FENSTER *f, const char *tool, const char *arg)
{
 char line[AI_AGENT_ARG_LINE_MAX];
 snprintf(line, sizeof line, "[agent] %s refused: %s: %s", tool, AI_CHAT_WHY_WEB_OFF, arg);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("agent web off %s %s", tool, arg);
 return ai_tool_error_alloc(AI_CHAT_WHY_WEB_OFF);
}

/**
 * ai_chat_tools_offered - The tools the chat may run, as the model is told them.
 * Return: the four workspace tools, plus the two web tools while the web is on.
 */
static const char *ai_chat_tools_offered(void)
{
 if (wpe_ai_web_state() == WPE_AI_WEB_ON) return AI_CHAT_TOOLS_WITH_WEB;
 return AI_CHAT_TOOLS_WORKSPACE;
}

/**
 * ai_chat_refuse_tool - Answer a tool line the chat cannot run: model, pane, trace.
 * @f: the window the pane belongs to; @tool: the tool the model named;
 * @lead: the result's first words; @why: the pane's reason.
 *
 * The painter has already shown the tool line as a dim status, so this is
 * the line the user reads: which tool was not run and why.  The model reads
 * the tools it may use instead, so the turn goes on to an answer.
 * Return: the malloc'd result the model reads.
 */
static char *ai_chat_refuse_tool(FENSTER *f, const char *tool, const char *lead,
                                 const char *why)
{
 char result[AI_CHAT_REFUSAL_MAX], line[AI_CHAT_REFUSAL_MAX];
 snprintf(result, sizeof result, "(%s: you may use %s; answer from what you have)",
          lead, ai_chat_tools_offered());
 snprintf(line, sizeof line, "[AI] %s was not run: %s; answering from what the chat has.",
          tool, why);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("chat tool refused %s: %s", tool, result);
 return strdup(result);
}

/**
 * ai_web_notice_commands - The first-use notice's two lines about the commands the assistant runs.
 * @f: the window whose pane shows them.
 *
 * What the user gets: before turning the web on they are told that commands can then reach the
 * internet and look names up through this machine's resolver, and where that is turned off; when the
 * lookups are already off they are told so, not that they are on.
 */
static void ai_web_notice_commands(FENSTER *f)
{
 const char *second = AI_WEB_NOTICE_COMMANDS_LOOKUPS;

 if (!wpe_contain_lookups())
  second = AI_WEB_NOTICE_COMMANDS_NO_LOOKUPS;
 ai_pane(f, AI_WEB_NOTICE_COMMANDS_1, AI_ROLE_MACHINERY, 1);
 ai_pane(f, second, AI_ROLE_MACHINERY, 1);
 wpe_ai_trace("web notice lookups=%s", wpe_contain_lookups_name(wpe_contain_lookups()));
}

/**
 * ai_web_notice - Ask once, at first need, whether the chat may reach the web.
 * @f: the window the pane belongs to.
 *
 * Shaped like the assistant's own first-use notice: plain lines saying what
 * leaves the machine (the query, to the engine set in Options > AI) and that
 * the model stays where it is, one attention line, a blocking read.  y or
 * Enter saves AIWeb : on at once, so a crash later cannot lose the answer;
 * n or Esc leaves the switch unanswered, so the question comes back at the
 * next need, and the permanent off lives in Options > AI, which the notice
 * names.  Any other key leaves the notice up.
 * Return: 1 when the web is now on, 0 for not now.
 */
static int ai_web_notice(FENSTER *f)
{
 char host[AI_URL_HOST_MAX], line[AI_CHAT_NOTE_MAX];
 WpeAsk ask = WPE_ASK("web-notice");
 ai_url_host(ai_search_url_template(), host, sizeof host);
 ai_pane(f, "Web access -- first use.  To answer this the assistant wants to search the",
         AI_ROLE_MACHINERY, 1);
 snprintf(line, sizeof line,
          "web.  Your query is sent to the search engine set in Options > AI (now %s)", host);
 ai_pane(f, line, AI_ROLE_MACHINERY, 1);
 ai_pane(f, "and the pages it picks are fetched from there; nothing else leaves this",
         AI_ROLE_MACHINERY, 1);
 ai_pane(f, "machine, and the model stays where it is -- local stays local.  Every search",
         AI_ROLE_MACHINERY, 1);
 ai_pane(f, "and every page is shown here, and Options > AI turns this off again.",
         AI_ROLE_MACHINERY, 1);
 ai_web_notice_commands(f);
 ai_pane_attn(f, AI_WEB_NOTICE_KEYS);
 wpe_ai_question_opens(f);
 ai_pane_ask_settle(f, &ask);
 for (;;) {
  int c = wpe_ai_question_key(&ask);
  if (c == WPE_ESC || e_toupper(c) == 'N') {
   ai_pane(f, AI_WEB_NOT_NOW_LINE, AI_ROLE_MACHINERY, 0);
   wpe_ai_trace("chat web access not enabled");
   return 0;
  }
  if (e_toupper(c) == 'Y' || c == WPE_CR || c == WPE_WR) {
   if (!wpe_ai_question_may_answer(c))
    continue;                      /* inside the second: "Press y again", still armed */
   e_ai_web = WPE_AI_WEB_ON;
   /* The user answered the question, so this is configuration from now on,
      even if XWPE_AI_WEB was what raised it this session. */
   wpe_ai_cfg_user_changed(WPE_AI_CFG_WEB);
   ai_persist_settings(f);
   wpe_ai_trace("chat web access enabled");
   return 1;
  }
  wpe_ai_question_not_mine(c);     /* none of its keys: he is typing */
 }
}

/**
 * ai_chat_web_answer - May this turn reach the web?
 * @s: the chat asking.
 *
 * On: yes.  Off: no.  Unanswered: the notice decides, and it is shown at
 * most once per question -- a model that keeps asking after a "not now"
 * reads the refusal again, it does not put the notice back on the screen.
 * Return: AI_WEB_ALLOWED, AI_WEB_OFF or AI_WEB_NOT_NOW.
 */
static enum ai_web_answer ai_chat_web_answer(ai_chat_session *s)
{
 int state = wpe_ai_web_state();
 if (state == WPE_AI_WEB_ON) return AI_WEB_ALLOWED;
 if (state == WPE_AI_WEB_OFF) return AI_WEB_OFF;
 if (s->web_declined) return AI_WEB_NOT_NOW;   /* asked once per question */
 if (ai_web_notice(s->ref)) return AI_WEB_ALLOWED;
 s->web_declined = 1;
 return AI_WEB_NOT_NOW;
}

/**
 * ai_chat_web_result_read - Did a web tool read what it was asked for?
 * @result: what the tool returned.
 *
 * A denial and a TOOL ERROR read nothing, so they name no source.
 * Return: 1 when the result is a page or search results.
 */
static int ai_chat_web_result_read(const char *result)
{
 if (!result) return 0;
 if (!strcmp(result, AI_TOOL_DENIED_RESULT)) return 0;
 if (!strncmp(result, AI_TOOL_ERROR_HEAD, AI_TOOL_ERROR_HEAD_LEN)) return 0;
 return 1;
}

/**
 * ai_chat_sources_append - Add a URL to this question's sources.
 * @s: the chat; @url: the address a web tool read.
 */
static void ai_chat_sources_append(ai_chat_session *s, const char *url)
{
 size_t ul = strlen(url), need = s->srclen + ul + sizeof AI_SOURCES_SEP;
 if (!ai_chat_buf_reserve(&s->sources, &s->srccap, need, AI_SOURCES_FIRST))
  return;
 if (s->srclen) {
  memcpy(s->sources + s->srclen, AI_SOURCES_SEP, sizeof AI_SOURCES_SEP - 1);
  s->srclen += sizeof AI_SOURCES_SEP - 1;
 }
 memcpy(s->sources + s->srclen, url, ul);
 s->srclen += ul;
 s->sources[s->srclen] = '\0';
}

/**
 * ai_chat_note_source - Remember the URL a web tool read, for the sources line.
 * @s: the chat; @tool/@arg: the web tool and its argument; @result: what it got.
 *
 * A search is remembered by the URL its query went to, a fetch by the page,
 * so the answer ends with every address it was built from.
 */
static void ai_chat_note_source(ai_chat_session *s, const char *tool, const char *arg,
                                const char *result)
{
 char url[AI_URL_MAX];
 if (!ai_chat_web_result_read(result)) return;
 if (!strcmp(tool, AI_TOOL_WEB_SEARCH))
  ai_search_url_for_query(arg, url, sizeof url);
 else
  snprintf(url, sizeof url, "%s", arg);
 ai_chat_sources_append(s, url);
}

/**
 * ai_chat_run_web_tool - Run a chat's web tool behind the switch and the dial.
 * @s: the chat; @tool: web_search or web_fetch; @arg: the query or the URL.
 *
 * The switch is asked first (its notice at first need), then the agent's
 * function approves through the dial, prints its lines and runs; a refusal
 * is answered aloud so the turn goes on.  A step that answered at once names
 * its source here; one that waits names it when its page has come
 * (ai_chat_page_done).
 * @text: receives the malloc'd result when the step answered at once.
 * Return: AI_STEP_WAITS while the page is read on the loop, else AI_STEP_RESULT.
 */
static void ai_chat_page_done(ai_async_op *op, char *result,
                              const char *tool, const char *arg);

static enum ai_tool_step ai_chat_run_web_tool(ai_chat_session *s, const char *tool,
                                              const char *arg, char **text)
{
 FENSTER *f = s->ref;
 enum ai_web_answer answer = ai_chat_web_answer(s);
 enum ai_tool_step step;
 if (answer == AI_WEB_OFF)
  return ai_step_result(text, ai_chat_refuse_tool(f, tool, AI_CHAT_REFUSED_WEB_OFF,
                                                  AI_CHAT_WHY_WEB_OFF));
 if (answer == AI_WEB_NOT_NOW)
  return ai_step_result(text, ai_chat_refuse_tool(f, tool, AI_CHAT_REFUSED_WEB_NOT_NOW,
                                                  AI_CHAT_WHY_WEB_NOT_NOW));
 if (!ai_page_owner(s->op, ai_chat_page_done, tool, arg))
  return ai_step_result(text, ai_page_no_memory());
 if (!strcmp(tool, AI_TOOL_WEB_SEARCH))
  step = ai_agent_tool_web_search(f, arg, text);
 else
  step = ai_agent_tool_web_fetch(f, arg, text);
 if (step == AI_STEP_RESULT)
  ai_chat_note_source(s, tool, arg, *text);
 return step;
}

/**
 * ai_chat_page_done - The page a chat's tool turn waited for has come.
 * @op: the chat's task; @result: what the model reads, taken over;
 * @tool, @arg: the request, for the sources line.
 *
 * The chat goes on exactly as after a tool that answered at once: the page
 * is named among the answer's sources and the next turn starts.
 */
static void ai_chat_page_done(ai_async_op *op, char *result,
                              const char *tool, const char *arg)
{
 ai_chat_session *s = op->ud;
 ai_chat_note_source(s, tool, arg, result);
 ai_chat_go_on_with_tool_result(s, result);
}

/**
 * ai_chat_command_done - The command a chat's tool turn waited for is done.
 * @op: the chat's task; @result: its output, taken over; @tool, @arg: unused
 * (a workspace tool is not a source of the answer).
 *
 * The chat goes on exactly as after a tool that answered at once.
 */
static void ai_chat_command_done(ai_async_op *op, char *result,
                                 const char *tool, const char *arg)
{
 (void)tool; (void)arg;
 ai_chat_go_on_with_tool_result(op->ud, result);
}

/**
 * ai_chat_show_sources - End an answer that read the web with the URLs it read.
 * @s: the chat, its answer painted.
 *
 * The user can check the answer against the pages it came from; a turn that
 * never reached the web ends as before.
 */
static void ai_chat_show_sources(ai_chat_session *s)
{
 char *line;
 size_t n;
 if (!s->sources || !s->srclen) return;
 if (!ai_pane_win(s->ref)) return;
 n = sizeof AI_SOURCES_HEAD + s->srclen;
 line = malloc(n);
 if (!line) return;
 snprintf(line, n, AI_SOURCES_HEAD "%s", s->sources);
 ai_pane(s->ref, line, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("chat sources %s", s->sources);
 free(line);
}

/* The line that ends a run: the model's answer or summary follows it. */
#define AI_DONE_MARKER     "DONE"
#define AI_DONE_MARKER_LEN (sizeof AI_DONE_MARKER - 1)
/* The pane line for a run that ended with nothing to say. */
#define AI_AGENT_DONE_LINE "[agent] done"
/* The most of a reasoning preamble the pane shows before a tool line. */
#define AI_AGENT_PREAMBLE_MAX 1024
/* Room for the reason a patch could not be applied. */
#define AI_PATCH_ERR_MAX 300
/* What the model reads for a patch it cannot make: no such file, no blocks. */
#define AI_PATCH_NO_FILE_RESULT   "TOOL ERROR: file not found (use write_file to create it)"
#define AI_PATCH_NO_BLOCKS_RESULT "TOOL ERROR: apply_patch needs SEARCH/REPLACE blocks"
/* What the user and the model read once the checklist is laid out, and what
   the model reads for a ticked step. */
#define AI_PLAN_LAID_OUT_LINE \
  "[plan] laid out - the checklist is in the Messages window (updates as steps finish)"
#define AI_PLAN_LAID_OUT_RESULT \
  "(plan shown -- now do the steps, one tool per turn, reporting each with TOOL step_done <task>)"
#define AI_PLAN_STEP_RESULT "(recorded)"

/* What the scan of a reply found: no protocol line, the DONE line, a TOOL line. */
enum ai_agent_marker { AI_MARK_NONE = 0, AI_MARK_DONE, AI_MARK_TOOL };

/**
 * ai_agent_marker_at - Which protocol line, if any, starts at @line.
 * @line: the start of a line of the reply.
 * Return: AI_MARK_TOOL, AI_MARK_DONE, or AI_MARK_NONE for prose.
 */
static enum ai_agent_marker ai_agent_marker_at(const char *line)
{
 if (wpe_tool_line_at(line)) return AI_MARK_TOOL;
 if (!strncmp(line, AI_DONE_MARKER, AI_DONE_MARKER_LEN)) return AI_MARK_DONE;
 return AI_MARK_NONE;
}

/**
 * ai_agent_find_marker - Find the reply's protocol line, past any reasoning preamble.
 * @reply: the model's reply; @kind: receives what was found.
 *
 * A tool-using model -- a local one especially -- often prefaces its action
 * with a sentence of reasoning ("let me read the files first..."); judging
 * only the reply's first line then mistakes the preamble for the final answer
 * and the tool call is never run.  The line starts are scanned instead.
 * Return: the start of the marker line, NULL (with @kind AI_MARK_NONE) when
 * the reply has none.
 */
static char *ai_agent_find_marker(char *reply, enum ai_agent_marker *kind)
{
 char *scan;
 for (scan = reply; scan; ) {
  *kind = ai_agent_marker_at(scan);
  if (*kind != AI_MARK_NONE) return scan;
  scan = strchr(scan, '\n');
  if (scan) scan++;
 }
 *kind = AI_MARK_NONE;
 return NULL;
}

/**
 * ai_agent_end_with_answer - Show the reply as the agent's answer: the run is over.
 * @f: the window the pane belongs to; @reply: the whole reply; @kind: whether
 * the model said DONE or simply wrote no marker.
 *
 * The whole reply is shown, not its first line: for a question task the
 * answer follows the DONE marker, and dropping it once left the user with
 * "DONE" and no answer.  An empty reply reads "[agent] done".
 * Return: 1, the loop's "finished".
 */
static int ai_agent_end_with_answer(FENSTER *f, const char *reply, enum ai_agent_marker kind)
{
 if (reply[0]) ai_pane_multiline(f, reply, AI_ROLE_ASSISTANT, 0);
 else ai_pane_multiline(f, AI_AGENT_DONE_LINE, AI_ROLE_ASSISTANT, 0);
 if (kind == AI_MARK_DONE) wpe_ai_trace("agent done");
 else wpe_ai_trace("agent answer (no marker)");
 return 1;
}

/**
 * ai_copy_bounded - Copy @len bytes into a buffer, cut to its room, NUL-terminated.
 * @dst/@cap: the buffer and its size; @src/@len: the bytes.
 */
static void ai_copy_bounded(char *dst, size_t cap, const char *src, size_t len)
{
 if (len >= cap) len = cap - 1;
 memcpy(dst, src, len);
 dst[len] = '\0';
}

/**
 * ai_agent_show_preamble - Show the reasoning the model wrote before its tool line.
 * @f: the window the pane belongs to; @reply: the reply; @act: where the
 * tool line starts in it.
 *
 * The thought is shown as the agent's own words, so the user reads why the
 * tool is being called and not only that it is; blank lines before the tool
 * line are not shown, and a thought longer than the room is cut.
 */
static void ai_agent_show_preamble(FENSTER *f, const char *reply, const char *act)
{
 char pre[AI_AGENT_PREAMBLE_MAX];
 size_t pl = (size_t)(act - reply);
 while (pl && (reply[pl-1] == '\n' || reply[pl-1] == ' ' || reply[pl-1] == '\t')) pl--;
 if (!pl) return;
 ai_copy_bounded(pre, sizeof pre, reply, pl);
 ai_pane_multiline(f, pre, AI_ROLE_ASSISTANT, 0);
}

/**
 * ai_agent_show_tool - Record the tool the model asked for: pane and trace.
 * @f: the window the pane belongs to; @tool/@arg: the request.
 *
 * Shown before any approval or run, so the pane carries the request even
 * when the user then denies it or the tool is unknown.
 */
static void ai_agent_show_tool(FENSTER *f, const char *tool, const char *arg)
{
 char line[AI_AGENT_PANE_LINE_MAX];
 snprintf(line, sizeof line, "[agent] %s %s", tool, arg);
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("agent tool=%s arg=%s", tool, arg);
}

/**
 * ai_agent_tool_write_file - Put the body of a write_file request through the write review.
 * @op: the running agent task; @path: the file; @firstnl: the newline that
 * ends the TOOL line, NULL when the request has no body.
 * @text: receives the malloc'd result when the step answered at once.
 * Return: AI_STEP_WAITS while the post-edit hook runs on the loop, else
 * AI_STEP_RESULT.
 */
static enum ai_tool_step ai_agent_tool_write_file(ai_async_op *op, const char *path,
                                                  const char *firstnl, char **text)
{
 char *content = NULL, *result;
 int waits;
 if (firstnl) content = ai_tool_body_content(firstnl);   /* final newline included */
 result = ai_agent_commit_write(op, AI_TOOL_WRITE_FILE, path, &content, &waits);
 free(content);
 if (waits) return ai_step_waits(text);
 return ai_step_result(text, result);
}

/**
 * ai_agent_apply_patch - Apply the model's SEARCH/REPLACE blocks to a file, through the write review.
 * @op: the running agent task; @path: the file; @firstnl: the newline that
 * ends the TOOL line, NULL when the request has no body.
 *
 * A precise edit: the blocks are applied to the file as it is now and the
 * result goes through the same review as write_file, so the user sees a diff
 * of only what changed.  A missing file, a missing body or an unmatched
 * SEARCH text is a TOOL ERROR the model reads and retries from, so a wrong
 * guess at the file's text never rewrites the wrong place.
 * Reading the file is a read like any other: a file outside the workspace
 * goes through the scope gate first (ai_scope_read_gate), at every dial, so
 * the model never learns whether an outside file exists, or what it holds,
 * before the user was asked.  The write review follows as for write_file.
 * @text: receives the malloc'd result when the step answered at once.
 * Return: AI_STEP_WAITS while the post-edit hook runs on the loop, else
 * AI_STEP_RESULT.
 */
static enum ai_tool_step ai_agent_apply_patch(ai_async_op *op, const char *path,
                                              const char *firstnl, char **text)
{
 char *old, *newc = NULL, *result, perr[AI_PATCH_ERR_MAX], real[WPE_PATH_SIZE];
 WpeReadOutcome o;
 int waits = 0;
 const char *place = ai_read_place(path, real, sizeof real);
 if (!ai_scope_read_gate(op->f, AI_TOOL_APPLY_PATCH, place, &result)) return ai_step_result(text, result);
 wpe_ai_test_swap_at(AI_TEST_SWAP_AFTER_READ_GATE);
 if (place == path) return ai_step_result(text, strdup(AI_PATCH_NO_FILE_RESULT));
 if (!ai_read_place_unmoved(op->f, real)) return ai_step_result(text, strdup(AI_TOOL_READ_MOVED_RESULT));
 old = wpe_path_read_judged(real, WPE_AI_BEFORE_IMAGE_MAX, WPE_READ_WHOLE_OR_REFUSE, NULL, &o);
 if (!old) return ai_step_result(text, ai_read_refusal_result(real, &o, AI_PATCH_NO_FILE_RESULT));
 if (!firstnl) result = strdup(AI_PATCH_NO_BLOCKS_RESULT);
 else if (!ai_apply_search_replace(old, firstnl + 1, &newc, perr, sizeof perr)) result = ai_tool_error_alloc(perr);
 else result = ai_agent_commit_write(op, AI_TOOL_APPLY_PATCH, path, &newc, &waits);
 free(old);
 free(newc);
 if (waits) return ai_step_waits(text);
 return ai_step_result(text, result);
}

/**
 * ai_agent_tool_plan - Lay out the model's checklist and tell both sides where it is.
 * @f: the window the pane belongs to; @firstnl: the newline that ends the
 * TOOL line, NULL when the request has no body (an empty plan).
 * Return: the malloc'd result that tells the model how to report each step.
 */
static char *ai_agent_tool_plan(FENSTER *f, const char *firstnl)
{
 if (firstnl) ai_todo_load(f, firstnl + 1);
 else ai_todo_load(f, "");
 ai_pane(f, AI_PLAN_LAID_OUT_LINE, AI_ROLE_MACHINERY, 0);
 return strdup(AI_PLAN_LAID_OUT_RESULT);
}

/**
 * ai_agent_tool_step_done - Tick a step of the checklist.
 * @f: the window the pane belongs to; @arg: the step's words.
 * Return: the malloc'd result the model reads.
 */
static char *ai_agent_tool_step_done(FENSTER *f, const char *arg)
{
 ai_plan_mark_done(f, arg);
 return strdup(AI_PLAN_STEP_RESULT);
}

/**
 * ai_agent_run_tool - Run the tool the model named, under the dial.
 * @op: the running agent task; @tool/@arg: the request; @firstnl: the
 * newline that ends the TOOL line, NULL when the request has no body.
 *
 * One place lists every tool the built-in agent has, so a reader finds in a
 * glance what the model may do and which of it asks: the read-only tools and
 * the checklist run unasked, the command and the web tools are gated as
 * commands, the two writes as writes.
 * @text: receives the malloc'd result when the step answered at once.
 * Return: AI_STEP_WAITS while a page or a command runs on the loop, else
 * AI_STEP_RESULT (@text may be NULL there: out of memory).
 */
static enum ai_tool_step ai_agent_run_tool(ai_async_op *op, const char *tool, const char *arg,
                                           const char *firstnl, char **text)
{
 FENSTER *f = op->f;
 if (ai_tool_is_shell_readonly(tool)) return ai_tool_run_readonly(f, AI_LEAD_AGENT, tool, arg, text);
 if (ai_tool_is_read(tool)) return ai_step_result(text, ai_tool_run_read(f, tool, arg));
 if (!strcmp(tool, AI_TOOL_RUN_COMMAND)) return ai_agent_tool_run_command(f, arg, text);
 if (!strcmp(tool, AI_TOOL_WEB_FETCH)) return ai_agent_tool_web_fetch(f, arg, text);
 if (!strcmp(tool, AI_TOOL_WEB_SEARCH)) return ai_agent_tool_web_search(f, arg, text);
 if (!strcmp(tool, AI_TOOL_WRITE_FILE)) return ai_agent_tool_write_file(op, arg, firstnl, text);
 if (!strcmp(tool, AI_TOOL_APPLY_PATCH)) return ai_agent_apply_patch(op, arg, firstnl, text);
 if (!strcmp(tool, AI_TOOL_PLAN)) return ai_step_result(text, ai_agent_tool_plan(f, firstnl));
 if (!strcmp(tool, AI_TOOL_STEP_DONE)) return ai_step_result(text, ai_agent_tool_step_done(f, arg));
 return ai_step_result(text, strdup(AI_TOOL_UNKNOWN_RESULT));
}

/**
 * ai_agent_feed_result - Hand a tool's result to the model as the next turn's input.
 * @op: the running agent task; @result: the malloc'd result, taken over (NULL
 * when none could be made).
 *
 * An empty result becomes an explicit note, so the model learns that
 * nothing matched instead of reading a broken tool and stalling.  When even
 * the note cannot be made the run goes on without a new turn line instead of
 * ending the editor.  The plan's study turns feed their results here too.
 */
static void ai_agent_feed_result(ai_async_op *op, char *result)
{
 char *tr;
 result = ai_tool_result_nonempty(result);
 tr = ai_step_turn_text(AI_TOOL_RESULT_HEAD, result);
 if (tr) ai_ml_add(&op->ml, "user", tr);
 free(tr);
 free(result);
}

/**
 * ai_agent_process - One agent turn: read the reply, run its tool, feed the result back.
 * @op: the running agent task; @reply: the model's reply, writable.
 *
 * The reply is the agent's answer when it carries no tool line; otherwise
 * the reasoning before the tool line is shown, the tool is run under the
 * dial and its result becomes the next turn.  Runs from the conversation
 * driver with the spinner paused, so an approval question can wait for keys.
 * Return: 1 when the agent is done, 0 to keep going, AI_PROCESS_WAITS when
 * the tool's page is read on the loop (ai_run_page_done goes on then).
 */
static void ai_run_page_done(ai_async_op *op, char *result,
                               const char *tool, const char *arg);
static int ai_agent_refuse_line(ai_async_op *op, const char *act, const WpeToolLine *tl,
                                enum wpe_tool_take how);
static int ai_agent_run_line(ai_async_op *op, WpeToolLine *tl);

static int ai_agent_process(ai_async_op *op, char *reply)
{
 FENSTER *f = op->f;
 enum ai_agent_marker kind;
 char *act;
 WpeToolLine tl;
 enum wpe_tool_take how;

 if (!e_window_is_open(op->cn, f)) return 1;
 act = ai_agent_find_marker(reply, &kind);
 if (kind != AI_MARK_TOOL) return ai_agent_end_with_answer(f, reply, kind);
 if (act > reply) ai_agent_show_preamble(f, reply, act);
 how = wpe_tool_line_take(act, &tl);
 if (how != WPE_TOOL_TAKE_WHOLE)
  return ai_agent_refuse_line(op, act, &tl, how);
 return ai_agent_run_line(op, &tl);
}

/**
 * ai_agent_refuse_line - A tool line that was not taken whole: say so, run nothing, go on.
 * @op: the agent task; @act: the line in the reply; @tl: the failed take;
 * @how: why.
 *
 * The pane and the model each get one sentence with the size and the bound,
 * and the run goes on, so the model can send a shorter line or write the
 * script to a file.
 * Return: 0, the loop's "keep going".
 */
static int ai_agent_refuse_line(ai_async_op *op, const char *act, const WpeToolLine *tl,
                                enum wpe_tool_take how)
{
 ai_agent_feed_result(op, ai_line_refuse(op->f, AI_LEAD_AGENT, act, tl, how,
                                         AI_TOOL_LINE_HINT_AGENT));
 return 0;
}

/* Room for the pane line that says a repeated read was not run, and for the
   line that says the run was stopped. */
#define AI_LOOP_LINE_MAX (AI_AGENT_PANE_LINE_MAX + 96)
/* Room for the result that tells the model a read was not run again. */
#define AI_LOOP_SKIP_RESULT_MAX 160

/**
 * ai_run_loop_kind - What a tool does to the workspace, for the loop detector.
 * @tool: the name after "TOOL ".
 * Return: the kind: files read, web read, write, command, or neither.
 */
static enum wpe_ai_loop_kind ai_run_loop_kind(const char *tool)
{
 if (ai_tool_is_shell_readonly(tool) || ai_tool_is_read(tool)) return WPE_AI_LOOP_LOOK;
 if (!strcmp(tool, AI_TOOL_WEB_FETCH) || !strcmp(tool, AI_TOOL_WEB_SEARCH)) return WPE_AI_LOOP_WEB;
 if (!strcmp(tool, AI_TOOL_WRITE_FILE) || !strcmp(tool, AI_TOOL_APPLY_PATCH)) return WPE_AI_LOOP_WRITE;
 if (!strcmp(tool, AI_TOOL_RUN_COMMAND)) return WPE_AI_LOOP_COMMAND;
 return WPE_AI_LOOP_OTHER;
}

/**
 * ai_agent_append_note - Add a line to the end of a tool's result.
 * @result: the malloc'd result, taken over (NULL allowed); @note: the line.
 * Return: the malloc'd result with the line after it; @result itself when
 * memory ran out, so the model still gets what the tool said.
 */
static char *ai_agent_append_note(char *result, const char *note)
{
 size_t have = result ? strlen(result) : 0, add = strlen(note);
 char *grown = realloc(result, have + add + 2);
 if (!grown) return result;
 grown[have] = '\n';
 memcpy(grown + have + 1, note, add + 1);
 return grown;
}

/**
 * ai_run_is_plan - Is this run a plan's study?
 * @op: the running task.  Return: 1 for a plan, 0 for an agent.
 */
static int ai_run_is_plan(const ai_async_op *op)
{
 return op->kind && !strcmp(op->kind, AI_KIND_PLAN);
}

/**
 * ai_run_nudge_if_due - Tell a run that has only read for a while to act.
 * @op: the running agent task; @result: the malloc'd result about to be sent,
 * taken over.
 * Return: @result, with the nudge after it when the run has read eight times
 * in its last fifteen calls and written nothing (said once per fifteen calls).
 */
static char *ai_run_nudge_if_due(ai_async_op *op, char *result)
{
 if (!wpe_ai_loop_wants_nudge(&op->loop)) return result;
 wpe_ai_trace("agent nudge calls=%d", op->loop.calls);
 if (ai_run_is_plan(op)) return ai_agent_append_note(result, WPE_AI_LOOP_NUDGE_PLAN);
 return ai_agent_append_note(result, WPE_AI_LOOP_NUDGE);
}

/**
 * ai_run_remember_repeat - Keep the call that just counted as a repeat.
 * @op: the running agent task; @tool, @arg: the call.
 *
 * What the user gets: when a run is stopped for repeating, the line names
 * the call that repeated, not whatever new call happened to be the last one.
 */
static void ai_run_remember_repeat(ai_async_op *op, const char *tool, const char *arg)
{
 (void) WPE_FMT_SHOWN(op->repeated, "%s %s", tool, arg);
}

/**
 * ai_run_loop_note - Say what the loop detector makes of a tool that has just run.
 * @op: the running agent task; @kind: the tool's kind; @tool, @arg: the call;
 * @result: its malloc'd result, taken over.
 *
 * What the user gets: a command that prints what it printed before, with no
 * file written between, is answered with "(same output as N turns ago)" so
 * the model sees it has made no progress; after eight reads and no write the
 * result also carries the nudge to make the change or reply DONE.
 * Return: the malloc'd result the model reads.
 */
static char *ai_run_loop_note(ai_async_op *op, enum wpe_ai_loop_kind kind,
                                const char *tool, const char *arg, char *result)
{
 int wrote = kind == WPE_AI_LOOP_WRITE && result &&
             !strncmp(result, AI_TOOL_WRITTEN_HEAD, sizeof AI_TOOL_WRITTEN_HEAD - 1);
 int ago = wpe_ai_loop_end(&op->loop, kind, result, result ? strlen(result) : 0, wrote);
 char same[AI_LOOP_SKIP_RESULT_MAX];
 if (ago) {
  ai_run_remember_repeat(op, tool, arg);
  (void) WPE_FMT_SHOWN(same, WPE_AI_LOOP_SAME_FMT, ago);
  result = ai_agent_append_note(result, same);
 }
 return ai_run_nudge_if_due(op, result);
}

/**
 * ai_run_stop_if_looping - End the run when its calls say it is stuck.
 * @op: the running agent task; @tool, @arg: the call that was just answered.
 *
 * What the user gets: a run that keeps asking for the same thing stops with
 * "[AI] the run is repeating <tool> <arg> - stopped (loop)" instead of using
 * every step; the files it wrote are offered for review as at any end.
 * Return: 1 when the run is over (end reason set), else 0.
 */
static int ai_run_stop_if_looping(ai_async_op *op, const char *tool, const char *arg)
{
 char line[AI_LOOP_LINE_MAX];
 if (!wpe_ai_loop_stuck(&op->loop)) return 0;
 if (op->repeated[0])
  (void) WPE_FMT_SHOWN(line, "[AI] the run is repeating %s - stopped (loop)", op->repeated);
 else
  (void) WPE_FMT_SHOWN(line, "[AI] the run is repeating %s %s - stopped (loop)", tool, arg);
 ai_pane(op->f, line, AI_ROLE_MACHINERY, 0);
 op->end_reason = AI_END_LOOP;
 return 1;
}

/**
 * ai_run_lead - The word that opens the pane lines of a run.
 * @op: the running task.  Return: "[agent]" for an agent, the plan's own for a plan.
 */
static const char *ai_run_lead(const ai_async_op *op)
{
 if (ai_run_is_plan(op)) return AI_MULTIFILE_PREFIX;
 return AI_LEAD_AGENT;
}

/**
 * ai_run_answer_repeat - Answer a read that repeats one made before anything changed.
 * @op: the running task (an agent's or a plan's); @tool, @arg: the request.
 *
 * What the user gets: the read is not run again; the pane says it was
 * skipped and the model is told to take the next step.  When this is the
 * call that makes the run stuck, the run ends instead.
 * Return: 1 when the run is over, else 0 (keep going).
 */
static int ai_run_answer_repeat(ai_async_op *op, const char *tool, const char *arg)
{
 char line[AI_LOOP_LINE_MAX], told[AI_LOOP_SKIP_RESULT_MAX];
 int stop;
 ai_run_remember_repeat(op, tool, arg);
 stop = ai_run_stop_if_looping(op, tool, arg);
 if (!stop) {
  (void) WPE_FMT_SHOWN(line, "%s skipped a repeated %s %s", ai_run_lead(op), tool, arg);
  ai_pane(op->f, line, AI_ROLE_MACHINERY, 0);
  wpe_ai_trace("agent skip tool=%s arg=%s", tool, arg);
  (void) WPE_FMT_SHOWN(told, WPE_AI_LOOP_SKIP_FMT, tool);
  ai_agent_feed_result(op, ai_run_nudge_if_due(op, strdup(told)));
 }
 return stop;
}

/* What the loop detector needs to know of a read: the file it is about and
   the state of the files it looks at. */
struct ai_loop_view {
 char          subject[WPE_PATH_RESOLVED_MAX];
 unsigned long stamp;
};

/**
 * ai_loop_stamp_file - Fold the state of a file (identity, size, times) into a stamp.
 * @stamp: the stamp so far, 0 to start; @place: the file's resolved path.
 * Return: the new stamp; a file that is not there is its name alone, so its
 * appearing is a change.
 */
static unsigned long ai_loop_stamp_file(unsigned long stamp, const char *place)
{
 WpeSeen seen;
 unsigned long folded;
 stamp = wpe_ai_loop_stamp(stamp, place, strlen(place));
 wpe_seen_forget(&seen);
 (void) wpe_seen_look_name(place, 1, &seen);
 folded = wpe_seen_fold(0, &seen);       /* the owner of the file's fields folds them */
 return wpe_ai_loop_stamp(stamp, &folded, sizeof folded);
}

/**
 * ai_loop_view_file - The view of a read of one file on the disk.
 * @v: receives the view; @file: the path the model named, without a range.
 */
static void ai_loop_view_file(struct ai_loop_view *v, const char *file)
{
 char real[WPE_PATH_RESOLVED_MAX];
 const char *place = ai_read_place(file, real, sizeof real);
 (void) WPE_FMT_SHOWN(v->subject, "%s", place);
 v->stamp = ai_loop_stamp_file(0, place);
}

/**
 * ai_loop_view_files - The view of a read of several files: their states together.
 * @v: receives the view; @arg: the words the model named.
 */
static void ai_loop_view_files(struct ai_loop_view *v, const char *arg)
{
 char word[WPE_PATH_SIZE], file[WPE_PATH_SIZE], real[WPE_PATH_RESOLVED_MAX];
 const char *rest = arg;
 WpeToolRange range;
 int n = 0;
 while (n < WPE_AI_READ_FILES_MAX && wpe_toolread_word(rest, word, sizeof word, &rest) == 0) {
  if (wpe_toolread_split(word, file, sizeof file, &range) == 0)
   v->stamp = ai_loop_stamp_file(v->stamp, ai_read_place(file, real, sizeof real));
  n++;
 }
}

/**
 * ai_loop_view_of - What the loop detector needs to know of a call before it runs.
 * @op: the running task; @tool, @arg: the call; @v: receives the view.
 *
 * What the user gets: a file that changed since the model read it (by the
 * user, by a program) is read again instead of being answered as already
 * read, and a file read in parts is told apart by what each part shows.
 * Calls that do not read files have no view (empty subject, stamp 0).
 */
static void ai_loop_view_of(ai_async_op *op, const char *tool, const char *arg,
                            struct ai_loop_view *v)
{
 char file[WPE_PATH_SIZE];
 WpeToolRange range;
 static const struct ai_loop_view nothing = { "", 0 };
 *v = nothing;
 if (!strcmp(tool, AI_TOOL_READ_FILES)) {
  ai_loop_view_files(v, arg);
  return;
 }
 if (strcmp(tool, AI_TOOL_READ_FILE) != 0) return;
 if (ai_run_is_plan(op)) return;      /* a plan's text is taken behind its gate (ai_plan_study_read) */
 if (wpe_toolread_split(arg, file, sizeof file, &range) != 0) return;
 ai_loop_view_file(v, file);
}

/**
 * ai_run_call_repeats - Record a tool call about to run: is it a repeat to answer without running?
 * @op: the running task (an agent's or a plan's); @kind: the call's kind; @tool, @arg: the call.
 * Return: 1 when a read repeats one made lately with nothing changed since.
 */
static int ai_run_call_repeats(ai_async_op *op, enum wpe_ai_loop_kind kind,
                               const char *tool, const char *arg)
{
 struct ai_loop_view view;
 ai_loop_view_of(op, tool, arg, &view);
 return wpe_ai_loop_begin_read(&op->loop, kind, tool, arg, view.subject, view.stamp)
        == WPE_AI_LOOP_SKIP;
}

/**
 * ai_agent_run_line - Record, run and answer a tool line taken whole.
 * @op: the agent task; @tl: the line, freed here.
 * Return: AI_PROCESS_WAITS while the tool's page is read on the loop, else 0.
 */
static int ai_agent_run_line(ai_async_op *op, WpeToolLine *tl)
{
 char *result;
 enum ai_tool_step step;
 enum wpe_ai_loop_kind kind = ai_run_loop_kind(tl->tool);
 int stop;
 ai_agent_show_tool(op->f, tl->tool, tl->arg);
 if (ai_run_call_repeats(op, kind, tl->tool, tl->arg)) {
  stop = ai_run_answer_repeat(op, tl->tool, tl->arg);
  wpe_tool_line_free(tl);
  return stop;
 }
 if (!ai_page_owner(op, ai_run_page_done, tl->tool, tl->arg)) {
  wpe_tool_line_free(tl);
  ai_agent_feed_result(op, ai_page_no_memory());
  return 0;                                     /* nothing ran: the model may resend */
 }
 step =ai_agent_run_tool(op, tl->tool, tl->arg, tl->end, &result);
 if (step == AI_STEP_WAITS) {
  wpe_tool_line_free(tl);
  return AI_PROCESS_WAITS;                      /* the page goes on from the loop */
 }
 ai_page_forget();                              /* the step answered: no task waits */
 result = ai_run_loop_note(op, kind, tl->tool, tl->arg, result);
 stop = ai_run_stop_if_looping(op, tl->tool, tl->arg);
 wpe_tool_line_free(tl);
 ai_agent_feed_result(op, result);
 return stop;                                   /* 1 ends a run that goes round, 0 keeps going */
}

/**
 * ai_run_page_done - The page a tool step waited for has come.
 * @op: the agent task; @result: what the model reads, taken over;
 * @tool, @arg: the request (unused: the pane already named it).
 *
 * The run goes on exactly as after any other tool: the result is the next
 * turn's input and the next turn starts.
 */
static void ai_run_page_done(ai_async_op *op, char *result,
                               const char *tool, const char *arg)
{
 enum wpe_ai_loop_kind kind = ai_run_loop_kind(tool);
 int stop;
 result = ai_run_loop_note(op, kind, tool, arg, result);
 stop = ai_run_stop_if_looping(op, tool, arg);
 ai_agent_feed_result(op, result);
 ai_conv_after_process(op, stop);
}

/**
 * ai_agent_offer_follow_up - Leave the pane ready for the next instruction.
 * @op: the agent task that has just ended.
 *
 * A finished run arms the chat input on the pane (the transcript stays in
 * view) so the user types the follow-up right there instead of re-opening
 * Alt-A; the workspace session carries the context forward and Esc leaves.
 * A run that ended because the connection died offers none of this: its last
 * line stays "[AI] transport error", so the user reads a failure, never a
 * task that looks done and asks what to do next.
 */
static void ai_agent_offer_follow_up(ai_async_op *op)
{
 if (op->transport_failed) return;
 ai_pane_attn(op->f, "done - type a follow-up below (Enter sends, Esc leaves)");
 e_ai_chat_arm(op->f);
}

/* Agent wrap-up: persist the exchange and, for a run that took a checkpoint
 * (at launch, or before a write once the dial was raised), offer the changeset
 * review (navigable like compile errors). */
static void ai_agent_finish(ai_async_op *op)
{
 if (op->ml.n > 0 && !strcmp(op->ml.role[op->ml.n - 1], "assistant"))
  wpe_ai_session_append(WPE_AI_TURN_ASSISTANT, op->ml.content[op->ml.n - 1]);
 wpe_ai_session_save(op->f);
 /* A run that took a checkpoint is reviewed whatever the dial reads now: the
    dial may have been lowered again after the writes it allowed. */
 if (op->checkpointed && wpe_ai_checkpoint_active()) {
  wpe_ai_mock_hold("review");
  wpe_ai_changeset_review(op->f);
 }
 ai_agent_offer_follow_up(op);
}

/* The agent's standing instructions: its tools, one action per turn, and how
   a run ends.  The tool names here are the ones ai_agent_run_tool answers to. */
static const char ai_agent_system_prompt[] =
   "You are an autonomous coding agent working in the current directory of the "
   "xwpe editor. Reply with EXACTLY ONE action per turn as a single first line:\n"
   "  TOOL plan          (for a multi-step task: follow with one task per line, "
   "then a line that is exactly @@END; shown to the user before you act)\n"
   "  TOOL step_done <task>   (mark a planned step complete as you finish it)\n"
   "  TOOL list_dir <path>\n"
   AI_READ_TOOLS_LINES
   "  TOOL glob <name-pattern>\n"
   AI_READ_TOOLS_RULES
   "  TOOL run_command <shell command>   (start the command with [git] when it "
   "is git work that must write the repository: add, commit, switch, branch, "
   "stash, fetch; hooks and config stay read-only)\n"
   "  TOOL web_search <query>   (search the web; returns result links to then "
   "read with web_fetch)\n"
   "  TOOL web_fetch <http(s) URL>   (read a web page when you need up-to-date "
   "or external information)\n"
   "  TOOL write_file <path>\n"
   "  TOOL apply_patch <path>\n"
   "For write_file, put the new file content on the following lines, ending "
   "with a line that is exactly @@END .\n"
   "PREFER apply_patch to change an EXISTING file (write_file is for a new file "
   "or a full rewrite).  For apply_patch, follow the TOOL line with one or more "
   "blocks and then a line that is exactly @@END :\n"
   "<<<<<<< SEARCH\n"
   "<exact lines from the file to replace>\n"
   "=======\n"
   "<the new lines>\n"
   ">>>>>>> REPLACE\n"
   "The SEARCH text must match the file verbatim; include enough surrounding "
   "lines to be unique.\n"
   "When the task is complete, reply with a line beginning DONE; then, on the "
   "following lines, give the user your answer (if they asked a question) or a "
   "short summary of what you changed. Output nothing else; wait for each tool "
   "result before continuing.";

/* Room for the pane's task line. */
#define AI_AGENT_TASK_LINE_MAX 1100
/* The pane line when no model is set and the check gave no words. */
#define AI_AGENT_NO_MODEL_LINE "no model set"

/**
 * ai_agent_ready - Can a run start: is the backend reachable and a model set?
 * @f: the window the pane belongs to; @resume, @goal: the run to start once
 * a model is chosen, when one has to be.
 *
 * The reason is shown in the pane before anything is sent, so the user
 * fixes the setting instead of watching a run that cannot begin.
 * Return: 1 when the run may start now.
 */
static int ai_agent_ready(FENSTER *f, ai_launch_fn resume, const char *goal)
{
 static const ai_ready_words words = { "", "", AI_AGENT_NO_MODEL_LINE };
 return ai_task_ready(f, resume, goal, &words) == AI_READY_NOW;
}

/**
 * ai_agent_announce_task - Open the run in the pane: the header, then the task.
 * @f: the window the pane belongs to; @goal: the task as the user typed it.
 *
 * The header names the backend and model the run uses and the task line
 * repeats the goal, so the transcript reads on its own later; the trace
 * records the task and the dial the run started under.
 */
static void ai_agent_announce_task(FENSTER *f, const char *goal)
{
 char st[AI_HEADER_MAX], line[AI_AGENT_TASK_LINE_MAX];
 ai_contain_notice_once(f);       /* before the header: the header, the task and what follows stay together */
 ai_header_text_shown(st, sizeof st);
 ai_pane(f, st, ai_header_role(), 0);
 (void) WPE_FMT_SHOWN(line, "[agent] task: %s", goal);
 ai_pane(f, line, AI_ROLE_MACHINERY, 1);
 wpe_ai_trace("agent task=%s", goal);
 wpe_ai_trace("agent policy=%s", wpe_ai_policy_name(e_ai_policy));
 wpe_ai_trace("agent containment=%s", wpe_contain_word(ai_engine_in_use()));
}

/**
 * ai_agent_op_new - The task record for a run on window @f.
 *
 * Remembers the window's id (the desktop's entry for its slot), so the run
 * can find its window again after the user switches windows, and names the
 * loop's two callbacks and its turn limit.
 * Return: the calloc'd task, NULL out of memory.
 */
static ai_async_op *ai_agent_op_new(FENSTER *f)
{
 ai_async_op *op = calloc(1, sizeof *op);
 int wi;
 if (!op) return NULL;
 op->f = f;
 op->cn = f->ed;
 wi = e_window_slot(f->ed, f);
 if (wi) op->save_id = f->ed->edt[wi];
 else op->save_id = -1;
 op->kind = AI_KIND_AGENT;
 op->max_iter = e_ai_agent_max_steps;
 wpe_ai_loop_init(&op->loop);
 op->process = ai_agent_process;
 op->finish = ai_agent_finish;
 return op;
}

/**
 * ai_agent_add_prior_turns - Carry the workspace session's last turns into the run.
 * @m: the run's message list; @f: the window the pane belongs to.
 *
 * A follow-up typed after a run ("now do the same for the tests") reads as
 * one conversation: the model sees what it was asked and answered before,
 * within the same byte budget the chat uses, and the pane says so when the
 * start of a long conversation no longer fits.
 */
static void ai_agent_add_prior_turns(struct ai_mlist *m, FENSTER *f)
{
 int np = 0, i;
 wpe_ai_msg *prior = ai_history_take(f, 0, &np, ai_history_budget(WPE_AI_PRIOR_SHARE, 0));
 if (!prior)
  return;
 for (i = 0; i < np; i++) ai_ml_add(m, prior[i].role, prior[i].content);
 free(prior);
}

/**
 * ai_agent_compose - Fill the run's message list and take its checkpoint.
 * @op: the task; @goal: the task's words; @extra: an optional system message
 * after the identity (the build-fix loop states its build command), NULL for none.
 *
 * The prompt's order: the tool list, who answers, the open files, then the
 * project instructions (which end by saying the tool list stands).  The pane
 * follows the same order: the task line, the project instructions, then the
 * checkpoint a raised dial calls for -- never unattended without one.
 * Return: 1 when the run may start, 0 when its checkpoint was stopped (Esc, the tool limit) or its
 * window closed meanwhile: the goal is then not recorded either, and the caller starts nothing.
 */
static int ai_agent_compose(ai_async_op *op, const char *goal, const char *extra)
{
 ai_ml_add(&op->ml, "system", ai_agent_system_prompt);
 ai_ml_add_identity(&op->ml);
 ai_ml_add_open_files(&op->ml, op->f);
 ai_ml_add_project_memory(&op->ml, op->f);
 if (!ai_agent_ensure_checkpoint(op, AI_CK_TAIL_LAUNCH)) return 0;
 if (extra && extra[0]) ai_ml_add(&op->ml, "system", extra);
 ai_ml_add_diagnostics(&op->ml);
 ai_agent_add_prior_turns(&op->ml, op->f);
 ai_ml_add(&op->ml, "user", goal);
 wpe_ai_session_append(WPE_AI_TURN_USER, goal);
 return 1;
}

/**
 * ai_agent_launch_stopped - A launch whose checkpoint was stopped starts nothing.
 * @op: the task that was composed and never started.
 *
 * The task was never started (g_ai_op is set only in ai_conv_start), so there is nothing to cancel: the
 * pane already said what happened, and the task's memory is let go.
 */
static void ai_agent_launch_stopped(ai_async_op *op)
{
 wpe_ai_trace("agent launch stopped");
 ai_op_free(op);
}

/**
 * ai_agent_launch - Start the built-in agent on an already-formed goal.
 * @f: the window the run belongs to; @goal: the task; @extra: an optional
 * system message after the identity, NULL for none; @resume: how the run is
 * started again once a model is chosen, when one has to be.
 *
 * Shared by Alt-A g (prompted) and Build & fix, so both runs open, prompt
 * and checkpoint the same way.  The external CLI is held to text only: the
 * agent drives its own tool protocol and runs each tool under the dial, so
 * the CLI's own tools, which would bypass that review, are never enabled.
 * Return: 0 always (the run goes on in the background).
 */
static int ai_agent_launch(FENSTER *f, const char *goal, const char *extra,
                           ai_launch_fn resume)
{
 ai_async_op *op;
 if (!ai_agent_ready(f, resume, goal)) return 0;
 ai_messages_start_run(f);          /* one run per Messages window, as F9 does */
 wpe_ai_taint_begin(goal);
 ai_agent_announce_task(f, goal);
 wpe_ai_session_load(f);
 e_ai_cli_mode = WPE_AI_CLI_TEXTONLY;
 op = ai_agent_op_new(f);
 if (!op) return 0;
 if (!ai_agent_compose(op, goal, extra)) {
  ai_agent_launch_stopped(op);
  return 0;
 }
 ai_conv_start(op, "[agent] working");
 return 0;
}

/* Queue adapter for the agent (matches the void(FENSTER*,const char*) slot). */
static void ai_launch_agent(FENSTER *f, const char *goal)
{
 ai_agent_launch(f, goal, NULL, ai_launch_agent);
}

int e_ai_agent(FENSTER *f)
{
 static char goal[AI_PROMPT_BUF];
#ifdef WPE_AI_AGENT_HOST
 /* When the Agent engine is set to Claude Code (Options > AI), Alt-A g runs the
    hosted CLI with its own tools instead of the built-in tool loop. */
 if (e_ai_agent_engine == WPE_AI_ENGINE_CLAUDE_HOST)
  return e_ai_host(f);
#endif
 /* Prompt first, then decide: if a task is already running, queue this one to
    start when that finishes (instead of cancelling it or refusing). */
 goal[0] = '\0';
 if (!e_ai_prompt1(goal, "AI agent task", f) || !goal[0])
  return 0;
#ifdef WPE_AI_AGENT_HOST
 /* One-time nudge for the Claude CLI backend: the built-in agent runs the model
    text-only and applies each tool itself under the dial -- it never hands the
    model a permission bypass, so "Auto" does not make Claude act on its own
    here.  Full autonomy (the model driving its own tools) is the Claude Code
    agent engine, which is where the dial reaches the model's own tools. */
 {
  static int nudged = 0;
  if (!nudged && e_ai_backend == WPE_AI_CLAUDECLI && e_ai_policy != WPE_AI_POLICY_ASK) {
   nudged = 1;
   ai_pane(f, "[tip] For full autonomy (the model runs its own tools/edits), set "
              "Options > AI: Agent = Claude Code -- the built-in agent keeps every "
              "tool under xwpe's review.", AI_ROLE_MACHINERY, 0);
  }
 }
#endif
 if (wpe_ai_busy()) {
  ai_enqueue(f, ai_launch_agent, goal);
  return 0;
 }
 return ai_agent_launch(f, goal, NULL, ai_launch_agent);
}

/* ai_build_command - the command that builds the current work, written into
   `out`.  Prefers `make` when a makefile is present (the usual project build);
   otherwise a syntax-only compile of the current file by its language, so a lone
   source file can still be checked.  With neither, there is nothing to run: a
   `make` with no makefile cannot build anything, so none is offered.  The
   command is shown to the user and handed to the agent verbatim -- nothing is
   hidden.  The file's path is quoted for /bin/sh, so a name with a quote or
   a ; in it stays one argument.  Returns 1 when a command was written, 0 when
   there is none, AI_BUILD_PATH_TOO_LONG when the quoted path does not fit
   (nothing is cut). */
#define AI_BUILD_PATH_TOO_LONG (-1)
static int ai_build_command(FENSTER *f, char *out, size_t sz)
{
 const char *dir = (f->dirct && f->dirct[0]) ? f->dirct : ".";
 const char *mk[] = { "GNUmakefile", "makefile", "Makefile", NULL };
 char path[WPE_PATH_SIZE];
 int i;
 struct stat st;
 for (i = 0; mk[i]; i++) {
  if (wpe_path_join(path, sizeof path, dir, mk[i]) != 0) continue;
  if (!stat(path, &st)) { snprintf(out, sz, "make"); return 1; }
 }
 if (f->datnam && f->datnam[0]) {
  char *full = e_mkfilename(f->dirct, f->datnam);
  const char *dot = strrchr(f->datnam, '.');
  const char *cc = NULL;
  if (dot) {
   if (!strcmp(dot, ".c")) cc = "gcc";
   else if (!strcmp(dot, ".cc") || !strcmp(dot, ".cpp") ||
            !strcmp(dot, ".cxx") || !strcmp(dot, ".C")) cc = "g++";
  }
  if (cc && full) {
   char quoted[1200];
   int fits = wpe_ai_shell_quote_whole(quoted, sizeof quoted, full) == 0;
   free(full);
   if (!fits) { out[0] = '\0'; return AI_BUILD_PATH_TOO_LONG; }
   if ((size_t)snprintf(out, sz, "%s -fsyntax-only -Wall %s", cc, quoted) >= sz) {
    out[0] = '\0';
    return AI_BUILD_PATH_TOO_LONG;
   }
   return 1;
  }
  free(full);
 }
 out[0] = '\0';
 return 0;
}

/**
 * ai_fix_build_say_none - Put the "no build command" line in the assistant
 * pane.
 * @f: the window it was asked from.
 * @name: what the line calls that window: its file name, or a stand-in.
 *
 * The user reads which file has no build command and where to set one.
 */
static void ai_fix_build_say_none(FENSTER *f, const char *name)
{
 char line[AI_CHAT_NOTE_MAX];

 snprintf(line, sizeof line, AI_FIX_BUILD_NONE_FMT, name);
 wpe_ai_trace("fix-build none for %s", name);
 ai_pane(f, line, AI_ROLE_MACHINERY, 1);
}

/**
 * ai_fix_build_refuse - Say that Build & fix has nothing to run for this file.
 * @f: the window it was asked from.
 *
 * With no makefile and no compiler check for the file's type, a build
 * command would only fail, and the agent would chase that failure; the user
 * reads which file has no build command and where to set one, and nothing
 * runs.  A window without a file name is called "this window".
 */
static void ai_fix_build_refuse(FENSTER *f)
{
 if (e_window_title_text(f)[0])
  ai_fix_build_say_none(f, e_window_title_text(f));
 else
  ai_fix_build_say_none(f, "this window");
}

/* e_ai_fix_build - run the build, and if it fails let the agent fix it in a loop:
   run the build command, read the compiler errors, edit the sources, re-run,
   repeat until it builds.  A specialised agent task -- it reuses the whole agent
   machinery (tools, permission dial, checkpoint/changeset) and just seeds the
   goal and the exact build command, so the user does not have to type either. */
static void ai_launch_fix_build(FENSTER *f, const char *goal);

/* The longest Build & fix command, and the room for the task that names it
   twice around its fixed text. */
#define AI_FIX_BUILD_LINE_MAX 1024
#define AI_FIX_BUILD_TEXT_MAX 512
#define AI_FIX_BUILD_GOAL_MAX (2 * AI_FIX_BUILD_LINE_MAX +AI_FIX_BUILD_TEXT_MAX)

/**
 * ai_fix_build_goal - Write the task that tells the agent which command to run.
 * @extra/@sz: the task; @cmd: the build command, shown to the user as is.
 *
 * The agent runs the command exactly as this task spells it, so the task
 * must hold all of it: a cut command would end inside its quoted file name
 * and the agent would run something other than what the pane showed.
 * Return: 0 with @extra holding the whole task, -1 when it would not fit.
 */
static int ai_fix_build_goal(char *extra, size_t sz, const char *cmd)
{
 if (wpe_fmt_whole(extra, sz,
   "You are fixing a failing build. The build command is:\n  %s\n"
   "First run it with `TOOL run_command %s`. If it succeeds (no errors), reply "
   "DONE. Otherwise read the compiler errors, edit the source files to fix the "
   "root cause (not by silencing warnings), then run the build command again. "
   "Repeat until the build succeeds, then reply DONE with a short summary of "
   "what you changed.", cmd, cmd) != WPE_FMT_OK)
  return -1;
 return 0;
}

static int e_ai_fix_build(FENSTER *f)
{
 char cmd[AI_FIX_BUILD_LINE_MAX],extra[AI_FIX_BUILD_GOAL_MAX];
 ai_question_acted();                 /* he asked for the fix: that is his act */
 if (wpe_ai_busy()) {
  ai_enqueue(f, ai_launch_fix_build, "");
  return 0;
 }
 int built = ai_build_command(f, cmd, sizeof cmd);
 if (built == AI_BUILD_PATH_TOO_LONG) {
  wpe_ai_trace("fix-build path too long");
  ai_pane(f, "[fix-build] the file's path is too long to put in a command; nothing ran",
          AI_ROLE_MACHINERY, 1);
  return 0;
 }
 if (!built) {
  ai_fix_build_refuse(f);
  return 0;
 }
 wpe_ai_trace("fix-build cmd=%s", cmd);
 { char line[1200]; snprintf(line, sizeof line, "[fix-build] build command: %s", cmd);
   ai_pane(f, line, AI_ROLE_MACHINERY, 1); }
 if (ai_fix_build_goal(extra, sizeof extra, cmd) != 0) {
  wpe_ai_trace("fix-build goal too long");
  ai_pane(f, "[fix-build] the build command is too long to hand to the agent; nothing ran",
          AI_ROLE_MACHINERY, 1);
  return 0;
 }
 return ai_agent_launch(f, "Fix the failing build.", extra, ai_launch_fix_build);
}

/**
 * ai_launch_fix_build - Queue hook: start the build-and-fix loop when free.
 * @f: the window it was asked from; @goal: unused, the goal is fixed.
 *
 * What the user gains: asking for a build fix during another task behaves
 * like every other action -- it waits its turn instead of being refused.
 */
static void ai_launch_fix_build(FENSTER *f, const char *goal)
{
 (void)goal;
 e_ai_fix_build(f);
}

/* ======================= PLAN mode (multi-file) ========================= */

#define AI_PLAN_MAX 32

typedef struct { char *path; char *text; } ai_proposal;

/** The words that begin a proposal's line: the path follows them. */
#define AI_PLAN_PROPOSE_WORD "PROPOSE "

/**
 * ai_plan_path_of_line - The path a PROPOSE line names, whole.
 * @line: the start of the line; @len: its length without the newline.
 *
 * A plan names the files it will change by the path the model wrote.  The
 * path is taken at its own length, minus the blanks and the carriage return
 * at its end, so a long path is never cut into the path of another file the
 * user would then be asked to accept a change for.
 * Return: the path, malloc'd; NULL when out of memory.
 */
static char *ai_plan_path_of_line(const char *line, size_t len)
{
 size_t skip = strlen(AI_PLAN_PROPOSE_WORD);
 size_t pl = len > skip ? len - skip : 0;
 const char *start = line + skip;

 while (pl && (start[pl - 1] == ' ' || start[pl - 1] == '\r'))
  pl--;
 return strndup(start, pl);
}

/* Collect PROPOSE <path> ... @@END blocks from a reply.  Returns 1 if the reply
 * also carried @@PLAN-DONE (or DONE). */
static int ai_plan_parse(const char *reply, ai_proposal *props, int *np)
{
 const char *p = reply;
 int done = 0;
 while (p && *p) {
  const char *nl = strchr(p, '\n');
  size_t l = nl ? (size_t)(nl - p) : strlen(p);
  if (!strncmp(p, "@@PLAN-DONE", 11) || (l >= 4 && !strncmp(p, "DONE", 4))) done = 1;
  else if (!strncmp(p, "PROPOSE ", 8) && *np < AI_PLAN_MAX) {
   const char *body, *endm;
   body = nl ? nl + 1 : p + l;
   endm = strstr(body, "\n@@END");
   if (!endm && !strncmp(body, "@@END", 5)) endm = body;
   {
    size_t cl = endm ? (size_t)(endm - body) : strlen(body);
    props[*np].path = ai_plan_path_of_line(p, l);
    /* The same cleaner as an Edit reply: one final newline, CRLF made LF, so
       a proposal with Windows line endings is diffed against the buffer on
       equal terms and shows only its real changes. */
    props[*np].text = ai_file_text(body, cl);
    (*np)++;
   }
   if (endm) { p = strchr(endm + 1, '\n'); if (p) p++; continue; }
   break;
  }
  if (!nl) break;
  p = nl + 1;
 }
 return done;
}

/* Plan carries the accumulated proposals and the study scope across turns. */
typedef struct {
 ai_proposal props[AI_PLAN_MAX];
 int    np;
 char **scope;
 int    nsc;
} ai_plan_data;

static void ai_plan_free_data(void *ud)
{
 ai_plan_data *pd = ud;
 int i;
 for (i = 0; i < pd->np; i++) { free(pd->props[i].path); free(pd->props[i].text); }
 wpe_ai_free_list(pd->scope, pd->nsc);
 free(pd);
}

/**
 * ai_plan_feed_result - Hand a study tool's result to the plan's next turn.
 * @op: the plan task; @result: the malloc'd result, taken over (NULL when the
 * study tool had no text).
 *
 * The plan reads a study tool's result exactly as the agent reads a tool's:
 * an empty result becomes an explicit note, so the model learns that nothing
 * matched instead of reading a broken tool.
 */
static void ai_plan_feed_result(ai_async_op *op, char *result)
{
 ai_agent_feed_result(op, result);
}

/**
 * ai_plan_read_file - Read a file for a plan turn, behind the scope gate, and record the call.
 * @op: the plan task; @tool, @arg: the call; @kind: its kind.
 * @text: receives the file's text, the refusal, or NULL for a file that could
 * not be read; @repeat: receives 1 when the call repeats one made lately with
 * the file as it was, and then @text is NULL.
 *
 * A file outside the workspace is asked about first, as in the chat and the
 * agent, so a plan cannot read what they could not: nothing of the file is
 * looked at before the answer.  The text is taken once and serves as the
 * state (its hash) and as the result.
 * Return: AI_STEP_RESULT.
 */
static enum ai_tool_step ai_plan_read_file(ai_async_op *op, const char *tool, const char *arg,
                                           enum wpe_ai_loop_kind kind, char **text, int *repeat)
{
 char *refused, *got;
 unsigned long state = 0;
 *repeat = 0;
 if (!ai_scope_read_gate(op->f, AI_TOOL_READ_FILE, arg, &refused)) {
  (void) wpe_ai_loop_begin(&op->loop, kind, tool, arg);
  return ai_step_result(text, refused);
 }
 got = wpe_ai_read_scope_file_state(op->f, arg, &state);
 if (wpe_ai_loop_begin_read(&op->loop, kind, tool, arg, NULL, state) == WPE_AI_LOOP_SKIP) {
  free(got);
  got = NULL;
  *repeat = 1;
 }
 return ai_step_result(text, got);
}

/**
 * ai_plan_run_tool - Run one study tool of a plan turn.
 * @op: the plan task; @tool/@arg: the request.
 *
 * Only the read-only tools run in plan mode; list_dir and grep run on the
 * editor's loop, so a search over a large tree leaves the editor taking keys.
 * @text: receives the malloc'd result when the step answered at once; NULL
 * there means "no text" (a file that could not be read), which the plan feeds
 * as an empty result.
 * Return: AI_STEP_WAITS while a command runs, else AI_STEP_RESULT.
 * What a command that ran on the loop answers goes through the same loop
 * detector as every other run's (ai_run_page_done).
 */
static enum ai_tool_step ai_plan_run_tool(ai_async_op *op, const char *tool, const char *arg,
                                          char **text)
{
 if (!strcmp(tool, AI_TOOL_LIST_DIR) || !strcmp(tool, AI_TOOL_GREP)) {
  if (!ai_page_owner(op, ai_run_page_done, tool, arg))
   return ai_step_result(text, ai_page_no_memory());
  return ai_tool_run_readonly(op->f, AI_MULTIFILE_PREFIX, tool, arg, text);
 }
 return ai_step_result(text, strdup("(only read-only tools are allowed in plan mode)"));
}

/**
 * ai_plan_show_first_line - Show the first line of a plan reply that is neither a tool call nor a plan.
 * @f: the window; @reply: the model's reply.
 *
 * The line is shown whole, however long: the user reads what the model said.
 */
static void ai_plan_show_first_line(FENSTER *f, const char *reply)
{
 const char *nl = strchr(reply, '\n');
 size_t len;
 char *line;
 if (nl) len = (size_t)(nl - reply);
 else len = strlen(reply);
 line = wpe_fmt_dup("%.*s", (int)len, reply);
 if (!line) return;
 ai_pane(f, line, AI_ROLE_ASSISTANT, 0);
 free(line);
}

/**
 * ai_plan_refuse_line - A plan's tool line that was not taken whole: say so, run nothing, go on.
 * @op: the plan task; @reply: the reply (the line is its first);
 * @tl/@how: the failed take.
 * Return: 0, to keep going.
 */
static int ai_plan_refuse_line(ai_async_op *op, const char *reply, const WpeToolLine *tl,
                               enum wpe_tool_take how)
{
 ai_plan_feed_result(op, ai_line_refuse(op->f, AI_MULTIFILE_PREFIX, reply, tl, how,
                                        AI_TOOL_LINE_HINT_READ));
 return 0;
}

/**
 * ai_plan_take_tool_turn - Run the study tool a plan turn asked for.
 * @op: the plan task; @tl: the line, taken whole, freed here.
 *
 * The pane names the tool, the tool runs, and its result becomes the next
 * turn's input; a list_dir or grep runs on the loop, so a search over a large
 * tree leaves the editor taking keys and the plan goes on when it is done.
 * A study that asks for the same thing again is told so and then stopped,
 * as an agent's run is (ai_run_stop_if_looping).
 * Return: AI_PROCESS_WAITS while a command runs, 1 when the study is stopped
 * for going round, else 0 to keep going.
 */
static int ai_plan_take_tool_turn(ai_async_op *op, WpeToolLine *tl)
{
 char *result, paneln[640];
 enum ai_tool_step step;
 enum wpe_ai_loop_kind kind = ai_run_loop_kind(tl->tool);
 int stop, repeat = 0;
 snprintf(paneln, sizeof paneln, AI_MULTIFILE_PREFIX " %s %s", tl->tool, tl->arg);
 ai_pane(op->f, paneln, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("plan tool=%s arg=%s", tl->tool, tl->arg);
 if (!strcmp(tl->tool, AI_TOOL_READ_FILE)) {
  step = ai_plan_read_file(op, tl->tool, tl->arg, kind, &result, &repeat);
 } else {
  repeat = ai_run_call_repeats(op, kind, tl->tool, tl->arg);
  if (!repeat) step = ai_plan_run_tool(op, tl->tool, tl->arg, &result);
 }
 if (repeat) {
  stop = ai_run_answer_repeat(op, tl->tool, tl->arg);
  wpe_tool_line_free(tl);
  return stop;
 }
 if (step == AI_STEP_WAITS) {
  wpe_tool_line_free(tl);
  return AI_PROCESS_WAITS;                    /* the command goes on from the loop */
 }
 ai_page_forget();                            /* the step answered: no task waits */
 result = ai_run_loop_note(op, kind, tl->tool, tl->arg, result);
 stop = ai_run_stop_if_looping(op, tl->tool, tl->arg);
 wpe_tool_line_free(tl);
 ai_plan_feed_result(op, result);
 return stop;
}

/* One plan turn: read-only tools while studying, then accumulate PROPOSE blocks
 * until @@PLAN-DONE.  Returns 1 when the plan is complete (or a plain answer),
 * AI_PROCESS_WAITS while its tool's command runs on the loop. */
static int ai_plan_process(ai_async_op *op, char *reply)
{
 ai_plan_data *pd = op->ud;
 FENSTER *f = op->f;
 WpeToolLine tl;
 enum wpe_tool_take how;
 int done;

 if (!e_window_is_open(op->cn, f)) return 1;
 done = ai_plan_parse(reply, pd->props, &pd->np);
 if (!done && wpe_tool_line_at(reply)) {
  how = wpe_tool_line_take(reply, &tl);
  if (how != WPE_TOOL_TAKE_WHOLE)
   return ai_plan_refuse_line(op, reply, &tl, how);
  return ai_plan_take_tool_turn(op, &tl);
 }
 if (!done && pd->np == 0) {
  ai_plan_show_first_line(f, reply);          /* neither a tool nor a plan: final text */
  return 1;
 }
 return done ? 1 : 0;
}

/* The outside-the-workspace mark and word are defined with the agent's write
   box (ai_diff_confirm_write), which shows them for the same reason. */

/* What the user chose in the approval box. */
#define AI_PLAN_CANCEL    0
#define AI_PLAN_APPLY_ALL 1
#define AI_PLAN_REVIEW    2

/* The count of a proposal whose diff ran short of memory, and what its row says instead. */
#define AI_PLAN_NOT_COUNTED (-1)
#define AI_PLAN_NOT_COUNTED_WORDS "(not counted: out of memory)"

/**
 * ai_plan_count_change - Lines a proposal adds and removes against the live file.
 * @f: the window the plan was asked from; @p: the proposal;
 * @plus: receives the lines added; @minus: receives the lines removed, both
 * AI_PLAN_NOT_COUNTED when the diff ran short of memory.
 *
 * The file is read as the editor has it now, unsaved edits included, so the
 * numbers in the box are the numbers Apply all acts on: an edit typed before
 * the plan is counted, not overwritten in silence.  A change that could not be
 * counted is said so, never shown as (+0 -0).
 *
 * Return: 1 when the file exists (as a buffer or on disk), 0 for a new file.
 */
static int ai_plan_count_change(FENSTER *f, const ai_proposal *p, int *plus, int *minus)
{
 char *now = wpe_ai_read_scope_file(f, p->path);
 wpe_ai_seg *segs;
 int ns, k;
 *plus = 0;
 *minus = 0;
 ns = wpe_ai_diff_reply_segments(now ? now : "", p->text, &segs);
 if (ns == WPE_AI_DIFF_NO_MEMORY) {
  *plus = AI_PLAN_NOT_COUNTED;
  *minus = AI_PLAN_NOT_COUNTED;
 }
 for (k = 0; k < ns; k++) {
  if (!segs[k].is_change) continue;
  *plus += segs[k].bn;
  *minus += segs[k].an;
 }
 wpe_ai_segs_free(segs, ns);
 if (!now) return 0;
 free(now);
 return 1;
}

/**
 * ai_plan_row - One line of the approval box for a proposal.
 * @f: the window the plan was asked from; @p: the proposal;
 * @attr: receives the row's colour.
 *
 * Return: the row, whole however long the path, in memory of its own (free
 * it), or NULL when memory is short.
 *
 * The row reads "  path  (+a -b)", with "[new file]" when nothing exists
 * under that name yet.  A file the plan would write outside the workspace
 * carries the gutter mark and the words "outside the workspace", in the
 * colour of a deletion, so the user sees before approving that the model is
 * reaching beyond the tree.  A file inside it that runs code (a git hook,
 * xwperc, the project instructions, the engine's settings) carries the same
 * mark and says so.  Neither is refused: the model may be right that the
 * file belongs there, but the user must see it.
 */
static char *ai_plan_row(FENSTER *f, const ai_proposal *p, int *attr)
{
 int plus, minus, exists, where, marked;
 char *clause = NULL;
 WpeFmtText t;

 exists = ai_plan_count_change(f, p, &plus, &minus);
 where = wpe_ai_scope_judge(f, p->path, WPE_SCOPE_WRITE, NULL, 0);
 marked = (where == WPE_SCOPE_OUTSIDE || where == WPE_SCOPE_PROTECTED || where == WPE_SCOPE_OWN_PLACE);
 if (marked) clause = ai_landing_clause(f, p->path);
 /* The row holds the whole path, however long: the box wraps it. */
 wpe_fmt_begin_heap(&t);
 if (marked) wpe_fmt_add(&t, "%s %s", AI_PLAN_OUTSIDE_MARK, p->path);
 else wpe_fmt_add(&t, "  %s", p->path);
 if (plus == AI_PLAN_NOT_COUNTED) wpe_fmt_add(&t, "  " AI_PLAN_NOT_COUNTED_WORDS);
 else wpe_fmt_add(&t, "  (+%d -%d)", plus, minus);
 if (!exists) wpe_fmt_add(&t, "  [new file]");
 if (where == WPE_SCOPE_OUTSIDE) wpe_fmt_add(&t, "  " AI_PLAN_OUTSIDE_WORD);
 if (where == WPE_SCOPE_PROTECTED) wpe_fmt_add(&t, "  " AI_PROTECTED_WORD);
 if (where == WPE_SCOPE_OWN_PLACE) wpe_fmt_add(&t, "  " AI_OWN_PLACE_WORD);
 if (clause) wpe_fmt_add(&t, "%s", clause);
 free(clause);
 if (marked) *attr = f->fb->db.fb;       /* the deletion colour: look twice   */
 else *attr = f->fb->dy.fb;             /* green: a proposed change          */
 return wpe_fmt_end_heap(&t, NULL);
}

/**
 * ai_plan_report_outside - Record in the pane that an applied file lies outside the workspace.
 * @f: the window the plan was asked from; @path: the file, as the model named it.
 *
 * The box warned before the choice; this line is the record after it, so a
 * user reading the pane later knows which file to look for beyond the tree.
 * Says nothing for a file inside the workspace.
 */
static void ai_plan_report_outside(FENSTER *f, const char *path)
{
 char *clause, *line;

 if (!wpe_ai_path_outside_workspace(f, path)) return;
 clause = ai_landing_clause(f, path);
 line = wpe_fmt_dup(AI_MULTIFILE_PREFIX " applied %s, %s%s", path, AI_PLAN_OUTSIDE_WORD, clause ? clause : "");
 if (line) ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 free(line);
 free(clause);
 wpe_ai_trace("plan applied outside workspace %s", path);
}

/* The plan box's keys: Enter and A apply every file by its row, so they wait for the rows to be shown;
   F and Q write nothing and answer at any time, with Esc. */
#define AI_PLAN_BOX_HINT      " Enter/A = Apply all    F = Review file-by-file    Q/Esc = Cancel "
#define AI_PLAN_BOX_FREE_HINT " F = Review file-by-file    Q/Esc = Cancel "
#define AI_PLAN_BOX_KEYS      "AFQ"
#define AI_PLAN_BOX_FREE_KEYS "FQ"

/**
 * ai_plan_choice - Show the approval box and return what the user chose.
 * @f: the window the plan was asked from; @pd: the proposals; @title: the box title.
 *
 * The plan is a modal confirmation popup, the same boxed overlay the Edit
 * review uses, so the choice is an explicit dialog that grabs the focus and
 * nothing paints under it, not a log line the user might miss.  Its rows are
 * the preview of a Multi-file change: live counts per file, the new-file and
 * outside-the-workspace marks.
 *
 * Return: AI_PLAN_APPLY_ALL, AI_PLAN_REVIEW or AI_PLAN_CANCEL.
 */
static int ai_plan_choice(FENSTER *f, ai_plan_data *pd, const char *title)
{
 char *rt[AI_PLAN_MAX];
 int ra[AI_PLAN_MAX];
 int nr = 0, i, key, lost = 0;
 for (i = 0; i < pd->np && nr < AI_PLAN_MAX; i++) {
  rt[nr] = ai_plan_row(f, &pd->props[i], &ra[nr]);
  if (!rt[nr]) lost = 1;
  nr++;
 }
 if (lost) key = AI_BOX_KEY_NONE;        /* a file with no row is never applied unseen */
 else key = ai_diff_box_show(f, rt, ra, nr, title, AI_PLAN_BOX_HINT, AI_PLAN_BOX_FREE_HINT,
                             AI_PLAN_BOX_KEYS, AI_PLAN_BOX_FREE_KEYS, 0);
 for (i = 0; i < nr; i++) free(rt[i]);
 if (key == 13 || key == 'A') return AI_PLAN_APPLY_ALL;
 if (key == 'F') return AI_PLAN_REVIEW;
 return AI_PLAN_CANCEL;
}

/**
 * ai_plan_review_file - Offer one proposal hunk by hunk in the open window.
 * @w: the window holding the file; @p: the proposal.
 *
 * The same diff box as an Edit, against the whole file as the window has it.
 *
 * Return: 1 when the user accepted something and it was applied, 0 otherwise.
 */
static int ai_plan_review_file(FENSTER *w, const ai_proposal *p)
{
 char *now = ai_full_file_text(w);        /* the diff needs the whole file */
 wpe_ai_seg *segs;
 int ns, applied = 0;
 char *result;
 ns = wpe_ai_diff_reply_segments(now ? now : "", p->text, &segs);
 free(now);
 if (ns == WPE_AI_DIFF_NO_MEMORY) {
  ai_diff_say_nomem(w);
  return 0;
 }
 result = ai_hunk_apply(w, segs, ns, NULL, NULL, NULL);
 if (result) {
  e_ai_apply_text(w, result);
  free(result);
  applied = 1;
 }
 wpe_ai_segs_free(segs, ns);
 return applied;
}

/**
 * ai_plan_apply_file - Put a proposal into its window without a review.
 * @w: the window holding the file; @p: the proposal.
 *
 * Every change of the proposal is taken, as Apply all promises, and the lines
 * it leaves alone are the window's own, so a carriage return kept as text in
 * one of them is still there: Apply all changes the lines the box counted
 * and no other.
 * Return: 1 when the window holds the proposal, 0 when memory ran short and
 * the window is as it was (said on the status row), so the run's last line
 * does not count it as applied.
 */
static int ai_plan_apply_file(FENSTER *w, const ai_proposal *p)
{
 char *now = ai_full_file_text(w);
 wpe_ai_seg *segs;
 int ns, k, *acc;
 char *result = NULL;

 ns = wpe_ai_diff_reply_segments(now ? now : "", p->text, &segs);
 free(now);
 if (ns == WPE_AI_DIFF_NO_MEMORY) {
  ai_diff_say_nomem(w);
  return 0;
 }
 acc = malloc((size_t)(ns > 0 ? ns : 1) * sizeof *acc);
 if (acc) {
  for (k = 0; k < ns; k++) acc[k] = 1;
  result = ai_segs_join_chosen(segs, ns, acc);
  free(acc);
 }
 wpe_ai_segs_free(segs, ns);
 if (!result) {
  wpe_buffer_say_nomem(e_window_text(w), "the new text");
  return 0;
 }
 e_ai_apply_text(w, result);
 free(result);
 return 1;
}

/* The text a Multi-file row carries in Messages and in the Alt-T list. */
#define AI_PLAN_ROW_TEXT AI_MULTIFILE_PREFIX " changed"

/* The files a Multi-file accept changed, one row each, for Messages and Alt-T. */
typedef struct {
 char *file[AI_PLAN_MAX];       /* the window's full file name: what Alt-T opens */
 char *shown[AI_PLAN_MAX];      /* the path as the plan named it: what the row reads */
 int   line[AI_PLAN_MAX];       /* the first changed line, 1-based */
 int   n;
} ai_plan_rows;

/**
 * ai_first_changed_line - The first line of @after that differs from @before.
 * @before: the window's text before the change; @after: the text after it.
 *
 * Used to point a Multi-file row at the spot the user wants to read first,
 * the way the Agent's review points at its first hunk.
 *
 * Return: the 1-based line in @after, 1 when the texts do not differ.
 */
static int ai_first_changed_line(const char *before, const char *after)
{
 wpe_ai_seg *segs;
 int ns, k, line = 1;
 ns = wpe_ai_diff_segments(before ? before : "", after ? after : "", &segs);
 for (k = 0; k < ns && !segs[k].is_change; k++)
  line += segs[k].an;
 if (k == ns) line = 1;
 wpe_ai_segs_free(segs, ns);
 return line;
}

/**
 * ai_plan_rows_add - Remember one file a Multi-file accept changed.
 * @rows: the list; @w: the window holding the file; @shown: the path as the
 * plan named it; @line: its first changed line.
 *
 * Collected while the plan is applied, so the rows are written once, after
 * every window is open, and Alt-T steps them in the order the plan gave.
 */
static void ai_plan_rows_add(ai_plan_rows *rows, FENSTER *w, const char *shown, int line)
{
 if (rows->n >= AI_PLAN_MAX) return;
 rows->file[rows->n] = e_mkfilename(w->dirct, w->datnam);
 rows->shown[rows->n] = strdup(shown);
 rows->line[rows->n] = line;
 rows->n++;
}

/**
 * ai_plan_rows_free - Release the rows once Messages and Alt-T have their copies.
 * @rows: the list.
 */
static void ai_plan_rows_free(ai_plan_rows *rows)
{
 int i;
 for (i = 0; i < rows->n; i++) {
  FREE(rows->file[i]);
  free(rows->shown[i]);
 }
 rows->n = 0;
}

/**
 * ai_plan_back_to_window - Put @w back on top after Messages took the focus.
 * @cn: the editor; @w: the file window the user was in.
 *
 * Writing the first Messages row opens that window on top.  The user stays in
 * the file the accept left them in, so Alt-T steps from that file's line, as
 * it does from a file window after a compile, and not from the line the
 * cursor happens to have in Messages.
 */
static void ai_plan_back_to_window(ECNT *cn, FENSTER *w)
{
 int wi;
 if (cn->f[cn->mxedt] == w) return;
 for (wi = 1; wi <= cn->mxedt; wi++)
  if (cn->f[wi] == w) { e_switch_window(cn->edt[wi], cn->f[cn->mxedt]); return; }
}

/**
 * ai_plan_register_rows - List the changed files in Messages and hand them to Alt-T / Alt-V.
 * @f: the window the plan was asked from; @rows: the files the accept changed.
 *
 * What the user gains: after accepting a Multi-file edit, Messages names each
 * changed file and its first changed line, and Alt-T / Alt-V step through
 * them the way they step through compiler errors, so every change can be
 * read before it is saved.  There is no keep or revert step: the edits live
 * in the open buffers, and Ctrl-U in a window takes that window's edit back.
 * The Messages window holds this run only, as it holds the last compile.
 */
static void ai_plan_register_rows(FENSTER *f, ai_plan_rows *rows)
{
 FENSTER *was = f->ed->f[f->ed->mxedt];
 char line[1400];
 char *texts[AI_PLAN_MAX];
 int i;
 if (rows->n == 0) return;
 ai_messages_start_run(f);
 wpe_ai_messages_run_output_begins(f);
 for (i = 0; i < rows->n; i++) {
  snprintf(line, sizeof line, "%s:%d: %s", rows->shown[i], rows->line[i], AI_PLAN_ROW_TEXT);
  e_d_p_message(line, f, 0);
  texts[i] = AI_PLAN_ROW_TEXT;
 }
 e_set_error_list(rows->n, rows->file, rows->line, NULL, texts);
 ai_plan_back_to_window(f->ed, was);
 wpe_ai_trace("plan rows n=%d", rows->n);
}

/* Room for one line the plan writes in the pane: a file's path and the
   system's reason; a longer line is cut at the pane, never run past. */
#define AI_PLAN_SKIP_LINE_MAX 1400

/**
 * ai_plan_say_not_opened - Say in the pane that a file of the plan could not
 * be opened, and why.
 * @f: the window the pane belongs to; @path: the file; @why: the read
 * owner's outcome of the refusal, its why DONE when the editor already said
 * why in its own box.
 *
 * While a plan is applied the editor opens each file in turn.  A refused
 * file does not stop the others and does not raise a box for each: the pane
 * line names the file and the reason ("Permission denied", "Is a
 * directory", "it is a pipe"), so the user can see which files were skipped
 * and fix them.
 */
static void ai_plan_say_not_opened(FENSTER *f, const char *path, const WpeReadOutcome *why)
{
 char line[AI_PLAN_SKIP_LINE_MAX];
 char reason[WPE_PATH_MSG_MAX];

 if (why->why != WPE_READ_DONE)
 {
  (void)wpe_read_reason(reason, sizeof reason, why);
  WPE_FMT_SHOWN(line, AI_MULTIFILE_PREFIX " could not open %s: %s", path, reason);
 }
 else
  WPE_FMT_SHOWN(line, AI_MULTIFILE_PREFIX " could not open %s", path);
 ai_pane(f, line, AI_ROLE_ERROR, 0);
}

/* Plan wrap-up: persist, then the permission moment -- list the proposed files
 * with +/- counts and apply-all / file-by-file / cancel. */
static void ai_plan_finish(ai_async_op *op)
{
 ai_plan_data *pd = op->ud;
 FENSTER *f = op->f;
 ai_plan_rows rows;
 char line[1400], title[80];
 int i, np = pd->np, mode, applied = 0;

 if (op->ml.n > 0 && !strcmp(op->ml.role[op->ml.n - 1], "assistant"))
  wpe_ai_session_append(WPE_AI_TURN_ASSISTANT, op->ml.content[op->ml.n - 1]);
 wpe_ai_session_save(f);

 if (np == 0) {
  ai_pane(f, AI_MULTIFILE_PREFIX " the model proposed no file changes", AI_ROLE_MACHINERY, 0);
  wpe_ai_trace("plan proposals=0");
  return;
 }
 snprintf(line, sizeof line, AI_MULTIFILE_PREFIX " the AI proposes to change %d file%s (review in the dialog):",
          np, np == 1 ? "" : "s");
 ai_pane(f, line, AI_ROLE_MACHINERY, 1);
 wpe_ai_trace("plan proposals=%d", np);
 snprintf(title, sizeof title, AI_MULTIFILE_NAME " - %d file%s", np, np == 1 ? "" : "s");
 mode = ai_plan_choice(f, pd, title);
 if (mode == AI_PLAN_CANCEL) {
  ai_pane(f, AI_MULTIFILE_PREFIX " cancelled - nothing changed", AI_ROLE_MACHINERY, 0);
  wpe_ai_trace("plan cancelled");
  return;
 }
 rows.n = 0;
 for (i = 0; i < np; i++) {
  ECNT *cn = f->ed;
  FENSTER *w;
  const char *path = pd->props[i].path;
  char *before, *after;
  int done;
  WpeReadOutcome open_why;
  if (e_edit_outcome(cn, pd->props[i].path, &open_why) != 0) {
   ai_plan_say_not_opened(f, path, &open_why);
   continue;
  }
  w = cn->f[cn->mxedt];
  before = ai_full_file_text(w);
  if (mode == AI_PLAN_APPLY_ALL) {
   done = ai_plan_apply_file(w, &pd->props[i]);
  } else {
   done = ai_plan_review_file(w, &pd->props[i]);
  }
  if (!done) {
   free(before);
   wpe_ai_trace("plan skipped %s", path);
   continue;
  }
  after = ai_full_file_text(w);
  ai_plan_rows_add(&rows, w, path, ai_first_changed_line(before, after));
  free(before);
  free(after);
  applied++;
  wpe_ai_trace("plan applied %s", path);
  ai_plan_report_outside(f, path);
 }
 snprintf(line, sizeof line, AI_MULTIFILE_PREFIX " applied %d of %d file%s - each is open (Ctrl-U undoes per window)", applied, np, np == 1 ? "" : "s");
 ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 ai_plan_register_rows(f, &rows);
 ai_plan_rows_free(&rows);
 wpe_ai_trace("plan done applied=%d", applied);
}

/**
 * ai_plan_request_text - The user turn of a multi-file run: the task, the
 * workspace's files and the file the user is in.
 * @f: the window the run was asked from; @task: what the user wants changed;
 * @pd: the run's data, which holds the workspace's file list.
 * Return: the malloc'd text (the caller frees it), NULL out of memory.
 *
 * The model is handed everything the run needs in one turn.  The text is as
 * long as it is: a long task never crowds out the file list or the current
 * file, and nothing in it is cut or marked.
 */
static char *ai_plan_request_text(FENSTER *f, const char *task, const ai_plan_data *pd)
{
 WpeFmtText t;
 char *cur, *full;
 int i;
 wpe_fmt_begin_heap(&t);
 wpe_fmt_add(&t, "TASK: %s\n\nWORKSPACE FILES:\n", task);
 for (i = 0; i < pd->nsc; i++)
  wpe_fmt_add(&t, "  %s\n", pd->scope[i]);
 cur = ai_current_file_text(f);
 if (cur) {
  full = e_mkfilename(f->dirct, f->datnam);
  wpe_fmt_add(&t, "\nCURRENT FILE (%s):\n%s", full ? full : "", cur);
  free(full);
  free(cur);
 }
 return wpe_fmt_end_heap(&t, NULL);
}

/**
 * ai_plan_launch - Start a multi-file study-and-propose run on `task`.
 * @f: the window it was asked from; @task: what the user wants changed.
 *
 * Split from the prompt so Alt-A f and a queued request share one launch: the
 * task is typed once and runs either now or when the running task ends.
 */
static void ai_plan_launch(FENSTER *f, const char *task)
{
 char line[1400];
 ECNT *cn = f->ed;
 ai_async_op *op;
 ai_plan_data *pd;
 int save_id = -1, wi;
 const char *sys =
   "You are a coding agent working on a multi-file workspace inside the xwpe "
   "editor. First STUDY: reply with EXACTLY ONE read-only action per turn as a "
   "single first line:\n"
   "  TOOL read_file <path>\n  TOOL grep <pattern>\n  TOOL list_dir <path>\n"
   "When you know what to change, reply with a PLAN: for each file to change,\n"
   "  PROPOSE <path>\n  <the complete new content of that file>\n  @@END\n"
   "(repeat for every file), then a final line:  @@PLAN-DONE <one-line summary>\n"
   "Do not modify files yourself; the editor applies the plan after the user "
   "approves it. Output nothing else.";

 if (ai_task_ready(f, ai_plan_launch, task, &ai_ready_words_task) != AI_READY_NOW)
  return;

 e_ai_cli_mode = WPE_AI_CLI_TEXTONLY;               /* xwpe owns every edit */
 wpe_ai_session_load(f);
 wpe_ai_taint_begin(task);
 pd = calloc(1, sizeof *pd);
 if (!pd) return;
 pd->nsc = wpe_ai_scope_files(f, e_project_is_open(), 1, &pd->scope);
 (void) WPE_FMT_SHOWN(line, AI_MULTIFILE_PREFIX " task: %s  (scope: %d files)",
                      task, pd->nsc);
 ai_pane(f, line, AI_ROLE_MACHINERY, 1);
 wpe_ai_trace("plan task=%s scope=%d", task, pd->nsc);

 for (wi = 1; wi <= cn->mxedt; wi++)
  if (cn->f[wi] == f) { save_id = cn->edt[wi]; break; }
 op = calloc(1, sizeof *op);
 if (!op) { ai_plan_free_data(pd); return; }
 op->f = f; op->cn = cn; op->save_id = save_id;
 op->kind = AI_KIND_PLAN;
 op->max_iter = e_ai_agent_max_steps + AI_PLAN_EXTRA_STEPS;
 wpe_ai_loop_init(&op->loop);
 op->process = ai_plan_process;
 op->finish = ai_plan_finish;
 op->ud = pd; op->free_ud = ai_plan_free_data;

 ai_ml_add(&op->ml, "system", sys);
 ai_ml_add_open_files(&op->ml, f);
 ai_ml_add_project_memory(&op->ml, f);
 {
  char *u = ai_plan_request_text(f, task, pd);
  if (u) {
   ai_ml_add(&op->ml, "user", u);
   free(u);
  }
 }
 wpe_ai_session_append(WPE_AI_TURN_USER, task);
 ai_conv_start(op, AI_MULTIFILE_PREFIX " working");
}

/**
 * e_ai_plan - Change several files at once (Alt-A f, "Multi-file edit").
 * @f: the window it was asked from.  Return: 0, the editor-action convention.
 *
 * Asks for the task first and only then looks at what is running, so the task
 * can be typed while another one finishes; it is then queued and starts by
 * itself, like every other assistant action.  A window that is not a file is
 * refused before the prompt opens (ai_refuse_non_file_window).
 */
static int e_ai_plan(FENSTER *f)
{
 static char task[AI_PROMPT_BUF];

 if (ai_refuse_non_file_window(f))
  return 0;
 task[0] = '\0';
 if (!e_ai_prompt1(task, AI_MULTIFILE_NAME ": task", f) || !task[0])
  return 0;
 if (wpe_ai_busy()) {
  ai_enqueue(f, ai_plan_launch, task);
  return 0;
 }
 ai_plan_launch(f, task);
 return 0;
}

#ifdef WPE_AI_AGENT_HOST
/* ================= external agent host (Claude Code native) ==============
 * Runs the real `claude` agent as a persistent stream-json session and renders
 * it in the docked pane: its assistant text and tool activity stream in, and a
 * file it edits on disk is reloaded into its open window (one Ctrl-U reverts).
 * The session stays live across turns; Alt-A g feeds the next turn, Esc during
 * a turn asks the engine to stop that turn, and Alt-A g with an empty prompt
 * (or Esc there) ends the session. */

static wpe_host *g_host;                /* the live session, or NULL */
static ECNT     *g_host_cn;             /* container, for liveness checks */
static FENSTER  *g_host_win;            /* pane's anchor window */
static char     *g_host_root;           /* the folder the engine was started in, malloc'd */
static int       g_host_fd = -1;        /* child stdout on the fd-loop */
static int       g_host_turn;           /* a turn is streaming */
static int       g_host_in_prompt;      /* a permission y/n modal is up */
static int       g_host_interrupting;   /* Esc asked the engine to stop its turn */
static struct wpe_ai_loop g_host_loop;  /* what the engine's tool calls this turn say about a run that goes round */
static int       g_host_loop_said;     /* the pane said this turn that the engine asks the same thing again */
/* The line that says it; Esc, the user's, is what ends a turn. */
#define AI_HOST_LOOP_LINE "[agent] asked the same thing 4 times; Esc stops it"
static int       g_host_deadline = WPE_TIMER_NONE; /* one-shot timer: the engine's time to comply */
static int       g_host_deadline_due;   /* it ran out while a permission modal was up */

/* The CLI's tool names, as it sends them in can_use_tool requests. */
#define HOST_TOOL_BASH          "Bash"
#define HOST_TOOL_WEBFETCH      "WebFetch"
#define HOST_TOOL_WEBSEARCH     "WebSearch"
#define HOST_TOOL_WRITE         "Write"
#define HOST_TOOL_EDIT          "Edit"
#define HOST_TOOL_MULTIEDIT     "MultiEdit"
#define HOST_TOOL_NOTEBOOKEDIT  "NotebookEdit"
#define HOST_TOOL_READ          "Read"
#define HOST_TOOL_GREP          "Grep"
#define HOST_TOOL_GLOB          "Glob"
#define HOST_TOOL_LS            "LS"
#define HOST_TOOL_NOTEBOOKREAD  "NotebookRead"

/* How the permission dial reads a CLI tool: the classes the built-in loop has,
   and the reads, which the workspace scope judges by their path. */
enum host_tool_class {
 HOST_TOOL_CLASS_COMMAND,               /* runs a command or reaches the web */
 HOST_TOOL_CLASS_WRITE,                 /* edits a file */
 HOST_TOOL_CLASS_READ,                  /* reads a file or a folder */
 HOST_TOOL_CLASS_OTHER                  /* anything else the CLI gates */
};

/* A short name for the hosted engine, for the pane messages: the configured
   command, else "Claude Code" (the built-in default). */
static const char *host_engine_name(void)
{
 const char *cmd = wpe_host_command();   /* what the spawn will actually run */
 return cmd ? cmd : "Claude Code";
}

/**
 * host_note_web_unenforceable - Say when the web switch cannot reach this CLI.
 * @f: the window the pane belongs to.
 *
 * The switch reaches a hosted CLI two ways: the deny list on the command line,
 * which the editor can only build for the `claude` it launches itself, and the
 * per-tool question, which only arrives if that CLI asks.  A CLI named in
 * Options gets neither flag, and the `auto` dial is where a CLI is least
 * likely to ask, so there the switch may not hold at all.  The user is told
 * once, when the session opens, rather than finding out from a search they
 * did not expect.
 */
static void host_note_web_unenforceable(FENSTER *f)
{
 if (!wpe_host_command()) return;                          /* our own claude: the flag holds */
 if (!ai_web_is_off()) return;
 if (e_ai_policy != WPE_AI_POLICY_AUTO) return;            /* it is asked per tool instead */
 ai_pane(f, "[agent] web access is off, but this engine is a command of your own at the"
            " auto dial: it is not asked per tool, so the switch cannot hold it back.",
         AI_ROLE_MACHINERY, 1);
}

/**
 * host_deadline_disarm - Drop the timer that bounds an interrupted turn.
 *
 * Called when the engine ended the turn in time, or when the session ends for
 * any reason, so a stale timer never fires into a session that no longer exists.
 */
static void host_deadline_disarm(void)
{
 wpe_timer_del(g_host_deadline);
 g_host_deadline = WPE_TIMER_NONE;
 g_host_deadline_due = 0;
}

/* How often a hosted turn is checked for silence, and the name the notice
   gives the engine's process. */
#define HOST_LIVE_TICK_MS   250L
#define HOST_LIVE_PROCESS   "the agent engine"

static int         g_host_live_timer = WPE_TIMER_NONE;  /* repeating: present only during a turn */
static wpe_ai_live g_host_live;                         /* what this turn's wait has said so far */

/**
 * host_live_read_session - What the hosted engine says about itself, for one heartbeat.
 * @in: the facts the owner decides from.
 *
 * The only place that reads the engine's last output, so the notice sees one
 * session and one clock.  The engine is a process the editor cannot ask, so
 * only the silence is known.
 */
static void host_live_read_session(wpe_ai_live_in *in)
{
 memset(in, 0, sizeof *in);
 in->now_ms = wpe_http_now_ms();
 in->phase = WPE_AI_LIVE_PHASE_PROCESS;
 in->silence_ms = in->now_ms - wpe_host_last_output_ms(g_host);
 in->notice_key_s = wpe_ai_stall_notice_seconds();
}

/**
 * host_live_write_notice - Tell the user the hosted engine has been quiet a while.
 * @in: this heartbeat's facts.
 *
 * What the user gets: one pane row that says the engine's process is alive,
 * how long it has been quiet and that Esc is theirs; the turn is not ended.
 */
static void host_live_write_notice(const wpe_ai_live_in *in)
{
 char text[WPE_AI_LIVE_LINE_MAX], row[WPE_AI_LIVE_LINE_MAX + sizeof AI_ATTN_MARK];
 char keep[AI_KEY_LABEL_MAX];
 wpe_ai_live_view v;
 memset(&v, 0, sizeof v);
 v.prefix = "[agent]";
 v.phase = in->phase;
 v.silence_s = in->silence_ms / AI_LIVE_MS_PER_S;
 v.is_process = 1;
 v.process_name = HOST_LIVE_PROCESS;
 v.keep_key = ai_live_key_label(WPE_ACT_AI_KEEP_WAITING, keep, sizeof keep);
 wpe_ai_live_notice_text(&v, text, sizeof text);
 WPE_FMT_SHOWN(row, "%s%s", AI_ATTN_MARK, text);
 ai_pane(g_host_win, row, AI_ROLE_ATTENTION, 0);
 wpe_ai_live_notice_written(&g_host_live);
 wpe_ai_trace("host wait notice=%d silence_s=%ld", g_host_live.notices, v.silence_s);
}

/**
 * host_live_notice_stands - Is the user being told the hosted engine is quiet?
 *
 * True from the notice until the engine speaks or the turn ends; it is what
 * puts Keep waiting in the Alt-A menu during a hosted turn.
 */
static int host_live_notice_stands(void)
{
 return g_host && g_host_turn && wpe_ai_live_notice_stands(&g_host_live);
}

/**
 * host_live_keep_waiting - Alt-A W during a hosted turn: put the notice away.
 *
 * The engine is not touched and the turn goes on; the notice returns one
 * notice time later if the silence still lasts.
 */
static void host_live_keep_waiting(void)
{
 wpe_ai_live_keep_waiting(&g_host_live);
 wpe_ai_trace("host wait keep=%d by=key", g_host_live.kept);
}

/**
 * host_live_tick - One heartbeat of a hosted turn: tell a long silence once.
 * @data: unused.
 *
 * Not while a permission box is up (the engine waits for the user then, and
 * the pane is not the user's focus), and not for a window that is gone.
 */
static void host_live_tick(void *data)
{
 wpe_ai_live_in in;
 (void)data;
 if (!g_host || !g_host_turn || g_host_in_prompt || !g_host_win)
  return;
 if (!e_window_is_open(g_host_cn, g_host_win))
  return;
 host_live_read_session(&in);
 if (wpe_ai_live_step(&g_host_live, &in) & WPE_AI_LIVE_DO_NOTICE)
  host_live_write_notice(&in);
}

/**
 * host_live_end - A turn or the session ended: no heartbeat is left running.
 */
static void host_live_end(void)
{
 wpe_timer_del(g_host_live_timer);
 g_host_live_timer = WPE_TIMER_NONE;
 wpe_ai_live_reset(&g_host_live);
}

/**
 * host_live_begin - A turn was sent: watch its silence from now on.
 */
static void host_live_begin(void)
{
 host_live_end();
 g_host_live_timer = wpe_timer_add(HOST_LIVE_TICK_MS, 1, host_live_tick, NULL);
 if (g_host_live_timer < 0)
  g_host_live_timer = WPE_TIMER_NONE;
}

/**
 * host_bring_pane_to_front - Put the pane on top so its last line is read.
 * @f: the window the session was anchored to (gives the desktop).
 *
 * When the session ends after the changeset review, the review's Messages
 * window sits on top of the pane, docked in the same place, and the "session
 * ended" line lands under it where the user cannot see it; uncovering it later
 * showed a stale image of the pane.  Switching to the pane is how the chat
 * surfaces it: a full repaint from the buffer, with the last line in view.
 */
static void host_bring_pane_to_front(FENSTER *f)
{
 ECNT *cn = f->ed;
 FENSTER *wf = ai_pane_existing(cn);
 int wi;
 if (!wf) return;
 if (cn->f[cn->mxedt] == wf) return;        /* already on top */
 for (wi = 1; wi <= cn->mxedt; wi++)
  if (cn->f[wi] == wf) { e_switch_window(cn->edt[wi], wf); return; }
}

/* The editor whose pane a kept "session ended" brings to the front. */
static ECNT *g_host_front_cn;

/**
 * host_front_show - The screen's owner brings the agent's pane to the top.
 * @data: unused.
 *
 * Run at once when no box or held button owns the screen, else once the
 * editor is back in its key loop, so the pane never jumps over a dialog or
 * a drag.  A pane closed meanwhile is not brought.
 */
static void host_front_show(void *data)
{
 ECNT *cn = g_host_front_cn;
 FENSTER *wf;
 (void)data;
 g_host_front_cn = NULL;
 if (!cn) return;
 wf = ai_pane_existing(cn);
 if (wf) host_bring_pane_to_front(wf);
}

/**
 * host_bring_pane_later - Ask the screen's owner to bring the pane to the top.
 * @cn: the editor the session was anchored to.
 */
static void host_bring_pane_later(ECNT *cn)
{
 g_host_front_cn = cn;
 wpe_paint_show(host_front_show, NULL, "the agent's pane");
}

static void host_end_deferred_clear(void);

static void e_ai_host_end(const char *why)
{
 host_end_deferred_clear();
 host_deadline_disarm();
 host_live_end();
 g_host_interrupting = 0;
 if (g_host_fd >= 0) { wpe_fd_del(g_host_fd); g_host_fd = -1; }
 if (g_host) { wpe_host_free(g_host); g_host = NULL; }
 wpe_ai_trace("host end notice=%s", why ? why : "(none)");
 if (g_host_win && why) {
  ai_pane(g_host_win, why, AI_ROLE_MACHINERY, 1);
  host_bring_pane_later(g_host_win->ed);
 }
 g_host_win = NULL; g_host_cn = NULL; g_host_turn = 0;
 free(g_host_root); g_host_root = NULL;
}

/**
 * host_end_session_notice - End the session and say so in the pane.
 *
 * The one line every way of ending a session shows, "[agent] <engine> session
 * ended", so the user reads the same words whether the prompt was left empty,
 * the CLI exited, or an interrupted turn ran past its bound.
 */
static void host_end_session_notice(void)
{
 char l[120];
 snprintf(l, sizeof l, "[agent] %.80s session ended", host_engine_name());
 e_ai_host_end(l);
}

/* How long the end of an engine that said nothing is waited for, at most, once its stream closed. */
#define HOST_END_REPORT_MS 500L
#define HOST_END_FALLBACK_MAX 160

static int  g_host_end_deferred;       /* the session's end waits for the report of the engine's exit */
static int  g_host_end_timer = WPE_TIMER_NONE;      /* the bound of that wait */
static char g_host_end_fallback[HOST_END_FALLBACK_MAX];  /* what is said when the exit is not what explains it */

/**
 * host_end_judged - End the session, saying why when the engine's command could not be run.
 * @fallback: the line to say when the engine ended in the ordinary way.
 */
static void host_end_judged(const char *fallback)
{
 char why[HOST_END_FALLBACK_MAX], line[360];

 g_host_end_deferred = 0;
 if (!g_host)
  return;
 if (wpe_host_run_failure(g_host, why, sizeof why)) {
  WPE_FMT_SHOWN(line, "[agent] could not run %.80s: %.160s", host_engine_name(), why);
  e_ai_host_end(line);
  return;
 }
 e_ai_host_end(fallback);
}

/** host_end_deferred_clear - Drop a wait for the engine's exit: the session ended by another way. */
static void host_end_deferred_clear(void)
{
 wpe_timer_del(g_host_end_timer);
 g_host_end_timer = WPE_TIMER_NONE;
 g_host_end_deferred = 0;
}

/** host_end_reported - The children's owner reported the engine's exit: the wait for it is over. */
static void host_end_reported(void *ud)
{
 (void)ud;
 if (!g_host_end_deferred)
  return;
 host_end_deferred_clear();
 host_end_judged(g_host_end_fallback);
}

/** host_end_report_late - The exit was not reported within the bound: the session ends in the ordinary words. */
static void host_end_report_late(void *data)
{
 (void)data;
 g_host_end_timer = WPE_TIMER_NONE;      /* a one-shot is gone once it has run */
 if (g_host_end_deferred)
  host_end_judged(g_host_end_fallback);
}

/**
 * host_end_defer - Wait, event driven and bounded, for the report of the engine's exit before saying why the session ended.
 * @fallback: the line to say if the exit explains nothing.
 *
 * The stream's hang-up can reach the editor a moment before the report of the exit does; the stream is
 * not watched meanwhile (it would wake the loop again and again), and the report ends the session.
 */
static void host_end_defer(const char *fallback)
{
 WPE_FMT_SHOWN(g_host_end_fallback, "%s", fallback);
 if (g_host_fd >= 0) { wpe_fd_del(g_host_fd); g_host_fd = -1; }
 g_host_end_deferred = 1;
 wpe_host_on_end(g_host, host_end_reported, NULL);
 g_host_end_timer = wpe_timer_add(HOST_END_REPORT_MS, 0, host_end_report_late, NULL);
 if (g_host_end_timer < 0)
  g_host_end_timer = WPE_TIMER_NONE;
}

/**
 * host_end_after_exit - The engine is gone (its stdout closed, or a message could not be sent): end the session.
 * @fallback: the line to say when the engine ended in the ordinary way.
 *
 * What the user gets: a hosted command that names no program, or one that cannot be run, is told so
 * ("could not run ...: the program was not found") whichever the editor learns first, the hang-up or
 * the failed send; they are two ways of seeing the same exit.
 */
static void host_end_after_exit(const char *fallback)
{
 if (!g_host)
  return;
 if (g_host_end_deferred)
  return;
 if (wpe_host_end_awaited(g_host))
  host_end_defer(fallback);
 else
  host_end_judged(fallback);
}

/** host_end_hung_up - The engine closed its stdout: end the session, in the words the cause deserves. */
static void host_end_hung_up(void)
{
 char l[120];

 WPE_FMT_SHOWN(l, "[agent] %.80s session ended", host_engine_name());
 host_end_after_exit(l);
}

/**
 * host_take_checkpoint - Checkpoint the workspace for a hosted session, and say so.
 * @f: the window the session is anchored to (its pane shows the line).
 *
 * The hosted engine edits files on disk with its own tools, so the checkpoint
 * is taken at session start, whatever the dial, and the whole session is
 * reviewable and revertible when it ends (Alt-A g, then Esc).  It used to be
 * taken silently; the pane now shows the same "[agent] checkpoint taken" line
 * the built-in loop shows, so the user knows the safety net is there before
 * the first turn goes out.  It is shown only when the checkpoint is real, so a
 * session whose before images could not be saved does not promise a revert the
 * session could not keep; the pane says that failure in its own words and then
 * what it costs (ai_say_checkpoint_state).
 * Return: WPE_AI_CK_*, or AI_CK_WINDOW_GONE; the line above is said only for a checkpoint that was not
 * stopped (the stop's own sentence is the caller's, host_checkpoint_lets_start).
 */
static int host_take_checkpoint(FENSTER *f)
{
 int how = ai_checkpoint_take(f->ed, f);

 if (how == WPE_AI_CK_TAKEN || how == WPE_AI_CK_NOT_TAKEN) ai_say_checkpoint_state(f);
 return how;
}

/**
 * host_checkpoint_lets_start - Take the session's checkpoint and answer whether the session may start.
 * @f: the window the session is anchored to; @why: receives the line that ends the session when it may not
 * (empty when nothing is to be said: the editor is ending or the window is gone).
 * Return: 1 to go on, 0 after Esc, the tool limit, or when the window closed during the wait.
 *
 * What the user gets: Esc in the checkpoint's box at the start of a hosted session ends it before the engine
 * is watched or sent anything, with "[agent] stopped while the checkpoint was taken; the session was not started".
 */
static int host_checkpoint_lets_start(FENSTER *f, char *why, size_t sz)
{
 int how = host_take_checkpoint(f);

 (void)wpe_fmt_shown(why, sz, "%s", "");
 if (how == WPE_AI_CK_STOPPED || how == WPE_AI_CK_LATE) {
  ai_checkpoint_sentence(how, AI_CK_TAIL_HOST, why, sz);
  return 0;
 }
 return how != AI_CK_WINDOW_GONE;
}

/* Non-host code (e.g. Options > Disable) asks whether a host is up. */
int  wpe_ai_host_active(void) { return g_host != NULL; }
void wpe_ai_host_shutdown(void) { if (g_host) e_ai_host_end(NULL); }

static void host_ev_text(const char *text, void *ud)
{ ai_pane_multiline((FENSTER *)ud, text, AI_ROLE_ASSISTANT, 0); }

static void host_ev_tool(const char *tool, const char *arg, void *ud)
{
 char l[720];
 snprintf(l, sizeof l, "[agent] %s %.640s", tool, arg ? arg : "");
 ai_pane((FENSTER *)ud, l, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("host tool=%s arg=%s", tool, arg ? arg : "");
}

static void host_ev_file(const char *path, void *ud)
{
 FENSTER *f = ud;
 char l[1200];
 wpe_ai_reload_open_window(f, path);         /* refresh the open buffer, one undo */
 snprintf(l, sizeof l, "[agent] edited %.1100s", path ? path : "");
 ai_pane(f, l, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("host edit=%s", path ? path : "");
}

static void host_ev_notice(const char *text, void *ud)
{ ai_pane((FENSTER *)ud, text ? text : "", AI_ROLE_MACHINERY, 0); }

/**
 * host_turn_end_notice - Tell the user how the turn ended and what comes next.
 * @f: the pane's window; @summary: the CLI's result text; @is_error: its flag.
 *
 * The assistant text already streamed, so the result field is not repeated on
 * success.  An error is named; a turn the user interrupted with Esc says so,
 * so the shorter answer is not mistaken for the engine's own ending; a normal
 * end says how to continue.  All three name Alt-A g as the way on.
 */
static void host_turn_end_notice(FENSTER *f, const char *summary, int is_error)
{
 char l[720];
 if (is_error)
  snprintf(l, sizeof l, "[agent] error: %.640s", (summary && summary[0]) ? summary : "run failed");
 else if (g_host_interrupting)
  snprintf(l, sizeof l, "[agent] turn interrupted - Alt-A g continues, Esc there ends");
 else
  snprintf(l, sizeof l, "[agent] turn complete - Alt-A g continues, Esc there ends");
 ai_pane(f, l, AI_ROLE_MACHINERY, 0);
}

/**
 * host_turn_finish - Leave the turn: no turn streams, no interrupt is pending.
 *
 * Drops the bound armed by an interrupt, so an engine that complied in time is
 * never ended by a timer meant for one that did not.
 */
static void host_turn_finish(void)
{
 host_deadline_disarm();
 host_live_end();
 g_host_interrupting = 0;
 g_host_turn = 0;
}

static void host_ev_result(const char *summary, int is_error, void *ud)
{
 FENSTER *f = ud;
 host_turn_end_notice(f, summary, is_error);
 wpe_ai_trace("host result is_error=%d interrupted=%d", is_error, g_host_interrupting);
 host_turn_finish();
}

/**
 * ai_host_tool_class - Class a CLI tool the way the built-in loop classes its own.
 * @name: the tool name from the can_use_tool request.
 *
 * The dial reads "edits" as "file edits pass, anything that runs or reaches
 * out asks".  The CLI's Bash, WebFetch and WebSearch are the commands; its
 * Write, Edit, MultiEdit and NotebookEdit are the writes; its Read, Grep,
 * Glob, LS and NotebookRead are the reads, judged by the workspace scope; a
 * tool the editor does not know asks rather than passing as if it were an
 * edit, which is how a web fetch used to be auto-approved under edits.
 * Return: HOST_TOOL_CLASS_COMMAND, HOST_TOOL_CLASS_WRITE, HOST_TOOL_CLASS_READ
 * or HOST_TOOL_CLASS_OTHER.
 */
static enum host_tool_class ai_host_tool_class(const char *name)
{
 if (!name) return HOST_TOOL_CLASS_OTHER;
 if (!strcmp(name, HOST_TOOL_BASH))      return HOST_TOOL_CLASS_COMMAND;
 if (!strcmp(name, HOST_TOOL_WEBFETCH))  return HOST_TOOL_CLASS_COMMAND;
 if (!strcmp(name, HOST_TOOL_WEBSEARCH)) return HOST_TOOL_CLASS_COMMAND;
 if (!strcmp(name, HOST_TOOL_WRITE))     return HOST_TOOL_CLASS_WRITE;
 if (!strcmp(name, HOST_TOOL_EDIT))      return HOST_TOOL_CLASS_WRITE;
 if (!strcmp(name, HOST_TOOL_MULTIEDIT)) return HOST_TOOL_CLASS_WRITE;
 if (!strcmp(name, HOST_TOOL_NOTEBOOKEDIT)) return HOST_TOOL_CLASS_WRITE;
 if (!strcmp(name, HOST_TOOL_READ))      return HOST_TOOL_CLASS_READ;
 if (!strcmp(name, HOST_TOOL_GREP))      return HOST_TOOL_CLASS_READ;
 if (!strcmp(name, HOST_TOOL_GLOB))      return HOST_TOOL_CLASS_READ;
 if (!strcmp(name, HOST_TOOL_LS))        return HOST_TOOL_CLASS_READ;
 if (!strcmp(name, HOST_TOOL_NOTEBOOKREAD)) return HOST_TOOL_CLASS_READ;
 return HOST_TOOL_CLASS_OTHER;
}

/**
 * ai_host_tool_is_web - Is this one of the host engine's two network tools?
 * @name: the tool the CLI named.
 *
 * The web switch has to recognise them by name here, because the host engine
 * runs its own tools and only reports them: there is no dispatcher of ours to
 * gate.
 * Return: 1 for WebSearch and WebFetch.
 */
static int ai_host_tool_is_web(const char *name)
{
 if (!name) return 0;
 return !strcmp(name, HOST_TOOL_WEBFETCH) || !strcmp(name, HOST_TOOL_WEBSEARCH);
}

/**
 * host_loop_kind - What a CLI tool does to the workspace, for the loop detector.
 * @name: the tool the engine named.
 * Return: the kind the built-in loop gives the same sort of tool.
 */
static enum wpe_ai_loop_kind host_loop_kind(const char *name)
{
 enum host_tool_class cls = ai_host_tool_class(name);
 if (ai_host_tool_is_web(name)) return WPE_AI_LOOP_WEB;
 if (cls == HOST_TOOL_CLASS_READ) return WPE_AI_LOOP_LOOK;
 if (cls == HOST_TOOL_CLASS_WRITE) return WPE_AI_LOOP_WRITE;
 if (cls == HOST_TOOL_CLASS_COMMAND) return WPE_AI_LOOP_COMMAND;
 return WPE_AI_LOOP_OTHER;
}

/**
 * host_loop_begin_turn - A new task goes to the engine: its calls are counted from nothing.
 */
static void host_loop_begin_turn(void)
{
 wpe_ai_loop_init(&g_host_loop);
 g_host_loop_said = 0;
}

/**
 * host_loop_read_state - The state of the file a hosted Read names, for the loop detector.
 * @tool: the engine's tool; @path: the file it names, or NULL.
 * Return: the state's number, 0 when the call is not a read of a file (nothing is known).
 *
 * The path is the engine's: relative to the folder it was started in.
 */
static unsigned long host_loop_read_state(const char *tool, const char *path)
{
 char *joined;
 unsigned long state;
 if (!path || !*path || strcmp(tool, HOST_TOOL_READ) != 0) return 0;
 if (path[0] == '/' || !g_host_root) return ai_loop_stamp_file(0, path);
 joined = wpe_fmt_dup("%s/%s", g_host_root, path);
 if (!joined) return 0;
 state = ai_loop_stamp_file(0, joined);
 free(joined);
 return state;
}

/**
 * host_loop_say - Say once that the engine keeps asking for the same thing.
 * @f: the pane's window.
 *
 * The engine has rules of its own: it reads a file again after it shortened
 * its context and runs helpers side by side.  So the turn is never ended
 * for this; the pane says it and Esc is the user's.
 */
static void host_loop_say(FENSTER *f)
{
 if (g_host_loop_said) return;
 g_host_loop_said = 1;
 ai_pane(f, AI_HOST_LOOP_LINE, AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("host loop said");
}

/**
 * host_ev_call - Count a tool the engine is about to run.
 * @tool: the engine's tool; @identity: the call by its whole input and the sub-agent
 * that asked; @path: the file it names or NULL; @ud: the pane's window.
 *
 * The engine runs its own tools, so nothing is answered from memory here.  A
 * read of a file is the same call only while the file is as it was; a search
 * or a listing has no known state and is never counted; a write the engine
 * made (host_ev_written) and any command it ran start the count again.
 */
static void host_ev_call(const char *tool, const char *identity, const char *path, void *ud)
{
 enum wpe_ai_loop_kind kind = host_loop_kind(tool);
 if (wpe_ai_loop_begin_read(&g_host_loop, kind, tool, identity, NULL,
                            host_loop_read_state(tool, path)) == WPE_AI_LOOP_SKIP)
  wpe_ai_trace("host repeat tool=%s", tool);
 if (kind == WPE_AI_LOOP_COMMAND) wpe_ai_loop_end(&g_host_loop, kind, NULL, 0, 0);
 if (wpe_ai_loop_stuck(&g_host_loop)) host_loop_say((FENSTER *)ud);
}

/**
 * ai_host_tool_asks_under_edits - Does this class need the box under "edits"?
 * @cls: the tool's class.
 *
 * Only a write passes on the dial's word; a command and anything unclassified
 * ask, so the user sees every request that is not a file edit.
 * Return: 1 when the dial position edits must still ask, 0 when it may pass.
 */
static int ai_host_tool_asks_under_edits(enum host_tool_class cls)
{
 if (cls == HOST_TOOL_CLASS_WRITE) return 0;
 return 1;
}

/* What the workspace scope says about a hosted tool's request. */
enum host_scope_answer {
 HOST_SCOPE_DIAL,                       /* inside the scope: the dial decides   */
 HOST_SCOPE_ALLOW,                      /* beyond it, and the user said yes     */
 HOST_SCOPE_DENY                        /* beyond it and refused, or no path    */
};

/**
 * host_path_names_a_home - Does this path start with a home-folder mark (`~`, `~/x`, `~user/x`)?
 * @path: the path a hosted tool's request carried.
 *
 * The user is protected from an engine that expands `~`: such a path is not a
 * file below the workspace, whatever the editor would make of it by joining it
 * to the workspace folder, so it must never be auto-approved as one.
 * Return: 1 when the path starts with `~`.
 */
static int host_path_names_a_home(const char *path)
{
 return path[0] == '~';
}

/**
 * ai_host_scope_path - The place a hosted tool's request is about.
 * @name: the CLI's tool name; @path: the path its request carried, or NULL;
 * @buf/@sz: room for the path made absolute.
 *
 * The path the request names is the one judged.  The engine runs in the
 * workspace's folder (g_host_root), so a relative path and a search that
 * names no path both mean a place below that folder, and are judged there,
 * whatever folder the editor itself was started in.  Any other tool of the
 * file classes that names no path cannot be judged, and what cannot be judged
 * is refused, never passed by its class.  A path that starts with `~` is not
 * a place below the workspace either: an engine that expands it reaches a
 * home folder, so it cannot be judged and is refused.
 * Return: the path to judge, or NULL when there is none, it names a home
 * folder, or it does not fit.
 */
static const char *ai_host_scope_path(const char *name, const char *path, char *buf, size_t sz)
{
 if (!path || !path[0]) {
  if (strcmp(name, HOST_TOOL_GREP) && strcmp(name, HOST_TOOL_GLOB)) return NULL;
  path = AI_TOOL_LIST_DIR_DEFAULT;
 }
 if (host_path_names_a_home(path)) return NULL;
 if (path[0] == '/' || !g_host_root) return path;
 if (wpe_path_join(buf, sz, g_host_root, path) != 0) return NULL;   /* one separator, even when the root ends in one */
 return buf;
}

/**
 * host_tool_judged_as_write - Is this request judged as a write beyond the workspace would be?
 * @cls: the tool's class; @path: the path its request carried, or NULL.
 *
 * The file-editing tools are writes.  A tool the editor does not know that
 * still names a path is held to the same rule, the strictest one: a grant
 * for reads does not widen it, and beyond the workspace it asks at every
 * dial, so a new tool of the engine cannot reach a file the scope would
 * refuse just because its name is not on the editor's list.
 * Return: 1 when the request takes the write judgement.
 */
static int host_tool_judged_as_write(enum host_tool_class cls, const char *path)
{
 if (cls == HOST_TOOL_CLASS_WRITE) return 1;
 return cls == HOST_TOOL_CLASS_OTHER && path && path[0];
}

/**
 * host_say_refusal - Say in the pane, and in the trace, that a hosted request was refused and why.
 * @f: the window the pane belongs to; @why: the sentence the engine reads too.
 */
static void host_say_refusal(FENSTER *f, const char *why)
{
 wpe_ai_pane_error(f, why);
 wpe_ai_trace("host act refused: %s", why);
}

/* How the sentence of a refused request ends: what did not happen.  Named only by host_outcome_of. */
#define HOST_NOTHING_WRITTEN "nothing was written"
#define HOST_NOTHING_READ "nothing was read"
#define HOST_NOTHING_RUN "nothing was run"

/**
 * host_outcome_of - What did not happen when a hosted request of this class is refused.
 * @cls: the tool's class.
 *
 * What the user gets: the refusal says the true thing for the tool that was asked, in the pane and to
 * the engine: a file edit was not written, a read of a file or folder was not read, and a command, a
 * tool the editor does not know (also when it names a place) or anything else was not run.  The one
 * owner of these three sentences on the hosted side: the reader of the request (we_ai_host.c) ends its
 * reasons before them, and every refusal below adds them here.
 * Return: the words, with no leading separator.
 */
static const char *host_outcome_of(enum host_tool_class cls)
{
 if (cls == HOST_TOOL_CLASS_WRITE) return HOST_NOTHING_WRITTEN;
 if (cls == HOST_TOOL_CLASS_READ) return HOST_NOTHING_READ;
 return HOST_NOTHING_RUN;
}

/**
 * host_no_place_refusal - Refuse a hosted request whose path names no place the scope can judge.
 * @f: the window the pane belongs to; @cls/@name: the tool's class and the CLI's name for it;
 * @path: the path its request carried, or NULL; @why/@whysz: receive the sentence of the refusal.
 *
 * What the user gets: a path with a `~` in front, a request with no path, or a path the editor
 * cannot place is not the user's no.  The pane says why it was refused and the engine reads the
 * same sentence, for a read as for a write, so neither takes it for an answer the user never gave,
 * and it ends with what did not happen for this kind of tool (host_outcome_of).
 * The one place that words this refusal.
 */
static void host_no_place_refusal(FENSTER *f, enum host_tool_class cls, const char *name, const char *path,
                                  char *why, size_t whysz)
{
 if (path && host_path_names_a_home(path)) {
  wpe_ai_trace("host %s path starts with ~: refused", name);
  (void)wpe_fmt_shown(why, whysz, "%s names %s, a place the editor cannot judge; %s", name, path,
                      host_outcome_of(cls));
 } else {
  wpe_ai_trace("host %s names no path: refused", name);
  (void)wpe_fmt_shown(why, whysz, "%s names no place the editor can judge; %s", name, host_outcome_of(cls));
 }
 host_say_refusal(f, why);
}

/**
 * host_scope_decide_place - Judge one place a hosted read names by the workspace scope.
 * @f: the window the pane belongs to; @name: the CLI's tool; @cls: its class;
 * @path: the place, or NULL; @why/@whysz: receive the sentence when the
 * request was refused for a path the editor cannot place.
 *
 * The scope is the same one the editor's own tools answer to: inside it, the
 * dial decides as it always did; beyond it the user is asked at every dial,
 * auto included, with the read box.  A read of `~`, or with no path, is
 * refused with its reason (@why), never with the user's "no".
 * Return: HOST_SCOPE_DIAL, HOST_SCOPE_ALLOW or HOST_SCOPE_DENY.
 */
static enum host_scope_answer host_scope_decide_place(FENSTER *f, const char *name, enum host_tool_class cls,
                                                      const char *path, char *why, size_t whysz)
{
 char folder[AI_LANDING_PLACE_MAX], abs[WPE_PATH_RESOLVED_MAX];
 const char *target;
 enum ai_scope_verdict verdict;
 target = ai_host_scope_path(name, path, abs, sizeof abs);
 if (!target) {
  host_no_place_refusal(f, cls, name, path, why, whysz);
  return HOST_SCOPE_DENY;
 }
 verdict = ai_scope_ask_read(f, name, target, folder, sizeof folder);
 if (verdict == AI_SCOPE_INSIDE_SCOPE) return HOST_SCOPE_DIAL;
 if (verdict == AI_SCOPE_USER_ALLOWED) return HOST_SCOPE_ALLOW;
 return HOST_SCOPE_DENY;
}

/**
 * host_scope_decide - Judge a hosted read tool by every place it names.
 * @f: the window the pane belongs to; @name: the CLI's tool; @cls: its class;
 * @act: the request read whole; @why/@whysz: receive the sentence of a refusal.
 *
 * What the user gets: a read that names a second place, or a Glob whose pattern
 * lies beyond the workspace whatever its path, is judged on each place
 * (host_scope_decide_place), so the one beyond is asked about at auto and is not
 * hidden behind the path inside.  A read whose path key names no place (none,
 * or an array) is judged as such first, so a Read is refused and a search is
 * judged at the working folder, and then on the other places it names.  A no or a place the editor cannot judge
 * refuses the request; a yes to a place beyond lets it pass the dial.  A write
 * is not judged here but by host_write_decides, in the box that shows what it
 * writes, and a command or a tool the editor does not know is not judged here.
 * Return: HOST_SCOPE_DIAL, HOST_SCOPE_ALLOW or HOST_SCOPE_DENY.
 */
static enum host_scope_answer host_scope_decide(FENSTER *f, const char *name, enum host_tool_class cls,
                                                const wpe_host_act *act, char *why, size_t whysz)
{
 enum host_scope_answer answer = HOST_SCOPE_DIAL, one;
 int i;
 if (cls != HOST_TOOL_CLASS_READ) return HOST_SCOPE_DIAL;
 if (!act->path || act->npaths == 0) answer = host_scope_decide_place(f, name, cls, act->path, why, whysz);
 if (answer == HOST_SCOPE_DENY) return HOST_SCOPE_DENY;
 for (i = 0; i < act->npaths; i++) {
  one = host_scope_decide_place(f, name, cls, act->paths[i], why, whysz);
  if (one == HOST_SCOPE_DENY) return HOST_SCOPE_DENY;
  if (one == HOST_SCOPE_ALLOW) answer = HOST_SCOPE_ALLOW;
 }
 return answer;
}

/* What the engine reads when the editor's own refusal does not fit the room of a reason. */
#define HOST_REFUSAL_FALLBACK "the request could not be shown whole; it was not run"

/**
 * host_refusal_to_why - Give the engine the reason a question was refused, not the user's "no".
 * @sentence: the refusal as the built-in loop gives its model; @why/@whysz: receive the engine's copy.
 *
 * What the user gets: a request that was too long to be asked is told to the engine as such, so the
 * engine does not report that the user refused it.  When the sentence does not fit, the engine
 * reads a fixed one.
 */
static void host_refusal_to_why(const char *sentence, char *why, size_t whysz)
{
 if (wpe_fmt_whole(why, whysz, "%s", sentence) == WPE_FMT_OK) return;
 (void)wpe_fmt_shown(why, whysz, "%s", HOST_REFUSAL_FALLBACK);
}

/* What the box shows for a request that carries no field at all. */
#define HOST_NO_FIELDS "(no fields)"

/**
 * host_fields_need_rows - Is this request asked field by field, in the rows of the paging box?
 * @act: the request read whole; @shown: its short argument (the command, the URL, the query).
 *
 * A request with only its main field is asked as it always was, in the pane.  A request with more
 * fields (a command that runs in the background, a fetch with a prompt), or a tool whose request has
 * no main field to show, is asked with all of them.
 * Return: 1 for rows.
 */
static int host_fields_need_rows(const wpe_host_act *act, const char *shown)
{
 return act->nfields > 1 || !shown[0];
}

/**
 * host_field_rows_free - Give back the rows host_field_rows made.
 * @rows: the rows; @n: how many.
 */
static void host_field_rows_free(char **rows, int n)
{
 int i;
 for (i = 0; i < n; i++) free(rows[i]);
 free(rows);
}

/**
 * host_field_rows - One row, "name: value", for each field of a request.
 * @act: the request read whole; @n: receives how many rows.
 *
 * What the user gets: every key the request carries is on a row of the question, in the order the
 * reader gave them, with the main one first.  A request with no field says so on its one row.
 * Return: the malloc'd rows, or NULL out of memory.
 */
static char **host_field_rows(const wpe_host_act *act, int *n)
{
 int i, count = act->nfields > 0 ? act->nfields : 1;
 char **rows = calloc((size_t)count, sizeof *rows);
 if (!rows) return NULL;
 for (i = 0; i < count; i++) {
  if (act->nfields > 0) rows[i] = wpe_fmt_dup("%s: %s", act->fields[i].name, act->fields[i].text);
  else rows[i] = wpe_fmt_dup("%s", HOST_NO_FIELDS);
  if (!rows[i]) {
   host_field_rows_free(rows, i);
   return NULL;
  }
 }
 *n = count;
 return rows;
}

/**
 * host_dial_asks_fields - Ask the dial or the user about a request with all of its fields.
 * @f: the window the pane belongs to; @cls: the tool's class; @what: the tool and its short argument;
 * @act: the request; @refusal: receives the refusal when the question could not be put.
 * Return: 1 allow, 0 deny.
 */
static int host_dial_asks_fields(FENSTER *f, enum host_tool_class cls, const char *what, const wpe_host_act *act,
                                 char **refusal)
{
 int n = 0, allowed;
 char **rows = host_field_rows(act, &n);
 if (!rows) {
  *refusal = strdup(AI_APPROVAL_NO_MEMORY);
  return 0;
 }
 allowed = ai_agent_approve_fields(f, what, (const char *const *)rows, n, ai_host_tool_asks_under_edits(cls),
                                   AI_NOUN_REQUEST, refusal);
 host_field_rows_free(rows, n);
 return allowed;
}

/**
 * host_dial_decides - Answer a hosted request the workspace scope let through.
 * @f: the window the pane belongs to; @cls: the tool's class; @name/@shown:
 * the tool and its short argument, for the box and the pane; @act: the request read whole.
 *
 * A request with more than its main field, or none, is asked with every field, one on each row of
 * the paging box (host_dial_asks_fields).
 *
 * A read inside the scope is never asked about, at any dial, exactly as the
 * editor's own read_file, list_dir, grep and glob are not: one judge gives one
 * answer, so the same file is not free to one engine and asked about by the
 * other.  Everything else goes to the dial (auto passes it, edits passes
 * writes and asks for the rest, ask asks).
 * @why/@whysz: receive the refusal's sentence when the question could not be
 * shown whole, so nobody denied the request: the pane has already said why and
 * the engine reads the same words, never "Denied by the user".
 * Return: 1 allow, 0 deny.
 */
static int host_dial_decides(FENSTER *f, enum host_tool_class cls, const char *name,
                             const char *shown, const wpe_host_act *act, char *why, size_t whysz)
{
 char *what, *refusal;
 int allowed;
 if (cls == HOST_TOOL_CLASS_READ) return 1;
 what = wpe_fmt_dup("%s %s", name, shown);
 if (!what) return 0;
 if (host_fields_need_rows(act, shown))
  allowed = host_dial_asks_fields(f, cls, what, act, &refusal);
 else
  allowed = ai_agent_approve(f, what, ai_host_tool_asks_under_edits(cls), AI_NOUN_REQUEST, &refusal);
 if (refusal) host_refusal_to_why(refusal, why, whysz);
 free(refusal);
 free(what);
 return allowed;
}

/**
 * host_write_place - The place a hosted write lands, spelled as the checkpoint's record spells it.
 * @f: the window the pane belongs to; @name: the CLI's tool; @path: the path its request named;
 * @buf/@sz: room for the place.
 *
 * A relative path means a place below the folder the engine runs in, and a link on the way leads
 * to the place the write really reaches, the same place the editor's own write is copied under.
 * One function for the copy before the answer and the note after the write, so a file reached
 * through a linked workspace is copied and listed under one name.
 * Return: the place (in @buf), or NULL when the request names none or it does not fit.
 */
static const char *host_write_place(FENSTER *f, const char *name, const char *path, char *buf, size_t sz)
{
 char abs[WPE_PATH_RESOLVED_MAX];
 const char *target = ai_host_scope_path(name, path, abs, sizeof abs);
 if (!target) return NULL;
 wpe_ai_path_real(f, target, buf, sz);
 if (buf[0]) return buf;
 if (wpe_ai_path_lexical(target, buf, sz) != 0) return NULL;
 return buf;
}

/* What a hosted write's box says for a field the engine did not send, and what the engine and the pane
   read when the box could not be put up. */
#define HOST_FIELD_NOT_SENT "(not sent)"
/* The words of the old side of a NotebookEdit's box when the cell it replaces cannot be shown. */
#define HOST_CELL_WHY_MAX     400
#define HOST_CELL_NOTE_ROOM   48
#define HOST_CELL_TYPE_UNKNOWN "(unknown)"
#define HOST_CELL_MODE_INSERT "insert"
#define HOST_CELL_MODE_DEFAULT "replace"

static char *host_cell_rows(const wpe_host_act *act, const char *type, const char *source);
static const char *host_cell_mode(const wpe_host_act *act);
#define HOST_WRITE_NOT_SHOWN "the change could not be shown"
/* How a head field of a cell shows a control byte: the first printable byte is a space, and 0x7f
   (DEL) is not printable. */
#define HOST_HEAD_FIRST_PRINTABLE 0x20
#define HOST_HEAD_DEL 0x7f
/* The most bytes an Edit or MultiEdit may change (places times the lengths of the two texts), so the box
   of an Edit stays one a person can read through; more is refused with a sentence. */
#define HOST_EDIT_CHANGED_MAX (1024UL * 1024UL)

/**
 * host_say_not_shown - Say that the box of a hosted request could not be put up, and what did not happen.
 * @cls: the tool's class; @why/@whysz: receive the sentence.
 *
 * What the user gets: the pane and the engine read that the change could not be shown, ending with the
 * words that are true for this tool (host_outcome_of), so an unknown tool is not said to have written.
 */
static void host_say_not_shown(enum host_tool_class cls, char *why, size_t whysz)
{
 (void)wpe_fmt_shown(why, whysz, "%s; %s", HOST_WRITE_NOT_SHOWN, host_outcome_of(cls));
}

/**
 * host_mark_name - The word the trace uses for the mark of a hosted write's box.
 * @mark: an AI_WRITE_MARK_* value.
 */
static const char *host_mark_name(int mark)
{
 if (mark == AI_WRITE_MARK_OUTSIDE) return "outside";
 if (mark == AI_WRITE_MARK_PROTECTED) return "protected";
 if (mark == AI_WRITE_MARK_OWN_PLACE) return "own-place";
 return "none";
}

/**
 * host_head_add_byte - Add one byte of a head field to the text, the way the box shows it.
 * @t: the heap text being built; @c: the byte.
 */
static void host_head_add_byte(WpeFmtText *t, unsigned char c)
{
 if (c == '\n') wpe_fmt_add(t, "\\n");
 else if (c == '\r') wpe_fmt_add(t, "\\r");
 else if (c == '\\') wpe_fmt_add(t, "\\\\");
 else if (c < HOST_HEAD_FIRST_PRINTABLE || c == HOST_HEAD_DEL) wpe_fmt_add(t, "\\x%02x", c);
 else wpe_fmt_add_bytes(t, (const char *)&c, 1);
}

/**
 * host_head_field - A field of a NotebookEdit's head lines, made safe to show on a row of its own.
 * @value: what the engine sent, or NULL when it did not send it.
 *
 * What the user gets: a cell id or a mode with a newline in it cannot start a row of its own and
 * pass for another field of the request; the newline and every other control byte show as an
 * escape (`\n`, `\x01`), so the row says what the engine sent.
 * Return: the malloc'd text ("(not sent)" for NULL), or NULL when memory is short.
 */
static char *host_head_field(const char *value)
{
 WpeFmtText t;
 const unsigned char *p;
 if (!value) value = HOST_FIELD_NOT_SENT;
 wpe_fmt_begin_heap(&t);
 for (p = (const unsigned char *)value; *p; p++) host_head_add_byte(&t, *p);
 return wpe_fmt_end_heap(&t, NULL);
}

/**
 * host_act_cell_text - The rows a NotebookEdit shows: its cell, its mode, its type, then the source.
 * @act: a CELL act.
 *
 * What the user gets: the cell that is changed and how, above the source that goes in, so the box
 * says what the engine's request says and nothing less.
 * Return: the malloc'd text, or NULL when memory is short.
 */
static char *host_act_cell_text(const wpe_host_act *act)
{
 return host_cell_rows(act, act->cell_type, act->content);
}

/**
 * host_cell_rows - The rows of one side of a NotebookEdit's box: the cell, the mode, the type, the source.
 * @act: a CELL act; @type: the cell type this side shows (NULL for "not sent"); @source: its source.
 * Return: the malloc'd text, or NULL when memory is short.
 */
static char *host_cell_rows(const wpe_host_act *act, const char *type, const char *source)
{
 char *id = host_head_field(act->cell_id);
 char *mode = host_head_field(host_cell_mode(act));
 char *shown = host_head_field(type);
 char *text = NULL;
 if (id && mode && shown) text = wpe_fmt_dup("cell: %s\nmode: %s\ntype: %s\n\n%s", id, mode, shown, source);
 free(id);
 free(mode);
 free(shown);
 return text;
}

/**
 * host_act_cell_old_text - The old side of a NotebookEdit's box: the cell as the notebook holds it now.
 * @act: a CELL act; @json: the notebook's text as host_act_old_text read it, NULL when it did not;
 * @creates: 1 when the notebook is not there; @refused: the sentence host_act_old_text gave when it
 * did not read it.
 *
 * What the user gets: a cell the engine replaces or deletes is shown beside what goes in, as a file's
 * old text is, so the box says what is lost.  A cell the engine inserts has no old text.  A notebook
 * that cannot be read, or has no such cell, is said in the old side's own words and the box is still
 * put up: the user is asked either way.
 * Return: the malloc'd text, or NULL when memory is short.
 */
static char *host_act_cell_old_text(const wpe_host_act *act, const char *json, int creates,
                                    const char *refused)
{
 char why[HOST_CELL_WHY_MAX] = "", gone[HOST_CELL_WHY_MAX + HOST_CELL_NOTE_ROOM];
 char *type = NULL, *source = NULL, *text;
 int shown = 0;
 if (!strcmp(host_cell_mode(act), HOST_CELL_MODE_INSERT)) return strdup("");
 if (creates)
  (void)WPE_FMT_SHOWN(why, "the notebook is not there");
 else if (json)
  shown = wpe_host_notebook_cell(json, act->cell_id, &type, &source, why, sizeof why);
 else
  (void)WPE_FMT_SHOWN(why, "%s", refused);
 if (shown)
  wpe_ai_trace("host notebook old cell shown");
 else
  wpe_ai_trace("host notebook old cell not shown: %s", why);
 if (shown) text = host_cell_rows(act, type, source);
 else {
  (void)WPE_FMT_SHOWN(gone, "(the old cell is not shown: %s)", why);
  text = host_cell_rows(act, HOST_CELL_TYPE_UNKNOWN, gone);
 }
 free(type);
 free(source);
 return text;
}

/**
 * host_act_cell_texts - The two sides of a NotebookEdit's box, once its notebook was read.
 * @act: a CELL act; @old_text: holds the notebook's text on entry and the old side on return;
 * @new_text: receives the new side; @creates: 1 on entry when the notebook is not there, 0 on return
 * (a missing notebook is a cell with nothing to show, never "a new file" of the box).
 */
static void host_act_cell_texts(const wpe_host_act *act, char **old_text, char **new_text, int *creates)
{
 char *json = *old_text;
 *old_text = host_act_cell_old_text(act, json, *creates, "");
 *new_text = host_act_cell_text(act);
 *creates = 0;
 free(json);
}

/**
 * host_act_old_text - The text the file holds now, for the old side of the box.
 * @act: the request; @place: where the file is; @old_text: receives the malloc'd text, "" for a file
 * that is not there; @creates: receives 1 for a file that is not there, else 0; @why/@whysz: receive
 * the sentence of a refusal.
 *
 * What the user gets: only a file that is not there is shown as new.  A file the editor refused to
 * read (a folder, a pipe, one too big) or that holds a NUL byte, which would cut the text the box
 * shows while the engine replaces after it too, is refused with its reason.
 * Return: 1, or 0 with the sentence.
 */
static int host_act_old_text(const wpe_host_act *act, const char *place, char **old_text, int *creates,
                             char *why, size_t whysz)
{
 WpeReadOutcome outcome;
 size_t len;
 char *text = ai_slurp_file_whole(place, &len, &outcome);
 *creates = 0;
 if (!text && wpe_read_outcome_missing(&outcome)) {
  *creates = 1;
  *old_text = strdup("");
  if (!*old_text) host_say_not_shown(HOST_TOOL_CLASS_WRITE, why, whysz);
  return *old_text != NULL;
 }
 if (!text) {
  (void)wpe_fmt_shown(why, whysz, "%s could not be read to show the change; %s", act->path,
                      host_outcome_of(HOST_TOOL_CLASS_WRITE));
  return 0;
 }
 if (len != strlen(text)) {
  free(text);
  (void)wpe_fmt_shown(why, whysz, "%s holds a NUL byte, so the change cannot be shown whole; %s",
                      act->path, host_outcome_of(HOST_TOOL_CLASS_WRITE));
  return 0;
 }
 *old_text = text;
 return 1;
}

/**
 * host_replace_refusal - The sentence for an Edit whose text does not fit the file.
 * @answer: what wpe_ai_text_replace said; @path: the file; @times: how many places held the text;
 * @why/@whysz: receive the sentence.
 */
static void host_replace_refusal(enum wpe_ai_replace answer, const char *path, size_t times,
                                 char *why, size_t whysz)
{
 const char *outcome = host_outcome_of(HOST_TOOL_CLASS_WRITE);
 if (answer == WPE_AI_REPLACE_ABSENT)
  (void)wpe_fmt_shown(why, whysz, "the text to replace is not in %s; %s", path, outcome);
 else if (answer == WPE_AI_REPLACE_MANY)
  (void)wpe_fmt_shown(why, whysz,
                      "the text to replace is in %s %zu times and the request does not say all; %s",
                      path, times, outcome);
 else if (answer == WPE_AI_REPLACE_NOTHING)
  (void)wpe_fmt_shown(why, whysz, "the request replaces nothing in %s; %s", path, outcome);
 else if (answer == WPE_AI_REPLACE_TOO_BIG)
  (void)wpe_fmt_shown(why, whysz,
                      "the change to %s is more than %lu bytes, too big to show; %s",
                      path, (unsigned long)HOST_EDIT_CHANGED_MAX, outcome);
 else
  host_say_not_shown(HOST_TOOL_CLASS_WRITE, why, whysz);
}

/**
 * host_act_edited_text - The file as it is once every replacement of the request was made, in order.
 * @act: an EDIT act (an Edit has one replacement, a MultiEdit several, each on the result of the
 * one before); @old_text: the file as it is; @why/@whysz: receive the sentence of a refusal.
 *
 * What the user gets: the new side of the box is the very text the engine's Edit will write, so a
 * change the file cannot take is refused here, not found by the engine after a yes.
 * Return: the malloc'd text, or NULL with the sentence.
 */
static char *host_act_edited_text(const wpe_host_act *act, const char *old_text, char *why, size_t whysz)
{
 char *current = strdup(old_text);
 size_t budget = HOST_EDIT_CHANGED_MAX;     /* what is left of the bytes the whole request may change */
 int i;
 for (i = 0; current && i < act->nedits; i++) {
  const wpe_host_edit *one = &act->edits[i];
  char *next = NULL;
  size_t times = 0, changed;
  enum wpe_ai_replace answer = budget ? wpe_ai_text_replace(current, one->old_text, one->new_text,
                                                             one->all, budget, &times, &next)
                                      : WPE_AI_REPLACE_TOO_BIG;
  free(current);
  if (answer != WPE_AI_REPLACE_DONE) {
   host_replace_refusal(answer, act->path, times, why, whysz);
   return NULL;
  }
  current = next;
  changed = times * (strlen(one->old_text) + strlen(one->new_text));
  budget = changed < budget ? budget - changed : 0;
 }
 if (!current) host_say_not_shown(HOST_TOOL_CLASS_WRITE, why, whysz);
 return current;
}

/**
 * host_act_texts - The two texts of a hosted write: the file as it is and as it will be.
 * @cls: the tool's class; @act: the request read whole; @place: where the file is; @old_text/@new_text: receive the malloc'd
 * texts; @creates: receives 1 when the file is not there yet; @why/@whysz: receive the sentence of a
 * refusal.
 *
 * What the user gets: one place turns the engine's request into what the diff box shows, so the box
 * and the write cannot disagree.  A Write is its whole text, an Edit or MultiEdit the file with every
 * replacement made, a NotebookEdit its cell and source, a tool the editor does not know every field
 * of its request.  The only function of the hosted side that reads the file from the disk.
 * Return: 1, or 0 with the sentence.
 */
static int host_act_texts(enum host_tool_class cls, const wpe_host_act *act, const char *place,
                          char **old_text, char **new_text, int *creates, char *why, size_t whysz)
{
 *old_text = NULL;
 *new_text = NULL;
 *creates = 0;
 if (act->kind == WPE_HOST_ACT_OTHER) {
  *old_text = strdup("");
  *new_text = strdup(act->whole ? act->whole : "");
 } else if (host_act_old_text(act, place, old_text, creates, why, whysz)) {
  if (act->kind == WPE_HOST_ACT_WRITE) *new_text = strdup(act->content);
  else if (act->kind == WPE_HOST_ACT_CELL) host_act_cell_texts(act, old_text, new_text, creates);
  else *new_text = host_act_edited_text(act, *old_text, why, whysz);
 } else if (act->kind == WPE_HOST_ACT_CELL) {
  *old_text = host_act_cell_old_text(act, NULL, 0, why);   /* a notebook that cannot be read still asks */
  *new_text = host_act_cell_text(act);
 }
 if (*old_text && *new_text) return 1;
 if (!why[0]) host_say_not_shown(cls, why, whysz);
 free(*old_text);
 free(*new_text);
 *old_text = NULL;
 *new_text = NULL;
 return 0;
}

/**
 * host_write_texts - The two texts of a hosted write, or the refusal said in the pane.
 * @f: the window the pane belongs to; @name: the CLI's tool; @act: the request; @old_text/@new_text:
 * receive the malloc'd texts; @creates: receives 1 when the file is not there yet; @why/@whysz:
 * receive the sentence of a refusal.
 *
 * What the user gets: a request whose file cannot be read or whose edit does not fit it is never
 * asked about: the pane says why and the engine reads the same sentence.
 * Return: 1, or 0 with the refusal said.
 */
static int host_write_texts(FENSTER *f, const char *name, const wpe_host_act *act, char **old_text,
                            char **new_text, int *creates, char *why, size_t whysz)
{
 char place[WPE_PATH_RESOLVED_MAX];
 enum host_tool_class cls = ai_host_tool_class(name);
 const char *where = host_write_place(f, name, act->path, place, sizeof place);
 if (!where) {
  (void)wpe_fmt_shown(why, whysz, "%s could not be read to show the change; %s", act->path,
                      host_outcome_of(cls));
  host_say_refusal(f, why);
  return 0;
 }
 if (host_act_texts(cls, act, where, old_text, new_text, creates, why, whysz)) return 1;
 host_say_refusal(f, why);
 return 0;
}

/**
 * host_write_trace - Record the answer to a hosted write's box.
 * @name: the CLI's tool; @target: the file; @mark: the box's mark; @answer: "allow", "deny" or "refused".
 */
static void host_write_trace(const char *name, const char *target, int mark, const char *answer)
{
 wpe_ai_trace("host write confirm %s %s mark=%s -> %s", name, target, host_mark_name(mark), answer);
}

/**
 * host_write_note_allowed - Say in the pane that a marked hosted write was allowed, and where it goes.
 * @f: the window the pane belongs to; @name: the CLI's tool; @target: the file; @mark: the box's mark.
 *
 * The engine edits the file itself after the yes, so the pane keeps the record here.
 */
static void host_write_note_allowed(FENSTER *f, const char *name, const char *target, int mark)
{
 char *line;
 if (mark == AI_WRITE_MARK_NONE) return;
 line = wpe_fmt_dup("[agent] %s %s, %s", name, target, ai_write_mark_word(mark, target));
 if (line) ai_pane(f, line, AI_ROLE_MACHINERY, 0);
 free(line);
}

/**
 * host_note_edit_landing - Tell the session the whole text an allowed Edit or MultiEdit will leave.
 * @act: the request; @new_text: the file with every replacement made, as host_act_texts gave it.
 *
 * What the user gets: when the edit's result is read late, after a change of yours landed, the editor
 * still knows the engine's own text from the one it computed and asked about, so your change is kept
 * at the engine's next write instead of being taken for the engine's.  A Write carries its text and
 * needs nothing here.
 */
static void host_note_edit_landing(const wpe_host_act *act, const char *new_text)
{
 if (act->kind != WPE_HOST_ACT_EDIT) return;
 wpe_host_edit_landing(g_host, act->path, new_text);
}

/**
 * host_cell_mode - What a NotebookEdit does: the mode it sent, or replace when it sent none or an empty one.
 * @act: a CELL act.  Return: the word, never NULL.
 *
 * What the user gets: a request with `edit_mode` empty is read by the engine as a replace, so the box says
 * replace and not a blank.
 */
static const char *host_cell_mode(const wpe_host_act *act)
{
 if (act->cell_mode && act->cell_mode[0])
  return act->cell_mode;
 return HOST_CELL_MODE_DEFAULT;
}

/**
 * host_cell_verb - The title words of a NotebookEdit's box: what it does and to which cell.
 * @name: the CLI's tool (not in the words: the box is narrow and the row below names the file); @act: a CELL act.
 *
 * What the user gets: what is done (replace, insert or delete) and the cell's id stand in the title,
 * outside the two sides that are compared, so a diff that folds the cell's rows away, or a delete whose
 * new side is empty, still says what it does.  A mode the engine did not send is its default, replace.
 * Return: the malloc'd words ("delete cell c1 of"), or NULL when memory is short.
 */
static char *host_cell_verb(const char *name, const wpe_host_act *act)
{
 char *id = host_head_field(act->cell_id);
 char *mode = host_head_field(host_cell_mode(act));
 char *words = NULL;
 if (id && mode)
  words = wpe_fmt_dup("%s cell %s of", mode, id);
 free(id);
 free(mode);
 return words;
}

/**
 * host_write_confirm - Ask about a hosted write in the editor's own diff box.
 * @f: the window the pane belongs to; @name: the CLI's tool; @act: the request read whole;
 * @target: the file as judged; @mark: the box's mark (AI_WRITE_MARK_*); @warn/@links: the box's
 * warnings about the file itself (AI_WRITE_WARN_*) and how many names it has; @why/@whysz: receive
 * the sentence when nobody was asked.
 *
 * What the user gets: the diff of what the engine will write, in the box the editor's own write_file
 * gives (its marks, its warnings, its paging, `y` only after the last row), and no yes to a write the
 * box did not show.  The box names the engine's tool in its title.
 * Return: AI_ANSWER_YES, AI_ANSWER_NO (the user's no), or AI_ANSWER_LOST with the sentence in @why.
 */
static enum ai_answer host_write_confirm(FENSTER *f, const char *name, const wpe_host_act *act,
                                         const char *target, int mark, unsigned warn,
                                         unsigned long links, char *why, size_t whysz)
{
 char *old_text, *new_text, *cell_verb = NULL;
 const char *verb = name;
 int creates;
 enum ai_answer answer;
 if (!host_write_texts(f, name, act, &old_text, &new_text, &creates, why, whysz)) {
  host_write_trace(name, target, mark, "refused");
  return AI_ANSWER_LOST;
 }
 if (act->kind == WPE_HOST_ACT_CELL)
  cell_verb = host_cell_verb(name, act);
 if (cell_verb)
  verb = cell_verb;
 answer = ai_diff_confirm_write(f, verb, target, old_text, new_text, mark, warn, links, creates);
 free(cell_verb);
 if (answer == AI_ANSWER_YES) host_note_edit_landing(act, new_text);
 free(old_text);
 free(new_text);
 if (answer == AI_ANSWER_LOST) {
  host_say_not_shown(ai_host_tool_class(name), why, whysz);
  host_write_trace(name, target, mark, "refused");
  return answer;
 }
 if (answer == AI_ANSWER_YES) host_write_note_allowed(f, name, target, mark);
 host_write_trace(name, target, mark, answer == AI_ANSWER_YES ? "allow" : "deny");
 return answer;
}

/**
 * host_write_needs_box - Does this hosted write show its diff, or may the dial pass it?
 * @cls: the tool's class; @mark: where the file lies (AI_WRITE_MARK_*); @warn: what is wrong with
 * the file itself (AI_WRITE_WARN_*).
 *
 * A file beyond the workspace, one that runs code, one in a folder of the editor's own, one with
 * several names and one replaced under its window always asks.
 * Inside the workspace a write asks at the dial `ask`, and a tool the editor does not know asks at
 * `edits` too; a known write passes at `edits` and everything passes at `auto`, as the editor's own
 * write does.
 * Return: 1 when the diff box is shown.
 */
static int host_write_needs_box(enum host_tool_class cls, int mark, unsigned warn)
{
 if (mark != AI_WRITE_MARK_NONE || warn != 0) return 1;
 return !ai_dial_passes(ai_host_tool_asks_under_edits(cls));
}

/**
 * host_write_passes - Let the dial pass a hosted write inside the workspace, and say so in the pane.
 * @f: the window the pane belongs to; @name: the CLI's tool; @act: the request read whole;
 * @why/@whysz: receive the sentence of a refusal.
 *
 * What the user gets: an Edit whose text is not in the file, or is there twice with no replace_all, is
 * refused at every dial, so the engine does not learn it from a failed write after the editor said
 * yes.  Anything else the dial passes shows the auto-approved line.
 * Return: 1 to allow, 0 to deny.
 */
static int host_write_passes(FENSTER *f, const char *name, const wpe_host_act *act, char *why, size_t whysz)
{
 char *old_text, *new_text, *what;
 int creates;
 if (act->kind == WPE_HOST_ACT_EDIT) {
  if (!host_write_texts(f, name, act, &old_text, &new_text, &creates, why, whysz)) return 0;
  host_note_edit_landing(act, new_text);
  free(old_text);
  free(new_text);
 }
 what = wpe_fmt_dup("%s %s", name, act->path);
 if (!what) return 0;
 ai_agent_note_auto_approved(f, what);
 free(what);
 return 1;
}

/**
 * host_write_no_place - Refuse a hosted write whose path names no place the scope can judge.
 * @f: the window the pane belongs to; @cls/@name: the tool's class and the CLI's name for it;
 * @path: the path its request carried; @why/@whysz: receive the sentence of the refusal.
 *
 * What the user gets: a path with a `~` in front, or one the editor cannot place, is not the user's
 * no.  The pane says why it was refused and the engine reads the same sentence, so neither takes it
 * for an answer the user never gave.
 * Return: 0, deny.
 */
static int host_write_no_place(FENSTER *f, enum host_tool_class cls, const char *name, const char *path,
                               char *why, size_t whysz)
{
 host_no_place_refusal(f, cls, name, path, why, whysz);
 return 0;
}

/**
 * host_write_file_judge - What the file a hosted write lands in calls for: warnings, or a refusal.
 * @f: the window the pane belongs to; @target: the file as judged; @warn: receives the AI_WRITE_WARN_*
 * bits the box must carry; @links: receives how many names the file has; @why/@whysz: receive the
 * sentence of a refusal.
 *
 * What the user gets: the engine's write is judged for the same file the editor's own write is
 * (ai_write_box_warn): a file with several names, one of which may lie outside the workspace, and a
 * file another program replaced or changed since the window read it, both asked about.  A
 * replacement the editor's own write refuses (a program, another user's file, not a plain file) is
 * refused with the write owner's sentence, never asked.  A file that does not exist yet or cannot
 * be looked at has nothing to warn about.  Nothing is said here: the caller says the refusal.
 * Return: 1 when the write goes on to the box or the dial, 0 when refused (@why holds the sentence).
 */
static int host_write_file_judge(FENSTER *f, const char *target, unsigned *warn, unsigned long *links,
                                 char *why, size_t whysz)
{
 char real[WPE_PATH_RESOLVED_MAX];
 WpeWriteExpect look;
 WpeAiWindowFile window;
 *warn = 0;
 *links = 0;
 if (wpe_path_look_write(target, real, sizeof real, &look) != 0) return 1;
 window = wpe_ai_window_file_state(f, real, &look);
 if (window != WPE_AI_WINDOW_FILE_UNCHANGED &&
     wpe_write_replacement_refused_sentence(real, window == WPE_AI_WINDOW_FILE_CHANGED, why, whysz))
  return 0;
 *links = (unsigned long)look.nlink;
 *warn = ai_write_box_warn(window, ai_write_has_many_names(&look));
 return 1;
}

/**
 * host_write_file_refused - Refuse a hosted write whose file the editor's own write would refuse.
 * @f: the window the pane belongs to; @why: the write owner's sentence.
 *
 * What the user gets: the pane says why, and the engine reads the same sentence, not "Denied by the
 * user": nobody was asked.
 * Return: 0, deny.
 */
static int host_write_file_refused(FENSTER *f, const char *why)
{
 host_say_refusal(f, why);
 return 0;
}

/**
 * host_write_file_decides - Must the file a hosted write lands in be asked about or refused?
 * @f: the window the pane belongs to; @target: the file as judged.
 *
 * What the user gets: among the files a tool the editor does not know names, one with several names
 * or one replaced under its window decides the question, as a file beyond the workspace does, so a
 * plain file named first never lets the dial pass it.
 * Return: 1 when it warns or is refused.
 */
static int host_write_file_decides(FENSTER *f, const char *target)
{
 char why[WPE_WRITE_SENTENCE_MAX];
 unsigned long links;
 unsigned warn;
 if (!host_write_file_judge(f, target, &warn, &links, why, sizeof why)) return 1;
 return warn != 0;
}

/**
 * host_act_deciding_path - The path of a request that decides where its write is judged.
 * @f: the window the pane belongs to; @name: the CLI's tool; @act: the request read whole.
 *
 * What the user gets: a tool the editor does not know may name more than one place, under any key
 * (file_path and path, a `destination`, an array of places).  Every one is judged, and one the editor
 * cannot place, that lies beyond the workspace, in a protected file or in a place of the editor's
 * own, or whose file has several names or was replaced under its window (host_write_file_decides)
 * decides, so a file inside never hides the one to ask about.  A request with one place, or a tool
 * with a table, is judged by that place.
 * Return: the path to judge.
 */
static const char *host_act_deciding_path(FENSTER *f, const char *name, const wpe_host_act *act)
{
 char abs[WPE_PATH_RESOLVED_MAX];
 int i;
 for (i = 0; i < act->npaths; i++) {
  const char *target = ai_host_scope_path(name, act->paths[i], abs, sizeof abs);
  if (!target) return act->paths[i];
  if (ai_agent_where_mark(wpe_ai_scope_judge(f, target, WPE_SCOPE_WRITE, NULL, 0)) != AI_WRITE_MARK_NONE)
   return act->paths[i];
  if (host_write_file_decides(f, target)) return act->paths[i];
 }
 if ((!act->path || !act->path[0]) && act->npaths > 0) return act->paths[0];
 return act->path;
}

/**
 * host_write_decides - Answer a hosted request judged as a write: the scope, then the dial or the box.
 * @f: the window the pane belongs to; @cls: the tool's class; @name: the CLI's tool; @act: the request
 * read whole; @why/@whysz: receive the sentence when the request was refused and not asked.
 *
 * What the user gets: where the file lies and what the file is decide who asks, as for the editor's
 * own write (host_write_file_judge, host_write_needs_box), and what is asked is always the diff of
 * what will be written, never a field of the request.
 * Return: 1 to allow, 0 to deny.
 */
static int host_write_decides(FENSTER *f, enum host_tool_class cls, const char *name,
                              const wpe_host_act *act, char *why, size_t whysz)
{
 char abs[WPE_PATH_RESOLVED_MAX];
 const char *target = ai_host_scope_path(name, act->path, abs, sizeof abs);
 unsigned long links;
 unsigned warn;
 int mark;
 if (!target) return host_write_no_place(f, cls, name, act->path, why, whysz);
 mark = ai_agent_where_mark(wpe_ai_scope_judge(f, target, WPE_SCOPE_WRITE, NULL, 0));
 if (!host_write_file_judge(f, target, &warn, &links, why, whysz)) return host_write_file_refused(f, why);
 if (host_write_needs_box(cls, mark, warn))
  return host_write_confirm(f, name, act, target, mark, warn, links, why, whysz) == AI_ANSWER_YES;
 return host_write_passes(f, name, act, why, whysz);
}

/**
 * host_cover_paths - The paths whose old text one yes to a hosted write must keep.
 * @act: the request; @path: the path that decided it; @paths: receives them (room for
 * WPE_HOST_ACT_PATHS_MAX).
 *
 * What the user gets: a tool the editor does not know may name two files (file_path and path) and the
 * one yes covers both, so `r` brings back each of them, not only the one that decided the question.
 * Return: how many paths.
 */
static int host_cover_paths(const wpe_host_act *act, const char *path, const char **paths)
{
 int i;
 if (act->npaths <= 1) {
  paths[0] = path;
  return 1;
 }
 for (i = 0; i < act->npaths; i++) paths[i] = act->paths[i];
 return act->npaths;
}

/**
 * host_cover_allowed_write - Copy the file of a write the editor is about to allow, then give the answer.
 * @f: the window the pane belongs to; @cls/@name/@act/@path: the request and the path that decided
 * it; @ok: the answer the scope, the dial and the user gave; @why/@whysz: receive the sentence of
 * a refusal.
 *
 * What the user gets: when the answer is yes to a write, the file's old text is kept before the
 * answer goes back to the engine, exactly as for the editor's own tools (wpe_ai_hosted_write_allowed):
 * by the checkpoint or the engine's own last write, or else in `<file>.bak`, so the review shows
 * the diff, `r` restores the checkpoint's text and the text of yours that nothing else holds is in
 * a file.  A write whose old text cannot be kept is refused: the pane says nothing was written and
 * what to do, and the engine reads the same sentence.  Nothing is granted that the dial would not
 * grant: only a yes can become a no.  The trace line comes after the copy.
 * Return: @ok, or 0 when the copy of a text held nowhere could not be made.
 */
static int host_cover_allowed_write(FENSTER *f, enum host_tool_class cls, const char *name,
                                    const wpe_host_act *act, const char *path, int ok, char *why, size_t whysz)
{
 char place[WPE_PATH_RESOLVED_MAX];
 const char *paths[WPE_HOST_ACT_PATHS_MAX];
 int i, n = 0;
 if (ok && host_tool_judged_as_write(cls, path)) n = host_cover_paths(act, path, paths);
 for (i = 0; ok && i < n; i++) {
  if (host_write_place(f, name, paths[i], place, sizeof place) &&
      !wpe_ai_hosted_write_allowed(f, place, why, whysz)) {
   wpe_ai_pane_error(f, why);
   ok = 0;
  }
 }
 wpe_ai_trace("host permission tool=%s allow=%d", name, ok);
 return ok;
}

/**
 * host_act_classify - What kind of act a request is, for the editor that decides on it.
 * @cls: the tool's class; @act: the request as the engine's reader gave it.
 *
 * One classifier says "judged as a write": the class of the tool and whether it names a path
 * (host_tool_judged_as_write).  A tool the reader has a table for keeps the kind it was read as.
 * A tool the editor does not know that names a place, under a path key or any other key, is OTHER; a
 * tool that names no file is NONE and keeps its path for the read half of the scope.
 * Return: the kind.
 */
static enum wpe_host_act_kind host_act_classify(enum host_tool_class cls, const wpe_host_act *act)
{
 if (act->kind != WPE_HOST_ACT_NONE) return act->kind;
 if (host_tool_judged_as_write(cls, act->path)) return WPE_HOST_ACT_OTHER;
 if (cls == HOST_TOOL_CLASS_OTHER && act->npaths > 0) return WPE_HOST_ACT_OTHER;
 return WPE_HOST_ACT_NONE;
}

/**
 * host_refuse_unreadable - Refuse a request the editor cannot show whole, and say why on both sides.
 * @f: the window the pane belongs to; @cls: the tool's class; @act: the request, UNREADABLE;
 * @why/@whysz: receive the sentence.
 *
 * What the user gets: the pane says the sentence, and the engine reads the same one as the reason, so
 * a request that was never asked about is not taken for the user's "no".  The reader's reason ends
 * with what did not happen for this kind of tool (host_outcome_of): a Read says nothing was read.
 */
static void host_refuse_unreadable(FENSTER *f, enum host_tool_class cls, const wpe_host_act *act,
                                   char *why, size_t whysz)
{
 (void)wpe_fmt_shown(why, whysz, "%s; %s", act->whole, host_outcome_of(cls));
 host_say_refusal(f, why);
}

/**
 * host_permission_answer - The answer to a permission request: the scope and the dial, then the copy.
 * @f: the window the pane belongs to; @cls/@name/@shown/@act: the request;
 * @why/@whysz: receive the sentence of a refusal that is not the user's no.
 * Return: 1 to allow, 0 to deny.
 *
 * What the user gets: one place decides, and no yes leaves it without the copy of the file's old
 * text (host_cover_allowed_write), so the engine can never write a file the editor did not cover.
 * A request the editor could not read whole is refused before the scope or the dial is asked.
 */
static int host_permission_answer(FENSTER *f, enum host_tool_class cls, const char *name, const char *shown,
                                  const wpe_host_act *act, char *why, size_t whysz)
{
 const char *path = act->path;
 enum wpe_host_act_kind kind = host_act_classify(cls, act);
 enum host_scope_answer scope;
 int ok;
 if (kind == WPE_HOST_ACT_UNREADABLE) {
  host_refuse_unreadable(f, cls, act, why, whysz);
  return 0;
 }
 if (kind != WPE_HOST_ACT_NONE) {
  wpe_host_act judged = *act;       /* the act as the classifier judged it: a tool with no table is OTHER */
  judged.kind = kind;
  judged.path = host_act_deciding_path(f, name, act);
  path = judged.path;
  ok = host_write_decides(f, cls, name, &judged, why, whysz);
 } else {
  scope = host_scope_decide(f, name, cls, act, why, whysz);
  if (scope == HOST_SCOPE_DIAL)
   ok = host_dial_decides(f, cls, name, shown, act, why, whysz);
  else
   ok = (scope == HOST_SCOPE_ALLOW);
 }
 return host_cover_allowed_write(f, cls, name, act, path, ok, why, whysz);
}

/* What the box calls the host of the engine's own search, whose address the editor does not see. */
#define HOST_TAINT_SEARCH_HOST "the web (WebSearch)"

/**
 * host_taint_lets - Does a request of the engine pass the question that follows text it read?
 * @f: the window the pane belongs to; @tool/@shown: the CLI's tool and its short argument.
 * Return: 1 when the tool is not a web tool, nothing was read, or the user allowed the host.
 */
static int host_taint_lets(FENSTER *f, const char *tool, const char *shown)
{
 char host[WPE_AI_TAINT_HOST_MAX];
 char *refusal;
 int ok;
 if (!ai_host_tool_is_web(tool)) return 1;
 if (!strcmp(tool, HOST_TOOL_WEBFETCH)) ai_url_host(shown, host, sizeof host);
 else (void)WPE_FMT_SHOWN(host, "%s", HOST_TAINT_SEARCH_HOST);
 ok = ai_taint_gate(f, tool, shown, host, &refusal);
 free(refusal);
 return ok;
}

/**
 * host_taint_learns - The engine was allowed a tool: what it reads from now on counts as read.
 * @cls: the tool's class; @tool/@shown: the CLI's tool and argument; @act: the request read whole.
 */
static void host_taint_learns(enum host_tool_class cls, const char *tool, const char *shown, const wpe_host_act *act)
{
 char host[WPE_AI_TAINT_HOST_MAX];
 if (cls == HOST_TOOL_CLASS_READ) ai_taint_note_file(act->path ? act->path : shown);
 if (!strcmp(tool, HOST_TOOL_WEBFETCH)) {
  ai_url_host(shown, host, sizeof host);
  ai_taint_note_web(host);
 }
}

/**
 * host_ev_permission - The CLI asks to use a tool; the scope, the dial and the user decide.
 * @tool: the CLI's tool name; @arg: its short argument; @act: the request read
 * whole (act->path is the file or folder it names, or NULL); @ud: the pane's window.
 *
 * A file tool is judged by the workspace scope first (host_scope_decide), so
 * a read or write beyond it asks at every dial, auto included.  What the
 * scope lets through is answered by host_dial_decides: a read inside it
 * passes at every dial, and the rest reuses the built-in loop's approval
 * (auto passes everything with the auto-approved line, edits passes writes
 * and asks for the rest, ask asks every time) and its denial record, so a refused WebFetch
 * shows "[agent] denied: WebFetch <url>" exactly as a refused web_fetch does.
 * g_host_in_prompt stays up for the whole answer, the box AND the copy of a write's old text:
 * git's question runs the loop, and the deadline and heartbeat timers of the turn must not end
 * or touch the session while the pump of this very request is on the stack (the fd pump is
 * already kept out, since the slot whose callback runs is not polled).
 * Return: 1 allow, 0 deny (the CLI then reads "Denied by the user", or the sentence in @why
 * when the copy of the old text could not be made).
 */
static int host_ev_permission(const char *tool, const char *arg, const wpe_host_act *act,
                              char *why, size_t whysz, void *ud)
{
 FENSTER *f = ud;
 const char *name = tool ? tool : "tool";
 const char *shown = arg ? arg : "";
 enum host_tool_class cls = ai_host_tool_class(tool);
 int ok;
 /* The web switch decides before the dial does.  The dial asks at two of its
    three positions, so at `auto` a host task would have reached the network
    with the switch off and nothing on screen; refusing here makes the switch
    mean the same thing for the host engine as for the editor's own tools. */
 if (ai_host_tool_is_web(tool) && ai_web_is_off()) {
  free(ai_agent_refuse_web(f, name, shown));
  return 0;
 }
 g_host_in_prompt = 1;
 ok = host_taint_lets(f, tool, shown);
 if (ok) ok = host_permission_answer(f, cls, name, shown, act, why, whysz);
 if (ok) host_taint_learns(cls, tool, shown, act);
 g_host_in_prompt = 0;
 wpe_host_restart_silence(g_host);      /* the time the box and the check were up was the user's, not the engine's quiet */
 if (!ok && !why[0]) free(ai_agent_deny(f, name, shown));   /* the pane and trace lines; the model text is the CLI's own */
 return ok;
}

/* The longest name of a file one pane sentence about an engine's edit carries: a longer path is cut
   to it and ends in "...", so the words of the sentence are never the part that is cut. */
#define HOST_SHOWN_PATH_ROOM 200

/**
 * host_say_unplaced_edit - Say that an edit the engine reported names a place the editor cannot judge.
 * @f: the window the pane belongs to; @path: the path the engine's edit named, or NULL.
 *
 * What the user gets: an edit at a place the editor cannot form (a `~` the engine expanded itself, a
 * path too long to hold) is no row of the review and has no copy, and the pane says so, where it used
 * to say nothing and the user could not tell whether the review had missed a file the engine wrote.
 */
static void host_say_unplaced_edit(FENSTER *f, const char *path)
{
 char line[WPE_AI_REFUSAL_LINE_MAX];
 char named[HOST_SHOWN_PATH_ROOM] = "";
 (void)WPE_FMT_SHOWN(named, "%s", path ? path : "");
 wpe_ai_trace("host edit names no place the editor can judge: %s", named);
 if (WPE_FMT_SHOWN(line, "an edit named %s, a place the editor cannot judge: the review may not "
                         "list it", named) != WPE_FMT_FAILED)
  wpe_ai_pane_error(f, line);
}

/**
 * host_ev_written - The engine's edit came back done: tell the checkpoint a file was written.
 * @path: the file the edit tool named; @ud: the pane's window.
 *
 * What the user gets: a file the engine edited that the checkpoint holds no copy of is said once
 * in the pane and the review lists it as changed, no copy, where it used to be silent.  An edit
 * the editor copied before it said yes needs nothing here.  Called once per edit as its result
 * arrives, so a turn with any number of edits is told in full.  An edit whose path names no place
 * the editor can judge cannot be a row of the review, and says so instead of being dropped.
 */
static void host_ev_written(const char *path, const char *sha, void *ud)
{
 FENSTER *f = ud;
 char place[WPE_PATH_RESOLVED_MAX];
 wpe_ai_loop_note_write(&g_host_loop);
 if (!host_write_place(f, HOST_TOOL_WRITE, path, place, sizeof place)) {
  host_say_unplaced_edit(f, path);
  return;
 }
 wpe_ai_checkpoint_wrote(f, place, WPE_AI_WRITER_HOSTED, sha);
}

/**
 * host_ev_denied_written - The engine reported as done an edit that was refused.
 * @path: the file the refused edit named; @by_user: 1 when the user was asked and said no, 0 when
 * the editor refused by itself; @ud: the pane's window.
 *
 * What the user gets: a refused edit is never listed as an ordinary written edit, but when the
 * engine says it was done anyway the pane says so plainly, naming the file (cut and marked when it
 * is long), in words true of who refused it.  When the file changed (the checkpoint looked at it
 * and it is no longer that file) the review lists it as changed with no copy, as for any write the
 * editor could not copy first; when it did not, the pane says it is as it was.
 */
static void host_ev_denied_written(const char *path, int by_user, void *ud)
{
 FENSTER *f = ud;
 char line[WPE_AI_REFUSAL_LINE_MAX];
 char named[HOST_SHOWN_PATH_ROOM] = "";
 char place[WPE_PATH_RESOLVED_MAX];
 const char *refuser = by_user ? "you" : "the editor";
 (void)WPE_FMT_SHOWN(named, "%s", path ? path : "");
 if (WPE_FMT_SHOWN(line, "an edit %s refused was reported as done: %s", refuser, named) != WPE_FMT_FAILED)
  wpe_ai_pane_error(f, line);
 if (!host_write_place(f, HOST_TOOL_WRITE, path, place, sizeof place)) {
  host_say_unplaced_edit(f, path);
  return;
 }
 if (wpe_ai_checkpoint_changed(f, place, WPE_AI_WRITER_HOSTED)) return;
 if (WPE_FMT_SHOWN(line, "%s is as it was", named) != WPE_FMT_FAILED)
  wpe_ai_pane_error(f, line);
}

static const wpe_host_events g_host_ev = {
 host_ev_text, host_ev_tool, host_ev_file, host_ev_notice, host_ev_result,
 host_ev_permission, host_ev_written, host_ev_denied_written, host_ev_call
};

/* The files the built-in engine is given as the project's instructions, in order: the editor's own,
   the file the engine itself used to read from the folder, then the cross-tool one.  The text goes
   to the engine in a file of the run's own folder (the engine's `--append-system-prompt-file`), so
   no other user of the machine sees it in a process list and it stands outside the user's task. */
static const char *const host_project_file_names[] = { ".xwpe-ai.md", "CLAUDE.md", "AGENTS.md" };
#define HOST_PROJECT_LEAF    "host-instructions.md"
#define HOST_PROJECT_HEAD    "These are the instructions of the project, from its %s file.\n\n"
/* The engine read its folder's instruction file whole, so it gets the file whole up to this many
   bytes unless the user set AIProjectInstructionsMax himself. */
#define HOST_PROJECT_CEILING 65536

/**
 * host_project_bound - The most bytes of the project's instructions the hosted engine is given.
 * Return: the ceiling while AIProjectInstructionsMax is as it came, else what the user set.
 */
static size_t host_project_bound(void)
{
 if (!e_ai_project_max_named)
  return HOST_PROJECT_CEILING;
 return (size_t)e_ai_project_max;
}

/**
 * host_instructions_file - Write the project's instructions for the built-in engine, as a file it reads.
 * @f: the pane's window; @path: receives the file's path; @n: its room.
 *
 * What the user gets: the built-in engine reads only the user's own settings, so it no longer reads
 * the folder's own instruction file by itself.  The editor gives it that file (.xwpe-ai.md, else
 * CLAUDE.md, else AGENTS.md) as added system text, whole up to HOST_PROJECT_CEILING, under the same
 * AIProjectInstructions setting as its own agent (off means none).  The pane names the file, and says
 * when it was cut.  A command of your own (AIHostCommand) reads what it reads and is given nothing.
 * Return: 1 when a file was written, 0 when there is none to give.
 */
static int host_instructions_file(FENSTER *f, char *path, size_t n)
{
 struct ai_project_memory_info info;
 WpeWriteOutcome o;
 WpeOwnDir dir;
 char *body, *text;
 int ok;
 wpe_write_own_remove(WPE_OWN_RUN, NULL, HOST_PROJECT_LEAF);    /* none of an earlier session stays */
 if (wpe_host_command() || !ai_ml_wants_project_memory())
  return 0;
 body = ai_project_memory_of(f, &info, host_project_bound(), host_project_file_names,
                             sizeof host_project_file_names / sizeof host_project_file_names[0]);
 if (!body)
  return 0;
 text = wpe_fmt_dup(HOST_PROJECT_HEAD "%s\n", info.name, body);
 free(body);
 if (!text)
  return 0;
 ok = wpe_write_own_bytes(WPE_OWN_RUN, NULL, HOST_PROJECT_LEAF, text, strlen(text), &o) == 0 &&
      wpe_own_dir(WPE_OWN_RUN, NULL, WPE_OWN_LOOK, &dir, &o) == 0 &&
      wpe_fmt_whole(path, n, "%s/%s", dir.path, HOST_PROJECT_LEAF) == WPE_FMT_OK;
 free(text);
 if (!ok) {
  wpe_ai_pane_error(f, "the project's instructions could not be given to the engine");
  return 0;
 }
 ai_project_memory_announce(f, &info);
 return 1;
}

/**
 * host_start_session - Start the hosted engine, told which folders it may already read.
 * @err/@errsz: receive the reason when it cannot start.
 *
 * The folders the user allowed (the include directories of his own options,
 * never a folder's IncludePath; the roots in xwperc, the folders granted so far) go to the engine as --add-dir, so it
 * does not ask the editor about a read the editor would let through.  A folder
 * granted after the session started is not known to the engine, which then
 * asks, and the editor answers from the same list.  The engine starts in the
 * workspace's folder (g_host_root), so what it reads without asking is the
 * workspace and a relative path it names means the same place to both.
 * @f: the pane's window, whose workspace the session works in.
 * Return: the session, or NULL.
 */
static wpe_host *host_start_session(FENSTER *f, char *err, size_t errsz)
{
 const char *dirs[WPE_HOST_ADD_DIR_MAX + 1];
 char **list;
 int n = wpe_ai_scope_read_dirs(&list), i;
 wpe_host *h;
 char instructions[WPE_PATH_SIZE] = "";
 for (i = 0; i < n && i < WPE_HOST_ADD_DIR_MAX; i++) dirs[i] = list[i];
 dirs[i] = NULL;
 free(g_host_root);
 g_host_root = wpe_ai_workspace_dir(f);
 (void)host_instructions_file(f, instructions, sizeof instructions);   /* leaves the path empty when there is none */
 h = wpe_host_start(e_ai_model, "", e_ai_policy, g_host_root, dirs, instructions, err, errsz);
 wpe_ai_free_list(list, n);
 return h;
}

/**
 * host_end_interrupt_overdue - End a session whose engine ignored the interrupt.
 *
 * The user pressed Esc, AIToolTimeout seconds passed and the turn is still
 * open: waiting longer would leave the editor tied to an engine that does not
 * listen.  The session ends as on a child exit, with the same pane line.  The
 * changeset review opens first when something was checkpointed and the editor
 * is in its own key loop; from inside a dialog's key read a modal review would
 * stack on the dialog, so there the session simply ends.
 */
static void host_end_interrupt_overdue(void)
{
 if (!g_host || !g_host_interrupting) return;
 wpe_ai_trace("host interrupt deadline: session ended after %d s", e_ai_tool_timeout);
 if (wpe_ai_checkpoint_active() && ai_screen_idle())
  wpe_ai_changeset_review(g_host_win);
 host_end_session_notice();
}

/**
 * host_deadline_fire - The one-shot timer of an interrupted turn ran out.
 * @data: unused.
 *
 * Runs on the fd-loop like the heartbeat, so the editor never blocks waiting
 * for the engine: it keeps taking keys, and the bound holds whether the
 * engine has gone silent or keeps streaming.  When it falls due while the
 * user is answering a permission question, the session is still inside the
 * engine's event pump; ending it there would free the session under the
 * pump, so the end is left to host_deadline_run_due once the pump returns.
 */
static void host_deadline_fire(void *data)
{
 (void)data;
 g_host_deadline = WPE_TIMER_NONE;     /* a one-shot is gone once it has run */
 if (g_host_in_prompt) {
  g_host_deadline_due = 1;
  return;
 }
 host_end_interrupt_overdue();
}

/**
 * host_deadline_run_due - End the turn whose deadline passed under a modal.
 *
 * Called after the engine's event pump returns, the one point where the
 * session can be freed safely, so an engine that ignored Esc is still given
 * up even when its time ran out while the user was answering it.
 */
static void host_deadline_run_due(void)
{
 if (!g_host_deadline_due) return;
 g_host_deadline_due = 0;
 host_end_interrupt_overdue();
}

/**
 * host_deadline_arm - Give the engine AIToolTimeout seconds to end the turn.
 *
 * A one-shot timer of the fd-loop, so the wait is an event, not a loop.
 */
static void host_deadline_arm(void)
{
 host_deadline_disarm();
 g_host_deadline = wpe_timer_add((long)e_ai_tool_timeout * WPE_TIMER_MS_PER_S, 0,
                                 host_deadline_fire, NULL);
 if (g_host_deadline < 0)
  g_host_deadline = WPE_TIMER_NONE;
}

/* fd-loop callback: drain and render the session's stream-json events. */
static void host_fd_cb(int fd, void *data)
{
 int turn_done = 0, hup = 0;
 (void)fd; (void)data;
 if (!g_host || g_host_in_prompt) return;   /* not while a permission modal is up */
 if (!e_window_is_open(g_host_cn, g_host_win)) { e_ai_host_end(NULL); return; }
 wpe_host_pump(g_host, &g_host_ev, g_host_win, &turn_done, &hup);
 if (hup) host_end_hung_up();
 host_deadline_run_due();
}

/**
 * wpe_ai_host_turn_active - Is the hosted engine streaming a turn right now?
 *
 * The owner of the key asks this for the turn's claim, so the key that ends a
 * built-in task also interrupts a hosted one instead of closing the pane.
 * Return: 1 while a turn is open, 0 otherwise.
 */
int wpe_ai_host_turn_active(void)
{
 if (!g_host) return 0;
 return g_host_turn;
}

/**
 * wpe_ai_host_interrupt_pending - Is an interrupt the user asked for still
 * waiting for the engine to end its turn?
 *
 * The owner of the key asks this: while the engine has not answered, a second
 * Esc belongs to this turn and ends nothing else, however long the engine
 * takes (its own bound ends the session).
 * Return: 1 while the interrupt is pending.
 */
int wpe_ai_host_interrupt_pending(void)
{
 if (!g_host) return 0;
 return g_host_interrupting;
}

/**
 * wpe_ai_host_interrupt - Esc during a hosted turn: ask the engine to stop it.
 *
 * The pane says "[agent] interrupting ..." at once, the request goes out on the
 * stream-json channel, and the engine gets AIToolTimeout seconds to end the
 * turn; when it does, the pane shows "turn interrupted" and the session stays
 * alive for the next Alt-A g.  A second Esc while the first is pending changes
 * nothing.  A write failure (the CLI's stdin gone) is left to the same bound,
 * so the user is never stuck either way.
 */
void wpe_ai_host_interrupt(void)
{
 int rc;
 if (!wpe_ai_host_turn_active()) return;
 if (g_host_interrupting) { wpe_ai_trace("host interrupt already pending"); return; }
 g_host_interrupting = 1;
 rc = wpe_host_interrupt(g_host);
 ai_pane(g_host_win, "[agent] interrupting ...", AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("host interrupt sent rc=%d bound=%d s", rc, e_ai_tool_timeout);
 host_deadline_arm();
}

/* Room for the hosted engine's echo of the user's task in the pane. */
#define HOST_ECHO_LINE_MAX 1100
/* What a start that gave no reason is said with. */
#define AI_HOST_NO_REASON "?"
/* The pane line when the editor's loop has no room to read the agent: its
   output would never arrive, so the session ends before the task is sent. */
#define HOST_UNWATCHED_LINE \
 "[agent] could not watch the agent: too many open streams - session ended"

/**
 * host_echo_task - Show the task the user sent to the hosted engine.
 * @f: the window the pane belongs to; @task: the whole task.
 *
 * The pane line has a room of its own; a longer task is shown cut and ends
 * with "...", while the engine is sent the whole task.
 */
static void host_echo_task(FENSTER *f, const char *task)
{
 char l[HOST_ECHO_LINE_MAX];
 (void) WPE_FMT_SHOWN(l, "[agent] you: %s", task);
 ai_pane(f, l, AI_ROLE_USER, 0);
}

/**
 * host_start_reason - The reason a start gave for not starting the engine.
 * @err: the reason, empty when the start gave none.
 * Return: that reason, or the word that stands for none.
 */
static const char *host_start_reason(const char *err)
{
 if (err[0])
  return err;
 return AI_HOST_NO_REASON;
}

/**
 * host_say_start_failed - Say in the pane why the hosted engine did not start.
 * @f: the pane's window; @err: the reason the start gave, empty for none.
 *
 * What the user gets: the whole reason, however long the folder it names.  The
 * line is built in memory of its own and the pane wraps it, so the remedy at
 * its end (the option that allows the folder) is read and not cut off by a
 * line of a fixed size.
 */
static void host_say_start_failed(FENSTER *f, const char *err)
{
 char *line = wpe_fmt_dup("[agent] could not start %s: %s", host_engine_name(),
                          host_start_reason(err));

 if (!line)
  return;
 ai_pane(f, line, AI_ROLE_ERROR, 1);
 free(line);
}

int e_ai_host(FENSTER *f)
{
 static char task[AI_PROMPT_BUF];
 char err[AI_START_WHY_MAX], stopped[AI_CK_SENTENCE_MAX];

 if (!wpe_ai_enabled()) {
  ai_pane(f, AI_OFF_LINE, AI_ROLE_MACHINERY, 1);
  return 0;
 }
 if (wpe_ai_busy()) {
  ai_pane(f, "[AI] a task is already running - press Esc to cancel it, or wait",
          AI_ROLE_MACHINERY, 1);
  return 0;
 }
 if (g_host && g_host_turn) {
  ai_pane(f, "[agent] still working on the previous turn", AI_ROLE_MACHINERY, 1);
  return 0;
 }
 task[0] = '\0';
 { char title[120];
   snprintf(title, sizeof title, "%.80s: %s", host_engine_name(),
            g_host ? "next (Esc ends)" : "task");
   if (!e_ai_prompt1(task, title, f) || !task[0]) {
    if (g_host) {                        /* empty/Esc ends a live session */
     /* Safe to go modal here (user context, not the fd callback): let the user
        review/revert what the agent changed against the start-of-session
        checkpoint, then tear down.  His Esc is his act: the review it brings
        opens for him, not behind a key he never presses. */
     ai_question_acted();
     if (wpe_ai_checkpoint_active()) wpe_ai_changeset_review(f);
     host_end_session_notice();
    }
    return 0;
   }
 }
 if (!g_host) {
  err[0] = '\0';
  ai_contain_notice_once(f);
  g_host = host_start_session(f, err, sizeof err);
  if (!g_host) {
   host_say_start_failed(f, err);
   return 0;
  }
  g_host_win = f; g_host_cn = f->ed;
  g_host_fd = wpe_host_fd(g_host);
  ai_messages_start_run(f);        /* the session is the hosted engine's run */
  wpe_ai_task_begins();
  if (!host_checkpoint_lets_start(f, stopped, sizeof stopped)) {   /* before the engine's descriptor is watched: the checkpoint waits on the loop, and nothing of the engine may run under that wait */
   wpe_ai_trace("host start stopped");
   e_ai_host_end(stopped[0] ? stopped : NULL);
   return 0;
  }
  if (e_fd_watch(g_host_fd, POLLIN, host_fd_cb, NULL, "the agent") < 0) {
   e_ai_host_end(HOST_UNWATCHED_LINE);
   return 0;
  }
  { char l[160];
    snprintf(l, sizeof l, "[agent] engine: %.80s - session started (Esc at the prompt ends it)",
             host_engine_name());
    ai_pane(f, l, AI_ROLE_MACHINERY, 1); }
  ai_contain_link_once(f);         /* the start's view is made: what it left out of the PATH links */
  host_note_web_unenforceable(f);
  wpe_ai_trace("host start policy=%s adapter=%d", wpe_ai_policy_name(e_ai_policy), e_ai_host_adapter);
 }
 host_echo_task(f, task);
 wpe_ai_taint_begin(task);
 if (wpe_host_send(g_host, task) != 0) {
  host_end_after_exit("[agent] send failed - session ended");
  return 0;
 }
 /* The Enter that sent the request was his act (e_ai_prompt1): what he typed since, while the
    checkpoint was taken, says he went on working, so it is not counted as his act again here. */
 g_host_turn = 1;
 host_live_begin();
 ai_pane(f, "[agent] working... (Esc interrupts the turn)", AI_ROLE_MACHINERY, 0);
 wpe_ai_trace("host send");
 return 0;
}
#else  /* no agent host in this build: Esc has no hosted turn to interrupt */
int  wpe_ai_host_turn_active(void) { return 0; }
int  wpe_ai_host_interrupt_pending(void) { return 0; }
void wpe_ai_host_interrupt(void) { }
#endif /* WPE_AI_AGENT_HOST */

/* ======================= Bottom-bar action menu ========================= */
/* The "Alt-A AI" entry on the editor's bottom bar (mouse-clickable) and any
 * unrecognised Alt-A letter open this popup so every AI action is discoverable
 * without memorising the prefix letters -- the same role e_lsp_ui_menu plays
 * for the language server. */

#define AI_MENU_TEXTW 30
/* The widest a row may be made by a longer name; and the room one row's text takes. */
#define AI_MENU_TEXTW_MAX 40
/* "Alt-A X": the key text at the right of a row, and the blank before it. */
#define AI_MENU_CODE_LEN 7

/* Cycle the permission level (ask -> edits -> auto) from the menu.  The menu row
 * shows the CURRENT level ("Permissions: ask"), so this reads like a toggle. */
static int e_ai_menu_policy(FENSTER *f)
{
 e_ai_cycle_policy(f);
 return 0;
}

/* What the bar says when Clear conversation is asked for while a turn runs. */
#define AI_CLEAR_REFUSED_LINE " AI: a turn is running. Esc cancels it first, then Clear conversation"

/**
 * ai_turn_running - Is the assistant in the middle of a turn?
 *
 * True while a reply streams into the pane or an Edit, Complete, Multi-file or
 * Agent task runs.  Clearing the conversation then would lose the question the
 * reply answers, and the reply would be saved as a conversation of its own.
 */
static int ai_turn_running(void)
{
 if (wpe_ai_busy()) return 1;
 if (g_ai_chat && g_ai_chat->active) return 1;
 return 0;
}

/* Forget the workspace conversation so the next request starts fresh.  Confirmed
 * with a status-line flash, so it never opens the pane just to report it.  While
 * a turn runs the request is refused with a flash of its own: nothing changes on
 * disk or in memory, and the line tells the user Esc cancels the turn first. */
static int e_ai_menu_new_session(FENSTER *f)
{
 if (ai_turn_running()) {
  wpe_ai_flash(f, AI_CLEAR_REFUSED_LINE);
  return 0;
 }
 wpe_ai_session_reset(f);
 wpe_ai_flash(f, " AI conversation cleared for this workspace");
 return 0;
}

/* The divider row's action: do nothing (the submenu calls the selected row's
 * fkt on Enter, so it must not be NULL). */
static int e_ai_menu_divider(FENSTER *f) { (void)f; return 0; }

/* The caption of the picker that withdraws a granted read folder, and the
   words of the flash that says one was withdrawn. */
#define AI_GRANT_PICK_TITLE "Read folders (Enter withdraws)"
#define AI_GRANT_WITHDRAWN_FLASH " AI: that folder is no longer open for reading"

/**
 * e_ai_menu_read_folders - List the folders opened for reading and withdraw one.
 * @f: the current window.
 *
 * The row exists only while the session has a folder the user opened with
 * "this folder" in a read box.  The picker lists them; Enter on one takes it
 * back, so reads there ask again.  Esc leaves them as they are.
 */
static int e_ai_menu_read_folders(FENSTER *f)
{
 const char *labels[WPE_AI_GRANTS_MAX];
 int n = wpe_ai_scope_grant_count(), i, sel;
 if (n > WPE_AI_GRANTS_MAX) n = WPE_AI_GRANTS_MAX;
 if (n <= 0) return 0;
 for (i = 0; i < n; i++)
  labels[i] = wpe_ai_scope_grant_at(i);       /* the folder itself, at its own length */
 sel = e_ai_pick(f, AI_GRANT_PICK_TITLE, labels, n, 0, AI_PICKER_NO_FIELD, 1);
 if (sel < 0) return 0;
 wpe_ai_trace("agent read folder withdrawn %s", labels[sel]);
 wpe_ai_scope_grant_withdraw(sel);
 wpe_ai_flash(f, AI_GRANT_WITHDRAWN_FLASH);
 return 0;
}

/**
 * ai_contain_info_print - Print the report of the Containment info row into the pane @f.
 */
static void ai_contain_info_print(FENSTER *f)
{
 char line[AI_CONTAIN_NOTICE_MAX];
 int i;

 for (i = 0; wpe_contain_info_line(i, line, sizeof line); i++)
  ai_pane(f, line, AI_ROLE_MACHINERY, 1);
 wpe_ai_trace("agent containment info lines=%d", i);
}

/**
 * ai_contain_info_arrived - The probe ended: the report the row owed goes into the pane.
 * @data: the desktop (ECNT) the row was opened on.
 */
static void ai_contain_info_arrived(void *data)
{
 FENSTER *pane = ai_pane_existing((ECNT *)data);

 if (pane)
  ai_contain_info_print(pane);
}

/**
 * e_ai_menu_contain_info - Print how far the assistant's commands are held into the pane.
 * @f: the current window.
 *
 * The user who wants to know what the assistant's commands can reach opens
 * this row and reads, in the pane, the mode in force and where it came from,
 * what this system can hold, what each kind of command is held in with the web
 * off and on, the engines, and the test seam when one is set.  It starts no
 * command.  The first use in a session asks the system what it can hold (bwrap
 * and pasta are started to see that they work), which takes a moment: the row
 * says "checking the sandbox..." at once and prints the report when the answer
 * comes, so nothing waits for it.
 */
static int e_ai_menu_contain_info(FENSTER *f)
{
 if (!wpe_contain_system_ready() && wpe_contain_system_begin(ai_contain_info_arrived, f->ed)) {
  ai_pane(f, "[AI] checking the sandbox...", AI_ROLE_MACHINERY, 1);
  wpe_ai_trace("agent containment info waits for the probe");
  return 0;
 }
 ai_contain_info_print(f);
 return 0;
}

/* Fill `it` with the menu rows (name left, "Alt-A <key>" right-aligned so the
 * keyboard shortcut lines up like the LSP menu).  The Model and Permissions rows
 * show the CURRENT value so the active setup is visible; a blank separator
 * divides the actions from the settings.  Returns the row count. */
/* The AI action menu, as one source of truth shared by three call sites: the
   dropdown built in e_ai_menu_items, the shortcut probe ai_menu_has_key, and
   the direct dispatch ai_menu_dispatch_key.  A NULL name is a divider.  The
   Permissions row shows the live policy, so its caption is filled in at build
   time; only its key and function are constant here. */
static const struct ai_menu_row {
 const char *name; int action; int (*fkt)(FENSTER *);
} ai_menu_rows[] = {
 { "Ask (chat)",          WPE_ACT_AI_ASK,          e_ai_chat             },
 { "Edit current file",   WPE_ACT_AI_EDIT,         e_ai_edit             },
 { "Complete at cursor",  WPE_ACT_AI_COMPLETE,     e_ai_complete         },
 { "Multi-file edit",     WPE_ACT_AI_PLAN,         e_ai_plan             },
 { "Agent (tools)",       WPE_ACT_AI_AGENT,        e_ai_agent            },
 { "Build & fix (agent)", WPE_ACT_AI_FIX_BUILD,    e_ai_fix_build        },
 { NULL,                  WPE_ACT_NONE,            NULL                  },   /* separator */
 { "Permissions",         WPE_ACT_AI_POLICY,       e_ai_menu_policy      },
 { "Read folders",        WPE_ACT_AI_READ_FOLDERS, e_ai_menu_read_folders },  /* only while a folder is open */
 { "Containment info",    WPE_ACT_AI_CONTAIN_INFO, e_ai_menu_contain_info },
 { "Clear conversation",  WPE_ACT_AI_NEW_SESSION,  e_ai_menu_new_session },
 { "AI settings...",      WPE_ACT_AI_SETTINGS,     e_ai_options          },
 { "Keep waiting",        WPE_ACT_AI_KEEP_WAITING, e_ai_menu_keep_waiting },   /* only while a notice stands */
 { "Retry with less context", WPE_ACT_AI_RETRY_SHORTER, e_ai_menu_retry_shorter },  /* only while it is on offer */
 { "Open the question",   WPE_ACT_AI_OPEN_QUESTION, e_ai_menu_open_question }  /* only while a question waits */
};

/**
 * ai_menu_style - The key style the assistant's menu reads its letters in.
 */
static int ai_menu_style(void)
{
 return(WpeEditor ? wpe_binding_style(WpeEditor->edopt) : WPE_STYLE_BORLAND);
}

/**
 * ai_menu_row_key - The letter after Alt-A that runs a menu row.
 * @r: a row of ai_menu_rows.
 * Return: the upper-case letter the key table binds to the row's action, 0
 * for the divider.
 */
static int ai_menu_row_key(const struct ai_menu_row *r)
{
 if (r->action == WPE_ACT_NONE)
  return 0;
 return wpe_binding_first_code((WpeAction)r->action, ai_menu_style(), WPE_CTX_PREFIX_AI);
}
#define AI_MENU_NROWS ((int)(sizeof ai_menu_rows / sizeof ai_menu_rows[0]))
/* The most rows the menu can show: every row of the table. */
#define AI_MENU_MAXROWS AI_MENU_NROWS

/**
 * ai_menu_row_shown - Does the menu offer this row now?
 * @r: a row of ai_menu_rows.
 *
 * Every row is always offered except Read folders, which appears only while
 * the session has a folder the user opened for reading, and the two rows of a
 * long wait, which appear only while the notice stands (Retry with less
 * context only when the run can be sent again shorter); without these the
 * menu is exactly the menu it always was.
 * Return: 1 when the row is shown.
 */
static int ai_menu_row_shown(const struct ai_menu_row *r)
{
 if (r->fkt == e_ai_menu_read_folders) return wpe_ai_scope_grant_count() > 0;
 if (r->fkt == e_ai_menu_keep_waiting) return ai_live_keep_offered();
 if (r->fkt == e_ai_menu_retry_shorter) return ai_live_retry_offered();
 if (r->fkt == e_ai_menu_open_question) return ai_question_waits();
 return 1;
}

/**
 * ai_menu_text_width - How wide the menu's rows are.
 *
 * AI_MENU_TEXTW, or wider while a row with a longer name is shown, so the
 * keys stay in one column and nothing is cut.
 */
static int ai_menu_text_width(void)
{
 int i, w = AI_MENU_TEXTW, need;
 for (i = 0; i < AI_MENU_NROWS; i++) {
  if (!ai_menu_rows[i].name || !ai_menu_row_shown(&ai_menu_rows[i])) continue;
  need = (int)strlen(ai_menu_rows[i].name) + 1 + AI_MENU_CODE_LEN;
  if (need > w) w = need;
 }
 return w > AI_MENU_TEXTW_MAX ? AI_MENU_TEXTW_MAX : w;
}

/**
 * ai_menu_has_key - Whether a typed letter is one of the AI menu shortcuts.
 * @key: the character the user pressed (case-insensitive).
 * Return: 1 if a selectable menu row uses that letter, else 0.
 */
static int ai_menu_has_key(int key)
{
 int i, up = e_toupper(key);
 for (i = 0; i < AI_MENU_NROWS; i++)
  if (ai_menu_rows[i].fkt && ai_menu_row_key(&ai_menu_rows[i]) && ai_menu_row_shown(&ai_menu_rows[i]) &&
      wpe_binding_action(up, ai_menu_style(), WPE_CTX_PREFIX_AI) == (WpeAction)ai_menu_rows[i].action)
   return 1;
 return 0;
}

/**
 * ai_menu_dispatch_key - Run the AI menu action bound to a shortcut letter.
 * @f:   current window.
 * @key: a letter the user typed (case-insensitive), e.g. 'a' for Ask.
 * Return: 1 if a menu action matched and ran, 0 if no action uses that letter.
 *
 * Lets a habitual "Alt-A a" reach Ask directly -- including right after the
 * one-time consent notice, where the letter would otherwise be swallowed.
 */
static int ai_menu_dispatch_key(FENSTER *f, int key)
{
 int i, up = e_toupper(key);
 for (i = 0; i < AI_MENU_NROWS; i++)
  if (ai_menu_rows[i].fkt && ai_menu_row_key(&ai_menu_rows[i]) && ai_menu_row_shown(&ai_menu_rows[i]) &&
      wpe_binding_action(up, ai_menu_style(), WPE_CTX_PREFIX_AI) == (WpeAction)ai_menu_rows[i].action) {
   ai_menu_rows[i].fkt(f);
   return 1;
  }
 return 0;
}

static int e_ai_menu_items(OPTK *it)
{
 static char label[AI_MENU_MAXROWS][AI_MENU_TEXTW_MAX + 4];
 static char perm_row[48], grants_row[48];
 int i, k = 0, textw = ai_menu_text_width();

 snprintf(perm_row, sizeof perm_row, "Permissions: %s",
          wpe_ai_policy_name(e_ai_policy));
 snprintf(grants_row, sizeof grants_row, "Read folders: %d", wpe_ai_scope_grant_count());
 for (i = 0; i < AI_MENU_NROWS; i++) {
  const char *name = ai_menu_rows[i].name;
  char code[12];
  int pad, hl, j;
  if (!ai_menu_row_shown(&ai_menu_rows[i])) continue;
  if (!name) {                                  /* blank, non-selectable divider */
   for (j = 0; j < textw; j++) label[k][j] = '-';
   label[k][textw] = '\0';
   it[k] = WpeFillSubmenuItem(label[k], -1, 0, e_ai_menu_divider);
   k++;
   continue;
  }
  if (ai_menu_rows[i].fkt == e_ai_menu_policy)  /* show the live policy caption */
   name = perm_row;
  if (ai_menu_rows[i].fkt == e_ai_menu_read_folders)
   name = grants_row;
  snprintf(code, sizeof code, "Alt-A %c", ai_menu_row_key(&ai_menu_rows[i]));   /* 7 chars */
  pad = textw - (int)strlen(name) - (int)strlen(code);
  if (pad < 1)
   pad = 1;
  snprintf(label[k], sizeof label[k], "%s%*s%s", name, pad, "", code);
  hl = (int)strlen(label[k]) - 1;               /* the letter in "Alt-A X" */
  it[k] = WpeFillSubmenuItem(label[k], hl, (char)ai_menu_row_key(&ai_menu_rows[i]), ai_menu_rows[i].fkt);
  k++;
 }
 return k;
}

/**
 * ai_menu_run_dropdown - Hand the keyboard to the dropdown engine until it closes.
 * @items: the rows; @xa, @ya, @xe, @ye: the box; @f: the current window.
 * Return: the engine's verdict: a menu-bar index when the user pressed that
 * menu's Alt letter, anything else when a row ran or the box was dismissed.
 *
 * The dropdown hangs from no menu-bar entry, and the engine is told so, which
 * keeps a second Alt-A (and Alt-K, Alt-C, ...) from running a row and leaves
 * Left and Right without effect.  The AI heartbeat's repaint is suppressed
 * while the menu owns the input (a task may be running underneath): otherwise
 * it steals the caret and drops keystrokes.
 */
static int ai_menu_run_dropdown(OPTK *items, int xa, int ya, int xe, int ye, FENSTER *f)
{
 return WpeHandleSubmenuFromPrefix(xa, ya, xe, ye, AltA, items, f);
}

/**
 * ai_menu_names_bar_menu - Did the dropdown close on a menu-bar letter?
 * @verdict: what ai_menu_run_dropdown returned.
 *
 * The engine answers with the bar index when the user pressed, say, Alt-F
 * with the dropdown open; the File menu should then open, as it would have
 * from the editor.
 */
static int ai_menu_names_bar_menu(int verdict)
{
 return verdict >= 0 && verdict < MENOPT;
}

int e_ai_menu(FENSTER *f)
{
 OPTK items[AI_MENU_MAXROWS];
 int n, xa, xe, ya, ye, w, verdict;

 if (!wpe_ai_enabled())
 {
  ai_pane(f, AI_OFF_LINE, AI_ROLE_MACHINERY, 1);
  return 0;
 }
 n = e_ai_menu_items(items);
 wpe_ai_trace("menu open n=%d", n);
 w = ai_menu_text_width() + 5;            /* box width incl. frame + margins   */
 xa = 54;                                 /* roughly under the "Alt-A AI" entry */
 if (xa + w > MAXSCOL - 1)                /* keep it on screen                  */
  xa = MAXSCOL - 1 - w;
 if (xa < 1)
  xa = 1;
 xe = xa + w;
 ye = MAXSLNS - 2;                        /* bottom edge just above the bar...   */
 ya = ye - (n + 1);                       /* ...so the list opens upward         */
 if (ya < 1)
  ya = 1;
 verdict = ai_menu_run_dropdown(items, xa, ya, xe, ye, f);
 if (ai_menu_names_bar_menu(verdict))
  WpeHandleMainmenu(verdict, f);
 /* A menu action (Ask, or a host follow-up) may have armed the chat input while
    the menu was still up -- ai_pane_paint suppresses painting under an open
    dropdown, so the prompt/hint would not appear until the next keystroke.  The
    menu is closed now, so paint the pane once here to surface it immediately. */
 if (g_ai_chat_focus && g_ai_chat_pane)
  ai_pane_paint(g_ai_chat_pane);
 return 0;
}

/* ================= a window closes: let go of it ==========================
 * Everything asynchronous in this file remembers the window it was started
 * from: the background op (Edit, Complete, Agent, Plan) repaints its spinner
 * through it on every heartbeat and applies the reply to it, a chat stream
 * paints into the pane found from it, the queued follow-up launches on it, the
 * armed chat input lives in it, and the hosted agent anchors its pane to it.
 * e_window_close tells us here, before it frees the window, so none of those
 * is left holding freed memory. */

/**
 * ai_op_note_window_gone - Tell the user the task went away with its window.
 * @cn: the desktop; @closing: the window on its way out; @kind: "edit", ...
 *
 * The spinner line has already gone with the task (ai_spin_end), so the note
 * is appended where it stood rather than written over whatever line is last
 * now.  Writes into the pane that is already open and nowhere else: opening
 * the pane here would push a window onto the stack while e_window_close is
 * in the middle of popping one, and painting into the pane when the pane is
 * the window being closed would paint into freed memory.
 */
static void ai_op_note_window_gone(ECNT *cn, FENSTER *closing, const char *kind)
{
 FENSTER *wf = ai_pane_existing(cn);
 char line[120];
 if (!wf || wf == closing)
  return;
 snprintf(line, sizeof line, "[AI %s] dropped - its window was closed", kind);
 ai_tr_line(wf, line, AI_ROLE_MACHINERY);
 ai_pane_paint(wf);
}

/**
 * ai_op_drop_for_window - End the background op if it targets the closing window.
 * @closing: the window e_window_close is about to free.
 *
 * Leaves the fd-loop (stream and heartbeat) first, so no spinner tick or reply
 * callback can run against the window after this returns, then frees the op
 * and notes it in the pane.  The reply is never applied anywhere: its target
 * file is gone.  The trace line ("edit target gone") is the same one the late
 * reply path prints, so a trace reader sees one event whichever side caught it.
 */
/**
 * ai_op_targets_window - Does the running task go away with this window?
 * @op: the running task; @closing: the window e_window_close is about to free.
 *
 * An Edit, Complete, Agent or Plan belongs to the file window it was started
 * from.  A chat turn belongs to the pane it streams into: Ctrl-W on the pane
 * ends the stream, so no token can re-create an empty pane afterwards.
 * Return: 1 when the task must be dropped with the window.
 */
static int ai_op_targets_window(const ai_async_op *op, const FENSTER *closing)
{
 if (op->f == closing)
  return 1;
 if (!op->kind || strcmp(op->kind, AI_KIND_CHAT))
  return 0;
 return e_window_pane(closing) == WPE_PANE_ASSISTANT;
}

static void ai_op_drop_for_window(FENSTER *closing)
{
 ai_async_op *op = g_ai_op;
 ECNT *cn;
 const char *kind;
 if (!op || !ai_op_targets_window(op, closing))
  return;
 cn = op->cn;
 kind = op->kind ? op->kind : "task";
 wpe_ai_trace("%s target gone", kind);
 ai_op_detach(op);
 ai_op_free(op);
 ai_op_note_window_gone(cn, closing, kind);
}

/**
 * ai_queue_drop_for_window - Forget a queued request whose window is closing.
 * @closing: the window e_window_close is about to free.
 *
 * A request queued behind the running task would launch on that window when
 * the task ends; with the window gone there is nothing to launch it on.
 */
static void ai_queue_drop_for_window(FENSTER *closing)
{
 if (!g_ai_queue.pending || g_ai_queue.f != closing)
  return;
 wpe_ai_trace("queued request dropped (window closed)");
 ai_queue_clear();
}

/**
 * ai_chat_drop_for_window - End a streaming chat anchored to the closing window.
 * @closing: the window e_window_close is about to free.
 *
 * The chat finds the pane and the workspace through its anchor window on every
 * delta; once that window is gone the stream is closed and the partial answer
 * stays in the pane as far as it got.  A turn that runs as a task is dropped
 * with the task (ai_op_drop_for_window); this catches a session that got no
 * task, so no stream ever outlives its window.
 */
static void ai_chat_drop_for_window(FENSTER *closing)
{
 ai_chat_session *s = g_ai_chat;
 if (!s || s->ref != closing)
  return;
 wpe_ai_trace("chat target gone");
 s->active = 0;
 ai_chat_finish(s);
}

/**
 * ai_chat_input_drop_for_window - Disarm the chat input when its pane closes.
 * @closing: the window e_window_close is about to free.
 *
 * The "> " input rows live in the pane's own buffer, which is freed with the
 * pane; forgetting the armed pane here keeps the next keystroke from being
 * routed into it.
 */
static void ai_chat_input_drop_for_window(FENSTER *closing)
{
 if (!g_ai_chat_pane || g_ai_chat_pane != closing)
  return;
 g_ai_chat_focus = 0;
 g_ai_chat_pane = NULL;
 g_ai_input_rows = 0;
 ai_chat_forget_header();            /* the next pane shows the header and hints again */
}

#ifdef WPE_AI_AGENT_HOST
/**
 * ai_host_drop_for_window - End the hosted agent session anchored to the window.
 * @closing: the window e_window_close is about to free.
 *
 * The host renders its events through its anchor window; ending the session
 * here (silently, the pane message would need the window) stops the child and
 * its fd-loop callback before the window is freed.
 */
static void ai_host_drop_for_window(FENSTER *closing)
{
 if (!g_host || g_host_win != closing)
  return;
 wpe_ai_trace("host target gone");
 e_ai_host_end(NULL);
}
#endif

/**
 * wpe_ai_window_closing - Let go of every pending AI reference to a window.
 * @closing: the window e_window_close is about to free.
 *
 * Called from e_window_close once the close is certain (after the "save?"
 * question, before the window is freed).  Until now a background Edit, Agent or
 * Plan kept the window it was started from and repainted its spinner through it
 * on every heartbeat, so closing that window with Ctrl-W while "[AI edit]
 * working" was spinning crashed the editor on the next tick (a read through the
 * freed window).  For the user: Ctrl-W on a file during a pending AI task just
 * closes the file; the pane reports the task as dropped, nothing is applied
 * anywhere, and the editor keeps taking keys.
 *
 * The close notifies the AI layer rather than having every heartbeat re-check
 * the window stack: a liveness scan after the free can only compare addresses,
 * and a freed window's address is reused by the next window opened, so a late
 * check can mistake a new file for the old target; the stream and the
 * heartbeat would also keep running for a reply nobody can apply.  Dropping at
 * close time is exact, happens once, and is the same answer for every kind of
 * pending work: the op, the queued request, the chat stream, the armed chat
 * input, the hosted agent and the background caret window.
 */
void wpe_ai_window_closing(FENSTER *closing)
{
 ai_hook_drop_for_window(closing);
 ai_queue_drop_for_window(closing);
 ai_op_drop_for_window(closing);
 ai_chat_drop_for_window(closing);
 ai_chat_input_drop_for_window(closing);
 if (ai_is_pane(closing)) {
  ai_roles_forget();
  ai_transcript_forget();
 }
#ifdef WPE_AI_AGENT_HOST
 ai_host_drop_for_window(closing);
#endif
 if (g_ai_bg_win == closing)
  g_ai_bg_win = NULL;
 if (g_ai_compose_win == closing)
  g_ai_compose_win = NULL;
 if (g_ai_paste_owed == closing) {
  g_ai_paste_owed = NULL;
  g_ai_paste_owed_cn = NULL;
  g_ai_paste_bytes = 0;
 }
}

#endif /* WPE_AI */

typedef int wpe_ai_ui_translation_unit;
