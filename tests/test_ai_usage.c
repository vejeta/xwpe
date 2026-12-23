/* test_ai_usage.c -- unit test for what a server says about a reply (we_ai_usage.c).
 * Links we_ai_usage.c alone; no editor, no socket -- always runs.
 *
 * The servers count a prompt in three ways: OpenAI's prompt_tokens and Ollama's
 * prompt_eval_count include what the server had cached, Claude's input_tokens
 * leave out what it read from or wrote to its cache.  Each row feeds one
 * server's own line and says what the whole prompt is, and that the figures the
 * cost totals read (in, cached) stay as the server gave them.
 */
#include <stdio.h>
#include <string.h>

#include <json.h>

#include "test_watchdog.h"
#include "../we_ai_usage.h"

static int failures;

static void fail(const char *name, const char *why)
{
 printf("FAIL %s: %s\n", name, why);
 failures++;
}

static void expect(const char *name, long got, long want)
{
 if (got == want) return;
 printf("FAIL %s: got %ld, wanted %ld\n", name, got, want);
 failures++;
}

static struct json_object *parse(const char *text)
{
 struct json_object *o = json_tokener_parse(text);
 if (!o) fail("parse", text);
 return o;
}

/* @scenario SC-ai-agent-135 */
static void row_ollama_includes_the_cached_part(void)
{
 wpe_ai_usage u;
 struct json_object *o = parse("{\"done\":true,\"prompt_eval_count\":701,\"eval_count\":23,"
                               "\"prompt_eval_cached_count\":600,\"done_reason\":\"stop\"}");
 memset(&u, 0, sizeof u);
 wpe_ai_usage_read_ollama(o, &u);
 expect("ollama prompt", u.prompt, 701);
 expect("ollama in", u.in, 701);
 expect("ollama cached", u.cached, 600);
 expect("ollama out", u.out, 23);
 json_object_put(o);
}

static void row_ollama_without_a_count_leaves_the_prompt_unknown(void)
{
 wpe_ai_usage u;
 struct json_object *o = parse("{\"done\":true,\"done_reason\":\"stop\"}");
 memset(&u, 0, sizeof u);
 wpe_ai_usage_read_ollama(o, &u);
 expect("ollama none prompt", u.prompt, 0);
 json_object_put(o);
}

static void row_openai_includes_the_cached_part(void)
{
 wpe_ai_usage u;
 struct json_object *o = parse("{\"usage\":{\"prompt_tokens\":1200,\"completion_tokens\":40,"
                               "\"prompt_tokens_details\":{\"cached_tokens\":1000}}}");
 memset(&u, 0, sizeof u);
 wpe_ai_usage_read_openai(o, NULL, &u);
 expect("openai prompt", u.prompt, 1200);
 expect("openai in", u.in, 1200);
 expect("openai cached", u.cached, 1000);
 json_object_put(o);
}

static void row_claude_adds_what_it_read_and_wrote_to_its_cache(void)
{
 wpe_ai_usage u;
 struct json_object *o = parse("{\"type\":\"message_start\",\"message\":{\"usage\":{"
                               "\"input_tokens\":30,\"cache_read_input_tokens\":900,"
                               "\"cache_creation_input_tokens\":70}}}");
 memset(&u, 0, sizeof u);
 wpe_ai_usage_read_claude(o, "message_start", &u);
 expect("claude prompt", u.prompt, 1000);
 expect("claude in stays the server's own", u.in, 30);
 expect("claude cached stays the read part", u.cached, 900);
 json_object_put(o);
}

static void row_claude_with_a_read_and_no_creation_field(void)
{
 wpe_ai_usage u;
 struct json_object *o = parse("{\"message\":{\"usage\":{\"input_tokens\":10,"
                               "\"cache_read_input_tokens\":90}}}");
 memset(&u, 0, sizeof u);
 wpe_ai_usage_read_claude(o, "message_start", &u);
 expect("claude read only prompt", u.prompt, 100);
 json_object_put(o);
}

static void row_claude_that_names_no_cache_figure_does_not_say_enough(void)
{
 wpe_ai_usage u;
 struct json_object *o = parse("{\"message\":{\"usage\":{\"input_tokens\":10}}}");
 memset(&u, 0, sizeof u);
 wpe_ai_usage_read_claude(o, "message_start", &u);
 expect("claude unknown prompt", u.prompt, 0);
 expect("claude unknown in", u.in, 10);
 json_object_put(o);
}

static void row_claude_delta_keeps_the_prompt(void)
{
 wpe_ai_usage u;
 struct json_object *start = parse("{\"message\":{\"usage\":{\"input_tokens\":5,"
                                   "\"cache_read_input_tokens\":95,\"cache_creation_input_tokens\":0}}}");
 struct json_object *delta = parse("{\"usage\":{\"output_tokens\":12},"
                                   "\"delta\":{\"stop_reason\":\"max_tokens\"}}");
 memset(&u, 0, sizeof u);
 wpe_ai_usage_read_claude(start, "message_start", &u);
 wpe_ai_usage_read_claude(delta, "message_delta", &u);
 expect("claude delta prompt", u.prompt, 100);
 expect("claude delta out", u.out, 12);
 if (strcmp(u.reason, WPE_AI_REASON_CUT) != 0) fail("claude delta reason", u.reason);
 json_object_put(start);
 json_object_put(delta);
}

/** One word's class, whatever its letter case. */
static void expect_class(const char *word, enum wpe_ai_end_class want)
{
 wpe_ai_usage u;

 memset(&u, 0, sizeof u);
 snprintf(u.reason, sizeof u.reason, "%s", word);
 if (wpe_ai_usage_end_class(&u) != want)
  fail("end class of", word);
}

/** The three classes of the word a server ends a reply with, and the word that is none. */
static void row_the_end_words_fall_in_their_classes(void)
{
 static const char *const clean[] = { "stop", "STOP", "eos", "eos_token", "end", "complete", "tool_calls",
                                      "function_call", "tool_use", "" };
 static const char *const cut[] = { "length", "max_tokens", "MAX_TOKENS", "model_length", "Length",
                                     "model_context_window_exceeded", "CONTINUATION" };
 static const char *const filtered[] = { "content_filter", "refusal", "safety", "RECITATION", "BLOCKLIST",
                                         "PROHIBITED_CONTENT", "SPII" };
 static const char *const failed[] = { "load", "unload", "error", "abort", "pause_turn", "server_timeout",
                                       "schema_enforcement_failed", "MALFORMED_FUNCTION_CALL" };
 static const char *const unknown[] = { "weird_stop", "stopped", "lengthy", "OTHER", "FINISH_REASON_UNSPECIFIED" };
 size_t i;

 for (i = 0; i < sizeof clean / sizeof clean[0]; i++)
  expect_class(clean[i], WPE_AI_END_CLEAN);
 for (i = 0; i < sizeof cut / sizeof cut[0]; i++)
  expect_class(cut[i], WPE_AI_END_CUT);
 for (i = 0; i < sizeof filtered / sizeof filtered[0]; i++)
  expect_class(filtered[i], WPE_AI_END_FILTERED);
 for (i = 0; i < sizeof failed / sizeof failed[0]; i++)
  expect_class(failed[i], WPE_AI_END_FAILED);
 for (i = 0; i < sizeof unknown / sizeof unknown[0]; i++)
  expect_class(unknown[i], WPE_AI_END_UNKNOWN);
 if (wpe_ai_usage_end_class(NULL) != WPE_AI_END_CLEAN)
  fail("end class of no usage", "NULL");
}

int main(void)
{
 row_the_end_words_fall_in_their_classes();
 row_ollama_includes_the_cached_part();
 row_ollama_without_a_count_leaves_the_prompt_unknown();
 row_openai_includes_the_cached_part();
 row_claude_adds_what_it_read_and_wrote_to_its_cache();
 row_claude_with_a_read_and_no_creation_field();
 row_claude_that_names_no_cache_figure_does_not_say_enough();
 row_claude_delta_keeps_the_prompt();
 test_watchdog_disarm();
 if (failures) { printf("%d failure(s)\n", failures); return 1; }
 printf("test_ai_usage: all cases passed\n");
 return 0;
}
