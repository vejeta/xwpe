/* we_ai_toolcall.h -- the owner of the bytes of a model's tool line.
 *
 * A model asks for a tool with one line, "TOOL <name> <argument>".  The
 * argument is a command, a path, a pattern, a URL or a query, and it must
 * reach what acts on it exactly as the model wrote it, or not at all.  This
 * file is the one place that takes such a line into memory of its own, whole,
 * up to one stated bound; every loop of the assistant (chat, agent, plan)
 * takes its line here and never copies it into an array of its own.
 *
 * Plain C over libc and we_fmt.h, so a unit test builds it alone.
 */
#ifndef WE_AI_TOOLCALL_H
#define WE_AI_TOOLCALL_H

#include <stddef.h>
#include "we_fmt.h"

/* The bytes of a tool line, "TOOL " and the argument included, without its
   newline and without the blanks that end it.  Sixteen paths of PATH_MAX fit.
   The longest real line measured is 1394 bytes; the old bound was 1099.  A
   unit may lower it with -D to reach a refusal with a short text. */
#ifndef WPE_TOOL_LINE_MAX
#define WPE_TOOL_LINE_MAX 65536
#endif

/* The bytes of a shell command the editor builds from a line (a quote of the
   argument is written as four bytes, so a line under the first bound can
   build a command over this one; it is then refused, not started cut).  The
   smallest single-word limit of the systems the project builds on is 131071
   (Linux's MAX_ARG_STRLEN), so a command of this size always starts. */
#ifndef WPE_TOOL_COMMAND_MAX
#define WPE_TOOL_COMMAND_MAX 131071
#endif

/* The words that start a tool line, and how many bytes that is. */
#define WPE_TOOL_MARKER     "TOOL "
#define WPE_TOOL_MARKER_LEN (sizeof WPE_TOOL_MARKER - 1)

/* How taking a text of the model's ended.  There is no "cut". */
enum wpe_tool_take {
  WPE_TOOL_TAKE_WHOLE = 0,   /* every byte is held                            */
  WPE_TOOL_TAKE_TOO_LONG,    /* over the bound: nothing is held               */
  WPE_TOOL_TAKE_NO_MEMORY    /* nothing is held                               */
};

/* One tool line, in memory of its own. */
typedef struct {
  char       *text;   /* the line after "TOOL ", NUL ended; NULL unless WHOLE */
  char       *tool;   /* the name, inside text, a trailing ':' dropped        */
  char       *arg;    /* the argument, inside text; "" when there is none     */
  size_t      bytes;  /* the line's bytes in the reply, also when refused     */
  const char *end;    /* the newline that ended it in the reply, or NULL      */
  int         wrapped; /* it began with the model's call tag: so may its body's end line carry the closing tag */
} WpeToolLine;

/* One call to a tool, whatever form the model made it in: the name, the
   argument as the tools take it, the body a write, a patch or a plan carries
   (taken by its own length, so a line "@@END" inside it is text), and the id
   the server gave the call (NULL for a call written as a TOOL line).  The
   dial, the approval box, the sandbox and the loop detector all see this and
   never the form. */
typedef struct {
  char *tool;   /* the name                                            */
  char *arg;    /* the argument, whole                                 */
  char *body;   /* a file's content, a patch, a checklist; NULL for none */
  char *id;     /* the server's id of the call; NULL in text form      */
} WpeToolCall;

/** wpe_toolcall_free - Give back what a call holds (safe on a zeroed one). */
void wpe_toolcall_free(WpeToolCall *c);

/* What a model's answer held of native calls: none, a call that was read, a
   call that could not be read, or memory that ran out.  The numbers are those
   of enum wpe_toolwire_read, which reads the arguments. */
#define WPE_NATIVE_NO_CALL   (-1)
#define WPE_NATIVE_READ      0
#define WPE_NATIVE_BAD       1
#define WPE_NATIVE_NO_MEMORY 2

/* The first call of one answer, taken out of its stream, with what the
   history needs of it as the server sent it. */
#define WPE_NATIVE_WHY_MAX 480
typedef struct {
  int         how;       /* WPE_NATIVE_*                                        */
  WpeToolCall call;      /* the call, when how is WPE_NATIVE_READ               */
  int         extra;     /* calls the answer held beyond the first              */
  char        why[WPE_NATIVE_WHY_MAX];   /* what is wrong, when how is BAD       */
  char       *sent_id;   /* the call's id as sent (a made one when it sent none) */
  char       *sent_name; /* its name as sent                                    */
  char       *sent_args; /* its arguments as sent, "{}" when they were not JSON */
} WpeNativeCall;

/** wpe_native_call_free - Give back what a taken call holds. */
void wpe_native_call_free(WpeNativeCall *n);

/**
 * wpe_toolwire_tools_bytes - The bytes the tools array adds to every request
 * of a run that sends it (written by the one reader of the wire,
 * we_ai_toolwire.c), for the budget that keeps a request inside the window.
 */
size_t wpe_toolwire_tools_bytes(void);

/**
 * wpe_tool_line_at - Does a tool line start at @at?
 * The loops find the line with this one test, so "TOOL " is judged in one
 * place and a reply's tool line is never mistaken for an answer.
 * Return: 1 when @at starts with the marker, 0 otherwise.
 */
int wpe_tool_line_at(const char *at);

/**
 * wpe_tool_body_opens - Does the line at @at open a body of the agent or the chat: a TOOL write_file,
 * apply_patch or plan line?  Return: 1 when it does.
 */
int wpe_tool_body_opens(const char *at);

/**
 * wpe_plan_body_opens - Does the line at @at open a body the multi-file plan reads: what
 * wpe_tool_body_opens says, or a PROPOSE line?  Return: 1 when it does.
 */
int wpe_plan_body_opens(const char *at);

/**
 * wpe_tool_body_end - Where the text of a tool body ends: its @@END line, and only a line that is exactly that.
 * @body: the text after the TOOL line.  The one reader of the end: the tool that takes the text, the reader
 * that judges the reply and the pane that shows it end a body at the same line ("  @@END" and "@@ENDING
 * soon" are the file's own text).
 * Return: @body itself when it opens with the line (an empty body), the newline before the line otherwise,
 * NULL when the body never ends.
 */
const char *wpe_tool_body_end(const char *body);

/**
 * wpe_tool_body_end_in - wpe_tool_body_end for a body whose opening line began with the model's call tag
 * (@wrapped is the line's `wrapped` flag): the wrapper may close on the end line ("@@END</tool_call>"), and only
 * then is that closing tag a part of the end mark.
 */
const char *wpe_tool_body_end_in(const char *body, int wrapped);

/* The loops that read a reply for calls.  Each is taught its own openers (the agent and the chat TOOL write_file,
   apply_patch and plan; the plan those and PROPOSE), and the owner takes the set from the loop's name, so no loop
   asks the end-mark rule with the openers of another. */
enum wpe_reader { WPE_READER_AGENT, WPE_READER_CHAT, WPE_READER_PLAN };

/**
 * wpe_reply_orphan_end - Does a line that is exactly @@END stand in the reply with no opener that owns it?
 * A model that wrote a file in a form the editor does not read (an opener with a bullet, bold, backticks, a
 * tab, "Write_file", "create_file") still ends its text with @@END, and what stands before that line may hold
 * a TOOL line of the file's own.  The reply was not read right: the caller runs and writes nothing and asks again.
 * No list of the openers a model may write is needed.  @who: the loop that asks; its own openers own an end.
 * Return: 1 when there is such a line.
 */
int wpe_reply_orphan_end(const char *reply, enum wpe_reader who);

/**
 * wpe_tool_line_take - Take the tool line that starts at @at, whole.
 * The user's command, path, pattern, URL or query then reaches its tool
 * exactly as the model wrote it.  A line over WPE_TOOL_LINE_MAX is not
 * taken: the caller says so in the pane and to the model and runs nothing.
 * The argument ends before the blanks, tabs and carriage return that end the
 * line, in every loop alike.
 */
enum wpe_tool_take wpe_tool_line_take(const char *at, WpeToolLine *tl)
  WPE_FMT_MUST_READ;

/* What a reply that holds neither a TOOL line nor a DONE line is. */
enum wpe_reply_form {
  WPE_REPLY_PROSE = 0,         /* an answer                                     */
  WPE_REPLY_CALL_UNREADABLE,   /* it looks like a call in a form we do not read */
  WPE_REPLY_EMPTY              /* nothing at all, or only the placeholder       */
};

/* What the history keeps in place of a reply that was not read, and what the
   model copies when it repeats it: both count as unreadable again. */
#define WPE_TOOL_PLACEHOLDER_CALL  "(a tool call in another form)"
#define WPE_TOOL_PLACEHOLDER_EMPTY "(an empty reply)"

/** Tells whether the @len bytes at @name are the name of one of the caller's tools. */
typedef int (*wpe_tool_name_fn)(const char *name, size_t len);

/**
 * wpe_reply_form - Is a reply that has not been read as a call an answer?
 * @reply: the assistant's own text of this turn; @is_ours: tells our tools' names; @stop_word: the word
 * that opens the answer's own line (DONE).
 *
 * A call in another form needs the whole shape: a line that opens with a tag a model is known to write
 * calls in (<tool_call, <function=, <|tool...|>, DeepSeek's and gpt-oss's, [TOOL_CALLS]), or an object with
 * a "name" of one of OUR tools and its "arguments" or "parameters", or TOOL in capitals with a name of ours
 * that has an underscore (a name with none only when it is all the reply holds).  A bare bracket, brace,
 * <x> or the word tool is prose.  What is quoted does not count: a fence (by its mark and length), code
 * indented by four blanks, a > quote.  The lines are looked at up to the first @stop_word line.  The caller
 * has already run a TOOL call it could read: that call is the reply and is never judged here.  An empty reply,
 * and one that is a placeholder the editor wrote, are not answers either.  The marks only decide to ask
 * again: nothing is ever run from one.
 */
enum wpe_reply_form wpe_reply_form(const char *reply, wpe_tool_name_fn is_ours, const char *stop_word);

/**
 * wpe_fence_run - The one reading of a code fence's opening: how long a run of fence marks begins @text.
 * @text: a line after its indentation; @mark: receives the mark, a backtick or a tilde.
 * Return: the length of the run (three or more of the same mark), or 0 when the line opens no fence.
 *
 * The reply readers (the tool-call judge and the Edit's code cleaner) ask this, so a fence of tildes is a
 * fence everywhere and one reading of it is kept.
 */
size_t wpe_fence_run(const char *text, char *mark);

/**
 * wpe_fence_closes - Does the line @text close the fence opened with @run marks of @mark?
 * @text: a line after its indentation.
 * Return: 1 when it is a run of the same mark at least as long as the opening one with nothing but blanks
 * after it (as CommonMark has it); a run of the other mark, or a shorter one, is the fence's content.
 */
int wpe_fence_closes(const char *text, char mark, size_t run);

/**
 * wpe_reply_thought_end - Where the answer starts when a closing think tag came with no opening one.
 * @reply: the reply as the model sent it.
 *
 * Servers that eat the opening tag send "thought </think> answer".  The tag counts only when it stands
 * alone on its line (any letter case, <think> or <thinking>), once, and not in a place that is quoted
 * (a fence of any kind, indented code, a > quote) or the body of a write_file, apply_patch or plan, where it
 * is the text of the file.  Return: the bytes up to and with that line, or 0 when there is none.
 */
size_t wpe_reply_thought_end(const char *reply);

/** wpe_tool_line_free - Give back what a take holds (safe on a refusal). */
void wpe_tool_line_free(WpeToolLine *tl);

/**
 * wpe_tool_line_peek - Where the name and the argument of a line are, for a
 * line that is only shown (the chat's status while a reply streams).  No byte
 * is copied: the results point into @at, which holds @len bytes.
 */
void wpe_tool_line_peek(const char *at, size_t len, const char **tool,
                        size_t *tool_len, const char **arg, size_t *arg_len);

/* What a refusal says, so the pane and the model read the same fact. */
typedef struct {
  const char *tool;   /* "run_command"                                        */
  const char *what;   /* "line", "command"                                    */
  const char *verb;   /* "runs": the editor <verb> a text up to the limit     */
  const char *done;   /* "run": Nothing was <done>                            */
  const char *hint;   /* what to send instead, or NULL                        */
  size_t      limit;  /* the bound that was passed                            */
} WpeToolRefusal;

/**
 * wpe_tool_refusal_result - What the model reads for a text that was not
 * taken: "TOOL ERROR: the <what> is <bytes> bytes, more than the <limit> the
 * editor <verb>. Nothing was <done>. <hint>"  (free it)
 */
char *wpe_tool_refusal_result(enum wpe_tool_take how, const WpeToolRefusal *r,
                              size_t bytes);

/**
 * wpe_tool_refusal_shown - The same fact as the pane's one sentence,
 * "<lead> <tool> not <done>: the <what> is <bytes> bytes, more than the
 * <limit> the editor <verb>", in @out of @n bytes.
 */
void wpe_tool_refusal_shown(char *out, size_t n, const char *lead,
                            enum wpe_tool_take how, const WpeToolRefusal *r,
                            size_t bytes);

#endif
