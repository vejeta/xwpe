/* test_ai_toolwire.c -- the tools as the servers' JSON names them.
 *
 * The table gives the "tools" array; a call a server sent is read strictly
 * (the whole text, one object, the table's fields, each a string, no NUL, no
 * line break where a line is wanted); the pieces of a streamed call are
 * joined by their index however small they come; a history is written with
 * the call and its result.  Nothing here starts the editor.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "linebuf.h"
#include "../we_ai_toolwire.h"

static int fail;

static void check(int cond, const char *what, const char *at)
{
 if (cond) return;
 printf("FAIL: %s (%s)\n", what, at ? at : "");
 fail++;
}

/** read - Read a call with the tool and arguments; the call is left in @c. */
static enum wpe_toolwire_read read_args(const char *tool, const char *args, WpeToolCall *c, char *why)
{
 why[0] = '\0';
 return wpe_toolwire_read_call(tool, args, c, why, 400);
}

/** refused - Is the call refused, with a reason that holds @word? */
static void refused(const char *tool, const char *args, const char *word, const char *what)
{
 WpeToolCall c;
 char why[400];
 enum wpe_toolwire_read how = read_args(tool, args, &c, why);
 check(how == WPE_TOOLWIRE_READ_BAD, "a call that is not whole is refused", what);
 check(c.tool == NULL && c.arg == NULL && c.body == NULL, "a refusal holds no text", what);
 check(strstr(why, word) != NULL, "the reason names the cause", what);
 check(strstr(why, "Nothing was run") != NULL, "the reason says nothing was run", what);
}

/** accepted - The call is read, and its argument and body are as given. */
static void accepted(const char *tool, const char *args, const char *arg, const char *body,
                     const char *what)
{
 WpeToolCall c;
 char why[400];
 enum wpe_toolwire_read how = read_args(tool, args, &c, why);
 check(how == WPE_TOOLWIRE_READ_OK, "a whole call is read", what);
 if (how != WPE_TOOLWIRE_READ_OK) return;
 check(c.tool && !strcmp(c.tool, tool), "the name is kept", what);
 check(c.arg && !strcmp(c.arg, arg), "the argument is what the text form takes", what);
 if (body) check(c.body && !strcmp(c.body, body), "the body is kept whole", what);
 else check(c.body == NULL, "no body", what);
 check(c.id == NULL, "a call read from arguments has no id yet", what);
 wpe_toolcall_free(&c);
}

/** test_tools_array_from_the_table - One function per tool, each with its schema. */
static void test_tools_array_from_the_table(void)
{
 struct json_object *arr = wpe_toolwire_tools_array();
 size_t i, n, k;
 const WpeToolSpec *t = wpe_toolwire_table(&n);
 check(arr && json_object_get_type(arr) == json_type_array, "an array", "");
 if (!arr) return;
 check(json_object_array_length(arr) == n, "one entry per tool", "");
 for (i = 0; i < json_object_array_length(arr) && i < n; i++) {
  struct json_object *e = json_object_array_get_idx(arr, i), *ty, *fn, *name, *par, *props, *req;
  check(json_object_object_get_ex(e, "type", &ty) && !strcmp(json_object_get_string(ty), "function"),
        "type function", t[i].name);
  check(json_object_object_get_ex(e, "function", &fn), "a function", t[i].name);
  if (!fn) continue;
  check(json_object_object_get_ex(fn, "name", &name) && !strcmp(json_object_get_string(name), t[i].name),
        "the name of the table", t[i].name);
  check(json_object_object_get_ex(fn, "parameters", &par), "parameters", t[i].name);
  check(par && json_object_object_get_ex(par, "properties", &props), "properties", t[i].name);
  check(par && json_object_object_get_ex(par, "required", &req) &&
        (int)json_object_array_length(req) == t[i].nfields, "every field required", t[i].name);
  for (k = 0; props && k < (size_t)t[i].nfields; k++) {
   struct json_object *p, *pt;
   check(json_object_object_get_ex(props, t[i].field[k].name, &p), "the field is there", t[i].name);
   check(p && json_object_object_get_ex(p, "type", &pt) && !strcmp(json_object_get_string(pt), "string"),
         "every field is a string", t[i].name);
  }
 }
 json_object_put(arr);
}

/** test_the_text_list_and_the_schema_name_the_same_tools - The table is the one list. */
static void test_the_text_list_and_the_schema_name_the_same_tools(void)
{
 struct json_object *arr = wpe_toolwire_tools_array();
 size_t i, j, n;
 const WpeToolSpec *t = wpe_toolwire_table(&n);
 for (i = 0; i < n; i++) {
  int seen = 0;
  for (j = 0; arr && j < json_object_array_length(arr); j++) {
   struct json_object *fn, *name;
   json_object_object_get_ex(json_object_array_get_idx(arr, j), "function", &fn);
   json_object_object_get_ex(fn, "name", &name);
   if (!strcmp(json_object_get_string(name), t[i].name)) seen++;
  }
  check(seen == 1, "each tool of the table is in the schema once", t[i].name);
  check(wpe_toolwire_find(t[i].name) == t + i, "find gives the row", t[i].name);
  check(t[i].nfields >= 1 && t[i].nfields <= WPE_TOOLWIRE_FIELDS_MAX, "one or two fields", t[i].name);
 }
 check(wpe_toolwire_find("nothing") == NULL, "a name that is no tool", "");
 json_object_put(arr);
}

/** chunk - A chunk's "delta" with one piece of a call at @index. */
static struct json_object *chunk(int index, const char *id, const char *name, const char *args)
{
 struct json_object *d = json_object_new_object(), *arr = json_object_new_array();
 struct json_object *el = json_object_new_object(), *fn = json_object_new_object();
 json_object_object_add(el, "index", json_object_new_int(index));
 if (id) json_object_object_add(el, "id", json_object_new_string(id));
 if (name) json_object_object_add(fn, "name", json_object_new_string(name));
 if (args) json_object_object_add(fn, "arguments", json_object_new_string(args));
 json_object_object_add(el, "function", fn);
 json_object_array_add(arr, el);
 json_object_object_add(d, "tool_calls", arr);
 return d;
}

/** feed - Give one chunk to the stream and drop it. */
static void feed(WpeToolStream *ws, struct json_object *d)
{
 check(wpe_toolwire_stream_delta(ws, d) == 1, "a chunk with a piece of a call", "");
 json_object_put(d);
}

/** test_arguments_in_pieces_are_joined_by_index - One byte at a time, two calls interleaved. */
static void test_arguments_in_pieces_are_joined_by_index(void)
{
 static const char first[] = "{\"path\":\"TASK.md\"}";
 static const char second[] = "{\"pattern\":\"foo bar\"}";
 WpeToolStream ws;
 WpeToolCall c;
 char why[400], one[2] = { 0, 0 };
 size_t i;
 int extra;
 memset(&ws, 0, sizeof ws);
 feed(&ws, chunk(0, "call_a", "read_file", ""));
 feed(&ws, chunk(1, "call_b", "grep", ""));
 for (i = 0; i < strlen(first) || i < strlen(second); i++) {
  if (i < strlen(first)) { one[0] = first[i]; feed(&ws, chunk(0, NULL, NULL, one)); }
  if (i < strlen(second)) { one[0] = second[i]; feed(&ws, chunk(1, NULL, NULL, one)); }
 }
 check(wpe_toolwire_stream_any(&ws), "a call was seen", "");
 check(wpe_toolwire_stream_take(&ws, &c, &extra, why, sizeof why) == WPE_TOOLWIRE_READ_OK,
       "the first call is read", why);
 check(extra == 1, "one more call was sent", "");
 check(c.tool && !strcmp(c.tool, "read_file"), "its name", "");
 check(c.arg && !strcmp(c.arg, "TASK.md"), "its argument is whole", c.arg);
 check(c.id && !strcmp(c.id, "call_a"), "its id is kept", "");
 wpe_toolcall_free(&c);
 wpe_toolwire_stream_free(&ws);

 memset(&ws, 0, sizeof ws);
 check(wpe_toolwire_stream_take(&ws, &c, &extra, why, sizeof why) == WPE_TOOLWIRE_NO_CALL,
       "an answer with no call", "");
 check(!wpe_toolwire_stream_any(&ws), "none seen", "");
 feed(&ws, chunk(0, "x", "read_file", "{\"path\":\"a\""));
 check(wpe_toolwire_stream_take(&ws, &c, &extra, why, sizeof why) == WPE_TOOLWIRE_READ_BAD,
       "a call cut inside its arguments is refused", why);
 wpe_toolwire_stream_free(&ws);
}

/** test_an_index_that_would_overflow_is_ignored - No call is counted for it. */
static void test_an_index_that_would_overflow_is_ignored(void)
{
 WpeToolStream ws;
 WpeNativeCall n;
 struct json_object *d = chunk(2147483647, "x", "list_dir", "{}");

 memset(&ws, 0, sizeof ws);
 wpe_toolwire_stream_delta(&ws, d);
 json_object_put(d);
 check(ws.seen == 0, "an index of two billion counts no call", "");
 check(!wpe_toolwire_stream_any(&ws), "the answer holds no call", "");
 d = chunk(WPE_TOOLWIRE_CALLS_MAX + 3, "y", "list_dir", "{}");
 wpe_toolwire_stream_delta(&ws, d);
 json_object_put(d);
 wpe_toolwire_stream_result(&ws, &n);
 check(n.how == WPE_NATIVE_BAD, "an index past the kept calls leaves the first one unread", "");
 wpe_native_call_free(&n);
 wpe_toolwire_stream_free(&ws);
}

/** test_a_call_that_is_not_run_is_sent_back_as_an_empty_object - Whatever it said. */
static void test_a_call_that_is_not_run_is_sent_back_as_an_empty_object(void)
{
 WpeToolStream ws;
 WpeNativeCall n;
 struct json_object *d = chunk(0, "c", "no_such_tool", "{\"a\":\"a long text that is valid json\"}");

 memset(&ws, 0, sizeof ws);
 wpe_toolwire_stream_delta(&ws, d);
 json_object_put(d);
 wpe_toolwire_stream_result(&ws, &n);
 check(n.how == WPE_NATIVE_BAD, "a tool that does not exist", "");
 check(n.sent_args && !strcmp(n.sent_args, "{}"), "its arguments go back as an empty object", n.sent_args);
 wpe_native_call_free(&n);
 wpe_toolwire_stream_free(&ws);
}

/** test_arguments_are_read_strictly - Half an object, two, a number for a path, ... */
static void test_arguments_are_read_strictly(void)
{
 accepted("read_file", "{\"path\":\"TASK.md\"}", "TASK.md", NULL, "a plain read");
 accepted("read_file", "{\"path\":\"a.c:1-20\"}  \n", "a.c:1-20", NULL, "blanks after the object");
 accepted("grep_in", "{\"path\":\"src\",\"pattern\":\"two words\"}", "src two words", NULL,
          "two fields join with a blank");
 accepted("run_command", "{\"command\":\"echo a\\necho b\"}", "echo a\necho b", NULL,
          "a command may take two lines");
 accepted("write_file", "{\"path\":\"f.txt\",\"content\":\"a\\n@@END\\nb\\n\"}", "f.txt",
          "a\n@@END\nb\n", "a marker line is text of a file");
 accepted("apply_patch", "{\"path\":\"f.c\",\"patch\":\"<<<<<<< SEARCH\\nx\\n=======\\n@@END\\n>>>>>>> REPLACE\\n\"}",
          "f.c", "<<<<<<< SEARCH\nx\n=======\n@@END\n>>>>>>> REPLACE\n", "a marker line is text of a patch");
 accepted("plan", "{\"tasks\":\"one\\ntwo\"}", "", "one\ntwo\n", "a plan is a body, ended by a line break as a write is");

 refused("read_file", "{\"path\":\"a\"", "not one whole JSON object", "half an object");
 refused("read_file", "{\"path\":\"a\"}{\"path\":\"b\"}", "not one whole JSON object", "two objects");
 refused("read_file", "{\"path\":\"a\"} and then", "not one whole JSON object", "text after the object");
 refused("read_file", "[\"a\"]", "not one whole JSON object", "an array");
 refused("read_file", "", "not one whole JSON object", "no text");
 refused("read_file", "{\"path\":5}", "must be a string", "a number for a path");
 refused("read_file", "{\"path\":null}", "must be a string", "a null for a path");
 refused("read_file", "{}", "needs the field path", "a missing field");
 refused("read_file", "{\"path\":\"a\",\"extra\":\"b\"}", "no field extra", "a field not of the table");
 refused("read_file", "{\"path\":\"a\\u0000b\"}", "NUL", "a NUL in a path");
 refused("read_file", "{\"path\":\"a\\nb\"}", "one line", "a line break in a path");
 refused("read_file", "{\"path\":\"a\\rb\"}", "one line", "a carriage return in a path");
 refused("grep_in", "{\"path\":\"a b\",\"pattern\":\"x\"}", "one word", "a blank in a path of grep_in");
 refused("grep_in", "{\"path\":\"a\",\"pattern\":\"x\\ny\"}", "one line", "a line break in a pattern");
 refused("write_file", "{\"path\":\"a\\nb\",\"content\":\"x\"}", "one line", "a line break in a path to write");
 refused("write_file", "{\"path\":\"a\",\"content\":3}", "must be a string", "a number for content");
 refused("write_file", "{\"path\":\"a\"}", "needs the field content", "no content");
 refused("run_command", "{\"command\":\"x\\u0000y\"}", "NUL", "a NUL in a command");
 refused("run_commandx", "{\"command\":\"x\"}", "no tool named", "a tool that does not exist");
 refused("read_file\n", "{}", "no tool named", "a name with a line break");
}

/** test_the_history_holds_the_call_and_its_result - The messages a request carries. */
static void test_the_history_holds_the_call_and_its_result(void)
{
 struct json_object *a = wpe_toolwire_assistant_json("", "call_a", "read_file", "{\"path\":\"a\"}");
 struct json_object *r = wpe_toolwire_result_json("call_a", "1: x");
 struct json_object *calls, *c0, *id, *fn, *args, *tid, *role;
 check(a && json_object_object_get_ex(a, "tool_calls", &calls) && json_object_array_length(calls) == 1,
       "the message holds one call", "");
 c0 = json_object_array_get_idx(calls, 0);
 check(json_object_object_get_ex(c0, "id", &id) && !strcmp(json_object_get_string(id), "call_a"), "its id", "");
 check(json_object_object_get_ex(c0, "function", &fn) && json_object_object_get_ex(fn, "arguments", &args) &&
       !strcmp(json_object_get_string(args), "{\"path\":\"a\"}"), "its arguments, as sent", "");
 check(json_object_object_get_ex(r, "role", &role) && !strcmp(json_object_get_string(role), "tool"), "role tool", "");
 check(json_object_object_get_ex(r, "tool_call_id", &tid) && !strcmp(json_object_get_string(tid), "call_a"),
       "the result carries the id", "");
 json_object_put(a);
 json_object_put(r);
}

int main(void)
{
 test_tools_array_from_the_table();
 test_the_text_list_and_the_schema_name_the_same_tools();
 test_arguments_in_pieces_are_joined_by_index();
 test_arguments_are_read_strictly();
 test_an_index_that_would_overflow_is_ignored();
 test_a_call_that_is_not_run_is_sent_back_as_an_empty_object();
 test_the_history_holds_the_call_and_its_result();
 if (fail) {
  printf("%d failure(s)\n", fail);
  return 1;
 }
 printf("test_ai_toolwire: ok\n");
 return 0;
}
