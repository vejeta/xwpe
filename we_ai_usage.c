/* we_ai_usage.c -- see we_ai_usage.h. */
#include <string.h>
#include <strings.h>

#include <json.h>

#include "we_fmt.h"
#include "we_ai_live.h"
#include "we_ai_toolwire.h"
#include "we_ai_usage.h"

/* Nanoseconds in a millisecond, for the durations a server gives in nanoseconds. */
#define USAGE_NS_PER_MS 1000000LL

/**
 * wpe_ai_json_long - A JSON number field as a long.
 * @o: the object; @key: the field.  Return: its value, or -1 when it is absent.
 */
long wpe_ai_json_long(struct json_object *o, const char *key)
{
 struct json_object *v;
 if (!json_object_object_get_ex(o, key, &v))
  return -1;
 return (long)json_object_get_int64(v);
}

/**
 * wpe_ai_json_ns_as_ms - A duration the server gave in nanoseconds, in milliseconds.
 * @o: the object; @key: the field.  Return: the milliseconds, or -1 when it is absent.
 *
 * Read as 64 bits and cut down here: a long is 32 bits on some machines, where
 * a prompt read for three seconds would already wrap if kept in nanoseconds.
 * A figure past what a long holds (or past a day) is returned as one more than
 * the longest time a turn may teach, so the owner of the figures refuses it as
 * the wrong figure it is.
 */
long wpe_ai_json_ns_as_ms(struct json_object *o, const char *key)
{
 struct json_object *v;
 long long ms;
 if (!json_object_object_get_ex(o, key, &v))
  return -1;
 ms = (long long)json_object_get_int64(v) / USAGE_NS_PER_MS;
 if (ms < 0)
  return -1;
 if (ms > WPE_AI_LIVE_LEARN_MAX_MS)
  return WPE_AI_LIVE_LEARN_MAX_MS + 1;
 return (long)ms;
}

/**
 * usage_set_reason - Keep why the server stopped, in one vocabulary.
 * @u: the usage; @why: the server's word ("stop", "length", "end_turn",
 * "max_tokens", ...).
 *
 * The three backends say it three ways; the trace and the cut handling read
 * "stop" for a finished reply and "length" for one the output limit cut.
 */
static void usage_set_reason(wpe_ai_usage *u, const char *why)
{
 if (!why || !*why)
  return;
 if (!strcmp(why, "max_tokens"))
  why = WPE_AI_REASON_CUT;
 else if (!strcmp(why, "end_turn") || !strcmp(why, "stop_sequence"))
  why = "stop";
 WPE_FMT_SHOWN(u->reason, "%s", why);
 u->have = 1;
}

/* The words servers end a reply with, in three classes, compared without case.  Where each comes from:
     clean     stop (OpenAI, Ollama, llama.cpp, vLLM), end_turn and stop_sequence (the claude backend, mapped to stop above),
               tool_calls, function_call and tool_use (a reply that is the model's call: the words are the wire
               owner's, wpe_toolwire_reason_is_call), eos and eos_token (llama.cpp and Hugging Face servers),
               end and complete (other local servers);
     cut       length (OpenAI, Ollama, llama.cpp), max_tokens (the claude backend and Gemini, mapped to length
               above for the first), model_length (Mistral), model_context_window_exceeded
               (the claude backend: the window ended the reply), continuation (Gemini);
     filtered  content_filter (OpenAI, Azure), refusal (the claude backend), and Gemini's safety, recitation,
               blocklist, prohibited_content, spii, language, escalation and pup_limited_disabled;
     failed    load and unload (Ollama's answers to a request that only loaded or unloaded the model), error,
               abort (vLLM: the request was given up, so the text can stop anywhere), pause_turn,
               server_timeout and schema_enforcement_failed (the claude backend: the server's time ran out), and Gemini's malformed_function_call,
               malformed_response, unexpected_tool_call, too_many_tool_calls and missing_thought_signature.
   Gemini's "other" and "finish_reason_unspecified" say nothing and stay unknown.  The words are the servers'
   own, as their documentation lists them (read 2026-12-23).
   Any other word is unknown: the editor does not guess, the reply's own marks decide (wpe_ai_usage_end_class). */
static const struct { const char *word; enum wpe_ai_end_class class; } usage_end_words[] = {
 { "stop", WPE_AI_END_CLEAN }, { "eos", WPE_AI_END_CLEAN }, { "eos_token", WPE_AI_END_CLEAN },
 { "end", WPE_AI_END_CLEAN }, { "complete", WPE_AI_END_CLEAN },
 { "length", WPE_AI_END_CUT }, { "max_tokens", WPE_AI_END_CUT }, { "model_length", WPE_AI_END_CUT },
 { "model_context_window_exceeded", WPE_AI_END_CUT },
 { "continuation", WPE_AI_END_CUT },
 { "content_filter", WPE_AI_END_FILTERED }, { "refusal", WPE_AI_END_FILTERED }, { "safety", WPE_AI_END_FILTERED },
 { "recitation", WPE_AI_END_FILTERED }, { "blocklist", WPE_AI_END_FILTERED },
 { "prohibited_content", WPE_AI_END_FILTERED }, { "spii", WPE_AI_END_FILTERED },
 { "language", WPE_AI_END_FILTERED }, { "escalation", WPE_AI_END_FILTERED },
 { "pup_limited_disabled", WPE_AI_END_FILTERED },
 { "load", WPE_AI_END_FAILED }, { "unload", WPE_AI_END_FAILED }, { "error", WPE_AI_END_FAILED },
 { "abort", WPE_AI_END_FAILED }, { "pause_turn", WPE_AI_END_FAILED }, { "server_timeout", WPE_AI_END_FAILED },
 { "schema_enforcement_failed", WPE_AI_END_FAILED }, { "malformed_function_call", WPE_AI_END_FAILED },
 { "malformed_response", WPE_AI_END_FAILED }, { "unexpected_tool_call", WPE_AI_END_FAILED },
 { "too_many_tool_calls", WPE_AI_END_FAILED }, { "missing_thought_signature", WPE_AI_END_FAILED }
};

/**
 * wpe_ai_usage_end_class - How the server said the reply ended.
 * @u: what the server said about the reply.
 *
 * The user benefits because a reply is acted on only when the server said it was finished: a cut, filtered or
 * failed one is not, and a word nobody has met is not guessed at.
 * Return: the class; WPE_AI_END_CLEAN too when the server gave no word at all (older servers do not).
 */
enum wpe_ai_end_class wpe_ai_usage_end_class(const wpe_ai_usage *u)
{
 size_t i;

 if (!u || !u->reason[0] || wpe_toolwire_reason_is_call(u->reason))
  return WPE_AI_END_CLEAN;
 for (i = 0; i < sizeof usage_end_words / sizeof usage_end_words[0]; i++)
  if (!strcasecmp(u->reason, usage_end_words[i].word))
   return usage_end_words[i].class;
 return WPE_AI_END_UNKNOWN;
}

/**
 * usage_set_long - Store a figure the server gave, when it gave one.
 * @slot: where it goes; @v: the figure, -1 when absent.
 */
static void usage_set_long(wpe_ai_usage *u, long *slot, long v)
{
 if (v < 0)
  return;
 *slot = v;
 u->have = 1;
}

/**
 * wpe_ai_usage_read_ollama - Take the final line's counts: Ollama gives them flat.
 * @o: a streamed line; @u: the usage to fill.
 *
 * prompt_eval_count counts the whole prompt, the cached part included
 * (prompt_eval_cached_count says how much of it that was), so it is the prompt.
 */
void wpe_ai_usage_read_ollama(struct json_object *o, wpe_ai_usage *u)
{
 struct json_object *r;
 usage_set_long(u, &u->in, wpe_ai_json_long(o, "prompt_eval_count"));
 usage_set_long(u, &u->out, wpe_ai_json_long(o, "eval_count"));
 usage_set_long(u, &u->cached, wpe_ai_json_long(o, "prompt_eval_cached_count"));
 usage_set_long(u, &u->eval_ns, wpe_ai_json_long(o, "eval_duration"));
 usage_set_long(u, &u->prompt_ms, wpe_ai_json_ns_as_ms(o, "prompt_eval_duration"));
 usage_set_long(u, &u->load_ms, wpe_ai_json_ns_as_ms(o, "load_duration"));
 if (wpe_ai_json_long(o, "prompt_eval_count") > 0)
  u->prompt = u->in;
 if (json_object_object_get_ex(o, "done_reason", &r))
  usage_set_reason(u, json_object_get_string(r));
}

/**
 * wpe_ai_usage_read_openai - Take the counts of an OpenAI-shaped line.
 * @o: a streamed line; @c0: its first choice or NULL; @u: the usage to fill.
 *
 * The reason sits on the last choice and the counts on the extra chunk
 * stream_options asks for, so both are read wherever they come.  prompt_tokens
 * includes cached_tokens, so it is the prompt.
 */
void wpe_ai_usage_read_openai(struct json_object *o, struct json_object *c0, wpe_ai_usage *u)
{
 struct json_object *fin, *use, *det;
 if (c0 && json_object_object_get_ex(c0, "finish_reason", &fin) &&
     json_object_get_type(fin) == json_type_string)
  usage_set_reason(u, json_object_get_string(fin));
 if (!json_object_object_get_ex(o, "usage", &use) ||
     json_object_get_type(use) != json_type_object)
  return;
 usage_set_long(u, &u->in, wpe_ai_json_long(use, "prompt_tokens"));
 usage_set_long(u, &u->out, wpe_ai_json_long(use, "completion_tokens"));
 if (json_object_object_get_ex(use, "prompt_tokens_details", &det))
  usage_set_long(u, &u->cached, wpe_ai_json_long(det, "cached_tokens"));
 if (wpe_ai_json_long(use, "prompt_tokens") > 0)
  u->prompt = u->in;
}

/**
 * wpe_ai_usage_read_claude - Take the counts of a Claude event.
 * @o: the event; @type: its type; @u: the usage to fill.
 *
 * message_start carries the prompt's tokens, message_delta the answer's and
 * the stop reason ("max_tokens" is a reply the output limit cut).  input_tokens
 * leaves out what was read from the cache and what was written to it, so the
 * prompt is the three together; a message_start that names neither cache figure
 * does not say enough, and the prompt stays unknown.
 */
void wpe_ai_usage_read_claude(struct json_object *o, const char *type, wpe_ai_usage *u)
{
 struct json_object *msg, *use, *d, *sr;
 long in, from_cache, created;
 if (type && !strcmp(type, "message_start") &&
     json_object_object_get_ex(o, "message", &msg) &&
     json_object_object_get_ex(msg, "usage", &use)) {
  in = wpe_ai_json_long(use, "input_tokens");
  from_cache = wpe_ai_json_long(use, "cache_read_input_tokens");
  created = wpe_ai_json_long(use, "cache_creation_input_tokens");
  usage_set_long(u, &u->in, in);
  usage_set_long(u, &u->cached, from_cache);
  if (in >= 0 && (from_cache >= 0 || created >= 0))
   u->prompt = in + (from_cache > 0 ? from_cache : 0) + (created > 0 ? created : 0);
 }
 if (type && !strcmp(type, "message_delta")) {
  if (json_object_object_get_ex(o, "usage", &use))
   usage_set_long(u, &u->out, wpe_ai_json_long(use, "output_tokens"));
  if (json_object_object_get_ex(o, "delta", &d) &&
      json_object_object_get_ex(d, "stop_reason", &sr))
   usage_set_reason(u, json_object_get_string(sr));
 }
}
