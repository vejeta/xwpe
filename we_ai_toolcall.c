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
