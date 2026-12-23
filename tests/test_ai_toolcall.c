/* test_ai_toolcall.c -- the owner of the bytes of a model's tool line.
 *
 * A tool line is taken whole or refused, never shortened: the table takes a
 * line at every size around the old bound (1099, 1100, 1101) and around the
 * new one, with a colon after the name, a carriage return, blanks, no
 * argument and no newline, and checks the name, the argument, the size and
 * the newline that ended it.  A refused line holds no text.  The same table
 * runs through the peek that only shows a line.  A second build lowers the
 * bound with -D so the refusal is reached with a short text.  The failure of
 * memory is played through the linker's --wrap of malloc where it exists.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "linebuf.h"
#include "../we_ai_toolcall.h"

static int fail;

static void check(int cond, const char *what, size_t at)
{
 if (cond) return;
 printf("FAIL: %s (case %lu)\n", what, (unsigned long)at);
 fail++;
}

#ifdef WPE_TEST_LD_WRAP
extern void *__real_malloc(size_t n);
static int malloc_fails;
void *__wrap_malloc(size_t n)
{
 if (malloc_fails) return NULL;
 return __real_malloc(n);
}
#endif

/** make_line - "TOOL grep " and an argument of 'a' bytes, @total bytes long. */
static char *make_line(size_t total, const char *tail)
{
 const char *head = "TOOL grep ";
 size_t hl = strlen(head), tl = strlen(tail);
 char *s = malloc(total + tl + 1);
 if (!s) exit(2);
 memcpy(s, head, hl);
 if (total > hl) memset(s + hl, 'a', total - hl);
 memcpy(s + total, tail, tl + 1);
 return s;
}

/** size_row - Taking a line of @total bytes: whole up to the bound, refused over it. */
static void size_row(size_t total)
{
 char *line = make_line(total, "\nnext");
 WpeToolLine tl;
 enum wpe_tool_take how = wpe_tool_line_take(line, &tl);
 if (total > WPE_TOOL_LINE_MAX) {
  check(how == WPE_TOOL_TAKE_TOO_LONG, "over the bound is refused", total);
  check(tl.text == NULL && tl.arg == NULL && tl.tool == NULL, "a refusal holds no text", total);
  check(tl.bytes == total, "a refusal still says its size", total);
 } else {
  check(how == WPE_TOOL_TAKE_WHOLE, "up to the bound is taken", total);
  check(tl.text != NULL && !strcmp(tl.tool, "grep"), "the name", total);
  check(tl.bytes == total, "the size", total);
  check(strlen(tl.arg) == total - strlen("TOOL grep "), "the whole argument", total);
  check(tl.end == line + total, "the newline that ended it", total);
 }
 wpe_tool_line_free(&tl);
 free(line);
}

/** sizes - Around the old bound, around the new one, and the extremes. */
static void sizes(void)
{
 size_t table[] = { 11, 12, 13, 1099, 1100, 1101, 0, 0, 0 };
 size_t i, n = 6;
 table[n++] = WPE_TOOL_LINE_MAX - 1;
 table[n++] = WPE_TOOL_LINE_MAX;
 table[n++] = WPE_TOOL_LINE_MAX + 1;
 for (i = 0; i < n; i++) size_row(table[i]);
}

struct shape {
 const char *line;      /* the reply from the line's start                  */
 const char *tool;
 const char *arg;
 size_t bytes;          /* the line without its newline and its blanks, "TOOL " included */
 int has_end;           /* a newline ended it                               */
};

static const struct shape shapes[] = {
 { "TOOL read_file path/x\nrest", "read_file", "path/x", 21, 1 },
 { "TOOL read_file: path/x\n", "read_file", "path/x", 22, 1 },
 { "TOOL grep x  \r\n", "grep", "x", 11, 1 },
 { "TOOL grep x \t\r", "grep", "x", 11, 0 },
 { "TOOL list_dir", "list_dir", "", 13, 0 },
 { "TOOL list_dir:", "list_dir", "", 14, 0 },
 { "TOOL list_dir \n", "list_dir", "", 13, 1 },
 { "TOOL run_command a  b\n", "run_command", "a  b", 21, 1 },
 /* The trailing blank is not part of the argument even when it is escaped or
    inside an open quote: the one place the line is not kept byte for byte. */
 { "TOOL run_command touch a\\ \n", "run_command", "touch a\\", 25, 1 },
 { "TOOL run_command echo \"a \n", "run_command", "echo \"a", 24, 1 },
 { "TOOL TOOL x", "TOOL", "x", 11, 0 },
 { "TOOL ", "", "", 5, 0 },
};

/** shape_row - One shape through the take and through the peek. */
static void shape_row(size_t i)
{
 const struct shape *sh = &shapes[i];
 WpeToolLine tl;
 const char *tool, *arg, *nl = strchr(sh->line, '\n');
 size_t tool_len, arg_len, len = nl ? (size_t)(nl - sh->line) : strlen(sh->line);
 enum wpe_tool_take how = wpe_tool_line_take(sh->line, &tl);
 check(how == WPE_TOOL_TAKE_WHOLE, "a shape is taken", i);
 check(!strcmp(tl.tool, sh->tool), "the shape's name", i);
 check(!strcmp(tl.arg, sh->arg), "the shape's argument", i);
 check(tl.bytes == sh->bytes, "the shape's size", i);
 check((tl.end != NULL) == sh->has_end, "the shape's newline", i);
 wpe_tool_line_free(&tl);
 wpe_tool_line_peek(sh->line, len, &tool, &tool_len, &arg, &arg_len);
 check(tool_len == strlen(sh->tool) && !strncmp(tool, sh->tool, tool_len),
       "the peek's name", i);
 check(arg_len == strlen(sh->arg) && !strncmp(arg, sh->arg, arg_len),
       "the peek's argument", i);
}

/** marker_row - The test of a tool line's start. */
static void marker_row(void)
{
 check(wpe_tool_line_at("TOOL grep x"), "a marker is a tool line", 0);
 check(!wpe_tool_line_at("TOOLS grep x"), "TOOLS is prose", 1);
 check(!wpe_tool_line_at("tool grep x"), "lower case is prose", 2);
 check(!wpe_tool_line_at("TOOL"), "no blank is prose", 3);
}

/** words_row - The two sentences of a refusal hold the same two numbers. */
static void words_row(void)
{
 WpeToolRefusal r;
 char pane[300], *model;
 r.tool = "run_command";
 r.what = "line";
 r.verb = "runs";
 r.done = "run";
 r.hint = "Send a shorter line.";
 r.limit = 65536;
 wpe_tool_refusal_shown(pane, sizeof pane, "[agent]", WPE_TOOL_TAKE_TOO_LONG, &r, 70012);
 check(!strcmp(pane, "[agent] run_command not run: the line is 70012 bytes, "
                     "more than the 65536 the editor runs"), "the pane's sentence", 0);
 model = wpe_tool_refusal_result(WPE_TOOL_TAKE_TOO_LONG, &r, 70012);
 check(model && !strcmp(model, "TOOL ERROR: the line is 70012 bytes, more than the 65536 "
                               "the editor runs. Nothing was run. Send a shorter line."),
       "the model's sentence", 0);
 free(model);
 wpe_tool_refusal_shown(pane, sizeof pane, "[AI]", WPE_TOOL_TAKE_NO_MEMORY, &r, 0);
 check(!strcmp(pane, "[AI] run_command not run: out of memory for its line"),
       "the no-memory pane sentence", 1);
 model = wpe_tool_refusal_result(WPE_TOOL_TAKE_NO_MEMORY, &r, 0);
 check(model && !strcmp(model, "TOOL ERROR: the editor had no memory for this line. "
                               "Nothing was run."), "the no-memory model sentence", 1);
 free(model);
}

/** memory_row - No memory is an outcome of its own and holds nothing. */
static void memory_row(void)
{
#ifdef WPE_TEST_LD_WRAP
 WpeToolLine tl;
 enum wpe_tool_take how;
 malloc_fails = 1;
 how = wpe_tool_line_take("TOOL grep x", &tl);
 malloc_fails = 0;
 check(how == WPE_TOOL_TAKE_NO_MEMORY, "no memory is its own outcome", 0);
 check(tl.text == NULL && tl.arg == NULL, "no memory holds no text", 0);
#else
 printf("SKIP: no memory row, the linker has no --wrap\n");
#endif
}

/** is_ours - The names of the tools a stand-in agent has. */
static int is_ours(const char *name, size_t len)
{
 static const char *const names[] = { "read_file", "read_files", "run_command", "write_file", "grep", "plan" };
 size_t i;
 for (i = 0; i < sizeof names / sizeof names[0]; i++)
  if (strlen(names[i]) == len && !strncmp(names[i], name, len)) return 1;
 return 0;
}

/** test_what_looks_like_a_call - What a reply with no TOOL and no DONE line is. */
static void test_what_looks_like_a_call(void)
{
 static const struct { const char *reply; enum wpe_reply_form form; const char *why; } rows[] = {
  { "<tool_call>read_file\nTASK.md\n</tool_call>", WPE_REPLY_CALL_UNREADABLE, "the tag opening the reply" },
  { "Let me read it.\n<tool_call>\nread_file\n", WPE_REPLY_CALL_UNREADABLE, "the tag after a sentence" },
  { "  <function=read_file>\n<parameter=path>x</parameter>", WPE_REPLY_CALL_UNREADABLE, "function form, indented" },
  { "<tool_call>TOOL read_file TASK.md", WPE_REPLY_CALL_UNREADABLE, "tag then our line, not at a line start" },
  { "<invoke name=\"read_file\">", WPE_REPLY_CALL_UNREADABLE, "invoke form" },
  { "[TOOL_CALLS][{\"name\":\"read_file\"}]", WPE_REPLY_CALL_UNREADABLE, "Mistral form" },
  { "<|python_tag|>read_file(x)", WPE_REPLY_CALL_UNREADABLE, "Llama form" },
  { "", WPE_REPLY_EMPTY, "nothing" },
  { " \n\t\r\n", WPE_REPLY_EMPTY, "only blanks" },
  { "(a tool call in another form)", WPE_REPLY_CALL_UNREADABLE, "the placeholder copied" },
  { "(a tool call in another form)\n", WPE_REPLY_CALL_UNREADABLE, "the placeholder with its newline" },
  { "(an empty reply)", WPE_REPLY_EMPTY, "the empty placeholder copied" },
  { "I changed the file (a tool call in another form) as asked.", WPE_REPLY_PROSE, "the words inside prose" },
  { "```\n<tool_call>read_file</tool_call>\n```\nThat is the format.", WPE_REPLY_PROSE, "a fenced example" },
  { "```xml\n<invoke name=\"read_file\">\n```\nDone.", WPE_REPLY_PROSE, "a fenced example with a language" },
  { "The model writes <tool_call> in its replies.", WPE_REPLY_PROSE, "a tag inside a sentence" },
  { "It is finished: the file now has 3 lines.", WPE_REPLY_PROSE, "plain prose" },
  /* what is quoted does not count */
  { "The form is:\n~~~\n<tool_call>run_command ls</tool_call>\n~~~\nENDWORD", WPE_REPLY_PROSE, "a tilde fence" },
  { "The form is:\n````\n```\n<tool_call>run_command ls</tool_call>\n```\n````\nENDWORD", WPE_REPLY_PROSE,
    "a fence inside a longer one" },
  { "The form is:\n\n    <tool_call>run_command ls</tool_call>\n\nENDWORD", WPE_REPLY_PROSE, "code indented by four" },
  { "It says:\n> <tool_call>run_command ls</tool_call>\nENDWORD", WPE_REPLY_PROSE, "a quote" },
  { "```\n<tool_call>run_command ls</tool_call>", WPE_REPLY_PROSE, "a fence never closed" },
  /* talk of a tag, and tags that are not calls of ours */
  { "The root element is\n<invoker id=\"1\">\nENDWORD", WPE_REPLY_PROSE, "a tag that only looks like a mark" },
  { "This file parses replies that hold\n<invoke> blocks and turns them into rows.", WPE_REPLY_PROSE,
    "a mark with no name of ours after it" },
  { "Forms found:\n`<tool_call>` 3 times\nENDWORD", WPE_REPLY_PROSE, "inline code at a line start" },
  { "Forms found:\n- <tool_call>: 3\n- <invoke>: 1\nENDWORD", WPE_REPLY_PROSE, "a list" },
  { "<tool_call>", WPE_REPLY_PROSE, "a mark and no name" },
  { "<tool_call>nosuchtool ls</tool_call>", WPE_REPLY_PROSE, "a name that is none of ours" },
  /* the other forms are calls when the name of one of ours follows */
  { "<tool_code>run_command ls</tool_code>", WPE_REPLY_CALL_UNREADABLE, "tool_code" },
  { "<tool_use>run_command ls</tool_use>", WPE_REPLY_CALL_UNREADABLE, "tool_use" },
  { "<TOOL_CALL>run_command ls</TOOL_CALL>", WPE_REPLY_CALL_UNREADABLE, "capitals" },
  { "<toolcall>run_command ls</toolcall>", WPE_REPLY_CALL_UNREADABLE, "toolcall" },
  { "TOOL: run_command ls", WPE_REPLY_CALL_UNREADABLE, "TOOL and a colon" },
  { "**TOOL run_command ls**", WPE_REPLY_CALL_UNREADABLE, "a bold TOOL line" },
  { "`TOOL run_command ls`", WPE_REPLY_CALL_UNREADABLE, "a TOOL line in code marks" },
  { "tool run_command ls", WPE_REPLY_CALL_UNREADABLE, "lower case" },
  { "{\"name\": \"run_command\", \"arguments\": {\"command\": \"ls\"}}", WPE_REPLY_CALL_UNREADABLE,
    "a JSON object with our tool's name" },
  { "<|channel|>commentary to=functions.run_command<|message|>{}", WPE_REPLY_CALL_UNREADABLE, "channel form" },
  { "<invoke name=\"run_command\">", WPE_REPLY_CALL_UNREADABLE, "invoke with our name" },
  { "<function=read_files>\n<parameter=a.h", WPE_REPLY_CALL_UNREADABLE, "function with read_files" },
  /* the protocol lines decide for themselves; a mark before them comes first */
  { "<tool_call>run_command ls</tool_call>\nDONE all good", WPE_REPLY_CALL_UNREADABLE, "a tag, then DONE" },
  { "DONE ok\n<tool_call>run_command ls</tool_call>", WPE_REPLY_PROSE, "DONE, then a quoted tag" },
  { "<tool_call>\nTOOL run_command ls\n</tool_call>", WPE_REPLY_CALL_UNREADABLE, "a TOOL line inside a tag" },
  { "TOOL read_file x", WPE_REPLY_PROSE, "a TOOL line is read, not judged here" },
 };
 size_t i;
 for (i = 0; i < sizeof rows / sizeof rows[0]; i++)
  check(wpe_reply_form(rows[i].reply, is_ours, "DONE") == rows[i].form, rows[i].why, i);
}

int main(void)
{
 size_t i;
 test_what_looks_like_a_call();
 sizes();
 for (i = 0; i < sizeof shapes / sizeof shapes[0]; i++) shape_row(i);
 marker_row();
 words_row();
 memory_row();
 if (fail) {
  printf("%d failure(s)\n", fail);
  return 1;
 }
 printf("ok: test_ai_toolcall\n");
 return 0;
}
