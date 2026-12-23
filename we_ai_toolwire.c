/* we_ai_toolwire.c -- the tools as the servers' JSON names them.
 *
 * See we_ai_toolwire.h.  The rule kept here: a call the model made through
 * the server's "tool_calls" is read as a whole, strictly, or it is not read.
 * Half an object, two objects, text after the object, a number where a path
 * should be, a field that is not in the table, a NUL, or a line break where
 * a line is wanted: none of them is run.  The model is told which, in words.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "we_ai_toolwire.h"

#define TW_MIN_PIECE 64
/* The highest call index of a stream that is read: far more than a server sends, far below an
   overflow of the count that follows it. */
#define TW_INDEX_MAX 65536
#define TW_NO_ARGS "{}"
#define TW_NO_ID   "call_0"
#define TW_NO_NAME "unknown"
#define TW_NAME_SHOWN 40

/* The tools of the agent: the words and the fields the model reads, and what
   each field becomes in the call. */
static const WpeToolSpec tw_table[] = {
 { "plan", "For a multi-step task: show the user the steps before you act. One task per line.",
   1, { { "tasks", "the steps, one per line", WPE_TOOLWIRE_BODY } } },
 { "step_done", "Mark a planned step complete as you finish it.",
   1, { { "task", "the step", WPE_TOOLWIRE_ARG } } },
 { "list_dir", "List a folder.",
   1, { { "path", "the folder", WPE_TOOLWIRE_ARG } } },
 { "read_file", "Read a file: 200 numbered lines. path:201-260 gives lines 201 to 260.",
   1, { { "path", "the file, or file:from-to", WPE_TOOLWIRE_ARG } } },
 { "read_files", "Read several small files in one turn.",
   1, { { "paths", "the paths, separated by blanks", WPE_TOOLWIRE_ARG } } },
 { "grep", "Search the workspace: the first 80 matching lines.",
   1, { { "pattern", "what to look for", WPE_TOOLWIRE_ARG } } },
 { "grep_in", "Search one file or folder.",
   2, { { "path", "the file or folder", WPE_TOOLWIRE_WORD },
        { "pattern", "what to look for", WPE_TOOLWIRE_TAIL } } },
 { "read_result", "Read the part of a cut result: its note names the number.",
   1, { { "ref", "n or n:from-to", WPE_TOOLWIRE_ARG } } },
 { "glob", "Find files by name across the tree, for example *.c.",
   1, { { "pattern", "the name pattern", WPE_TOOLWIRE_ARG } } },
 { "run_command", "Run a shell command. Start it with [git] when it is git work that must write the repository.",
   1, { { "command", "the shell command", WPE_TOOLWIRE_COMMAND } } },
 { "web_search", "Search the web; returns result links to read with web_fetch.",
   1, { { "query", "the query", WPE_TOOLWIRE_ARG } } },
 { "web_fetch", "Read a web page.",
   1, { { "url", "the http or https address", WPE_TOOLWIRE_ARG } } },
 { "write_file", "Write a new file, or rewrite one whole.",
   2, { { "path", "the file", WPE_TOOLWIRE_ARG },
        { "content", "the whole new content", WPE_TOOLWIRE_BODY } } },
 { "apply_patch", "Change an existing file with SEARCH/REPLACE blocks.",
   2, { { "path", "the file", WPE_TOOLWIRE_ARG },
        { "patch", "one or more blocks: <<<<<<< SEARCH, the exact lines, =======, the new lines, >>>>>>> REPLACE",
          WPE_TOOLWIRE_BODY } } }
};

const WpeToolSpec *wpe_toolwire_table(size_t *n)
{
 *n = sizeof tw_table / sizeof tw_table[0];
 return tw_table;
}

const WpeToolSpec *wpe_toolwire_find(const char *name)
{
 size_t i, n;
 const WpeToolSpec *t = wpe_toolwire_table(&n);
 for (i = 0; i < n; i++)
  if (!strcmp(t[i].name, name)) return t + i;
 return NULL;
}

/**
 * tw_string_prop - The JSON object of a string field of a schema.
 * @what: the words for the model.  Return: a new object.
 */
static struct json_object *tw_string_prop(const char *what)
{
 struct json_object *p = json_object_new_object();
 json_object_object_add(p, "type", json_object_new_string("string"));
 json_object_object_add(p, "description", json_object_new_string(what));
 return p;
}

/**
 * tw_parameters - The schema of a tool's arguments: an object of strings.
 * @t: the tool.  Return: a new object.
 */
static struct json_object *tw_parameters(const WpeToolSpec *t)
{
 struct json_object *o = json_object_new_object();
 struct json_object *props = json_object_new_object();
 struct json_object *req = json_object_new_array();
 int i;
 for (i = 0; i < t->nfields; i++) {
  json_object_object_add(props, t->field[i].name, tw_string_prop(t->field[i].what));
  json_object_array_add(req, json_object_new_string(t->field[i].name));
 }
 json_object_object_add(o, "type", json_object_new_string("object"));
 json_object_object_add(o, "properties", props);
 json_object_object_add(o, "required", req);
 return o;
}

/**
 * tw_function - One entry of the "tools" array: a function with its schema.
 * @t: the tool.  Return: a new object.
 */
static struct json_object *tw_function(const WpeToolSpec *t)
{
 struct json_object *entry = json_object_new_object();
 struct json_object *fn = json_object_new_object();
 json_object_object_add(fn, "name", json_object_new_string(t->name));
 json_object_object_add(fn, "description", json_object_new_string(t->words));
 json_object_object_add(fn, "parameters", tw_parameters(t));
 json_object_object_add(entry, "type", json_object_new_string("function"));
 json_object_object_add(entry, "function", fn);
 return entry;
}

struct json_object *wpe_toolwire_tools_array(void)
{
 struct json_object *arr = json_object_new_array();
 size_t i, n;
 const WpeToolSpec *t = wpe_toolwire_table(&n);
 if (!arr) return NULL;
 for (i = 0; i < n; i++)
  json_object_array_add(arr, tw_function(t + i));
 return arr;
}

size_t wpe_toolwire_tools_bytes(void)
{
 struct json_object *arr = wpe_toolwire_tools_array();
 size_t n = 0;
 if (!arr) return 0;
 n = strlen(json_object_to_json_string_ext(arr, JSON_C_TO_STRING_PLAIN));
 json_object_put(arr);
 return n;
}

/**
 * tw_shown - A name a model sent, safe to put in a sentence the model and the
 * user read: printable bytes only, cut short.
 * @name: what was sent.
 * Return: a copy in memory of its own (free it), "" when memory ran out.
 */
static char *tw_shown(const char *name)
{
 size_t i, len = strlen(name);
 char *out;
 if (len > TW_NAME_SHOWN) len = TW_NAME_SHOWN;
 out = malloc(len + 1);
 if (!out) return NULL;
 for (i = 0; i < len; i++)
  out[i] = (name[i] >= ' ' && name[i] < 0x7f) ? name[i] : '?';
 out[len] = '\0';
 return out;
}

/**
 * tw_tool_names - The names of the tools as one list, for the sentence that
 * answers a name that is none of them.
 * Return: the list in memory of its own (free it), NULL out of memory.
 */
static char *tw_tool_names(void)
{
 size_t i, count;
 const WpeToolSpec *t = wpe_toolwire_table(&count);
 WpeFmtText text;
 wpe_fmt_begin_heap(&text);
 for (i = 0; i < count; i++)
  wpe_fmt_add(&text, "%s%s", i ? ", " : "", t[i].name);
 return wpe_fmt_end_heap(&text, NULL);
}

/**
 * tw_say - Write the reason a call is refused.
 * @why/@whyn: where; @fmt: the sentence.
 */
static void tw_say(char *why, size_t whyn, const char *fmt, const char *a, const char *b)
{
 if (!why || !whyn) return;
 (void) wpe_fmt_shown(why, whyn, fmt, a, b);
}

/**
 * tw_parse - Read @text as one JSON object, all of it.
 * @text: the arguments the server sent.
 * Return: the object, or NULL when the text is no JSON, is cut, has anything
 * but blanks after the object, or is not an object.
 */
static struct json_object *tw_parse(const char *text)
{
 struct json_tokener *tok = json_tokener_new();
 struct json_object *o;
 size_t len = strlen(text), at;
 if (!tok) return NULL;
 json_tokener_set_flags(tok, JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
 o = json_tokener_parse_ex(tok, text, (int)len);
 at = (size_t)tok->char_offset;
 if (json_tokener_get_error(tok) != json_tokener_success) {
  json_object_put(o);
  json_tokener_free(tok);
  return NULL;
 }
 json_tokener_free(tok);
 while (at < len && (text[at] == ' ' || text[at] == '\n' || text[at] == '\t' || text[at] == '\r')) at++;
 if (at < len || !o || json_object_get_type(o) != json_type_object) {
  json_object_put(o);
  return NULL;
 }
 return o;
}

/**
 * tw_field_text - The text of a field, when it is a string of the table.
 * @o: the object; @f: the field of the table; @t: the tool; @why: the reason.
 * Return: the string, NULL with a reason when it is missing or not a string.
 */
static const char *tw_field_text(struct json_object *o, const WpeToolField *f,
                                 const WpeToolSpec *t, char *why, size_t whyn)
{
 struct json_object *v;
 if (!json_object_object_get_ex(o, f->name, &v)) {
  tw_say(why, whyn, "TOOL ERROR: %s needs the field %s, and it is not there. Nothing was run.", t->name, f->name);
  return NULL;
 }
 if (json_object_get_type(v) != json_type_string) {
  tw_say(why, whyn, "TOOL ERROR: the field %s of %s must be a string. Nothing was run.", f->name, t->name);
  return NULL;
 }
 if ((size_t)json_object_get_string_len(v) != strlen(json_object_get_string(v))) {
  tw_say(why, whyn, "TOOL ERROR: the field %s of %s holds a NUL byte. Nothing was run.", f->name, t->name);
  return NULL;
 }
 return json_object_get_string(v);
}

/**
 * tw_shape_ok - Does a field's text have the shape its role asks for?
 * @f: the field; @t: the tool; @text: its text; @why: the reason.
 * Return: 1 when it has, else 0 with a reason.
 */
static int tw_shape_ok(const WpeToolField *f, const WpeToolSpec *t, const char *text,
                       char *why, size_t whyn)
{
 int lines_ok = f->role == WPE_TOOLWIRE_COMMAND || f->role == WPE_TOOLWIRE_BODY;
 if (!lines_ok && (strchr(text, '\n') || strchr(text, '\r'))) {
  tw_say(why, whyn, "TOOL ERROR: the field %s of %s must be one line. Nothing was run.", f->name, t->name);
  return 0;
 }
 if (f->role == WPE_TOOLWIRE_WORD && (strchr(text, ' ') || strchr(text, '\t'))) {
  tw_say(why, whyn, "TOOL ERROR: the field %s of %s must be one word, with no blank. Nothing was run.", f->name, t->name);
  return 0;
 }
 return 1;
}

/**
 * tw_only_the_table - Is every key of the object a field of the tool?
 * @o: the arguments; @t: the tool; @why: the reason.
 * Return: 1 when it is, else 0 with a reason that names the key.
 */
static int tw_only_the_table(struct json_object *o, const WpeToolSpec *t, char *why, size_t whyn)
{
 struct json_object_iter it;
 int i, known;
 json_object_object_foreachC(o, it) {
  known = 0;
  for (i = 0; i < t->nfields; i++)
   if (!strcmp(it.key, t->field[i].name)) known = 1;
  if (!known) {
   char *shown = tw_shown(it.key);
   tw_say(why, whyn, "TOOL ERROR: %s has no field %s. Nothing was run.", t->name, shown ? shown : "");
   free(shown);
   return 0;
  }
 }
 return 1;
}

/**
 * tw_join - Make "<first> <second>" in memory of its own.
 * Return: the text, NULL out of memory.
 */
static char *tw_join(const char *first, const char *second)
{
 size_t a = strlen(first), b = strlen(second);
 char *s = malloc(a + 1 + b + 1);
 if (!s) return NULL;
 memcpy(s, first, a);
 s[a] = ' ';
 memcpy(s + a + 1, second, b + 1);
 return s;
}

/**
 * tw_body_with_last_newline - A copy of a call's body that ends with a line break.
 * @text: the body as the server sent it.
 *
 * What the user gets: a file or a patch written by a native call is the same one the TOOL line
 * writes, where every line of the body, the last included, ends with its newline; a model that
 * sends "hello" and not "hello\n" does not leave a file with no final newline.  An empty body
 * stays empty.
 * Return: the text in memory of its own, NULL out of memory.
 */
static char *tw_body_with_last_newline(const char *text)
{
 size_t n = strlen(text);
 char *copy = malloc(n + 2);
 if (!copy) return NULL;
 memcpy(copy, text, n);
 if (n > 0 && text[n - 1] != '\n') copy[n++] = '\n';
 copy[n] = '\0';
 return copy;
}

/**
 * tw_put_field - Put one field's text into the call it belongs to.
 * @call: the call; @f: the field; @text: its text.
 * Return: 1 on success, 0 out of memory.
 */
static int tw_put_field(WpeToolCall *call, const WpeToolField *f, const char *text)
{
 char *joined;
 if (f->role == WPE_TOOLWIRE_BODY) {
  call->body = tw_body_with_last_newline(text);
  return call->body != NULL;
 }
 if (f->role == WPE_TOOLWIRE_TAIL) {
  joined = tw_join(call->arg ? call->arg : "", text);
  free(call->arg);
  call->arg = joined;
  return joined != NULL;
 }
 call->arg = strdup(text);
 return call->arg != NULL;
}

/**
 * tw_fill_call - Fill a call from the fields of an object that fits the table.
 * @o: the arguments; @t: the tool; @call: receives the call.
 * Return: a WPE_TOOLWIRE_READ_*.
 */
static enum wpe_toolwire_read tw_fill_call(struct json_object *o, const WpeToolSpec *t,
                                           WpeToolCall *call, char *why, size_t whyn)
{
 int i;
 const char *text;
 if (!tw_only_the_table(o, t, why, whyn)) return WPE_TOOLWIRE_READ_BAD;
 for (i = 0; i < t->nfields; i++) {
  text = tw_field_text(o, &t->field[i], t, why, whyn);
  if (!text) return WPE_TOOLWIRE_READ_BAD;
  if (!tw_shape_ok(&t->field[i], t, text, why, whyn)) return WPE_TOOLWIRE_READ_BAD;
  if (!tw_put_field(call, &t->field[i], text)) return WPE_TOOLWIRE_READ_NO_MEMORY;
 }
 if (!call->arg) call->arg = strdup("");
 if (!call->arg) return WPE_TOOLWIRE_READ_NO_MEMORY;
 return WPE_TOOLWIRE_READ_OK;
}

enum wpe_toolwire_read wpe_toolwire_read_call(const char *name, const char *args,
                                              WpeToolCall *call, char *why, size_t whyn)
{
 const WpeToolSpec *t = wpe_toolwire_find(name);
 struct json_object *o;
 enum wpe_toolwire_read how;
 memset(call, 0, sizeof *call);
 if (!t) {
  char *shown = tw_shown(name), *names = tw_tool_names();
  if (why && whyn)
   (void) wpe_fmt_shown(why, whyn, "TOOL ERROR: there is no tool named \"%s\". The tools are: %s. Nothing was run.",
                        shown ? shown : "", names ? names : "");
  free(shown);
  free(names);
  return WPE_TOOLWIRE_READ_BAD;
 }
 o = tw_parse(args);
 if (!o) {
  tw_say(why, whyn, "TOOL ERROR: the arguments of %s are not one whole JSON object. Nothing was run.%s", t->name, "");
  return WPE_TOOLWIRE_READ_BAD;
 }
 call->tool = strdup(t->name);
 how = call->tool ? tw_fill_call(o, t, call, why, whyn) : WPE_TOOLWIRE_READ_NO_MEMORY;
 json_object_put(o);
 if (how != WPE_TOOLWIRE_READ_OK) wpe_toolcall_free(call);
 return how;
}

/* ---- the pieces of a call in a stream ---- */

void wpe_toolwire_stream_free(WpeToolStream *ws)
{
 int i;
 for (i = 0; i < WPE_TOOLWIRE_CALLS_MAX; i++) {
  free(ws->id[i]);
  free(ws->name[i]);
  free(ws->args[i]);
 }
 memset(ws, 0, sizeof *ws);
}

/**
 * tw_keep_text - Keep a text the first time it comes (an id, a name).
 * @slot: where it goes; @text: what came.
 */
static void tw_keep_text(char **slot, const char *text)
{
 if (*slot || !text || !text[0]) return;
 *slot = strdup(text);
}

/**
 * tw_append_args - Add a piece of arguments to the call at @at.
 * @ws: the stream; @at: the call's index; @piece: the bytes that came.
 */
static void tw_append_args(WpeToolStream *ws, int at, const char *piece)
{
 size_t add = strlen(piece), need = ws->args_len[at] + add + 1;
 char *grown;
 if (need > ws->args_cap[at]) {
  size_t cap = ws->args_cap[at] ? ws->args_cap[at] : TW_MIN_PIECE;
  while (cap < need) cap *= 2;
  grown = realloc(ws->args[at], cap);
  if (!grown) { ws->lost = 1; return; }
  ws->args[at] = grown;
  ws->args_cap[at] = cap;
 }
 memcpy(ws->args[at] + ws->args_len[at], piece, add + 1);
 ws->args_len[at] += add;
}

/**
 * tw_take_piece - One element of a chunk's "tool_calls" array.
 * @ws: the stream; @el: the element.
 */
static void tw_take_piece(WpeToolStream *ws, struct json_object *el)
{
 struct json_object *idx, *id, *fn, *name, *args;
 int at = 0;
 if (json_object_object_get_ex(el, "index", &idx)) at = json_object_get_int(idx);
 if (at < 0 || at >= TW_INDEX_MAX) return;     /* an index no server means: counting it would overflow */
 if (at + 1 > ws->seen) ws->seen = at + 1;
 if (at >= WPE_TOOLWIRE_CALLS_MAX) return;
 if (json_object_object_get_ex(el, "id", &id))
  tw_keep_text(&ws->id[at], json_object_get_string(id));
 if (!json_object_object_get_ex(el, "function", &fn)) return;
 if (json_object_object_get_ex(fn, "name", &name))
  tw_keep_text(&ws->name[at], json_object_get_string(name));
 if (json_object_object_get_ex(fn, "arguments", &args) &&
     json_object_get_type(args) == json_type_string)
  tw_append_args(ws, at, json_object_get_string(args));
}

int wpe_toolwire_stream_delta(WpeToolStream *ws, struct json_object *delta)
{
 struct json_object *calls;
 size_t i, n;
 if (!json_object_object_get_ex(delta, "tool_calls", &calls)) return 0;
 if (json_object_get_type(calls) != json_type_array) return 0;
 n = json_object_array_length(calls);
 for (i = 0; i < n; i++)
  tw_take_piece(ws, json_object_array_get_idx(calls, i));
 return n > 0;
}

int wpe_toolwire_stream_any(const WpeToolStream *ws)
{
 return ws->seen > 0;
}

/* The words a server ends a reply with when the reply is the model's call: OpenAI's tool_calls, the older
   function_call, the claude backend's tool_use. */
static const char *const tw_call_reasons[] = { "tool_calls", "function_call", "tool_use" };

int wpe_toolwire_reason_is_call(const char *word)
{
 size_t i;

 for (i = 0; i < sizeof tw_call_reasons / sizeof tw_call_reasons[0]; i++)
  if (!strcasecmp(word, tw_call_reasons[i]))
   return 1;
 return 0;
}

int wpe_toolwire_stream_take(const WpeToolStream *ws, WpeToolCall *call, int *extra,
                             char *why, size_t whyn)
{
 enum wpe_toolwire_read how;
 memset(call, 0, sizeof *call);
 *extra = 0;
 if (ws->seen == 0) return WPE_TOOLWIRE_NO_CALL;
 *extra = ws->seen - 1;
 if (ws->lost) {
  tw_say(why, whyn, "TOOL ERROR: the editor had no memory for this call. Nothing was run.%s%s", "", "");
  return WPE_TOOLWIRE_READ_NO_MEMORY;
 }
 if (!ws->name[0]) {
  tw_say(why, whyn, "TOOL ERROR: the call has no tool name. Nothing was run.%s%s", "", "");
  return WPE_TOOLWIRE_READ_BAD;
 }
 how = wpe_toolwire_read_call(ws->name[0], ws->args[0] ? ws->args[0] : "", call, why, whyn);
 if (how == WPE_TOOLWIRE_READ_OK) {
  call->id = strdup(ws->id[0] ? ws->id[0] : TW_NO_ID);
  if (!call->id) {
   wpe_toolcall_free(call);
   return WPE_TOOLWIRE_READ_NO_MEMORY;
  }
 }
 return (int)how;
}

/**
 * tw_args_as_sent - The arguments for the history: as sent when they are one
 * JSON object, else "{}".
 * @args: what the server sent (may be NULL).
 * Return: a copy in memory of its own, NULL out of memory.
 */
static char *tw_args_as_sent(const char *args)
{
 struct json_object *o = args ? tw_parse(args) : NULL;
 char *copy = strdup(o ? args : "{}");
 json_object_put(o);
 return copy;
}

void wpe_toolwire_stream_result(const WpeToolStream *ws, WpeNativeCall *out)
{
 memset(out, 0, sizeof *out);
 out->how = wpe_toolwire_stream_take(ws, &out->call, &out->extra, out->why, sizeof out->why);
 if (out->how == WPE_TOOLWIRE_NO_CALL) return;
 out->sent_id = strdup(ws->id[0] ? ws->id[0] : TW_NO_ID);   /* a server that sent none: the history needs one */
 out->sent_name = strdup(ws->name[0] ? ws->name[0] : TW_NO_NAME);
 /* A call that was not run is sent back as an empty object: what it said is no history worth the
    bytes, and a refused call of any size must not grow the next request. */
 if (out->how == WPE_NATIVE_READ) out->sent_args = tw_args_as_sent(ws->args[0]);
 else out->sent_args = strdup(TW_NO_ARGS);
}

/* ---- the history of a request ---- */

struct json_object *wpe_toolwire_assistant_json(const char *content, const char *id,
                                                const char *name, const char *args)
{
 struct json_object *m = json_object_new_object();
 struct json_object *calls = json_object_new_array();
 struct json_object *call = json_object_new_object();
 struct json_object *fn = json_object_new_object();
 json_object_object_add(fn, "name", json_object_new_string(name));
 json_object_object_add(fn, "arguments", json_object_new_string(args));
 json_object_object_add(call, "id", json_object_new_string(id));
 json_object_object_add(call, "type", json_object_new_string("function"));
 json_object_object_add(call, "function", fn);
 json_object_array_add(calls, call);
 json_object_object_add(m, "role", json_object_new_string("assistant"));
 json_object_object_add(m, "content", json_object_new_string(content ? content : ""));
 json_object_object_add(m, "tool_calls", calls);
 return m;
}

struct json_object *wpe_toolwire_result_json(const char *id, const char *content)
{
 struct json_object *m = json_object_new_object();
 json_object_object_add(m, "role", json_object_new_string("tool"));
 json_object_object_add(m, "tool_call_id", json_object_new_string(id));
 json_object_object_add(m, "content", json_object_new_string(content));
 return m;
}
