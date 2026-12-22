/* we_ai_usage.h -- what a server says about one reply: the tokens, in one vocabulary.
 *
 * Pure C with json-c, no display header: the C tests link we_ai_usage.c alone.
 */
#ifndef WE_AI_USAGE_H
#define WE_AI_USAGE_H

struct json_object;

/* What the server told about one reply: the tokens the prompt and the answer
 * took, how many of the prompt it already had cached, and why it stopped
 * ("stop", "length", ... or "" when it did not say).
 *
 * `in` and `cached` are the server's own figures, kept as it gave them (the cost
 * totals read them apart).  The servers do not agree on what `in` holds: OpenAI's
 * prompt_tokens and Ollama's prompt_eval_count include the cached part, Claude's
 * input_tokens leave out what was read from or written to the cache.  `prompt` is
 * the whole prompt once, whatever the style, so the byte ratio, the context gauge
 * and the fold all read the same number. */
typedef struct {
 int  have;                 /* the server gave a figure at all                */
 long in, out, cached;
 long prompt;               /* the whole prompt in tokens, 0 when the server did not say enough */
 long eval_ns;              /* the time the server spent producing the answer */
 long prompt_ms;            /* the time it spent reading the prompt (0 = not said) */
 long load_ms;              /* the time it spent loading the model (0 = not said)  */
 char reason[24];
} wpe_ai_usage;

/* The stop reason of a reply the output limit cut, in the one vocabulary. */
#define WPE_AI_REASON_CUT "length"

/* A JSON number field as a long, -1 when absent; a duration in nanoseconds as
   milliseconds, -1 when absent. */
long wpe_ai_json_long(struct json_object *o, const char *key);
long wpe_ai_json_ns_as_ms(struct json_object *o, const char *key);

/* Take the counts of one streamed line of each backend into @u. */
void wpe_ai_usage_read_ollama(struct json_object *o, wpe_ai_usage *u);
void wpe_ai_usage_read_openai(struct json_object *o, struct json_object *c0, wpe_ai_usage *u);
void wpe_ai_usage_read_claude(struct json_object *o, const char *type, wpe_ai_usage *u);

#endif
