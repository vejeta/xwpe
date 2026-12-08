/* test_ai_live.c -- what the editor says while it waits for a model.
 *
 * The verdict table from the server's list of loaded models, the moment the
 * notice comes (the built-in pair, the key, the learned expectation), the
 * heartbeat's decisions in order, the learned prompt speed, and the words
 * the user reads.
 *
 * The bodies of the list are the documented shape of GET /api/ps (models[]
 * with name, model, size, size_vram, digest, expires_at).  The empty answer
 * {"models":[]} was recorded from the installed server on 2026-12-08, where
 * no model was loaded; no model was installed there to record a loaded one,
 * so the loaded bodies are the documented fields and the first run against a
 * real model confirms them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#include "linebuf.h"
#include "../we_ai_live.h"

static int fail;

static void check(int cond, const char *what)
{
 if (cond) return;
 printf("FAIL: %s\n", what);
 fail++;
}

static const char *const BODY_EMPTY = "{\"models\":[]}";
static const char *const BODY_FULL =
 "{\"models\":[{\"name\":\"qwen3:27b\",\"model\":\"qwen3:27b\",\"size\":22000000000,"
 "\"digest\":\"a1b2\",\"expires_at\":\"2026-12-08T10:00:00Z\",\"size_vram\":22000000000}]}";
static const char *const BODY_HALF =
 "{\"models\":[{\"name\":\"qwen3:27b\",\"model\":\"qwen3:27b\",\"size\":100,"
 "\"size_vram\":48}]}";
static const char *const BODY_OTHER =
 "{\"models\":[{\"name\":\"llama3:8b\",\"model\":\"llama3:8b\",\"size\":5,\"size_vram\":5}]}";
static const char *const BODY_LATEST =
 "{\"models\":[{\"name\":\"mistral:latest\",\"model\":\"mistral:latest\",\"size\":9,\"size_vram\":9}]}";
static const char *const BODY_NOSIZE =
 "{\"models\":[{\"name\":\"qwen3:27b\"}]}";

static wpe_ai_live_verdict verdict_of(const char *body, const char *model)
{
 wpe_ai_live_verdict v;
 wpe_ai_live_parse_ps(body, model, &v);
 return v;
}

/* @scenario SC-ai-runtime-46 */
static void test_verdicts(void)
{
 wpe_ai_live_verdict v;
 v = verdict_of(BODY_FULL, "qwen3:27b");
 check(v.verdict == WPE_AI_LIVE_WORKING && v.pct == 100, "ours at full VRAM is WORKING 100");
 v = verdict_of(BODY_HALF, "qwen3:27b");
 check(v.verdict == WPE_AI_LIVE_WORKING && v.pct == 48, "ours half on the GPU is WORKING 48");
 v = verdict_of(BODY_EMPTY, "qwen3:27b");
 check(v.verdict == WPE_AI_LIVE_LOADING, "nothing listed is LOADING");
 v = verdict_of(BODY_OTHER, "qwen3:27b");
 check(v.verdict == WPE_AI_LIVE_BUSY_OTHER, "another model only is BUSY_OTHER");
 v = verdict_of(BODY_LATEST, "mistral");
 check(v.verdict == WPE_AI_LIVE_WORKING, "an untagged request matches :latest");
 v = verdict_of(BODY_FULL, "qwen3");
 check(v.verdict == WPE_AI_LIVE_BUSY_OTHER, "a tag is not a prefix match");
 v = verdict_of(BODY_NOSIZE, "qwen3:27b");
 check(v.verdict == WPE_AI_LIVE_WORKING && v.pct == WPE_AI_LIVE_PCT_UNKNOWN,
       "ours without sizes is WORKING with no share");
 v = verdict_of("{\"models\":", "qwen3:27b");
 check(v.verdict == WPE_AI_LIVE_UNKNOWN, "a cut body is UNKNOWN");
 v = verdict_of("[1,2]", "qwen3:27b");
 check(v.verdict == WPE_AI_LIVE_UNKNOWN, "another shape is UNKNOWN");
 v = verdict_of("{\"error\":\"x\"}", "qwen3:27b");
 check(v.verdict == WPE_AI_LIVE_UNKNOWN, "no models field is UNKNOWN");
 v = verdict_of("{\"models\":7}", "qwen3:27b");
 check(v.verdict == WPE_AI_LIVE_UNKNOWN, "models that is no array is UNKNOWN");
 v = verdict_of(NULL, "qwen3:27b");
 check(v.verdict == WPE_AI_LIVE_UNKNOWN, "no body is UNKNOWN");
 check(wpe_ai_live_same_model("m:latest", "m") && wpe_ai_live_same_model("m", "m:latest"),
       "latest matches both ways");
 check(!wpe_ai_live_same_model("", "m") && !wpe_ai_live_same_model("m", NULL), "empty names match nothing");
 check(!strcmp(wpe_ai_live_verdict_name(WPE_AI_LIVE_WORKING), "working"), "the trace word of WORKING");
}

/* @scenario SC-ai-runtime-46 */
static void test_answers(void)
{
 wpe_ai_live_verdict v;
 wpe_ai_live_answer_verdict(WPE_AI_LIVE_ANS_REFUSED, 0, "", "m", &v);
 check(v.verdict == WPE_AI_LIVE_GONE, "a refused connect is GONE");
 wpe_ai_live_answer_verdict(WPE_AI_LIVE_ANS_BROKEN, 0, "", "m", &v);
 check(v.verdict == WPE_AI_LIVE_UNKNOWN, "a connection accepted and then closed says nothing: UNKNOWN");
 wpe_ai_live_answer_verdict(WPE_AI_LIVE_ANS_TIMED_OUT, 0, "", "m", &v);
 check(v.verdict == WPE_AI_LIVE_UNKNOWN, "a timed out ask is UNKNOWN, not GONE");
 wpe_ai_live_answer_verdict(WPE_AI_LIVE_ANS_DONE, 500, BODY_FULL, "qwen3:27b", &v);
 check(v.verdict == WPE_AI_LIVE_UNKNOWN, "a 500 is UNKNOWN");
 wpe_ai_live_answer_verdict(WPE_AI_LIVE_ANS_DONE, 404, "", "m", &v);
 check(v.verdict == WPE_AI_LIVE_UNKNOWN, "a 404 (a server with no /api/ps) is UNKNOWN");
 wpe_ai_live_answer_verdict(WPE_AI_LIVE_ANS_DONE, 200, BODY_FULL, "qwen3:27b", &v);
 check(v.verdict == WPE_AI_LIVE_WORKING, "a 200 with our model is WORKING");
}

/* @scenario SC-ai-runtime-46 */
static void test_absurd_figures(void)
{
 wpe_ai_live_verdict v;
 long expected;
 v = verdict_of("{\"models\":[{\"name\":\"m\",\"size\":9223372036854775807,"
                "\"size_vram\":9223372036854775806}]}", "m");
 check(v.verdict == WPE_AI_LIVE_WORKING && v.pct >= 0 && v.pct <= 100,
       "sizes at the top of 64 bits give a share in range, not an overflow");
 v = verdict_of("{\"models\":[{\"name\":\"m\",\"size\":9223372036854775807,"
                "\"size_vram\":4611686018427387903}]}", "m");
 check(v.pct == 49 || v.pct == 50, "half of a huge model is about half");
 wpe_ai_live_rate_reset();
 wpe_ai_live_learn("m", LONG_MAX, 1, 0);
 check(wpe_ai_live_expected_ms("m", 30000) == 0, "an absurd token count teaches nothing");
 wpe_ai_live_learn("m", 30000, LONG_MAX, 0);
 check(wpe_ai_live_expected_ms("m", 30000) == 0, "an absurd duration teaches nothing");
 wpe_ai_live_learn("m", 30000, 30000, 0);
 expected = wpe_ai_live_expected_ms("m", LONG_MAX);
 check(expected > 0 && expected <= WPE_AI_LIVE_LEARN_MAX_TOKENS * 1000L / WPE_AI_LIVE_RATE_MIN_TPS,
       "an absurd prompt size gives a bounded expectation");
 wpe_ai_live_rate_reset();
}

/* @scenario SC-ai-runtime-46 */
static void test_threshold(void)
{
 long ms = 1000;
 check(wpe_ai_live_threshold_ms(WPE_AI_LIVE_PHASE_AWAITING, 0, 0) == WPE_AI_LIVE_NOTICE_FIRST_S * ms,
       "before the first byte: 15 s");
 check(wpe_ai_live_threshold_ms(WPE_AI_LIVE_PHASE_STREAMING, 0, 0) == WPE_AI_LIVE_NOTICE_STREAM_S * ms,
       "inside an answer: 10 s");
 check(wpe_ai_live_threshold_ms(WPE_AI_LIVE_PHASE_PROCESS, 0, 0) == WPE_AI_LIVE_NOTICE_FIRST_S * ms,
       "a command-line child: the first-byte time");
 check(wpe_ai_live_threshold_ms(WPE_AI_LIVE_PHASE_AWAITING, 2, 0) == 2 * ms, "the key sets both phases (first)");
 check(wpe_ai_live_threshold_ms(WPE_AI_LIVE_PHASE_STREAMING, 2, 0) == 2 * ms, "the key sets both phases (stream)");
 check(wpe_ai_live_threshold_ms(WPE_AI_LIVE_PHASE_AWAITING, 0, 40 * ms) == 40 * ms,
       "a calibrated 40 s is not called late at 15 s");
 check(wpe_ai_live_threshold_ms(WPE_AI_LIVE_PHASE_AWAITING, 0, 3 * ms) == 15 * ms,
       "a short expectation never lowers the key");
 check(wpe_ai_live_threshold_ms(WPE_AI_LIVE_PHASE_AWAITING, 2, 40 * ms) == 40 * ms,
       "the expectation wins over a set key before the first byte");
 check(wpe_ai_live_threshold_ms(WPE_AI_LIVE_PHASE_STREAMING, 0, 40 * ms) == 10 * ms,
       "inside an answer the expectation does not count");
}

static wpe_ai_live_in input(int phase, long silence_ms, long now_ms, int can_ask)
{
 wpe_ai_live_in in;
 memset(&in, 0, sizeof in);
 in.phase = phase;
 in.silence_ms = silence_ms;
 in.now_ms = now_ms;
 in.notice_key_s = 2;
 in.can_ask = can_ask;
 return in;
}

/* @scenario SC-ai-runtime-46 */
static void test_step_with_probe(void)
{
 wpe_ai_live l;
 wpe_ai_live_in in;
 wpe_ai_live_verdict v = { WPE_AI_LIVE_WORKING, 100 };
 wpe_ai_live_reset(&l);
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 1000, 1000, 1);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTHING, "nothing under the threshold");
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 2000, 2000, 1);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_PROBE, "at the threshold: ask the server first");
 wpe_ai_live_probe_sent(&l, 2000);
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 2120, 2120, 1);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTHING, "while the ask is out: nothing, no second ask");
 check(wpe_ai_live_probe_answer(&l, &v) == 1, "the first answer asks for the row");
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 2240, 2240, 1);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTICE, "then the row is written");
 wpe_ai_live_notice_written(&l);
 check(l.notices == 1 && l.shown == WPE_AI_LIVE_WORKING, "one row written, stating WORKING");
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 5000, 5000, 1);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTHING, "the standing notice is quiet before 15 s");
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 17100, 17100, 1);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_PROBE, "15 s after the ask: ask again");
 wpe_ai_live_probe_sent(&l, 17100);
 check(wpe_ai_live_probe_answer(&l, &v) == 0, "the same verdict writes no new row");
 v.verdict = WPE_AI_LIVE_LOADING;
 check(wpe_ai_live_probe_answer(&l, &v) == 1, "a changed verdict writes a new row");
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 17200, 17200, 1);
 check((wpe_ai_live_step(&l, &in) & WPE_AI_LIVE_DO_NOTICE) != 0, "the step asks for it");
}

/* @scenario SC-ai-runtime-46 */
static void test_step_without_probe_and_episodes(void)
{
 wpe_ai_live l;
 wpe_ai_live_in in;
 wpe_ai_live_reset(&l);
 in = input(WPE_AI_LIVE_PHASE_PROCESS, 2500, 2500, 0);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTICE, "a backend that cannot be asked: the row at once");
 wpe_ai_live_notice_written(&l);
 in = input(WPE_AI_LIVE_PHASE_PROCESS, 40000, 40000, 0);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTHING, "and no ask, ever");
 /* the answer begins: a new silence is told again */
 wpe_ai_live_reset(&l);
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 3000, 3000, 0);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTICE, "first silence told");
 wpe_ai_live_notice_written(&l);
 in = input(WPE_AI_LIVE_PHASE_STREAMING, 100, 3200, 0);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTHING, "a byte came: the phase moved on, nothing to say");
 in = input(WPE_AI_LIVE_PHASE_STREAMING, 2500, 6000, 0);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTICE, "a later stop inside the answer is told again");
 wpe_ai_live_notice_written(&l);
 in = input(WPE_AI_LIVE_PHASE_STREAMING, 50, 6100, 0);
 wpe_ai_live_step(&l, &in);
 in = input(WPE_AI_LIVE_PHASE_STREAMING, 2500, 9000, 0);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTICE, "bytes between two stops: told again");
 in = input(WPE_AI_LIVE_PHASE_CONNECTING, 0, 9100, 1);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTHING, "connecting has its own line");
 in = input(WPE_AI_LIVE_PHASE_NONE, 99999, 9200, 1);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTHING, "no request, no notice");
}

/* @scenario SC-ai-runtime-46 */
static void test_calibration(void)
{
 long first;
 wpe_ai_live_rate_reset();
 check(wpe_ai_live_expected_ms("m", 30000) == 0, "nothing learned, nothing expected");
 wpe_ai_live_learn("m", 100, 100, 0);
 check(wpe_ai_live_expected_ms("m", 30000) == 0, "a tiny prompt teaches nothing");
 wpe_ai_live_learn("m", 30000, 30000, 5000);
 check(wpe_ai_live_expected_ms("m", 30000) == 0, "a turn that loaded the model teaches nothing");
 wpe_ai_live_learn("m", 30000, 0, 0);
 check(wpe_ai_live_expected_ms("m", 30000) == 0, "no prompt time teaches nothing");
 wpe_ai_live_learn("m", 30000, 30000, 100);
 first = wpe_ai_live_expected_ms("m", 30000);
 check(first == 30000, "1000 tok/s: 30k tokens take 30 s");
 check(wpe_ai_live_expected_ms("other", 30000) == 0, "another model starts from nothing");
 wpe_ai_live_learn("m", 30000, 15000, 100);
 check(wpe_ai_live_expected_ms("m", 30000) < first, "a faster turn lowers the expectation");
 check(wpe_ai_live_expected_ms("m", 30000) > 15000, "by a part, not at once");
 wpe_ai_live_learn("n", 1000, 1, 0);
 check(wpe_ai_live_expected_ms("n", 1000000) >= 1000000L * 1000 / WPE_AI_LIVE_RATE_MAX_TPS,
       "the speed is held to its range");
 wpe_ai_live_rate_reset();
 check(wpe_ai_live_expected_ms("n", 1000) == 0, "reset forgets");
}

static wpe_ai_live_view view(int phase)
{
 wpe_ai_live_view v;
 memset(&v, 0, sizeof v);
 v.prefix = "[agent]";
 v.phase = phase;
 v.silence_s = 12;
 v.model = "qwen3:27b";
 v.found.verdict = WPE_AI_LIVE_UNKNOWN;
 v.found.pct = WPE_AI_LIVE_PCT_UNKNOWN;
 return v;
}

/* @scenario SC-ai-runtime-46 */
static void test_words(void)
{
 char buf[WPE_AI_LIVE_LINE_MAX];
 wpe_ai_live_view v = view(WPE_AI_LIVE_PHASE_AWAITING);
 v.found.verdict = WPE_AI_LIVE_WORKING;
 v.found.pct = 100;
 v.expected_s = 40;
 v.answer_limit_s = 600;
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "[agent] no answer for 12s") == buf, "the row names the silence");
 check(strstr(buf, "qwen3:27b loaded, 100% GPU") != NULL, "and what the server reports");
 check(strstr(buf, "expected ~40s") != NULL, "and the usual time");
 check(strstr(buf, "ends at 600s (AIAnswerTimeout)") != NULL, "and when the editor itself would end it");
 check(strstr(buf, "Esc cancel") != NULL, "and the key");
 check(strstr(buf, "Alt-G") == NULL, "no key that is not bound yet");
 check(strstr(buf, "Alt-G L") == NULL, "retry is not offered");
 v.found.pct = 48;
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "48% GPU: slow") != NULL, "a model partly on the CPU is called slow");
 v.found.verdict = WPE_AI_LIVE_LOADING;
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "loading the model") != NULL, "LOADING in words");
 v.found.verdict = WPE_AI_LIVE_BUSY_OTHER;
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "another model") != NULL, "BUSY_OTHER in words");
 v.found.verdict = WPE_AI_LIVE_UNKNOWN;
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "connection open, server silent") != NULL, "UNKNOWN in words");
 v = view(WPE_AI_LIVE_PHASE_STREAMING);
 v.is_test = 1;
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "stream stopped for 12s") != NULL, "a stop inside the answer");
 check(strstr(buf, "AIAnswerTimeout") == NULL, "the answer deadline is named before the first byte only");
 check(strstr(buf, "test backend") != NULL, "the test backend says so");
 v = view(WPE_AI_LIVE_PHASE_PROCESS);
 v.prefix = "[AI]";
 v.is_process = 1;
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "the claude CLI is working (process alive) 12s") != NULL, "a command-line backend");
 check(strstr(buf, "stream stopped") == NULL && strstr(buf, "Alt-G L") == NULL,
       "no stream words and no retry for a child");
 v = view(WPE_AI_LIVE_PHASE_AWAITING);
 v.tokens = 31000;
 v.expected_s = 40;
 wpe_ai_live_wait_words(&v, buf, sizeof buf);
 check(!strcmp(buf, "model reading the prompt (~31k tokens) | usually 40s"), "the waiting line before the first byte");
 v.tokens = 800;
 v.expected_s = 0;
 wpe_ai_live_wait_words(&v, buf, sizeof buf);
 check(!strcmp(buf, "model reading the prompt (~800 tokens)"), "uncalibrated: no usually");
 v = view(WPE_AI_LIVE_PHASE_STREAMING);
 wpe_ai_live_wait_words(&v, buf, sizeof buf);
 check(buf[0] == '\0', "inside an answer the line adds nothing");
 v = view(WPE_AI_LIVE_PHASE_CONNECTING);
 v.peer = "localhost:11434";
 wpe_ai_live_wait_words(&v, buf, sizeof buf);
 check(!strcmp(buf, "connecting to localhost:11434"), "connecting names the server");
 v = view(WPE_AI_LIVE_PHASE_AWAITING);
 v.noticed = 1;
 v.found.verdict = WPE_AI_LIVE_LOADING;
 wpe_ai_live_wait_words(&v, buf, sizeof buf);
 check(strstr(buf, "loading the model") != NULL, "once the notice stands the line agrees with it");
}

/* @scenario SC-ai-runtime-52 */
static void test_the_keys_are_named_only_when_on_offer(void)
{
 char buf[WPE_AI_LIVE_LINE_MAX];
 wpe_ai_live_view v = view(WPE_AI_LIVE_PHASE_AWAITING);
 v.keep_key = "Alt-G W";
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "Alt-G W keep waiting") != NULL, "Keep waiting is named as the table spells the key");
 check(strstr(buf, "Alt-G L") == NULL, "Retry is not named when it is not on offer");
 v.retry_key = "Alt-G L";
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "Alt-G L retry with less context") != NULL, "Retry is named when it is on offer");
 check(strstr(buf, "Alt-G W keep waiting | Alt-G L retry with less context | Esc cancel") != NULL,
       "the keys come before Esc, in order");
 v.keep_key = "Ctrl-K";
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "Ctrl-K keep waiting") != NULL && strstr(buf, "Alt-G W") == NULL,
       "a rebound key is named as bound");
 v = view(WPE_AI_LIVE_PHASE_PROCESS);
 v.is_process = 1;
 v.keep_key = "Alt-G W";
 wpe_ai_live_notice_text(&v, buf, sizeof buf);
 check(strstr(buf, "Alt-G W keep waiting") != NULL && strstr(buf, "Alt-G L") == NULL,
       "a command-line backend gets Keep waiting and no retry");
}

/* @scenario SC-ai-runtime-53 */
static void test_keep_waiting_puts_the_next_notice_one_notice_time_later(void)
{
 wpe_ai_live l;
 wpe_ai_live_in in;
 wpe_ai_live_reset(&l);
 check(!wpe_ai_live_notice_stands(&l), "no notice, no keys");
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 2000, 2000, 0);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTICE, "the first notice at the key's time");
 wpe_ai_live_notice_written(&l);
 check(wpe_ai_live_notice_stands(&l), "the keys are on offer while the row stands");
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 2600, 2600, 0);
 wpe_ai_live_step(&l, &in);
 wpe_ai_live_keep_waiting(&l);
 check(l.kept == 1 && !wpe_ai_live_notice_stands(&l), "kept once, the row is put away");
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 4500, 4500, 0);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTHING, "before one notice time after the choice: quiet");
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 4600, 4600, 0);
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTICE, "one notice time after the choice: told again");
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 4700, 4700, 0);
 in.expected_ms = 40000;
 wpe_ai_live_notice_written(&l);
 wpe_ai_live_keep_waiting(&l);
 in = input(WPE_AI_LIVE_PHASE_AWAITING, 6800, 6800, 0);
 in.expected_ms = 40000;
 check(wpe_ai_live_step(&l, &in) == WPE_AI_LIVE_DO_NOTICE,
       "after a choice the notice time is the key's, not the expectation's");
 wpe_ai_live_notice_written(&l);
 in = input(WPE_AI_LIVE_PHASE_STREAMING, 100, 7000, 0);
 wpe_ai_live_step(&l, &in);
 check(l.defer_ms == 0, "bytes came: the choice is forgotten");
}

static wpe_ai_live_policy_in policy_in(int policy, int phase, int verdict, int retry)
{
 wpe_ai_live_policy_in p;
 memset(&p, 0, sizeof p);
 p.policy = policy;
 p.phase = phase;
 p.verdict = verdict;
 p.retry = retry;
 p.silence_ms = 20000;
 p.expected_ms = 10000;
 return p;
}

/* @scenario SC-ai-runtime-55 */
static void test_the_policy_decides_at_a_notice(void)
{
 wpe_ai_live_policy_in p;
 p = policy_in(WPE_AI_LIVE_POLICY_ASK, WPE_AI_LIVE_PHASE_STREAMING, WPE_AI_LIVE_WORKING, WPE_AI_LIVE_RETRY_NOW);
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_NONE, "ask leaves it to the user");
 p.policy = WPE_AI_LIVE_POLICY_WAIT;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_KEEP, "wait keeps waiting");
 p.policy = WPE_AI_LIVE_POLICY_CANCEL;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_END, "cancel ends it");
 p.phase = WPE_AI_LIVE_PHASE_PROCESS;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_NONE, "a command-line child is not the policy's");
 p = policy_in(WPE_AI_LIVE_POLICY_RETRY, WPE_AI_LIVE_PHASE_STREAMING, WPE_AI_LIVE_WORKING, WPE_AI_LIVE_RETRY_NOW);
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_RETRY, "retry sends it again shorter");
 p.verdict = WPE_AI_LIVE_UNKNOWN;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_RETRY, "an unknown server is retried too");
 p.verdict = WPE_AI_LIVE_LOADING;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_KEEP, "a model that is loading is waited for");
 p.verdict = WPE_AI_LIVE_BUSY_OTHER;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_KEEP, "another model's turn is waited for");
 p.verdict = WPE_AI_LIVE_WORKING;
 p.retry = WPE_AI_LIVE_RETRY_SPENT;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_END, "the retries used up end the run");
 p.verdict = WPE_AI_LIVE_LOADING;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_KEEP, "even then a loading model is waited for");
 p.verdict = WPE_AI_LIVE_WORKING;
 p.retry = WPE_AI_LIVE_RETRY_LATER;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_KEEP, "nothing to fold yet: wait");
 p.retry = WPE_AI_LIVE_RETRY_NEVER;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_KEEP, "a task that cannot be folded: wait");
 p = policy_in(WPE_AI_LIVE_POLICY_RETRY, WPE_AI_LIVE_PHASE_AWAITING, WPE_AI_LIVE_WORKING, WPE_AI_LIVE_RETRY_NOW);
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_RETRY, "before the first byte, past the measured time: retry");
 p.silence_ms = 9000;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_KEEP, "before the measured time has passed: wait");
 p.silence_ms = 20000;
 p.expected_ms = 0;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_KEEP, "nothing measured and no first byte: wait");
 p.policy = WPE_AI_LIVE_POLICY_CANCEL;
 check(wpe_ai_live_policy_act(&p) == WPE_AI_LIVE_ACT_END, "cancel does not wait for a measurement");
}

/* @scenario SC-ai-runtime-55 */
static void test_the_line_that_ends_the_request_names_the_key(void)
{
 char buf[WPE_AI_LIVE_LINE_MAX];
 wpe_ai_live_policy_stop_text(WPE_AI_LIVE_POLICY_CANCEL, "h:1", 12, 0, buf, sizeof buf);
 check(strstr(buf, "h:1") != NULL && strstr(buf, "12s") != NULL && strstr(buf, "AIStallPolicy") != NULL,
       "cancel: the server, the silence and the key");
 wpe_ai_live_policy_stop_text(WPE_AI_LIVE_POLICY_RETRY, NULL, 12, 3, buf, sizeof buf);
 check(strstr(buf, "3 retries") != NULL && strstr(buf, "AIStallPolicy") != NULL, "retry: how many and the key");
}

/* @scenario SC-ai-runtime-46 */
static void test_expected_time_fits_a_32_bit_long(void)
{
 wpe_ai_live_rate_reset();
 wpe_ai_live_learn("m", 1000, 1000000, 0);        /* 1 tok/s: held to the least speed */
 check(wpe_ai_live_expected_ms("m", WPE_AI_LIVE_LEARN_MAX_TOKENS) <= WPE_AI_LIVE_LEARN_MAX_MS,
       "the expectation never passes a day, so it fits a 32-bit long");
 wpe_ai_live_rate_reset();
}

int main(void)
{
 test_the_keys_are_named_only_when_on_offer();
 test_keep_waiting_puts_the_next_notice_one_notice_time_later();
 test_the_policy_decides_at_a_notice();
 test_the_line_that_ends_the_request_names_the_key();
 test_expected_time_fits_a_32_bit_long();
 test_verdicts();
 test_answers();
 test_absurd_figures();
 test_threshold();
 test_step_with_probe();
 test_step_without_probe_and_episodes();
 test_calibration();
 test_words();
 if (fail) {
  printf("%d check(s) failed\n", fail);
  return 1;
 }
 printf("test_ai_live: ok\n");
 return 0;
}
