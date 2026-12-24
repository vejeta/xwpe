/* we_ai_session.c -- what a saved assistant conversation may hold
   (see we_ai_session.h).  Plain C and json-c. */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include <json-c/json.h>

#include "we_ai_session.h"

/** The words a turn's role may have in the file, and how a role is spelled. */
#define SESSION_ROLE_USER      "user"
#define SESSION_ROLE_ASSISTANT "assistant"

/** The groups of an id and where the dashes stand: 8-4-4-4-12. */
#define SESSION_ID_DASH_1 8
#define SESSION_ID_DASH_2 13
#define SESSION_ID_DASH_3 18
#define SESSION_ID_DASH_4 23

/** wpe_ai_turn_role_name - The word a request carries for a turn's role. */
const char *wpe_ai_turn_role_name(wpe_ai_turn_role role)
{
 return role == WPE_AI_TURN_ASSISTANT ? SESSION_ROLE_ASSISTANT : SESSION_ROLE_USER;
}

/**
 * session_id_dash_at - Is a dash where an id has one?
 * @i: the position in the id.
 */
static int session_id_dash_at(size_t i)
{
 return i == SESSION_ID_DASH_1 || i == SESSION_ID_DASH_2 ||
        i == SESSION_ID_DASH_3 || i == SESSION_ID_DASH_4;
}

/**
 * wpe_ai_session_id_valid - Is this word a session id?
 * @s: the word, or NULL.
 * Return: 1 for 36 bytes of hex digits with dashes in the places of a UUID.
 *
 * What the user gets: a conversation file, or the command line tool's own
 * answer, cannot put a word of its choice after --resume on the tool's
 * command line.  A word that cannot start with a dash can never be read as
 * one of the tool's flags.
 */
int wpe_ai_session_id_valid(const char *s)
{
 size_t i;

 if (s == NULL || strlen(s) != WPE_AI_SESSION_ID_LEN)
  return 0;
 for (i = 0; i < WPE_AI_SESSION_ID_LEN; i++)
 {
  if (session_id_dash_at(i))
  {
   if (s[i] != '-')
    return 0;
  }
  else if (!isxdigit((unsigned char)s[i]))
   return 0;
 }
 return 1;
}

/**
 * session_role_of - The role a file's turn names, if the editor writes it.
 * @word: the role's text.
 * @role: receives it.
 * Return: 1 for "user" and "assistant", 0 for anything else.
 */
static int session_role_of(const char *word, wpe_ai_turn_role *role)
{
 if (strcmp(word, SESSION_ROLE_USER) == 0)
  *role = WPE_AI_TURN_USER;
 else if (strcmp(word, SESSION_ROLE_ASSISTANT) == 0)
  *role = WPE_AI_TURN_ASSISTANT;
 else
  return 0;
 return 1;
}

/**
 * session_take_id - Judge the resume word of a file.
 * @top: the file's object; @out: receives the word.
 * Return: WS_SESSION_OK, or WS_SESSION_BAD_ID for a word that is not an id.
 *
 * No word, or an empty one, is a conversation with nothing to resume.
 */
static ws_session_verdict session_take_id(struct json_object *top, ws_session_in *out)
{
 struct json_object *v;
 const char *s;

 if (!json_object_object_get_ex(top, "cli_session", &v))
  return WS_SESSION_OK;
 if (!json_object_is_type(v, json_type_string))
  return WS_SESSION_BAD_ID;
 s = json_object_get_string(v);
 if (*s == '\0')
  return WS_SESSION_OK;
 if (!wpe_ai_session_id_valid(s))
  return WS_SESSION_BAD_ID;
 memcpy(out->id, s, WPE_AI_SESSION_ID_LEN + 1);
 return WS_SESSION_OK;
}

/**
 * session_take_read - Keep what the file says the conversation had read.
 * @top: the file's object; @out: receives it.
 * A file with no "read" gives the unknown source (WPE_AI_SESSION_READ_UNKNOWN), which counts as read; an empty
 * "read" is a conversation that read nothing.
 * Return: WS_SESSION_OK; a "read" that is no string, or longer than a source the editor writes, is not the
 * editor's and refuses the file like any other forged field.
 *
 * Only the first source is kept, never an allowed host or command: a file nobody but the editor wrote could
 * otherwise allow a host before the user said so.  A forged one can only make the conversation more careful.
 */
static ws_session_verdict session_take_read(struct json_object *top, ws_session_in *out)
{
 struct json_object *v;
 const char *s;

 if (!json_object_object_get_ex(top, "read", &v)) {      /* an older editor's file: what it read was not kept */
  out->read = strdup(WPE_AI_SESSION_READ_UNKNOWN);
  return out->read ? WS_SESSION_OK : WS_SESSION_NO_MEMORY;
 }
 if (!json_object_is_type(v, json_type_string))
  return WS_SESSION_BAD_CONTENT;
 s = json_object_get_string(v);
 if (strlen(s) >= WPE_AI_SESSION_READ_MAX)
  return WS_SESSION_BAD_CONTENT;
 out->read = strdup(s);
 return out->read ? WS_SESSION_OK : WS_SESSION_NO_MEMORY;
}

/**
 * session_take_hosted - Keep what a talk with a hosted engine adds: the program it was with.
 * @top: the file's object; @out: receives it.
 * Return: WS_SESSION_OK; a "program" that is no string or is too long is not the editor's and refuses the file
 * like any other forged field.
 */
static ws_session_verdict session_take_hosted(struct json_object *top, ws_session_in *out)
{
 struct json_object *v;
 const char *s;

 if (json_object_object_get_ex(top, "program", &v)) {
  if (!json_object_is_type(v, json_type_string))
   return WS_SESSION_BAD_CONTENT;
  s = json_object_get_string(v);
  if (strlen(s) >= WPE_AI_SESSION_PROGRAM_MAX)
   return WS_SESSION_BAD_CONTENT;
  out->program = strdup(s);
  if (out->program == NULL)
   return WS_SESSION_NO_MEMORY;
 }
 return WS_SESSION_OK;
}

/** The most hex digits the time of a name has: far beyond any real clock, short of a time that wraps when one is added. */
#define SESSION_NAME_TIME_DIGITS 13

/**
 * session_name_ok - Is @s the name of a turn, a clear, a source or a word as the editor makes it?
 * A bounded text that begins with a time in hex of a believable size: a damaged or forged file that names a time too
 * far off would make every later name look older than a clear.
 */
static int session_name_ok(const char *s)
{
 size_t digits = 0;

 if (strlen(s) >= WPE_AI_SESSION_TID_MAX)
  return 0;
 while (isxdigit((unsigned char)s[digits]))
  digits++;
 return digits >= 1 && digits <= SESSION_NAME_TIME_DIGITS;
}

/**
 * session_take_stamps - Keep a set of members each with a name, as the record's rules write it: [["name","text"],...].
 * @arr: the JSON array; @out: receives it; @words: each text must be a session id (else only a bounded text).
 * Return: WS_SESSION_OK, or BAD_CONTENT for anything that is not what the editor writes.
 */
static ws_session_verdict session_take_stamps(struct json_object *arr, ws_session_stamps *out, int words)
{
 size_t count, i;

 if (!json_object_is_type(arr, json_type_array))
  return WS_SESSION_BAD_CONTENT;
 count = json_object_array_length(arr);
 if (count == 0)
  return WS_SESSION_OK;
 if (count > WPE_AI_SESSION_STAMPS_MAX)
  return WS_SESSION_BAD_CONTENT;
 out->key = calloc(count, sizeof *out->key);
 out->at = calloc(count, sizeof *out->at);
 if (!out->key || !out->at)
  return WS_SESSION_NO_MEMORY;
 for (i = 0; i < count; i++) {
  struct json_object *m = json_object_array_get_idx(arr, i), *a, *k;
  const char *as, *ks;
  if (!json_object_is_type(m, json_type_array) || json_object_array_length(m) != 2)
   return WS_SESSION_BAD_CONTENT;
  a = json_object_array_get_idx(m, 0);
  k = json_object_array_get_idx(m, 1);
  if (!json_object_is_type(a, json_type_string) || !json_object_is_type(k, json_type_string))
   return WS_SESSION_BAD_CONTENT;
  as = json_object_get_string(a);
  ks = json_object_get_string(k);
  if (!session_name_ok(as) || !*ks || strlen(ks) >= WPE_AI_SESSION_READ_MAX)
   return WS_SESSION_BAD_CONTENT;
  if (words && !wpe_ai_session_id_valid(ks))
   return WS_SESSION_BAD_ID;
  out->at[i] = strdup(as);
  out->key[i] = strdup(ks);
  out->n = (int)i + 1;
  if (!out->at[i] || !out->key[i])
   return WS_SESSION_NO_MEMORY;
 }
 return WS_SESSION_OK;
}

/** session_take_record - Keep the record's own parts: the name of the newest clear, the sources, words and refusals. */
static ws_session_verdict session_take_record(struct json_object *top, ws_session_in *out)
{
 struct json_object *rec, *v;
 ws_session_verdict r;

 if (!json_object_object_get_ex(top, "record", &rec))
  return WS_SESSION_OK;                                  /* an older editor's file: it has none of these */
 if (!json_object_is_type(rec, json_type_object))
  return WS_SESSION_BAD_CONTENT;
 out->has_record = 1;
 if (json_object_object_get_ex(rec, "cleared", &v)) {
  if (!json_object_is_type(v, json_type_string) || !session_name_ok(json_object_get_string(v)))
   return WS_SESSION_BAD_CONTENT;
  out->cleared = strdup(json_object_get_string(v));
  if (!out->cleared)
   return WS_SESSION_NO_MEMORY;
 }
 if (json_object_object_get_ex(rec, "read", &v) && (r = session_take_stamps(v, &out->read_items, 0)) != WS_SESSION_OK)
  return r;
 if (json_object_object_get_ex(rec, "words", &v) && (r = session_take_stamps(v, &out->words, 1)) != WS_SESSION_OK)
  return r;
 if (json_object_object_get_ex(rec, "refused", &v) && (r = session_take_stamps(v, &out->refused, 1)) != WS_SESSION_OK)
  return r;
 return WS_SESSION_OK;
}

static void stamps_free(ws_session_stamps *s)
{
 int i;

 for (i = 0; i < s->n; i++) { free(s->key[i]); free(s->at[i]); }
 free(s->key);
 free(s->at);
 memset(s, 0, sizeof *s);
}

/**
 * session_check_place - Is the file kept for the place the caller is resuming?
 * @top: the file's object; @place: the caller's project file or folder.
 * Return: WS_SESSION_OK, or WS_SESSION_WRONG_PLACE.
 *
 * A file of an older editor names no place and is read.
 */
static ws_session_verdict session_check_place(struct json_object *top, const char *place)
{
 struct json_object *v;

 if (!json_object_object_get_ex(top, "place", &v))
  return WS_SESSION_OK;
 if (!json_object_is_type(v, json_type_string))
  return WS_SESSION_WRONG_PLACE;
 return strcmp(json_object_get_string(v), place) == 0 ? WS_SESSION_OK : WS_SESSION_WRONG_PLACE;
}

/**
 * session_take_turn - Judge one turn of a file and keep it.
 * @m: the turn's object; @out: the conversation so far, room for the turn.
 * Return: WS_SESSION_OK, WS_SESSION_BAD_ROLE, WS_SESSION_BAD_CONTENT or
 * WS_SESSION_NO_MEMORY.
 */
static ws_session_verdict session_take_turn(struct json_object *m, ws_session_in *out)
{
 struct json_object *r, *c;
 wpe_ai_turn_role role;
 char *text;

 if (!json_object_is_type(m, json_type_object))
  return WS_SESSION_BAD_CONTENT;
 if (!json_object_object_get_ex(m, "role", &r) || !json_object_is_type(r, json_type_string) ||
     !session_role_of(json_object_get_string(r), &role))
  return WS_SESSION_BAD_ROLE;
 if (!json_object_object_get_ex(m, "content", &c) || !json_object_is_type(c, json_type_string))
  return WS_SESSION_BAD_CONTENT;
 text = strdup(json_object_get_string(c));
 if (text == NULL)
  return WS_SESSION_NO_MEMORY;
 out->role[out->n] = role;
 out->content[out->n] = text;
 out->tid[out->n] = NULL;
 if (json_object_object_get_ex(m, "tid", &r))            /* the turn's name: a string of a bounded length */
 {
  if (!json_object_is_type(r, json_type_string) ||
      !session_name_ok(json_object_get_string(r)))
  {
   out->n++;                                              /* the turn is held: it is freed with the others */
   return WS_SESSION_BAD_CONTENT;
  }
  out->tid[out->n] = strdup(json_object_get_string(r));
 }
 out->n++;
 return WS_SESSION_OK;
}

/**
 * session_take_turns - Judge every turn of a file and keep them.
 * @top: the file's object; @out: receives the turns.
 * Return: WS_SESSION_OK, or the first reason a turn is not the editor's.
 */
static ws_session_verdict session_take_turns(struct json_object *top, ws_session_in *out)
{
 struct json_object *arr;
 ws_session_verdict v;
 size_t count, i;

 if (!json_object_object_get_ex(top, "messages", &arr))
  return WS_SESSION_OK;
 if (!json_object_is_type(arr, json_type_array))
  return WS_SESSION_BAD_CONTENT;
 count = json_object_array_length(arr);
 if (count == 0)
  return WS_SESSION_OK;
 out->role = calloc(count, sizeof *out->role);
 out->content = calloc(count, sizeof *out->content);
 out->tid = calloc(count, sizeof *out->tid);
 if (out->role == NULL || out->content == NULL || out->tid == NULL)
  return WS_SESSION_NO_MEMORY;
 for (i = 0; i < count; i++)
 {
  v = session_take_turn(json_object_array_get_idx(arr, i), out);
  if (v != WS_SESSION_OK)
   return v;
 }
 return WS_SESSION_OK;
}

/** ws_session_in_free - Free what a judged conversation holds, and empty it. */
void ws_session_in_free(ws_session_in *in)
{
 int i;

 for (i = 0; i < in->n; i++)
 {
  free(in->content[i]);
  if (in->tid)
   free(in->tid[i]);
 }
 free(in->role);
 free(in->content);
 free(in->tid);
 free(in->read);
 free(in->program);
 free(in->cleared);
 stamps_free(&in->read_items);
 stamps_free(&in->words);
 stamps_free(&in->refused);
 memset(in, 0, sizeof *in);
}

/**
 * ws_session_parse - Judge a saved conversation and take what it holds.
 * @json: the file's text; @place: the project file or folder being resumed;
 * @out: receives the conversation.
 * Return: WS_SESSION_OK, or why the file is not used (then @out is empty).
 *
 * What the user gets: a conversation file that was not written by the editor
 * (a forged turn with a role of its own, a resume word that is not an id, a
 * file kept for another project) is never sent to the model and never steers
 * the command line tool, whoever put it in the state folder.
 */
ws_session_verdict ws_session_parse(const char *json, const char *place, ws_session_in *out)
{
 struct json_object *top;
 ws_session_verdict v;

 memset(out, 0, sizeof *out);
 top = json == NULL ? NULL : json_tokener_parse(json);
 if (top == NULL || !json_object_is_type(top, json_type_object))
 {
  if (top != NULL)
   json_object_put(top);
  return WS_SESSION_NOT_JSON;
 }
 v = session_check_place(top, place);
 if (v == WS_SESSION_OK)
  v = session_take_read(top, out);
 if (v == WS_SESSION_OK)
  v = session_take_id(top, out);
 if (v == WS_SESSION_OK)
  v = session_take_hosted(top, out);
 if (v == WS_SESSION_OK)
  v = session_take_record(top, out);
 if (v == WS_SESSION_OK)
  v = session_take_turns(top, out);
 json_object_put(top);
 if (v != WS_SESSION_OK)
  ws_session_in_free(out);
 return v;
}

/** ws_session_verdict_words - Why a file was not used, in words for the trace. */
const char *ws_session_verdict_words(ws_session_verdict v)
{
 switch (v)
 {
 case WS_SESSION_OK:           return "ok";
 case WS_SESSION_NOT_JSON:     return "not a conversation";
 case WS_SESSION_BAD_ROLE:     return "a turn with a role the editor never writes";
 case WS_SESSION_BAD_CONTENT:  return "a turn that is not text";
 case WS_SESSION_BAD_ID:       return "a resume word that is not an id";
 case WS_SESSION_WRONG_PLACE:  return "kept for another place";
 case WS_SESSION_NO_MEMORY:    return "out of memory";
 }
 return "not used";
}
