/* we_ai_toolwire.h -- the tools as the servers' JSON names them.
 *
 * The one table of the agent's tools: each has a name, the words the model
 * reads, and one or two string fields.  From it the editor writes the
 * "tools" array of a request, reads the arguments of a call the server sent
 * (strictly: the whole text, an object, only the fields of the table, each a
 * string) and joins the pieces of a call that arrive in a stream.  Nothing
 * else in the editor reads or writes the keys of a tool call on the wire.
 *
 * json-c and libc only, so a unit test builds it alone.
 */
#ifndef WE_AI_TOOLWIRE_H
#define WE_AI_TOOLWIRE_H

#include <stddef.h>
#include <json-c/json.h>

#include "we_ai_toolcall.h"

/* What a field of a tool is, for the text form's one line and its body. */
enum wpe_toolwire_role {
  WPE_TOOLWIRE_ARG,      /* the argument of the line: no line break         */
  WPE_TOOLWIRE_WORD,     /* a word of it (a path before a pattern): no
                            line break and no blank                         */
  WPE_TOOLWIRE_TAIL,     /* the rest of the argument, after a blank         */
  WPE_TOOLWIRE_COMMAND,  /* a shell command: it may take several lines      */
  WPE_TOOLWIRE_BODY      /* the body: a file, a patch, a checklist          */
};

typedef struct {
  const char            *name;   /* "path"                                  */
  const char            *what;   /* what it holds, for the model            */
  enum wpe_toolwire_role role;
} WpeToolField;

#define WPE_TOOLWIRE_FIELDS_MAX 2

typedef struct {
  const char   *name;        /* "read_file": the name of the text form too   */
  const char   *words;       /* what the tool does, for the model            */
  int           nfields;     /* 1 or 2                                       */
  WpeToolField  field[WPE_TOOLWIRE_FIELDS_MAX];
} WpeToolSpec;

/** wpe_toolwire_table - The tools: @n receives how many. */
const WpeToolSpec *wpe_toolwire_table(size_t *n);

/** wpe_toolwire_find - The tool named @name, NULL when there is none. */
const WpeToolSpec *wpe_toolwire_find(const char *name);

/**
 * wpe_toolwire_tools_array - The "tools" array of a request for the OpenAI
 * shape, one function with a schema per tool of the table.
 * Return: a new json array (the caller puts it), NULL out of memory.
 */
struct json_object *wpe_toolwire_tools_array(void);

/** What reading the arguments of a call came to. */
enum wpe_toolwire_read {
  WPE_TOOLWIRE_READ_OK = 0,   /* the call is made                          */
  WPE_TOOLWIRE_READ_BAD,      /* no tool of the table, or arguments that
                                 are not what the table says: @why says
                                 which, in the words the model reads       */
  WPE_TOOLWIRE_READ_NO_MEMORY
};

/**
 * wpe_toolwire_read_call - Make a call from a tool name and its arguments.
 * @name: the tool; @args: the arguments, the JSON text the server sent;
 * @call: receives the call (its id is left NULL); @why: receives the reason
 * for a refusal, @whyn its room.
 *
 * Strict: the whole text must be one JSON object, with exactly the fields of
 * the tool's table row, each a string; a NUL anywhere is refused, and so is a
 * line break in every field but a command and the body fields.  Nothing is
 * run from a text the model did not send whole.
 * Return: a WPE_TOOLWIRE_READ_*.
 */
enum wpe_toolwire_read wpe_toolwire_read_call(const char *name, const char *args,
                                              WpeToolCall *call, char *why, size_t whyn);

/* The most calls one answer is read for: the rest are counted, not kept. */
#define WPE_TOOLWIRE_CALLS_MAX 8

/* The calls of one streamed answer, joined from their pieces. */
typedef struct {
  char  *id[WPE_TOOLWIRE_CALLS_MAX];
  char  *name[WPE_TOOLWIRE_CALLS_MAX];
  char  *args[WPE_TOOLWIRE_CALLS_MAX];
  size_t args_len[WPE_TOOLWIRE_CALLS_MAX];
  size_t args_cap[WPE_TOOLWIRE_CALLS_MAX];
  int    seen;              /* the highest index seen, plus one              */
  int    lost;              /* a piece that could not be kept (memory)       */
} WpeToolStream;

/** wpe_toolwire_stream_free - Give back what a stream holds. */
void wpe_toolwire_stream_free(WpeToolStream *ws);

/**
 * wpe_toolwire_stream_delta - Take the "tool_calls" of one streamed chunk.
 * @ws: the calls so far; @delta: the chunk's "delta" object.
 *
 * Pieces are joined by their index: the id and the name come once, the
 * arguments in pieces of any size.
 * Return: 1 when the chunk carried a piece of a call, else 0.
 */
int wpe_toolwire_stream_delta(WpeToolStream *ws, struct json_object *delta);

/**
 * wpe_toolwire_stream_take - The first call of the answer, read, and how many
 * more there were.
 * @ws: the answer's calls; @call: receives the first; @extra: receives the
 * number of the others; @why/@whyn: the reason for a refusal.
 * Return: WPE_TOOLWIRE_READ_OK, _BAD for a call that cannot be read, or the
 * count of calls is zero (-1).
 */
#define WPE_TOOLWIRE_NO_CALL WPE_NATIVE_NO_CALL
int wpe_toolwire_stream_take(const WpeToolStream *ws, WpeToolCall *call, int *extra,
                             char *why, size_t whyn);

/** wpe_toolwire_stream_any - Did the answer carry a call at all? */
int wpe_toolwire_stream_any(const WpeToolStream *ws);

/** wpe_toolwire_reason_is_call - Is @word (compared without case) a word a server ends a reply with when the
 *  reply is the model's call (tool_calls, function_call, tool_use)?  Return: 1 when it is. */
int wpe_toolwire_reason_is_call(const char *word);

/**
 * wpe_toolwire_stream_result - Take the first call of the answer out of its
 * stream.
 * @ws: the answer's calls; @out: receives the call, what is wrong with it,
 * and the id, name and arguments as sent for the history.
 *
 * A call that cannot be read still has its id, so the history can answer it;
 * its arguments go into the history as sent when they are a JSON object and
 * as {} when they are not, which a strict server would refuse.
 */
void wpe_toolwire_stream_result(const WpeToolStream *ws, WpeNativeCall *out);

/**
 * wpe_toolwire_assistant_json - The message that holds a call, as the history
 * of a request writes it.
 * @id, @name, @args: the call as the server sent it; @content: the words
 * that came with it (may be empty).
 * Return: a new json object, NULL out of memory.
 */
struct json_object *wpe_toolwire_assistant_json(const char *content, const char *id,
                                                const char *name, const char *args);

/**
 * wpe_toolwire_result_json - The message that answers a call.
 * @id: the call's id; @content: the result.
 * Return: a new json object, NULL out of memory.
 */
struct json_object *wpe_toolwire_result_json(const char *id, const char *content);

#endif
