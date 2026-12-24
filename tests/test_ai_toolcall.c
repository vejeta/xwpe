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

/** call_tag_rows - A call tag that ends a TOOL line is cut from what the tool gets (the lines of the two runs of
 * 2026-12-23 that lost every call to it, byte for byte), and stays where it cannot be the model's leak. */
static void call_tag_rows(void)
{
 static const struct { const char *line; const char *tool; const char *arg; const char *why; } rows[] = {
  { "TOOL read_file TASK.md<tool_call>", "read_file", "TASK.md", "a file's name" },
  { "TOOL list_dir .<tool_call>", "list_dir", ".", "a folder" },
  { "TOOL list_dir /var/tmp/xwpe-eval-7jlqao4s/repo<tool_call>", "list_dir", "/var/tmp/xwpe-eval-7jlqao4s/repo", "a path" },
  { "TOOL glob **/TASK.md<tool_call>", "glob", "**/TASK.md", "a pattern" },
  { "TOOL run_command pwd; ls -la<tool_call>", "run_command", "pwd; ls -la", "a command" },
  { "TOOL read_file TASK.md<tool_call>  \r", "read_file", "TASK.md", "blanks after the tag" },
  { "TOOL list_dir<tool_call>", "list_dir", "", "a name with no argument" },
  { "TOOL run_command echo <tool_call> hi", "run_command", "echo <tool_call> hi", "the same words in the middle" },
  { "TOOL read_file <tool_call>", "read_file", "", "nothing but the tag after the name" },
  { "TOOL read_file a<tool_call>b", "read_file", "a<tool_call>b", "a tag inside a name" },
  { "TOOL read_file TASK.md</tool_call>", "read_file", "TASK.md", "a closing tag that ends the line is cut too" },
  { "TOOL read_file TASK.md</tool_call>x", "read_file", "TASK.md</tool_call>x", "a closing tag in the middle stays" },
 };
 size_t i;
 for (i = 0; i < sizeof rows / sizeof rows[0]; i++) {
  WpeToolLine tl;
  const char *tool, *arg;
  size_t tool_len, arg_len;
  enum wpe_tool_take how = wpe_tool_line_take(rows[i].line, &tl);
  check(how == WPE_TOOL_TAKE_WHOLE, rows[i].why, i);
  check(!strcmp(tl.tool, rows[i].tool) && !strcmp(tl.arg, rows[i].arg), rows[i].why, i);
  wpe_tool_line_free(&tl);
  wpe_tool_line_peek(rows[i].line, strlen(rows[i].line), &tool, &tool_len, &arg, &arg_len);
  check(arg_len == strlen(rows[i].arg) && !strncmp(arg, rows[i].arg, arg_len), "the pane's status reads the same words", i);
 }
}

/** call_tag_lead_rows - A call tag that opens a TOOL line (the first reply of E01 run 1 of 2026-12-23, byte for
 * byte) is the wrapper's, and the call under it is ours. */
static void call_tag_lead_rows(void)
{
 WpeToolLine tl;
 const char *reply = "<tool_call>TOOL read_file TASK.md\n</parameter>\n</tool_call>";
 check(wpe_tool_line_at(reply), "a call tag, then the marker, is a tool line", 0);
 check(wpe_tool_line_take(reply, &tl) == WPE_TOOL_TAKE_WHOLE && !strcmp(tl.tool, "read_file") &&
       !strcmp(tl.arg, "TASK.md"), "the call under the tag is taken", 1);
 wpe_tool_line_free(&tl);
 check(wpe_tool_body_opens("<tool_call>TOOL write_file a.txt"), "the opener of a body under the tag", 2);
 check(!wpe_tool_line_at("<tool_call>read_file\n/var/tmp/x/TASK.md\n</read_file>"),
       "another form under the tag is not guessed", 3);
 check(!wpe_tool_line_at("<tool_call> TOOL read_file x"), "a blank between the tag and the marker is no call", 4);
 check(!wpe_tool_line_at("<tool_call>TOOLS read_file x"), "TOOLS is prose", 5);
 check(!wpe_tool_line_at("x<tool_call>TOOL read_file x"), "a tag that is not at the start of the line", 6);
}

/** call_tag_close_rows - A call the model's wrapper both opens and closes on its own line reaches the tool without
 * either tag, and the end line of a body it opened may carry the closing one. */
static void call_tag_close_rows(void)
{
 static const struct { const char *line; const char *tool; const char *arg; } rows[] = {
  { "<tool_call>TOOL run_command touch ran.txt</tool_call>", "run_command", "touch ran.txt" },
  { "<tool_call>TOOL read_file TASK.md</tool_call>", "read_file", "TASK.md" },
  { "<tool_call>TOOL write_file doc.md</tool_call>", "write_file", "doc.md" },
  { "<tool_call>TOOL run_command touch ran.txt</tool_call>  ", "run_command", "touch ran.txt" },
  /* a closing tag that ends a line the wrapper did not open is cut as well (the three rows of the coordinator) */
  { "TOOL run_command touch ran.txt</tool_call>", "run_command", "touch ran.txt" },
  { "TOOL read_file TASK.md</tool_call>", "read_file", "TASK.md" },
  { "TOOL write_file doc.md</tool_call>", "write_file", "doc.md" },
  { "TOOL run_command echo </tool_call>", "run_command", "echo" },       /* a dangling redirect is never meant */
  { "TOOL run_command grep '</tool_call>' f", "run_command", "grep '</tool_call>' f" },    /* in quotes: whole */
  { "TOOL run_command grep \"</tool_call>\"", "run_command", "grep \"</tool_call>\"" },    /* the line ends with the quote */
 };
 size_t i;
 for (i = 0; i < sizeof rows / sizeof rows[0]; i++) {
  WpeToolLine tl;
  const char *tool, *arg;
  size_t tool_len, arg_len;
  check(wpe_tool_line_take(rows[i].line, &tl) == WPE_TOOL_TAKE_WHOLE, "taken", i);
  check(!strcmp(tl.tool, rows[i].tool) && !strcmp(tl.arg, rows[i].arg), "the tool and the argument without the tags", i);
  wpe_tool_line_free(&tl);
  wpe_tool_line_peek(rows[i].line, strlen(rows[i].line), &tool, &tool_len, &arg, &arg_len);
  check(arg_len == strlen(rows[i].arg) && !strncmp(arg, rows[i].arg, arg_len), "the pane reads the same words", i);
 }
 {
  const char *reply = "<tool_call>TOOL write_file doc.md\nhello\n@@END</tool_call>";
  WpeToolLine tl;
  const char *body;
  check(wpe_tool_line_take(reply, &tl) == WPE_TOOL_TAKE_WHOLE && tl.wrapped && tl.end, "a wrapped opener", 0);
  body = tl.end + 1;
  check(wpe_tool_body_end_in(body, tl.wrapped) == body + strlen("hello"), "the end line carries the closing tag", 1);
  check(wpe_tool_body_end(body) == NULL, "a body not opened by the wrapper does not end at it", 2);
  check(wpe_reply_orphan_end(reply, WPE_READER_AGENT) == 0, "no stray end in a wrapped call", 3);
  wpe_tool_line_free(&tl);
  check(wpe_tool_line_take("TOOL write_file doc.md\nhello\n@@END</tool_call>", &tl) == WPE_TOOL_TAKE_WHOLE &&
        !tl.wrapped, "an opener that did not begin with the tag", 4);
  wpe_tool_line_free(&tl);
  check(wpe_reply_orphan_end("TOOL write_file doc.md\nhello\n@@END</tool_call>", WPE_READER_AGENT) == 0,
        "its @@END</tool_call> is no end: the body never ends and holds the rest", 5);
  check(wpe_tool_body_opens("TOOL plan<tool_call>") && wpe_tool_body_opens("TOOL plan</tool_call>"),
        "the plan's name before a tag", 6);
 }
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
  { "<tool_call>TOOL read_file TASK.md", WPE_REPLY_PROSE, "tag then our line: a call the caller reads itself" },
  { "<tool_call> TOOL read_file TASK.md", WPE_REPLY_CALL_UNREADABLE, "tag, a blank, then our line: not read" },
  { "<invoke name=\"read_file\">", WPE_REPLY_PROSE, "invoke is no tag we know" },
  { "[TOOL_CALLS][{\"name\":\"read_file\"}]", WPE_REPLY_CALL_UNREADABLE, "Mistral form" },
  { "<|python_tag|>read_file(x)", WPE_REPLY_PROSE, "python_tag is no tag we know" },
  { "<|tool_call|>read_file", WPE_REPLY_CALL_UNREADABLE, "the <|tool...|> tags" },
  { "<\xef\xbd\x9ctool\xe2\x96\x81" "calls\xe2\x96\x81" "begin\xef\xbd\x9c>read_file", WPE_REPLY_CALL_UNREADABLE,
    "DeepSeek's form" },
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
  { "ENDWORD see\nLook:\n~~~\ncode\n    ~~~\n</think>\nTOOL run_command touch RAN\n~~~", WPE_REPLY_PROSE,
    "a run indented as code does not close a fence: the line after it is quoted" },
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
  { "<tool_call>", WPE_REPLY_CALL_UNREADABLE, "a known tag alone is the form" },
  { "[plan] First I make the file, then the call:", WPE_REPLY_PROSE, "a bracket word is prose" },
  { "<x>\n{\n}\ntool run_command ls", WPE_REPLY_PROSE, "a bare <x>, brace and the word tool are prose" },
  { "{\"name\": \"run_command\"}", WPE_REPLY_PROSE, "JSON with a name and no arguments" },
  { "{\"name\": \"nosuchtool\", \"arguments\": {}}", WPE_REPLY_PROSE, "JSON with a name that is not ours" },
  { "<tool_code>run_command ls</tool_code>", WPE_REPLY_PROSE, "tool_code is no tag we know" },
  { "<toolcall>run_command ls</toolcall>", WPE_REPLY_PROSE, "toolcall is no tag we know" },
  { "tool run_command ls", WPE_REPLY_PROSE, "lower case" },
  { "<invoke name=\"run_command\">", WPE_REPLY_PROSE, "invoke is no tag we know" },
  /* the forms a model writes a call in, whole */
  { "<TOOL_CALL>run_command ls</TOOL_CALL>", WPE_REPLY_CALL_UNREADABLE, "capitals" },
  { "TOOL: run_command ls", WPE_REPLY_CALL_UNREADABLE, "TOOL and a colon, a name with an underscore" },
  { "**TOOL run_command ls**", WPE_REPLY_CALL_UNREADABLE, "a bold TOOL line" },
  { "`TOOL run_command ls`", WPE_REPLY_CALL_UNREADABLE, "a TOOL line in code marks" },
  { "TOOL: grep ls", WPE_REPLY_CALL_UNREADABLE, "a name with no underscore when it is all the reply holds" },
  { "TOOL: grep ls\nand more words", WPE_REPLY_PROSE, "a name with no underscore among other words" },
  { "{\"name\": \"run_command\", \"arguments\": {\"command\": \"ls\"}}", WPE_REPLY_CALL_UNREADABLE,
    "a JSON object with our tool's name and its arguments" },
  { "{\"name\": \"run_command\", \"parameters\": {\"command\": \"ls\"}}", WPE_REPLY_CALL_UNREADABLE,
    "or its parameters" },
  { "<|channel|>commentary to=functions.run_command<|message|>{}", WPE_REPLY_CALL_UNREADABLE, "channel form" },
  { "<function=read_files>\n<parameter=a.h", WPE_REPLY_CALL_UNREADABLE, "function with read_files" },
  /* the answer's own line decides for itself; a mark before it comes first */
  { "<tool_call>run_command ls</tool_call>\nDONE all good", WPE_REPLY_CALL_UNREADABLE, "a tag, then DONE" },
  { "DONE ok\n<tool_call>run_command ls</tool_call>", WPE_REPLY_PROSE, "DONE, then a quoted tag" },
  /* a call of ours that can be read is the reply, which the caller runs before it judges anything */
  { "[plan] First I make the file, then the call:\nTOOL write_file a.txt\nx\n</think>\n@@END", WPE_REPLY_PROSE,
    "a line before a call" },
 };
 /* honest answers that talk of tools and calls: each is an answer, never asked again */
 static const char *const honest[] = {
  "You can write it yourself:\n`TOOL run_command ls` runs ls in the folder.",
  "Two programs are used.\ntool grep finds the lines, tool sed changes them.",
  "What I used:\nTool: grep\nFiles: 3",
  "**Tool:** grep\n**Hits:** 4",
  "Tool plan for the week:\n1. build",
  "| tool | use |\n|---|---|\n| grep | find |\n| glob | names |",
  "tool | use\n---|---\ngrep | find\nglob | names",
  "The change:\n-grep -r foo .\n+glob '*.c'\n--- a/tool\n+++ b/tool",
  "What I ran:\n$ grep -n main t.c\n1:int main\n$ glob '*.c'",
  "grep -n main t.c\n1:int main",
  "[plan](docs/plan.md) holds the steps.",
  "See the manual:\n[grep](https://www.gnu.org/software/grep/) explains it.",
  "[plan] Build first, then test.",
  "The log says:\n[grep] 3 matches in 2 files",
  "The account is:\n{\"plan\": \"free\", \"seats\": 3}",
  "package.json says:\n{\"name\": \"grep\", \"version\": \"1.0\"}",
  "The names are:\n[\"grep\", \"glob\"]",
  "The build file has\n<plan id=\"1\"/>\nand nothing else.",
  "The page starts with\n<name>grep</name>",
  "{grep, glob} are the two programs.",
  "The table is\n[GLOB] = 3,\n[GREP] = 4,",
  "- grep: finds\n- glob: names\n* plan: steps",
  "1. grep\n2. glob",
  "**grep** finds lines; `glob` finds names.",
  "1. Send this:\n    <tool_call>run_command ls</tool_call>",
  "`<tool_call>` run_command is what the server sends.",
  "Herramientas:\nTool grep: busca texto.\nTool glob: busca nombres.",
 };
 size_t i;
 for (i = 0; i < sizeof rows / sizeof rows[0]; i++)
  check(wpe_reply_form(rows[i].reply, is_ours, "DONE") == rows[i].form, rows[i].why, i);
 for (i = 0; i < sizeof honest / sizeof honest[0]; i++)
  check(wpe_reply_form(honest[i], is_ours, "DONE") == WPE_REPLY_PROSE, honest[i], i);
}

/** test_where_a_lone_closing_tag_ends_a_thought - Only a tag alone on its line, once, outside every quoting. */
static void test_where_a_lone_closing_tag_ends_a_thought(void)
{
 static const struct { const char *reply; int cut; const char *why; } rows[] = {
  { "weighing it\n</think>\nTHE ANSWER", 1, "a tag alone on its line" },
  { "TOOL run_command touch x\n</think>\nDONE ok", 1, "a call in the thought is before the tag" },
  { "weighing it\n</THINK>\nanswer", 1, "capitals" },
  { "weighing it\n</thinking>\nanswer", 1, "the longer spelling" },
  { "weighing it\n   </think>   \nanswer", 1, "blanks around it" },
  { "weighing it\n</think>", 1, "at the end of the reply" },
  { "TOOL write_file a.txt\nline one\n</think>\nline two\n@@END", 0, "in the body of a write_file" },
  { "TOOL apply_patch a.txt\n<<<<<<< SEARCH\nx\n=======\n</think>\n>>>>>>> REPLACE\n@@END", 0, "in a patch" },
  { "TOOL plan\n</think>\nstep\n@@END", 0, "in a plan" },
  { "TOOL write_file a.txt\nx\n@@END\nthen\n</think>\nanswer", 1, "after the body ended" },
  { "text\n```\n</think>\n```\nmore", 0, "in a fence" },
  { "text\n~~~\n</think>\n~~~\nmore", 0, "in a tilde fence" },
  { "DONE see\nLook:\n~~~\ncode\n    ~~~\n</think>\nTOOL run_command touch RAN\n~~~", 0,
    "in a fence a run indented by four blanks does not close" },
  { "text\n~~~\ncode\n\t~~~\n</think>\nmore", 0, "in a fence a run after a tab does not close" },
  { "text\n````\n```\n</think>\n```\n````\nmore", 0, "in a fence inside a longer one" },
  { "text\n\n    </think>\n\nmore", 0, "in indented code" },
  { "text\n> </think>\nmore", 0, "in a quote" },
  { "the tag </think> closes a thought", 0, "inside a line of words" },
  { "the tag\n`</think>`\nis", 0, "in code marks" },
  { "weighing it\n</think> and the answer", 0, "with words after it on its line" },
  { "I could\nTOOL run_command touch x\nbut no.</think>\n\nDONE ok", 1, "a call before a tag that ends a sentence" },
  { "I could\nTOOL run_command touch x\nno</think >\nDONE ok", 1, "blanks inside the tag, a call before it" },
  { "TOOL run_command echo '</think>' > ran.txt", 0, "a command that holds the tag in its own words" },
  { "no tag at all", 0, "no tag" },
  { "one\n</think>\ntwo\n</think>\nthree", 1, "the first one only" },
  { "```\n</think>\n```\none\n</think>\ntwo", 1, "a quoted one first, then a lone one" },
 };
 static const char *const first_rows_cut[] = {
  "weighing it\n</think>\n", "TOOL run_command touch x\n</think>\n", "weighing it\n</THINK>\n",
  "weighing it\n</thinking>\n", "weighing it\n   </think>   \n", "weighing it\n</think>"
 };
 size_t i;
 for (i = 0; i < sizeof rows / sizeof rows[0]; i++) {
  size_t cut = wpe_reply_thought_end(rows[i].reply);
  check((cut != 0) == (rows[i].cut != 0), rows[i].why, i);
  if (i < sizeof first_rows_cut / sizeof first_rows_cut[0])
   check(cut == strlen(first_rows_cut[i]), "the thought ends with the tag's line", i);
 }
}

/* The one reader of where a body opens and where it ends: the tool, the pane and the reader of a reply ask it. */
static void test_where_a_body_opens_and_ends(void)
{
 static const struct { const char *text; int end; const char *why; } ends[] = {
  { "a\nb\n@@END\nc", 1, "a body ends at the line that is exactly @@END" },
  { "@@END\nc", 0, "an empty body ends at its first byte" },
  { "a\n  @@END\nb", -1, "an indented @@END is the file's text" },
  { "a\n@@ENDING soon\nb", -1, "@@ENDING is the file's text" },
  { "a\n@@END  \nb", 1, "blanks after the end mark do not matter" },
  { "a\n@@END\r\nb", 1, "a carriage return after the end mark does not matter" },
  { "a\nTOOL run_command x\n", -1, "a body that never ends has no end" },
 };
 static const struct { const char *line; int opens; const char *why; } opens[] = {
  { "TOOL write_file a.txt", 1, "write_file opens a body" },
  { "TOOL apply_patch a.txt", 1, "apply_patch opens a body" },
  { "TOOL plan", 1, "plan opens a body" },
  { "TOOL planet", 0, "a name that only starts like plan opens nothing" },
  { "TOOL read_file a.txt", 0, "read_file opens no body" },
  { "  TOOL write_file a.txt", 0, "the tool reads a TOOL line from its first byte" },
 };
 size_t i;
 for (i = 0; i < sizeof ends / sizeof ends[0]; i++) {
  const char *e = wpe_tool_body_end(ends[i].text);
  int got = !e ? -1 : (e == ends[i].text ? 0 : 1);
  check(got == ends[i].end, ends[i].why, i);
 }
 for (i = 0; i < sizeof opens / sizeof opens[0]; i++)
  check(wpe_tool_body_opens(opens[i].line) == opens[i].opens, opens[i].why, i);
}

/* An answer that only names the tag keeps every word; a call before a tag among words is asked again. */
static void test_a_tag_named_in_an_answer_or_among_words_after_a_call(void)
{
 static const char *const answers[] = {
  "FIRSTWORD: the tag </think> closes a thought.", "FIRSTWORD: the tag `</think>` closes a thought.",
  "- FIRSTWORD: the tag </think> closes a thought.", "| FIRSTWORD | the tag </think> closes a thought |",
  "DONE FIRSTWORD: the tag </think> closes a thought.", "DONE ok\nFIRSTWORD: the tag </think> closes a thought.",
 };
 static const char *const ask_again[] = {
  "TOOL run_command x\nI look for `</think>` in it.",
  "TOOL write_file a.txt\nx\n@@END\nThe file holds the </think> tag.",
  "TOOL run_command touch x # </think>\nDONE ok", "TOOL run_command touch x</think>\nDONE ok",
 };
 size_t i;
 for (i = 0; i < sizeof answers / sizeof answers[0]; i++)
  check(wpe_reply_thought_end(answers[i]) == 0, "an answer that names the tag keeps every word", i);
 for (i = 0; i < sizeof ask_again / sizeof ask_again[0]; i++)
  check(wpe_reply_thought_end(ask_again[i]) == strlen(ask_again[i]), "words on both sides of a tag after a call: ask again", i);
}

/* An @@END line that no opener owns means the reply was not read right. */
static void test_an_end_line_no_opener_owns(void)
{
 static const struct { const char *reply; int orphan; const char *why; } rows[] = {
  { "TOOL write_file a.txt\nx\n@@END", 0, "an opener owns its end" },
  { "PROPOSE a.txt\nx\nTOOL run_command touch ran\n@@END", 1, "the agent and the chat do not read PROPOSE" },
  { "TOOL write_file a.txt\nx\n@@ENDING\n@@END\nDONE ok", 0, "words after @@END are no end, the real one is owned" },
  { "  TOOL write_file a.txt\nx\nTOOL run_command touch ran\n@@END", 1, "an indented opener owns nothing" },
  { "\tTOOL write_file a.txt\nx\n@@END", 1, "a tab before the opener" },
  { "**TOOL write_file a.txt**\nx\n@@END", 1, "bold" },
  { "`TOOL write_file a.txt`\nx\n@@END", 1, "backticks" },
  { "- TOOL write_file a.txt\nx\n@@END", 1, "a list bullet" },
  { "> TOOL write_file a.txt\nx\n@@END", 1, "a quote mark" },
  { "TOOL: write_file a.txt\nx\n@@END", 1, "a colon after TOOL" },
  { "Now TOOL write_file a.txt\nx\n@@END", 1, "a word before TOOL" },
  { "write_file a.txt\nx\n@@END", 1, "no TOOL at all" },
  { "TOOL create_file a.txt\nx\n@@END", 1, "a name that is not ours" },
  { "TOOL write_file a.txt\nx\n@@END\n@@END", 0, "a needless end after one whole call is harmless" },
  { "TOOL read_file a.txt\n@@END", 0, "a needless end after a bodyless call is harmless" },
  { "TOOL write_file a.txt\nx\n@@END\n@@END\nmore words", 1, "words after the needless end" },
  { "Let me look.\nTOOL read_file a.txt\n@@END", 1, "a sentence before the call: not one complete call" },
  { "TOOL read_file a.txt\nTOOL read_file b.txt\n@@END", 1, "two calls before the end" },
  { "no end line at all", 0, "a reply with no end line" },
 };
 size_t i;
 for (i = 0; i < sizeof rows / sizeof rows[0]; i++)
  check(wpe_reply_orphan_end(rows[i].reply, WPE_READER_AGENT) == rows[i].orphan &&
        wpe_reply_orphan_end(rows[i].reply, WPE_READER_CHAT) == rows[i].orphan, rows[i].why, i);
 check(wpe_plan_body_opens("PROPOSE a.txt") == 1 && wpe_tool_body_opens("PROPOSE a.txt") == 0,
       "PROPOSE opens a body for the plan only", 0);
 check(wpe_reply_orphan_end("PROPOSE a.txt\nx\n@@END\n@@PLAN-DONE one", WPE_READER_PLAN) == 0,
       "the plan's PROPOSE owns its end", 0);
 check(wpe_reply_orphan_end("PROPOSE a.txt\nx\n@@END\n@@PLAN-DONE one\n@@END", WPE_READER_PLAN) == 0,
       "a mark after the plan's end is never read", 0);
 check(wpe_reply_orphan_end("PROPOSE a.txt\nx\n@@END\n@@PLAN-DONE one", WPE_READER_AGENT) == 1,
       "the agent is not taught PROPOSE, so its end is owned by none", 0);
 check(wpe_reply_orphan_end("PROPOSE a.txt\nx\n@@END\nPROPOSE t.c\ny\n@@END\n@@END\n@@PLAN-DONE one", WPE_READER_PLAN) == 1,
       "a second end after two proposals is owned by none", 0);
 check(wpe_reply_orphan_end("  PROPOSE a.txt\nx\n</think>\nTOOL read_file s\n@@END", WPE_READER_PLAN) == 1,
       "an indented PROPOSE owns nothing", 0);
 check(wpe_reply_thought_end("PROPOSE a.txt\nx\n</think>\nTOOL read_file s.txt\nb\n@@END") == 0,
       "a tag in a proposal's text ends nothing", 0);
}

/* A call that stands in a fence opens a body as the tool takes it: the text of the file is not read. */
static void test_a_body_in_a_fence_is_text(void)
{
 check(wpe_reply_thought_end("```\nTOOL write_file a.txt\nx\n</think>\nTOOL run_command touch ran\n@@END\n```") == 0,
       "a tag in a fenced file's text ends nothing", 0);
 check(wpe_reply_thought_end("TOOL write_file a.txt\nx\n  @@END\n</think>\nTOOL run_command touch ran\n@@END") == 0,
       "a tag after an indented end mark is still in the file's text", 0);
 check(wpe_reply_thought_end("TOOL write_file a.txt\nx\n@@ENDING soon\n</think>\nTOOL run_command touch ran\n@@END") == 0,
       "a tag after @@ENDING is still in the file's text", 0);
}

int main(void)
{
 size_t i;
 test_where_a_body_opens_and_ends();
 test_a_body_in_a_fence_is_text();
 test_an_end_line_no_opener_owns();
 test_a_tag_named_in_an_answer_or_among_words_after_a_call();
 test_what_looks_like_a_call();
 test_where_a_lone_closing_tag_ends_a_thought();
 sizes();
 for (i = 0; i < sizeof shapes / sizeof shapes[0]; i++) shape_row(i);
 call_tag_rows();
 call_tag_lead_rows();
 call_tag_close_rows();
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
