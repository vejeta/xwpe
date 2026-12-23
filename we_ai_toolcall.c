/* we_ai_toolcall.c -- the owner of the bytes of a model's tool line.
 *
 * See we_ai_toolcall.h.  The rule kept here: a tool acts on the argument of a
 * line that was taken whole, byte for byte as the model wrote it, or it does
 * not act.  A line that is too long, or for which there is no memory, is
 * never shortened and never run; the caller says so twice, in the pane and
 * to the model, with the words built below.
 */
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

/* The forms a model writes a call in, other than ours.  They are used only to
   ask again, never to run anything. */
static const char *const tc_call_marks[] = {
 "<tool_call", "<function=", "<function_calls", "<invoke", "<|tool_call",
 "<|python_tag|>", "[TOOL_CALLS]"
};
#define TC_FENCE "```"

/**
 * tc_line_end - The start of the line after the one that starts at @at.
 * Return: @at's next line, or the end of the text.
 */
static const char *tc_line_end(const char *at)
{
 const char *nl = strchr(at, TC_BLANK_NL);
 return nl ? nl + 1 : at + strlen(at);
}

/**
 * tc_line_is_call_mark - Does the line at @at start with a form of a call?
 * @at: the line, after its leading blanks.  Return: 1 or 0.
 */
static int tc_line_is_call_mark(const char *at)
{
 size_t i;
 for (i = 0; i < sizeof tc_call_marks / sizeof tc_call_marks[0]; i++)
  if (!strncmp(at, tc_call_marks[i], strlen(tc_call_marks[i]))) return 1;
 return 0;
}

/**
 * tc_blank_text - Is @s only blanks?  Return: 1 when it holds nothing else.
 */
static int tc_blank_text(const char *s)
{
 while (*s && tc_is_blank(*s)) s++;
 return *s == '\0';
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

enum wpe_reply_form wpe_reply_form(const char *reply)
{
 const char *line;
 int fenced = 0;
 enum wpe_reply_form copied;
 if (tc_blank_text(reply)) return WPE_REPLY_EMPTY;
 while (tc_is_blank(*reply)) reply++;
 copied = tc_is_placeholder(reply);
 if (copied != WPE_REPLY_PROSE) return copied;
 for (line = reply; *line; line = tc_line_end(line)) {
  const char *text = line;
  while (*text == TC_BLANK_SPACE || *text == TC_BLANK_TAB) text++;
  if (!strncmp(text, TC_FENCE, strlen(TC_FENCE))) { fenced = !fenced; continue; }
  if (!fenced && tc_line_is_call_mark(text)) return WPE_REPLY_CALL_UNREADABLE;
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
