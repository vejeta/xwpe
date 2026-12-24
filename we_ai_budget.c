/* we_ai_budget.c -- see we_ai_budget.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "we_fmt.h"
#include "we_ai.h"
#include "we_ai_toolcall.h"
#include "we_ai_budget.h"

#define BG_THOUSAND 1000LL
#define BG_PERCENT  100
#define BG_HALF     2        /* the answer never takes more than this share of what the window leaves */
#define BG_EMA_OLD  3        /* a new figure weighs 1 part in BG_EMA_OLD + 1 */
#define BG_LEDGER_INTRO \
  WPE_AI_LEDGER_HEAD ": the editor shortened your earlier steps to keep the task inside the " \
  "model's window. Their results are no longer shown.\n"
#define BG_LEDGER_OMITTED "(%d earlier steps left out)\n"
#define BG_LEDGER_OMITTED_ROOM 40   /* the bytes that line takes at most, its count written out */
#define BG_LEDGER_WRITTEN "Files written so far%s: %s\n"
#define BG_LEDGER_WRITTEN_LEFT_OUT " (%d older not listed)"
#define BG_LEDGER_WRITTEN_LEFT_OUT_ROOM 40
#define BG_LEDGER_PLAN_LEFT_OUT_ROOM 48
#define BG_WRITTEN_SEP '\n'          /* between written names: no argument line can hold one */
#define BG_WRITTEN_JOIN ", "         /* between them as the model reads the list */
#define BG_LEDGER_SHARE_DIV 4       /* the checklist and the written files take a quarter of the message each, at most */
#define BG_LEDGER_PLAN    "Your checklist now:\n%s"
#define BG_LEDGER_ADVICE \
  "Do not re-read files you already understood; ask only for the range you still need.\n"
#define BG_ERROR_SCAN_MAX 1024   /* the bytes of a server's error text that are read */
#define BG_UTF8_MAX 4       /* the most bytes of one character */

#define BG_MODELS_MAX 8        /* the models whose ratio is kept besides the active one */

typedef struct {
 char name[WPE_AI_CPT_MODEL_MAX];
 int milli;
} bg_cpt_slot;

static int g_cpt_milli = WPE_AI_CPT_START_MILLI;     /* the ratio of the active model */
static char g_cpt_model[WPE_AI_CPT_MODEL_MAX];       /* the active model's name */
static bg_cpt_slot g_cpt_slots[BG_MODELS_MAX];       /* the others, oldest first */
static int g_cpt_slot_n;

int wpe_ai_cpt_milli(void)
{
 return g_cpt_milli;
}

void wpe_ai_cpt_reset(void)
{
 g_cpt_milli = WPE_AI_CPT_START_MILLI;
 memset(g_cpt_model, 0, sizeof g_cpt_model);
 g_cpt_slot_n = 0;
}

/** bg_cpt_find - The slot of @name among the models set aside, -1 when none. */
static int bg_cpt_find(const char *name)
{
 int i;
 for (i = 0; i < g_cpt_slot_n; i++)
  if (!strcmp(g_cpt_slots[i].name, name))
   return i;
 return -1;
}

/** bg_cpt_take - Remove slot @i from the set-aside models and return its ratio. */
static int bg_cpt_take(int i)
{
 int milli = g_cpt_slots[i].milli;
 memmove(&g_cpt_slots[i], &g_cpt_slots[i + 1], (size_t)(g_cpt_slot_n - i - 1) * sizeof g_cpt_slots[0]);
 g_cpt_slot_n--;
 return milli;
}

/** bg_cpt_put - Set the active model's ratio aside; the oldest one goes when the table is full. */
static void bg_cpt_put(void)
{
 int i = bg_cpt_find(g_cpt_model);
 if (i >= 0)
  bg_cpt_take(i);
 if (g_cpt_slot_n == BG_MODELS_MAX)
  bg_cpt_take(0);
 (void)WPE_FMT_SHOWN(g_cpt_slots[g_cpt_slot_n].name, "%s", g_cpt_model);
 g_cpt_slots[g_cpt_slot_n].milli = g_cpt_milli;
 g_cpt_slot_n++;
}

void wpe_ai_cpt_use_model(const char *model)
{
 char name[WPE_AI_CPT_MODEL_MAX];
 int i;
 (void)WPE_FMT_SHOWN(name, "%s", model ? model : "");
 if (!strcmp(name, g_cpt_model))
  return;
 bg_cpt_put();
 i = bg_cpt_find(name);
 g_cpt_milli = i >= 0 ? bg_cpt_take(i) : WPE_AI_CPT_START_MILLI;
 (void)WPE_FMT_SHOWN(g_cpt_model, "%s", name);
}

/**
 * bg_clamped_bytes - @bytes held to WPE_AI_BUDGET_BYTES_CAP.
 * A figure that large is never a real conversation; clamping it keeps every
 * product below in range of a 64-bit long long.  The bytes a token count
 * stands for (wpe_ai_bytes_for_tokens) can be 4.5 times the cap, and are held
 * to half of what a size_t holds, which matters on a 32-bit machine.
 */
static long long bg_clamped_bytes(size_t bytes)
{
 if (bytes > (size_t)WPE_AI_BUDGET_BYTES_CAP)
  return WPE_AI_BUDGET_BYTES_CAP;
 return (long long)bytes;
}

/**
 * wpe_ai_cpt_learn - Take the server's own count of a prompt into the estimate.
 * @prompt_tokens: what the server counted; @bytes: what was sent.
 *
 * What the user gets: the fold happens at the right moment for the model in
 * use, not for a guess made once for every model.  The figure moves a part
 * at a time and stays within WPE_AI_CPT_MIN_MILLI..WPE_AI_CPT_MAX_MILLI.
 */
void wpe_ai_cpt_learn(long prompt_tokens, size_t bytes)
{
 long long sample, step;
 if (prompt_tokens <= 0 || bytes == 0)
  return;
 sample = bg_clamped_bytes(bytes) * BG_THOUSAND / prompt_tokens;
 if (sample < WPE_AI_CPT_MIN_MILLI)
  sample = WPE_AI_CPT_MIN_MILLI;
 if (sample > WPE_AI_CPT_MAX_MILLI)
  sample = WPE_AI_CPT_MAX_MILLI;
 step = (sample - g_cpt_milli) / (BG_EMA_OLD + 1);
 if (step == 0 && sample != g_cpt_milli)
  step = sample > g_cpt_milli ? 1 : -1;     /* always reaches the figure it is moving to */
 g_cpt_milli += (int)step;
}

long wpe_ai_tokens_for_bytes(size_t bytes)
{
 long long per = g_cpt_milli;
 return (long)((bg_clamped_bytes(bytes) * BG_THOUSAND + per - 1) / per);
}

size_t wpe_ai_bytes_for_tokens(long tokens)
{
 long long t = tokens;
 if (t <= 0)
  return 0;
 if (t > WPE_AI_BUDGET_BYTES_CAP)
  t = WPE_AI_BUDGET_BYTES_CAP;
 t = t * g_cpt_milli / BG_THOUSAND;                 /* up to 4.5 times the cap: more than a 32-bit size_t holds */
 return t > (long long)(((size_t)-1) >> 1) ? (size_t)(((size_t)-1) >> 1) : (size_t)t;
}

long wpe_ai_input_tokens(int window, int num_predict)
{
 long long room = (long long)window - num_predict - WPE_AI_CTX_SAFETY;
 return room > 0 ? (long)room : 0;
}

int wpe_ai_answer_room(int window, int wanted)
{
 long long left = (long long)window - WPE_AI_CTX_SAFETY;
 long long room = left / BG_HALF;
 if (left <= 0)
  return WPE_AI_OUTPUT_FLOOR;
 if (wanted < room)
  room = wanted;
 return room < WPE_AI_OUTPUT_FLOOR ? WPE_AI_OUTPUT_FLOOR : (int)room;
}

size_t wpe_ai_fold_limit_bytes(long input_tokens)
{
 return wpe_ai_bytes_for_tokens(input_tokens) / BG_PERCENT * WPE_AI_FOLD_PERCENT;
}

size_t wpe_ai_ledger_bound(size_t limit)
{
 size_t quarter = limit / WPE_AI_PRIOR_SHARE;
 return quarter < WPE_AI_LEDGER_MAX ? quarter : WPE_AI_LEDGER_MAX;
}

/**
 * bg_fits - Would the conversation, less @saved bytes plus @reserve, reach @limit?
 */
static int bg_fits(size_t total, size_t saved, size_t reserve, size_t limit)
{
 size_t after = total - saved;
 if (reserve > (size_t)-1 - after)
  return 0;
 return after + reserve <= limit;
}

/** bg_bytes_of_oldest - The bytes of the oldest @count exchanges. */
static size_t bg_bytes_of_oldest(const size_t *ex, int count)
{
 size_t sum = 0;
 int i;
 for (i = 0; i < count; i++)
  sum += ex[i];
 return sum;
}

/**
 * wpe_ai_fold_plan - Choose how many of the oldest exchanges to fold.
 *
 * What the user gets: a long task goes on past the window.  Two thirds of the
 * exchanges between the anchors and the newest few go first, so the prefix
 * the server has cached stays the same for many turns; when that is not
 * enough the tail shrinks, down to the last exchange alone.  An exchange is
 * one reply of the model and what came back for it, of whatever number of
 * messages, so a call is never folded apart from its result.
 */
int wpe_ai_fold_plan(const size_t *ex, int nx, size_t other, size_t limit, size_t reserve)
{
 size_t total = other;
 int i, keep, drop;
 for (i = 0; i < nx; i++)
  total += ex[i];
 if (total <= limit || nx < 2)
  return 0;                             /* it fits, or only the last exchange is there */
 keep = nx - 1 < WPE_AI_FOLD_KEEP_TAIL ? nx - 1 : WPE_AI_FOLD_KEEP_TAIL;
 drop = (2 * (nx - keep) + 2) / 3;      /* two thirds of the middle, rounded up */
 if (bg_fits(total, bg_bytes_of_oldest(ex, drop), reserve, limit))
  return drop;
 for (; keep >= 1; keep--) {
  drop = nx - keep;
  if (bg_fits(total, bg_bytes_of_oldest(ex, drop), reserve, limit))
   return drop;
 }
 return nx - 1;                         /* the best there is: the caller checks the size */
}

/**
 * wpe_ai_context_exceeded_text - Does a server's error say the prompt did not fit?
 * @msg: the error text, may be NULL.
 *
 * What the user gets: an answer like "input length exceeds context length" is
 * taken for what it is, so the run folds and asks again instead of ending on
 * an error line.  Case does not matter.
 * Return: 1 when it does, else 0.
 */
int wpe_ai_context_exceeded_text(const char *msg)
{
 /* Broad on purpose: servers word an overflow many ways, and a phrase missed
  * ends the run on an error line where folding and asking again would have
  * finished it.  A server error that merely mentions a context size is folded
  * once at worst, and the second ask answers or fails with its own words. */
 static const char *const phrases[] = {
  "context length", "context size", "context window", "context_length_exceeded",
  "maximum context", "too many tokens", "prompt is too long", NULL };
 size_t at, scanned = 0;
 int p;
 while (msg && msg[scanned] && scanned < BG_ERROR_SCAN_MAX)
  scanned++;
 for (at = 0; at < scanned; at++)
  for (p = 0; phrases[p]; p++)
   if (strncasecmp(msg + at, phrases[p], strlen(phrases[p])) == 0)
    return 1;
 return 0;
}

void wpe_ai_ledger_free(wpe_ai_ledger *l)
{
 free(l->lines);
 free(l->written);
 memset(l, 0, sizeof *l);
}

/** The words that close a labelled head: the origin, a bracket's worth of colon, the line end. */
#define BG_DATA_HEAD_END "):\n"

const char *wpe_ai_tool_result_body(const char *text)
{
 const char *end;
 if (!text)
  return "";
 if (strncmp(text, WPE_AI_TOOL_RESULT_HEAD, sizeof WPE_AI_TOOL_RESULT_HEAD - 1) == 0)
  return text + sizeof WPE_AI_TOOL_RESULT_HEAD - 1;
 if (strncmp(text, WPE_AI_TOOL_RESULT_DATA_HEAD, sizeof WPE_AI_TOOL_RESULT_DATA_HEAD - 1) == 0) {
  end = strstr(text, BG_DATA_HEAD_END);
  if (end)
   return end + sizeof BG_DATA_HEAD_END - 1;
 }
 return text;
}

static char bg_result_origin[WPE_AI_TOOL_RESULT_ORIGIN_MAX];

void wpe_ai_result_origin_set(const char *origin)
{
 size_t i, n = 0;
 bg_result_origin[0] = '\0';
 if (!origin)
  return;
 for (i = 0; origin[i] && n + 1 < sizeof bg_result_origin; i++)          /* one line, never a bracket that ends the head early */
  bg_result_origin[n++] = (origin[i] == '\n' || origin[i] == '\r' || origin[i] == ')') ? ' ' : origin[i];
 bg_result_origin[n] = '\0';
}

const char *wpe_ai_result_origin_peek(void)
{
 return bg_result_origin;
}

#define BG_KEPT_ORIGINS 256
static struct { int id; long n; char origin[WPE_AI_TOOL_RESULT_ORIGIN_MAX]; } bg_kept[BG_KEPT_ORIGINS];
static size_t bg_kept_next;

void wpe_ai_result_origin_keep(int id, long n)
{
 size_t slot = bg_kept_next, i;
 int same = 0;
 for (i = 0; i < BG_KEPT_ORIGINS; i++)          /* Clear starts the numbers again under the same id: write over the old entry */
  if (bg_kept[i].n == n && bg_kept[i].id == id) {
   slot = i;
   same = 1;
   break;
  }
 bg_kept[slot].id = id;
 bg_kept[slot].n = n;
 (void)WPE_FMT_SHOWN(bg_kept[slot].origin, "%s", bg_result_origin);
 if (!same)
  bg_kept_next = (bg_kept_next + 1) % BG_KEPT_ORIGINS;
}

const char *wpe_ai_result_origin_kept(int id, long n)
{
 size_t i;
 for (i = 0; i < BG_KEPT_ORIGINS; i++)
  if (bg_kept[i].n == n && bg_kept[i].id == id && bg_kept[i].origin[0])
   return bg_kept[i].origin;
 return "";
}

const char *wpe_ai_result_head_take(char *out, size_t n)
{
 if (bg_result_origin[0])
  (void)wpe_fmt_shown(out, n, "%s%s" BG_DATA_HEAD_END, WPE_AI_TOOL_RESULT_DATA_HEAD, bg_result_origin);
 else
  (void)wpe_fmt_shown(out, n, "%s", WPE_AI_TOOL_RESULT_HEAD);
 bg_result_origin[0] = '\0';
 return out;
}

/** bg_result_body - The result's own text, past the head that carries it. */
static const char *bg_result_body(const char *result)
{
 return wpe_ai_tool_result_body(result);
}

/**
 * bg_last_line - The last non-blank line of @text, in @out of @n bytes, "" if none.
 */
static void bg_last_line(const char *text, char *out, size_t n)
{
 size_t end = strlen(text), start;
 while (end && (text[end - 1] == '\n' || text[end - 1] == '\r' || text[end - 1] == ' '))
  end--;
 start = end;
 while (start && text[start - 1] != '\n')
  start--;
 if (end - start > WPE_AI_LEDGER_LAST_MAX * BG_UTF8_MAX)
  end = start + WPE_AI_LEDGER_LAST_MAX * BG_UTF8_MAX;
 (void)wpe_fmt_shown(out, n, "%.*s", (int)(end - start), text + start);
}

/** bg_is_tool - Does @name (of @len bytes) read as @word? */
static int bg_is_tool(const char *name, size_t len, const char *word)
{
 return strlen(word) == len && strncmp(name, word, len) == 0;
}

/**
 * bg_find_tool_line - The model's tool line in a reply, past any reasoning.
 * @reply: the reply; @len: set to the line's bytes.
 * Return: the line's start, NULL when the reply has none.
 */
static const char *bg_find_tool_line(const char *reply, size_t *len)
{
 const char *p = reply, *nl;
 while (p && *p) {
  if (wpe_tool_line_at(p)) {
   nl = strchr(p, '\n');
   *len = nl ? (size_t)(nl - p) : strlen(p);
   return p;
  }
  nl = strchr(p, '\n');
  p = nl ? nl + 1 : NULL;
 }
 return NULL;
}

/**
 * bg_line_of - One ledger line for an exchange.
 * @tool, @tl: the tool's name and its length; @arg, @al: the argument;
 * @result: the result message; @out, @n: where the line goes; @wrote: set to
 * 1 when the exchange wrote a file.
 *
 * "read_file x.c:1-200 -> 6000 bytes", "run_command make -> last line: ...",
 * "wrote x.c": what the model did and how big the answer was, so it can
 * tell what it already knows without being shown it again.
 */
static void bg_line_of(const char *tool, size_t tl, const char *arg, size_t al,
                       const char *result, char *out, size_t n, int *wrote)
{
 const char *body = bg_result_body(result);
 int alen = (int)(al > WPE_AI_LEDGER_ARG_MAX ? WPE_AI_LEDGER_ARG_MAX : al);
 char last[WPE_AI_LEDGER_LAST_MAX + 8] = "";
 *wrote = 0;
 if (bg_is_tool(tool, tl, "write_file") || bg_is_tool(tool, tl, "apply_patch")) {
  if (strncmp(body, WPE_AI_ERROR_HEAD, sizeof WPE_AI_ERROR_HEAD - 1) == 0) {
   (void)wpe_fmt_shown(out, n, "%.*s %.*s -> refused", (int)tl, tool, alen, arg);
   return;
  }
  *wrote = 1;
  (void)wpe_fmt_shown(out, n, "wrote %.*s", alen, arg);
  return;
 }
 if (bg_is_tool(tool, tl, "run_command")) {
  bg_last_line(body, last, sizeof last);
  (void)wpe_fmt_shown(out, n, "run_command %.*s -> %lu bytes, last line: %s", alen, arg,
                      (unsigned long)strlen(body), last);
  return;
 }
 (void)wpe_fmt_shown(out, n, "%.*s %.*s -> %lu bytes", (int)tl, tool, alen, arg,
                     (unsigned long)strlen(body));
}

/**
 * bg_already_written - Is the path of @al bytes at @arg among the written files?
 * The names are ", " apart, and @arg is not NUL ended, so each name is
 * compared by its own length.
 */
static int bg_already_written(const wpe_ai_ledger *l, const char *arg, size_t al)
{
 const char *name = l->written, *end;
 while (name && *name) {
  end = strchr(name, BG_WRITTEN_SEP);
  if ((size_t)(end ? end - name : (long)strlen(name)) == al && strncmp(name, arg, al) == 0)
   return 1;
  name = end ? end + 1 : NULL;
 }
 return 0;
}

/** bg_written_make_room - Let the oldest names go until @need more bytes fit within the list's bound. */
static void bg_written_make_room(wpe_ai_ledger *l, size_t need)
{
 while (l->wlen > 0 && l->wlen + need + 1 > WPE_AI_LEDGER_WRITTEN_MAX) {
  const char *sep = strchr(l->written, BG_WRITTEN_SEP);
  size_t cut = sep ? (size_t)(sep - l->written) + 1 : l->wlen;
  memmove(l->written, l->written + cut, l->wlen - cut + 1);
  l->wlen -= cut;
  l->written_dropped++;
 }
}

/** bg_note_written - Add a path to the ledger's list of written files, once. */
static int bg_note_written(wpe_ai_ledger *l, const char *arg, size_t al)
{
 char *grown;
 size_t room;
 if (al > WPE_AI_LEDGER_ARG_MAX)
  al = WPE_AI_LEDGER_ARG_MAX;
 if (bg_already_written(l, arg, al))
  return 0;
 if (l->written)
  bg_written_make_room(l, al + 1);
 room = l->wlen + al + 2 + 1;
 grown = realloc(l->written, room);
 if (!grown)
  return -1;
 l->written = grown;
 if (l->wlen == 0)
  l->written[0] = '\0';
 else {
  l->written[l->wlen++] = BG_WRITTEN_SEP;
 }
 memcpy(l->written + l->wlen, arg, al);
 l->wlen += al;
 l->written[l->wlen] = '\0';
 return 0;
}

/** bg_trim_front - Drop the oldest lines until the ledger is within @max_bytes. */
static void bg_trim_front(wpe_ai_ledger *l, size_t max_bytes)
{
 while (l->len > max_bytes) {
  char *nl = memchr(l->lines, '\n', l->len);
  size_t cut = nl ? (size_t)(nl - l->lines) + 1 : l->len;
  memmove(l->lines, l->lines + cut, l->len - cut);
  l->len -= cut;
  l->omitted++;
 }
 if (l->lines)
  l->lines[l->len] = '\0';
}

/** bg_append_line - Add @line and its newline to the ledger's lines. */
static int bg_append_line(wpe_ai_ledger *l, const char *line)
{
 size_t add = strlen(line) + 1;
 char *grown = realloc(l->lines, l->len + add + 1);
 if (!grown)
  return -1;
 l->lines = grown;
 memcpy(l->lines + l->len, line, add - 1);
 l->lines[l->len + add - 1] = '\n';
 l->len += add;
 l->lines[l->len] = '\0';
 return 0;
}

int wpe_ai_ledger_add(wpe_ai_ledger *l, const char *assistant, const char *result,
                      size_t max_bytes)
{
 char line[WPE_AI_LEDGER_LINE_MAX];
 const char *at, *tool = NULL, *arg = NULL;
 size_t len = 0, tl = 0, al = 0;
 int wrote = 0;
 at = bg_find_tool_line(assistant ? assistant : "", &len);
 if (at) {
  wpe_tool_line_peek(at, len, &tool, &tl, &arg, &al);
  bg_line_of(tool, tl, arg, al, result, line, sizeof line, &wrote);
  if (bg_is_tool(tool, tl, "plan") || bg_is_tool(tool, tl, "step_done"))
   l->plan_seen = 1;
 } else {
  (void)WPE_FMT_SHOWN(line, "reply without a tool (%lu bytes)",
                      (unsigned long)strlen(assistant ? assistant : ""));
 }
 if (bg_append_line(l, line) != 0)
  return -1;
 l->folded++;
 if (wrote && bg_note_written(l, arg, al) != 0)
  return -1;
 bg_trim_front(l, max_bytes);
 return 0;
}

/** bg_plan_line_len - The bytes of the checklist line at @p, its newline included. */
static size_t bg_plan_line_len(const char *p)
{
 const char *nl = strchr(p, '\n');
 return nl ? (size_t)(nl - p) + 1 : strlen(p);
}

static int bg_plan_line_done(const char *p);

/** bg_plan_line_open - Is the checklist line at @p a step still to do? */
static int bg_plan_line_open(const char *p)
{
 return !bg_plan_line_done(p);
}

/** bg_plan_line_done - Is the checklist line at @p a finished step ("[x]")? */
static int bg_plan_line_done(const char *p)
{
 while (*p == ' ')
  p++;
 return p[0] == '[' && (p[1] == 'x' || p[1] == 'X') && p[2] == ']';
}

#define BG_UTF8_CONT_MASK 0xC0      /* the bits that tell a continuation byte of a UTF-8 character... */
#define BG_UTF8_CONT      0x80      /* ...when they read 10 */
#define BG_CUT_MARK " (cut)"        /* ends a step that was cut at a word: the model knows there was more */
#define BG_CUT_MIN 24               /* the room under which a cut step is not worth its mark */

/**
 * bg_word_cut - How many bytes of the line at @p to keep, at a space, within @room bytes; 0 when not even a word fits.
 */
static size_t bg_word_cut(const char *p, size_t room)
{
 size_t len = bg_plan_line_len(p), at;
 if (len > 0 && p[len - 1] == '\n')
  len--;
 if (len <= room)
  return len;
 for (at = room; at > 8; at--)
  if (p[at] == ' ')                 /* a cut inside the step's own leading marker is no cut */
   return at;
 for (at = room; at > 8; at--)      /* no blank in the room (a long path, text with no spaces): at a character's end */
  if (((unsigned char)p[at] & BG_UTF8_CONT_MASK) != BG_UTF8_CONT)
   return at;
 return 0;
}

/**
 * bg_bounded_list - One bound for every list of the ledger: @list (entries of a line each) cut to @room bytes in
 * whole entries.  What is still to do (@is_open says so, NULL when no entry is) comes first, in order, then as many
 * of the others as fit, the newest first; the entries kept stay in their order.  *@left_out is how many entries
 * were not kept, so the caller can say it on a last line.
 *
 * What the user gets: a long task that was folded still tells the model what is left to do, and a name or a step
 * is never cut in half.
 * Return: the entries kept, each ending in a newline, from malloc; NULL when none fits or memory is short.
 */
static char *bg_bounded_list(const char *plan, size_t room, int (*is_open)(const char *), int *left_open_count,
                             int *left_other_count)
{
 size_t total = 0, used = 0, n = 0, i, at, cut_len = 0, cut_at = 0;
 size_t *start = NULL, *size = NULL;
 char *keep = NULL, *out = NULL, *p;
 int left_open = 0, left_other = 0, cut_done = 0;

 *left_open_count = 0;
 *left_other_count = 0;

 for (at = 0; plan[at]; at += bg_plan_line_len(plan + at))
  n++;
 start = calloc(n + 1, sizeof *start);
 size = calloc(n + 1, sizeof *size);
 keep = calloc(n + 1, 1);
 if (!start || !size || !keep)
  goto done;
 for (i = 0, at = 0; plan[at]; i++, at += size[i - 1]) {
  start[i] = at;
  size[i] = bg_plan_line_len(plan + at);
  total += size[i];
 }
 for (i = 0; i < n; i++)                           /* what is still to do, in order */
  if (is_open && is_open(plan + start[i])) {
   if (used + size[i] <= room) {
    keep[i] = 1;
    used += size[i];
   } else if (!cut_done && room > used + BG_CUT_MIN) {
    size_t at_word = bg_word_cut(plan + start[i], room - used - sizeof BG_CUT_MARK);
    if (at_word > 0) {                             /* the next step to do is cut at a word, never dropped */
     keep[i] = 2;
     cut_len = at_word;
     cut_at = i;
     used += at_word + sizeof BG_CUT_MARK;
    }
    cut_done = 1;
   }
  }
 for (i = n; i-- > 0;)                             /* then the others, the newest first */
  if (!(is_open && is_open(plan + start[i])) && used + size[i] <= room) {
   keep[i] = 1;
   used += size[i];
  }
 for (i = 0; i < n; i++)
  if (!keep[i]) {
   if (is_open && is_open(plan + start[i]))
    left_open++;
   else
    left_other++;
  }
 *left_open_count = left_open;
 *left_other_count = left_other;
 out = calloc(used + 2 + sizeof BG_CUT_MARK, 1);
 if (!out)
  goto done;
 p = out;
 for (i = 0; i < n; i++)
  if (keep[i] == 2) {                              /* the cut step: its words up to the cut, then the mark */
   memcpy(p, plan + start[i], cut_len);
   p += cut_len;
   memcpy(p, BG_CUT_MARK, sizeof BG_CUT_MARK - 1);
   p += sizeof BG_CUT_MARK - 1;
   *p++ = '\n';
  } else if (keep[i]) {
   memcpy(p, plan + start[i], size[i]);
   p += size[i];
   if (p[-1] != '\n')
    *p++ = '\n';                                   /* the last entry of a list may lack its newline */
  }
 (void)total;
 (void)cut_at;
 if (!*out) {
  free(out);
  out = NULL;
 }
done:
 free(start);
 free(size);
 free(keep);
 return out;
}

/**
 * bg_plan_left_out - The line that says what the checklist's cut left out: how many steps still to do and how many
 * done, each only when there are some ("1 to do and 20 done").  Return: the line from malloc, "" when nothing.
 */
static char *bg_plan_left_out(int todo, int done)
{
 if (todo > 0 && done > 0)
  return wpe_fmt_dup("  (%d to do and %d done not shown)\n", todo, done);
 if (todo > 0)
  return wpe_fmt_dup("  (%d to do not shown)\n", todo);
 if (done > 0)
  return wpe_fmt_dup("  (%d done not shown)\n", done);
 return wpe_fmt_dup("%s", "");
}

/**
 * bg_written_text - The written files as one line, the newest names within @share bytes, and how many older
 * ones are not listed.  Return: the line from malloc, or NULL when there is none.
 */
static char *bg_written_text(const wpe_ai_ledger *l, size_t share)
{
 size_t i, out_len = 0;
 int hidden = 0, none = 0;
 char *kept, *names, *left_out, *line;

 if (!l->written || !*l->written)
  return NULL;
 share = share > BG_LEDGER_WRITTEN_LEFT_OUT_ROOM + 32 ? share - BG_LEDGER_WRITTEN_LEFT_OUT_ROOM : 0;
 kept = bg_bounded_list(l->written, share, NULL, &none, &hidden);   /* a ", " is a byte more than the newline it replaces: slack is in the room */
 if (!kept)
  return NULL;
 names = calloc(strlen(kept) * 2 + 1, 1);
 if (!names) {
  free(kept);
  return NULL;
 }
 for (i = 0; kept[i]; i++) {
  if (kept[i] == BG_WRITTEN_SEP && kept[i + 1]) {
   memcpy(names + out_len, BG_WRITTEN_JOIN, strlen(BG_WRITTEN_JOIN));
   out_len += strlen(BG_WRITTEN_JOIN);
  } else if (kept[i] != BG_WRITTEN_SEP)
   names[out_len++] = kept[i];
 }
 hidden += l->written_dropped;
 left_out = hidden > 0 ? wpe_fmt_dup(BG_LEDGER_WRITTEN_LEFT_OUT, hidden) : wpe_fmt_dup("%s", "");
 line = left_out ? wpe_fmt_dup(BG_LEDGER_WRITTEN, left_out, names) : NULL;
 free(left_out);
 free(names);
 free(kept);
 return line;
}

char *wpe_ai_ledger_text(const wpe_ai_ledger *l, const char *plan, size_t max_bytes)
{
 char *omitted = NULL, *written = NULL, *planned = NULL, *text = NULL, *cut = NULL, *steps = NULL;
 size_t fixed, room;
 int dropped = l->omitted;

 if (l->written) {                       /* the written files: whole names, in a share of their own */
  size_t share = max_bytes / BG_LEDGER_SHARE_DIV < WPE_AI_LEDGER_WRITTEN_MAX ? max_bytes / BG_LEDGER_SHARE_DIV
                                                                              : WPE_AI_LEDGER_WRITTEN_MAX;
  written = bg_written_text(l, share);
 }
 if (plan && *plan) {                    /* the checklist: whole lines, in a share of its own */
  size_t share = max_bytes / BG_LEDGER_SHARE_DIV < WPE_AI_LEDGER_PLAN_MAX ? max_bytes / BG_LEDGER_SHARE_DIV
                                                                          : WPE_AI_LEDGER_PLAN_MAX;
  int todo = 0, done = 0;
  char *count;
  cut = bg_bounded_list(plan, share > BG_LEDGER_PLAN_LEFT_OUT_ROOM ? share - BG_LEDGER_PLAN_LEFT_OUT_ROOM : 0,
                        bg_plan_line_open, &todo, &done);
  count = bg_plan_left_out(todo, done);
  planned = cut && count ? wpe_fmt_dup(BG_LEDGER_PLAN "%s", cut, count) : NULL;
  free(count);
  free(cut);
 }
 fixed = strlen(BG_LEDGER_INTRO) + strlen(BG_LEDGER_ADVICE) + BG_LEDGER_OMITTED_ROOM +
         (written ? strlen(written) : 0) + (planned ? strlen(planned) : 0);
 room = max_bytes > fixed ? max_bytes - fixed : 0;
 if (l->lines && *l->lines) {                          /* the steps folded: the same bound as the other lists */
  int hidden = 0, none = 0;
  steps = bg_bounded_list(l->lines, room, NULL, &none, &hidden);
  dropped += hidden;
 }
 omitted = dropped ? wpe_fmt_dup(BG_LEDGER_OMITTED, dropped) : NULL;
 text = wpe_fmt_dup("%s%s%s%s%s%s", BG_LEDGER_INTRO, omitted ? omitted : "",
                    steps ? steps : "", written ? written : "",
                    planned ? planned : "", BG_LEDGER_ADVICE);
 free(omitted);
 free(steps);
 free(written);
 free(planned);
 return text;
}
