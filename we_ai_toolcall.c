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

#define TC_CALL_TAG "<tool_call>"
#define TC_CALL_CLOSE "</tool_call>"

/**
 * tc_text_len - The length of a tool line's words: its trimmed length, less a call tag that ends it.
 * A model that writes its calls between <tool_call> tags can end a TOOL line with the opening tag (the server's
 * end of turn leaked as text); the tool must get the line without it.  Only the end of the line is cut, and only
 * when words are left: the same words in the body of a file, or in the middle of a line, stay whole.
 */
static size_t tc_text_len(const char *s, size_t len)
{
 size_t n = tc_trimmed_len(s, len), tag = strlen(TC_CALL_TAG), close = strlen(TC_CALL_CLOSE);
 if (n > close && !memcmp(s + n - close, TC_CALL_CLOSE, close))   /* a closing tag that ends the line, opened or not */
  n = tc_trimmed_len(s, n - close);                              /* (inside quotes the line ends with the quote) */
 if (n > tag && !memcmp(s + n - tag, TC_CALL_TAG, tag)) n = tc_trimmed_len(s, n - tag);
 return n;
}

/**
 * tc_lead_len - The bytes of a call tag that opens a TOOL line (the leak of the same wrapper that ends one), 0 when
 * the line does not begin so.  The tag counts only when the marker follows it at once: a call is ours exactly, the
 * tag in front of it is the model's wrapper (the three replies of 2026-12-23 that could be read back began so).
 */
static size_t tc_lead_len(const char *at)
{
 size_t tag = strlen(TC_CALL_TAG);
 if (strncmp(at, TC_CALL_TAG, tag)) return 0;
 return strncmp(at + tag, WPE_TOOL_MARKER, WPE_TOOL_MARKER_LEN) ? 0 : tag;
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
 at += tc_lead_len(at);
 return !strncmp(at, WPE_TOOL_MARKER, WPE_TOOL_MARKER_LEN);
}

#define TC_END_MARK        "@@END"  /* the line that ends the body of a write_file, apply_patch or plan */

/** tc_names - Does the TOOL line at @at name the tool @word (the whole word)? */
static int tc_names(const char *at, const char *word)
{
 size_t n = strlen(word);
 const char *name = at + tc_lead_len(at) + WPE_TOOL_MARKER_LEN;
 return !strncmp(name, word, n) && (name[n] == ' ' || name[n] == '\t' || name[n] == '\r' || name[n] == '\n' ||
                                    name[n] == '\0' || name[n] == ':' || !strncmp(name + n, TC_CALL_TAG, strlen(TC_CALL_TAG)) ||
                                    !strncmp(name + n, TC_CALL_CLOSE, strlen(TC_CALL_CLOSE)));
}

#define TC_PROPOSE "PROPOSE "     /* the plan's own opener of a file's text */

int wpe_tool_body_opens(const char *at)
{
 return wpe_tool_line_at(at) && (tc_names(at, "write_file") || tc_names(at, "apply_patch") || tc_names(at, "plan"));
}

int wpe_plan_body_opens(const char *at)
{
 return !strncmp(at, TC_PROPOSE, strlen(TC_PROPOSE)) || wpe_tool_body_opens(at);
}

/**
 * tc_end_line_at - Is the line at @at exactly the end mark, with at most blanks after it?
 * @wrapped: the body was opened by a line that began with the model's call tag, so the same wrapper may close it
 * on the end line ("@@END</tool_call>"): only then is the closing tag a part of the end.
 */
static int tc_end_line_at(const char *at, int wrapped)
{
 size_t n = strlen(TC_END_MARK);
 if (strncmp(at, TC_END_MARK, n)) return 0;
 at += n;
 if (wrapped && !strncmp(at, TC_CALL_CLOSE, strlen(TC_CALL_CLOSE))) at += strlen(TC_CALL_CLOSE);
 while (*at == ' ' || *at == '\t' || *at == '\r') at++;
 return !*at || *at == '\n';
}

const char *wpe_tool_body_end_in(const char *body, int wrapped)
{
 const char *nl;
 if (tc_end_line_at(body, wrapped)) return body;
 for (nl = strchr(body, '\n'); nl; nl = strchr(nl + 1, '\n'))
  if (tc_end_line_at(nl + 1, wrapped)) return nl;
 return NULL;
}

const char *wpe_tool_body_end(const char *body)
{
 return wpe_tool_body_end_in(body, 0);
}

/* The tags of the forms a model writes a call in, other than ours (a line opens with one, in any letter
   case).  Used only to ask again, never to run anything. */
static const char *const tc_call_tags[] = {
 "<tool_call", "<function=", "<|tool", "<\xef\xbd\x9ctool", "<|channel|>", "[TOOL_CALLS]"
};
#define TC_FENCE_TICKS   '`'
#define TC_FENCE_TILDES  '~'
#define TC_FENCE_MIN     3
#define TC_INDENT_CODE   4        /* a line indented by this many blanks is code */
#define TC_JSON_SPAN     2000     /* how far into a reply a JSON call is read for its two fields */
#define TC_CAPITAL_TOOL  "TOOL"   /* the word that opens a call, in capitals */

/**
 * tc_line_end - The start of the line after the one that starts at @at.
 * Return: @at's next line, or the end of the text.
 */
static const char *tc_line_end(const char *at)
{
 const char *nl = strchr(at, TC_BLANK_NL);
 return nl ? nl + 1 : at + strlen(at);
}

/** tc_reader_opens - Does the line open a body for the loop @who (the openers it is taught)? */
static int tc_reader_opens(enum wpe_reader who, const char *line)
{
 if (who == WPE_READER_PLAN) return wpe_plan_body_opens(line);
 return wpe_tool_body_opens(line);
}

static int tc_blank_text_line(const char *s);

/** tc_rest_blank - Is there nothing but blanks and line breaks from @p to the end of the reply? */
static int tc_rest_blank(const char *p)
{
 while (*p && tc_is_blank(*p)) p++;
 return !*p;
}

/** tc_whole_call_before - Is what stands before @mark one complete call and nothing else (blank lines aside)? */
static int tc_whole_call_before(const char *reply, const char *mark, enum wpe_reader who)
{
 const char *p = reply, *next, *stop;
 while (p < mark && tc_blank_text_line(p)) p = tc_line_end(p);
 if (p >= mark || !wpe_tool_line_at(p)) return 0;
 next = tc_line_end(p);
 if (tc_reader_opens(who, p)) {
  stop = wpe_tool_body_end_in(next, tc_lead_len(p) > 0);
  if (!stop) return 0;
  next = tc_line_end(stop == next ? next : stop + 1);
 }
 while (next < mark && tc_blank_text_line(next)) next = tc_line_end(next);
 return next == mark;
}

#define TC_PLAN_DONE "@@PLAN-DONE"      /* the line that ends a plan: nothing after it is read */

int wpe_reply_orphan_end(const char *reply, enum wpe_reader who)
{
 const char *line = reply, *next, *stop;
 while (*line) {
  if (who == WPE_READER_PLAN && !strncmp(line, TC_PLAN_DONE, strlen(TC_PLAN_DONE))) return 0;
  if (tc_reader_opens(who, line)) {
   next = tc_line_end(line);
   stop = wpe_tool_body_end_in(next, tc_lead_len(line) > 0);
   if (!stop) return 0;                 /* a body that never ends holds the rest of the reply */
   line = tc_line_end(stop == next ? next : stop + 1);
   continue;
  }
  if (tc_end_line_at(line, 1))           /* harmless only as the needless last line of one complete call */
   return !(tc_rest_blank(tc_line_end(line)) && tc_whole_call_before(reply, line, who));
  line = tc_line_end(line);
 }
 return 0;
}

/** tc_word_byte - Is @c part of a name or a word (a letter, a digit or an underscore)? */
static int tc_word_byte(char c)
{
 return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/** tc_starts_ci - Does @s start with @prefix, in any letter case? */
static int tc_starts_ci(const char *s, const char *prefix)
{
 return !strncasecmp(s, prefix, strlen(prefix));
}

/** tc_has_underscore - Does the word of @len bytes at @w hold an underscore? */
static int tc_has_underscore(const char *w, size_t len)
{
 return memchr(w, '_', len) != NULL;
}

/**
 * tc_json_call - Is the object that opens at @at a call: the name of one of our tools and its arguments?
 * @at: the '{'; @is_ours: tells our tools' names.
 *
 * Needs the whole shape: a "name" whose value is one of ours AND an "arguments" or "parameters" key within
 * reach.  A config file or an example with a "name" alone is prose.
 */
static int tc_json_call(const char *at, wpe_tool_name_fn is_ours)
{
 size_t n = strnlen(at, TC_JSON_SPAN);
 char *span = malloc(n + 1);
 const char *p;
 int call = 0;
 if (!span) return 0;
 memcpy(span, at, n);
 span[n] = '\0';
 p = strstr(span, "\"name\"");
 if (p && (strstr(span, "\"arguments\"") || strstr(span, "\"parameters\""))) {
  p += strlen("\"name\"");
  while (*p == ' ' || *p == ':' || *p == '"') p++;
  n = 0;
  while (tc_word_byte(p[n])) n++;
  call = n && is_ours(p, n);
 }
 free(span);
 return call;
}

/**
 * tc_capital_tool_call - A TOOL line in capitals that the editor does not read as one: is it a call of ours?
 * @at: the line after its leading blanks; @alone: nothing else is in the reply; @is_ours: our names.
 *
 * "TOOL: read_file x", "**TOOL run_command ls**": TOOL in capitals, then one of our names that has an
 * underscore (a word like plan or grep is ordinary prose); or TOOL, a name of ours and an argument when
 * nothing else is in the reply.
 */
static int tc_capital_tool_call(const char *at, int alone, wpe_tool_name_fn is_ours)
{
 size_t n = 0, deco = 0, len;
 const char *name, *end;
 while (at[deco] == '*' || at[deco] == '`') deco++;
 at += deco;
 if (deco) {                           /* the decoration closes the line: "`TOOL x y` and words" is prose */
  end = at + strcspn(at, "\n");
  while (end > at && tc_is_blank(end[-1])) end--;
  len = (size_t)(end - at);
  if (len < deco || strspn(end - deco, "*`") < deco) return 0;
 }
 if (strncmp(at, TC_CAPITAL_TOOL, strlen(TC_CAPITAL_TOOL))) return 0;
 at += strlen(TC_CAPITAL_TOOL);
 while (*at == ':' || *at == ' ' || *at == '\t') at++;
 name = at;
 while (tc_word_byte(name[n])) n++;
 if (!n || !is_ours(name, n)) return 0;
 if (tc_has_underscore(name, n)) return 1;
 return alone && name[n] == ' ';
}

/**
 * tc_line_is_call - Does the line at @at look like a call in a form the editor does not read?
 * @at: the line after its leading blanks; @alone: nothing else is in the reply; @is_ours: our names.
 *
 * The whole shape is needed: a tag a model is known to write calls in (<tool_call, <function=, <|tool...|>,
 * DeepSeek's and gpt-oss's, [TOOL_CALLS]), or JSON with a name of ours and its arguments, or a TOOL line
 * that is nearly ours.  A bare bracket, brace, <x> or the word tool is prose.
 */
static int tc_line_is_call(const char *at, int alone, wpe_tool_name_fn is_ours)
{
 size_t i;
 for (i = 0; i < sizeof tc_call_tags / sizeof tc_call_tags[0]; i++)
  if (tc_starts_ci(at, tc_call_tags[i])) return 1;
 if (*at == '{') return tc_json_call(at, is_ours);
 return tc_capital_tool_call(at, alone, is_ours);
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

size_t wpe_fence_run(const char *text, char *mark)
{
 size_t n = 0;
 if (*text != TC_FENCE_TICKS && *text != TC_FENCE_TILDES) return 0;
 *mark = *text;
 while (text[n] == *mark) n++;
 return n >= TC_FENCE_MIN ? n : 0;
}

int wpe_fence_closes(const char *text, char mark, size_t run)
{
 char m = 0;
 size_t n = wpe_fence_run(text, &m);

 if (n < run || m != mark) return 0;
 text += n;
 while (*text == TC_BLANK_SPACE || *text == TC_BLANK_TAB || *text == '\r') text++;
 return *text == TC_BLANK_NL || *text == '\0';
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

/** What a reader of lines remembers of the quoting CommonMark knows: a fence (its mark and length) and the blank before. */
struct tc_lines {
 size_t fence_len;
 char   fence_mark;
 int    prev_blank;       /* an indented code block needs a blank line (or the start) before it */
 int    in_body;          /* between a write_file, apply_patch or plan line and its @@END */
 int    wrapped;          /* that line began with the model's call tag: its end may carry the closing tag */
};

/** tc_lines_start - Begin reading the lines of a reply. */
static void tc_lines_start(struct tc_lines *s)
{
 s->fence_len = 0;
 s->fence_mark = 0;
 s->prev_blank = 1;
 s->in_body = 0;
 s->wrapped = 0;
}

/**
 * tc_line_quoted - Is the line quoted: in or on a fence of any kind, indented code, or a > quote?
 * @s: the reading so far, which learns this line; @line: its start; @text: receives where its text starts
 * (after at most three blanks).  Return: 1 when it is quoted, and nothing in it is the reply's own words.
 */
static int tc_line_quoted(struct tc_lines *s, const char *line, const char **text)
{
 size_t indent = tc_indent(line), run;
 char mark = 0;
 int blank = tc_blank_text_line(line);
 const char *t = line + (indent < TC_INDENT_CODE ? indent : 0);
 while (*t == TC_BLANK_SPACE || *t == TC_BLANK_TAB) t++;
 *text = t;
 run = indent < TC_INDENT_CODE ? wpe_fence_run(t, &mark) : 0;
 if (s->fence_len) {                    /* in a fence: only its own closing line ends it */
  if (indent < TC_INDENT_CODE && wpe_fence_closes(t, s->fence_mark, s->fence_len)) s->fence_len = 0;
  s->prev_blank = 0;
  return 1;
 }
 if (run) { s->fence_len = run; s->fence_mark = mark; s->prev_blank = 0; return 1; }
 s->prev_blank = blank;
 return indent >= TC_INDENT_CODE || *t == '>';       /* indented code (a list item's too) or a quote */
}

/**
 * tc_body_line - Track the body of a call: is this line inside the text of a write_file, apply_patch or plan?
 * @s: the reading; @line: the line, from its first byte, as the tool reads it.  Return: 1 when the line is a
 * part of a body (or opens or ends one).
 *
 * A body is text for the tool, up to the line that is exactly @@END (wpe_tool_body_end's rule): nothing in it is
 * the reply's own words, so a closing tag or a TOOL line there is written into the file whole.  A call that
 * stands in a fence opens a body as well, because the tool takes it so.
 */
static int tc_body_line(struct tc_lines *s, const char *line)
{
 if (s->in_body) {
  if (tc_end_line_at(line, s->wrapped)) s->in_body = 0;
  return 1;
 }
 if (wpe_plan_body_opens(line)) {
  s->in_body = 1;
  s->wrapped = tc_lead_len(line) > 0;
  return 1;
 }
 return 0;
}

/**
 * tc_line_unquoted - Judge one line of a reply: 0 when it is the reply's own words, 1 when it is not
 * (quoted, or a part of a body).  @s learns the line, @text receives where its words start.
 */
static int tc_line_unquoted(struct tc_lines *s, const char *line, const char **text)
{
 int quoted;
 if (s->in_body) {                      /* a body's lines are the file's: no fence or quote in them counts */
  *text = line;
  return tc_body_line(s, line) == 0;
 }
 quoted = tc_line_quoted(s, line, text);
 return !(tc_body_line(s, line) || quoted);
}

/** tc_one_line - Is the reply a single line (blanks aside)? */
static int tc_one_line(const char *reply)
{
 const char *nl = strchr(reply, TC_BLANK_NL);
 return !nl || tc_blank_text(nl);
}

enum wpe_reply_form wpe_reply_form(const char *reply, wpe_tool_name_fn is_ours, const char *stop_word)
{
 const char *line, *text;
 struct tc_lines sc;
 size_t stop_len = strlen(stop_word);
 enum wpe_reply_form copied;
 int alone;
 if (tc_blank_text(reply)) return WPE_REPLY_EMPTY;
 while (tc_is_blank(*reply)) reply++;
 copied = tc_is_placeholder(reply);
 if (copied != WPE_REPLY_PROSE) return copied;
 alone = tc_one_line(reply);
 tc_lines_start(&sc);
 for (line = reply; *line; line = tc_line_end(line)) {
  if (!tc_line_unquoted(&sc, line, &text)) continue;
  if (!strncmp(text, stop_word, stop_len)) break;          /* the answer's own line decides */
  if (wpe_tool_line_at(text)) continue;                    /* a TOOL line the caller reads (or refuses) itself */
  if (tc_line_is_call(text, alone, is_ours)) return WPE_REPLY_CALL_UNREADABLE;
 }
 return WPE_REPLY_PROSE;
}

/** tc_find_close - The first closing think tag in the line that starts at @line (</think>, </thinking>, any
 * letter case, blanks before the '>'), its length in @len; NULL when the line has none. */
static const char *tc_find_close(const char *line, size_t *len)
{
 const char *p, *q;
 for (p = line; *p && *p != TC_BLANK_NL; p++) {
  if (!tc_starts_ci(p, "</think")) continue;
  q = p + strlen("</think");
  if (tc_starts_ci(q, "ing")) q += strlen("ing");
  while (*q == TC_BLANK_SPACE || *q == TC_BLANK_TAB) q++;
  if (*q == '>') { *len = (size_t)(q + 1 - p); return p; }
 }
 return NULL;
}

/** tc_blank_between - Are the bytes from @from up to @to only blanks? */
static int tc_blank_between(const char *from, const char *to)
{
 for (; from < to; from++)
  if (!tc_is_blank(*from)) return 0;
 return 1;
}

size_t wpe_reply_thought_end(const char *reply)
{
 const char *line, *text, *tag;
 struct tc_lines sc;
 size_t len;
 int seen_call = 0;
 tc_lines_start(&sc);
 for (line = reply; *line; line = tc_line_end(line)) {
  int call_line = !sc.in_body && wpe_tool_line_at(line);       /* a call stands here (an opener too) */
  int own = tc_line_unquoted(&sc, line, &text);
  if (call_line) seen_call = 1;
  if (!own) continue;
  tag = tc_find_close(text, &len);
  if (!tag) continue;
  if (tc_blank_between(text, tag) && tc_blank_text_line(tag + len))
   return (size_t)(tc_line_end(line) - reply);            /* alone on its line: the thought ends with the line */
  if (!seen_call) continue;                               /* words that name the tag in an answer, no call before it */
  if (call_line) {                                        /* the tag is in the call's own line */
   if (!tc_blank_text_line(tag + len)) continue;          /* words follow it (echo '</think>'): the command's text */
   return strlen(reply);                                  /* it ends the line: thought or command, ask again */
  }
  if (!tc_blank_between(text, tag) && !tc_blank_text_line(tag + len))
   return strlen(reply);                                  /* words on both sides of it: no clear answer, ask again */
  return (size_t)(tag + len - reply);                     /* the first one only: the thought ends with the tag */
 }
 return 0;
}

/**
 * tc_after_marker - Skip "TOOL " when the line starts with it.
 * @at: the line; @len: its bytes, shortened by the marker when skipped.
 */
static const char *tc_after_marker(const char *at, size_t *len)
{
 size_t lead = tc_lead_len(at);
 if (*len >= lead + WPE_TOOL_MARKER_LEN && wpe_tool_line_at(at)) {
  *len -= lead + WPE_TOOL_MARKER_LEN;
  return at + lead + WPE_TOOL_MARKER_LEN;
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
 len = tc_text_len(s, len);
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
 tl->wrapped = tc_lead_len(at) > 0;
 s = tc_after_marker(at, &len);
 len = tc_trimmed_len(s, len);
 tl->bytes = len + (size_t)(s - at);
 if (tl->bytes > WPE_TOOL_LINE_MAX) return WPE_TOOL_TAKE_TOO_LONG;
 len = tc_text_len(s, len);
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

void wpe_toolcall_free(WpeToolCall *c)
{
 free(c->tool);
 free(c->arg);
 free(c->body);
 free(c->id);
 memset(c, 0, sizeof *c);
}

void wpe_native_call_free(WpeNativeCall *n)
{
 wpe_toolcall_free(&n->call);
 free(n->sent_id);
 free(n->sent_name);
 free(n->sent_args);
 memset(n, 0, sizeof *n);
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
