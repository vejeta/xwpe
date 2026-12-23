/* we_ai_toolcall.c -- the owner of the bytes of a model's tool line.
 *
 * See we_ai_toolcall.h.  The rule kept here: a tool acts on the argument of a
 * line that was taken whole, byte for byte as the model wrote it, or it does
 * not act.  A line that is too long, or for which there is no memory, is
 * never shortened and never run; the caller says so twice, in the pane and
 * to the model, with the words built below.
 */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "we_ai_toolcall.h"

/* The bytes that end a line without being part of its argument. */
#define TC_BLANK_SPACE ' '
#define TC_BLANK_TAB   '\t'
#define TC_BLANK_CR    '\r'
#define TC_BLANK_NL    '\n'
#define TC_NAME_END    ' '
#define TC_NAME_COLON  ':'

/* The sentence shapes of a refusal, one family for pane and model. */
#define TC_SHOWN_LONG  "%s %s not %s: the %s is %lu bytes, more than the %lu the editor %s"
#define TC_SHOWN_MEM   "%s %s not %s: out of memory for its line"
#define TC_MODEL_LONG  "TOOL ERROR: the %s is %lu bytes, more than the %lu the editor %s. Nothing was %s.%s%s"
#define TC_MODEL_MEM   "TOOL ERROR: the editor had no memory for this line. Nothing was %s."
#define TC_TOOL_FALLBACK "the tool"

/**
 * tc_is_blank - Is this byte one that may trail a line?
 * @c: the byte.
 * Return: 1 for a blank, tab, carriage return or newline, else 0.
 */
static int tc_is_blank(char c)
{
 if (c == TC_BLANK_SPACE) return 1;
 if (c == TC_BLANK_TAB) return 1;
 if (c == TC_BLANK_CR) return 1;
 if (c == TC_BLANK_NL) return 1;
 return 0;
}

/**
 * tc_trimmed_len - The length of @s without the blanks that end it.
 * A line "TOOL grep x  \r" then runs as "TOOL grep x" in every loop alike, so
 * a name never carries stray blanks and a file name never a carriage return.
 */
static size_t tc_trimmed_len(const char *s, size_t len)
{
 while (len && tc_is_blank(s[len - 1])) len--;
 return len;
}

/**
 * tc_line_len - The bytes of the line that starts at @at, up to its newline.
 * @end: receives the newline, or NULL when the reply ends the line.
 */
static size_t tc_line_len(const char *at, const char **end)
{
 const char *nl = strchr(at, '\n');
 *end = nl;
 if (nl) return (size_t)(nl - at);
 return strlen(at);
}

int wpe_tool_line_at(const char *at)
{
 return !strncmp(at, WPE_TOOL_MARKER, WPE_TOOL_MARKER_LEN);
}

/* The words around a call's name in the other forms (tags, JSON keys, channels): they are passed over on
   the way from a mark to the name.  Used only to ask again, never to run anything. */
static const char *const tc_call_words[] = {
 "tool", "tool_call", "tool_calls", "toolcall", "tool_code", "tool_use", "tool_name", "function",
 "functions", "function_calls", "invoke", "call", "calls", "begin", "name", "to", "channel",
 "commentary", "python_tag", "antml", "parameter", "arguments", "id"
};
#define TC_FENCE_TICKS   '`'
#define TC_FENCE_TILDES  '~'
#define TC_FENCE_MIN     3
#define TC_INDENT_CODE   4        /* a line indented by this many blanks is code */
#define TC_INDENT_MARK   3        /* the most a mark may be indented */
#define TC_HOPS_MAX      8        /* the words passed over between a mark and a name */
#define TC_WORD_MAX      32

/**
 * tc_line_end - The start of the line after the one that starts at @at.
 * Return: @at's next line, or the end of the text.
 */
static const char *tc_line_end(const char *at)
{
 const char *nl = strchr(at, TC_BLANK_NL);
 return nl ? nl + 1 : at + strlen(at);
}

/** tc_word_byte - Is @c part of a name or a word (a letter, a digit or an underscore)? */
static int tc_word_byte(char c)
{
 return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/**
 * tc_is_call_word - Is the word of @len bytes at @w one that stands around a call's name?
 * Any letter case.
 */
static int tc_is_call_word(const char *w, size_t len)
{
 size_t i, j;
 for (i = 0; i < sizeof tc_call_words / sizeof tc_call_words[0]; i++) {
  const char *cw = tc_call_words[i];
  if (strlen(cw) != len) continue;
  for (j = 0; j < len && tolower((unsigned char)w[j]) == cw[j]; j++)
   ;
  if (j == len) return 1;
 }
 return 0;
}

/**
 * tc_name_follows - After a mark, does the name of one of our tools come, as the call's name?
 * @p: just after the mark's first byte; @is_ours: tells our tools' names.
 *
 * The words that stand around a name are passed over, with every separator (blanks, quotes, brackets,
 * '=', ':', '.', '|' and bytes of other scripts); the first word that is no such word is the name or
 * the end of the question.  A tag named for something else (<invoker id=1>) is not a call.
 */
static int tc_name_follows(const char *p, wpe_tool_name_fn is_ours)
{
 int hops;
 for (hops = 0; hops < TC_HOPS_MAX; hops++) {
  const char *w;
  size_t len = 0;
  while (*p && !tc_word_byte(*p)) p++;
  w = p;
  while (tc_word_byte(p[len])) len++;
  if (!len) return 0;
  if (is_ours(w, len)) return 1;
  if (len >= TC_WORD_MAX || !tc_is_call_word(w, len)) return 0;
  p = w + len;
 }
 return 0;
}

/**
 * tc_line_is_call - Does the line at @at look like the start of a call whose name is one of ours?
 * @at: the line after its leading blanks; @is_ours: tells our tools' names.
 *
 * A mark opens the line: a tag or bracket or brace, or the word TOOL (any case, in bold or in code
 * marks).  Prose that merely talks of a tag does not open with one.
 */
static int tc_line_is_call(const char *at, wpe_tool_name_fn is_ours)
{
 while (*at == '*' || *at == '`' || *at == '_') at++;
 if (*at == '<' || *at == '[' || *at == '{')
  return tc_name_follows(at + 1, is_ours);
 if (tc_word_byte(*at)) {
  size_t len = 0;
  while (tc_word_byte(at[len])) len++;
  if (len == strlen("tool") && tc_is_call_word(at, len))
   return tc_name_follows(at, is_ours);
 }
 return 0;
}

/** tc_indent - How many blanks start the line (a tab counts as a code indent). */
static size_t tc_indent(const char *line)
{
 size_t n = 0;
 while (line[n] == TC_BLANK_SPACE || line[n] == TC_BLANK_TAB) {
  if (line[n] == TC_BLANK_TAB) return TC_INDENT_CODE;
  n++;
 }
 return n;
}

/**
 * tc_fence_run - The length of a run of fence marks at the start of @text, and which mark.
 * @text: the line after its indent; @mark: receives '`' or '~'.  Return: 0 when it is no fence line.
 */
static size_t tc_fence_run(const char *text, char *mark)
{
 size_t n = 0;
 if (*text != TC_FENCE_TICKS && *text != TC_FENCE_TILDES) return 0;
 *mark = *text;
 while (text[n] == *mark) n++;
 return n >= TC_FENCE_MIN ? n : 0;
}

/**
 * tc_blank_text - Is @s only blanks?  Return: 1 when it holds nothing else.
 */
static int tc_blank_text(const char *s)
{
 while (*s && tc_is_blank(*s)) s++;
 return *s == '\0';
}

/** tc_blank_text_line - Is the line that starts at @s (up to its line break) only blanks? */
static int tc_blank_text_line(const char *s)
{
 while (*s && *s != TC_BLANK_NL && tc_is_blank(*s)) s++;
 return *s == '\0' || *s == TC_BLANK_NL;
}

/**
 * tc_is_placeholder - Is the whole reply one of the editor's own placeholders?
 * @s: the reply after its leading blanks.  Return: the form it stands for, or prose.
 */
static enum wpe_reply_form tc_is_placeholder(const char *s)
{
 size_t n = strlen(WPE_TOOL_PLACEHOLDER_CALL);
 if (!strncmp(s, WPE_TOOL_PLACEHOLDER_CALL, n) && tc_blank_text(s + n))
  return WPE_REPLY_CALL_UNREADABLE;
 n = strlen(WPE_TOOL_PLACEHOLDER_EMPTY);
 if (!strncmp(s, WPE_TOOL_PLACEHOLDER_EMPTY, n) && tc_blank_text(s + n))
  return WPE_REPLY_EMPTY;
 return WPE_REPLY_PROSE;
}

enum wpe_reply_form wpe_reply_form(const char *reply, wpe_tool_name_fn is_ours, const char *stop_word)
{
 const char *line;
 size_t fence_len = 0, stop_len = strlen(stop_word);
 char fence_mark = 0;
 int prev_blank = 1;                    /* an indented code block needs a blank line (or the start) before it */
 enum wpe_reply_form copied;
 if (tc_blank_text(reply)) return WPE_REPLY_EMPTY;
 while (tc_is_blank(*reply)) reply++;
 copied = tc_is_placeholder(reply);
 if (copied != WPE_REPLY_PROSE) return copied;
 for (line = reply; *line; line = tc_line_end(line)) {
  size_t indent = tc_indent(line), run;
  const char *text = line + (indent < TC_INDENT_CODE ? indent : 0);
  char mark = 0;
  int blank = tc_blank_text_line(line);
  while (*text == TC_BLANK_SPACE || *text == TC_BLANK_TAB) text++;
  run = indent < TC_INDENT_CODE ? tc_fence_run(text, &mark) : 0;
  if (fence_len) {                      /* in a fence: only its own closing line ends it */
   if (run >= fence_len && mark == fence_mark && tc_blank_text(text + run)) fence_len = 0;
   prev_blank = 0;
   continue;
  }
  if (run) { fence_len = run; fence_mark = mark; prev_blank = 0; continue; }
  if (indent >= TC_INDENT_CODE && prev_blank) { prev_blank = blank; continue; }   /* indented code */
  prev_blank = blank;
  if (*text == '>') continue;           /* a quote */
  if (!strncmp(text, stop_word, stop_len) || wpe_tool_line_at(text)) break;   /* the protocol lines decide */
  if (tc_line_is_call(text, is_ours)) return WPE_REPLY_CALL_UNREADABLE;
 }
 return WPE_REPLY_PROSE;
}

/**
 * tc_after_marker - Skip "TOOL " when the line starts with it.
 * @at: the line; @len: its bytes, shortened by the marker when skipped.
 */
static const char *tc_after_marker(const char *at, size_t *len)
{
 if (*len >= WPE_TOOL_MARKER_LEN && wpe_tool_line_at(at)) {
  *len -= WPE_TOOL_MARKER_LEN;
  return at + WPE_TOOL_MARKER_LEN;
 }
 return at;
}

/**
 * tc_name_len - The bytes of the tool name at the start of @s, a trailing
 * ':' dropped, so "read_file: path" still names "read_file".
 * @s: the text after the marker; @len: its bytes; @word: receives the bytes
 * up to the first blank (the name and its colon).
 */
static size_t tc_name_len(const char *s, size_t len, size_t *word)
{
 const char *sp = memchr(s, TC_NAME_END, len);
 size_t n = len;
 if (sp) n = (size_t)(sp - s);
 *word = n;
 if (n && s[n - 1] == TC_NAME_COLON) n--;
 return n;
}

/**
 * tc_split - Where the name and the argument are in the trimmed text @s that
 * follows the marker.  Nothing is copied.
 */
static void tc_split(const char *s, size_t len, const char **tool,
                     size_t *tool_len, const char **arg, size_t *arg_len)
{
 size_t word;
 *tool = s;
 *tool_len = tc_name_len(s, len, &word);
 if (word < len) {
  *arg = s + word + 1;
  *arg_len = len - word - 1;
 } else {
  *arg = s + len;
  *arg_len = 0;
 }
}

void wpe_tool_line_peek(const char *at, size_t len, const char **tool,
                        size_t *tool_len, const char **arg, size_t *arg_len)
{
 const char *s = tc_after_marker(at, &len);
 len = tc_trimmed_len(s, len);
 tc_split(s, len, tool, tool_len, arg, arg_len);
}

/**
 * tc_fill - Copy the line's name and argument into memory of its own.
 * @s/@len: the trimmed text after the marker; @tl: receives the copy.
 * Return: 1 when it was made, 0 when memory failed.
 */
static int tc_fill(const char *s, size_t len, WpeToolLine *tl)
{
 const char *tool, *arg;
 size_t tool_len, arg_len;
 tl->text = malloc(len + 1);
 if (!tl->text) return 0;
 memcpy(tl->text, s, len);
 tl->text[len] = '\0';
 tc_split(s, len, &tool, &tool_len, &arg, &arg_len);
 tl->tool = tl->text + (tool - s);
 tl->tool[tool_len] = '\0';
 tl->arg = tl->text + (arg - s);
 return 1;
}

enum wpe_tool_take wpe_tool_line_take(const char *at, WpeToolLine *tl)
{
 const char *s;
 size_t len;
 memset(tl, 0, sizeof *tl);
 len = tc_line_len(at, &tl->end);
 s = tc_after_marker(at, &len);
 len = tc_trimmed_len(s, len);
 tl->bytes = len + (size_t)(s - at);
 if (tl->bytes > WPE_TOOL_LINE_MAX) return WPE_TOOL_TAKE_TOO_LONG;
 if (!tc_fill(s, len, tl)) return WPE_TOOL_TAKE_NO_MEMORY;
 return WPE_TOOL_TAKE_WHOLE;
}

void wpe_tool_line_free(WpeToolLine *tl)
{
 free(tl->text);
 tl->text = NULL;
 tl->tool = NULL;
 tl->arg = NULL;
}

char *wpe_tool_refusal_result(enum wpe_tool_take how, const WpeToolRefusal *r,
                              size_t bytes)
{
 const char *gap = "";
 const char *hint = "";
 if (how == WPE_TOOL_TAKE_NO_MEMORY)
  return wpe_fmt_dup(TC_MODEL_MEM, r->done);
 if (r->hint && r->hint[0]) {
  gap = " ";
  hint = r->hint;
 }
 return wpe_fmt_dup(TC_MODEL_LONG, r->what, (unsigned long)bytes,
                    (unsigned long)r->limit, r->verb, r->done, gap, hint);
}

void wpe_tool_refusal_shown(char *out, size_t n, const char *lead,
                            enum wpe_tool_take how, const WpeToolRefusal *r,
                            size_t bytes)
{
 const char *tool = r->tool;
 if (!tool || !tool[0]) tool = TC_TOOL_FALLBACK;
 if (how == WPE_TOOL_TAKE_NO_MEMORY) {
  (void)wpe_fmt_shown(out, n, TC_SHOWN_MEM, lead, tool, r->done);
  return;
 }
 (void)wpe_fmt_shown(out, n, TC_SHOWN_LONG, lead, tool, r->done, r->what,
                     (unsigned long)bytes, (unsigned long)r->limit, r->verb);
}
