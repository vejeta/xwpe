/* we_ai_live.c -- see we_ai_live.h. */
#include <stdlib.h>
#include <string.h>
#include <json-c/json.h>

#include "we_fmt.h"
#include "we_ai_live.h"

#define LV_MS_PER_S      1000L
#define LV_PERCENT       100L
#define LV_K             1000L
#define LV_NO_TIME       (-1L)
#define LV_RATE_OLD      3        /* a new speed weighs 1 part in LV_RATE_OLD + 1 */
#define LV_MODEL_MAX     200
#define LV_LATEST        ":latest"
#define LV_PART_MAX      160
#define LV_SEP           " | "

/* The speed the model was last measured at: tokens of prompt per second.  One
 * model at a time, as the window ratio of we_ai_budget.c: a new model starts
 * from nothing. */
static char g_rate_model[LV_MODEL_MAX];
static long g_rate_tps;

void wpe_ai_live_reset(wpe_ai_live *l)
{
 memset(l, 0, sizeof *l);
 l->probe_at_ms = LV_NO_TIME;
 l->found.verdict = WPE_AI_LIVE_UNKNOWN;
 l->found.pct = WPE_AI_LIVE_PCT_UNKNOWN;
 l->shown = WPE_AI_LIVE_UNKNOWN;
}

/**
 * lv_default_s - The built-in notice time of a phase, in seconds.
 * @phase: WPE_AI_LIVE_PHASE_*.
 *
 * Before the first byte (and for a command-line child, which has no first
 * byte before its end) the model may be reading a long prompt; inside an
 * answer a gap of a few seconds already means the server stopped.
 */
static long lv_default_s(int phase)
{
 if (phase == WPE_AI_LIVE_PHASE_STREAMING)
  return WPE_AI_LIVE_NOTICE_STREAM_S;
 return WPE_AI_LIVE_NOTICE_FIRST_S;
}

/**
 * lv_key_ms - The notice time of a phase as the user set it, in milliseconds.
 * @phase: WPE_AI_LIVE_PHASE_*; @notice_key_s: AIStallNotice, 0 = the built-in pair.
 */
static long lv_key_ms(int phase, int notice_key_s)
{
 return (notice_key_s > 0 ? (long)notice_key_s : lv_default_s(phase)) * LV_MS_PER_S;
}

/**
 * wpe_ai_live_threshold_ms - How long a silence lasts before the user is told.
 * @phase: the phase; @notice_key_s: AIStallNotice, 0 = the built-in pair;
 * @expected_ms: what a prompt this size usually takes, 0 = not learned.
 *
 * What the user gets: a prompt the editor has measured at forty seconds is
 * not called late at fifteen.  Before the first byte the notice waits for the
 * longer of the key and the expected time; inside an answer only the key.
 * Return: milliseconds of silence.
 */
long wpe_ai_live_threshold_ms(int phase, int notice_key_s, long expected_ms)
{
 long key_ms = lv_key_ms(phase, notice_key_s);
 if (phase == WPE_AI_LIVE_PHASE_AWAITING && expected_ms > key_ms)
  return expected_ms;
 return key_ms;
}

/**
 * lv_begin_episode - A new silence starts: the phase changed or bytes came.
 * @l: the state; @phase: the phase now.
 *
 * The probe in flight is not touched (its answer is still the server's
 * word); what the pane shows is kept, so a second silence of the same
 * request names the server's last known verdict at once.
 */
static void lv_begin_episode(wpe_ai_live *l, int phase)
{
 l->phase = phase;
 l->noticed = 0;
 l->written = 0;
 l->answered = 0;
 l->probe_at_ms = LV_NO_TIME;
 l->last_silence_ms = 0;
 l->defer_ms = 0;
}

/**
 * lv_due_ms - The silence at which the next notice comes.
 * @l: the state; @in: the step's facts.
 *
 * The first notice of a silence comes at its threshold.  A user who chose to
 * keep waiting is told again one notice time after that choice, whatever the
 * expected time of the prompt was.
 */
static long lv_due_ms(const wpe_ai_live *l, const wpe_ai_live_in *in)
{
 if (l->defer_ms > 0)
  return l->defer_ms + lv_key_ms(in->phase, in->notice_key_s);
 return wpe_ai_live_threshold_ms(in->phase, in->notice_key_s, in->expected_ms);
}

/**
 * lv_phase_counts - Is this a phase whose silence the user is told about?
 * @phase: WPE_AI_LIVE_PHASE_*.
 *
 * Connecting and sending have their own deadlines and their own lines; the
 * silence that matters starts once the request is out.
 */
static int lv_phase_counts(int phase)
{
 return phase == WPE_AI_LIVE_PHASE_AWAITING || phase == WPE_AI_LIVE_PHASE_STREAMING ||
        phase == WPE_AI_LIVE_PHASE_PROCESS;
}

/**
 * lv_first_notice - What a silence that just crossed its threshold needs.
 * @l: the state; @in: the step's facts.
 *
 * The row waits for the server's answer when the backend can be asked, so
 * the user reads one row that says what the server reports, not a row that
 * says "asking" and a second one a moment later.
 * Return: WPE_AI_LIVE_DO_* bits.
 */
static int lv_first_notice(wpe_ai_live *l, const wpe_ai_live_in *in)
{
 int act = WPE_AI_LIVE_DO_NOTHING;
 if (in->can_ask && !l->probe_busy && l->probe_at_ms == LV_NO_TIME && !l->answered)
  act |= WPE_AI_LIVE_DO_PROBE;
 if (!in->can_ask || l->answered)
  act |= WPE_AI_LIVE_DO_NOTICE;
 return act;
}

/**
 * lv_standing_notice - What a notice that is on the pane needs.
 * @l: the state; @in: the step's facts.
 *
 * The server is asked again every WPE_AI_LIVE_PROBE_EVERY_MS; a new row is
 * written only when the verdict changed from the one the row on the pane
 * states.
 * Return: WPE_AI_LIVE_DO_* bits.
 */
static int lv_standing_notice(wpe_ai_live *l, const wpe_ai_live_in *in)
{
 int act = WPE_AI_LIVE_DO_NOTHING;
 if (in->can_ask && !l->probe_busy && in->now_ms - l->probe_at_ms >= WPE_AI_LIVE_PROBE_EVERY_MS)
  act |= WPE_AI_LIVE_DO_PROBE;
 if (l->answered && l->found.verdict != l->shown)
  act |= WPE_AI_LIVE_DO_NOTICE;
 return act;
}

/**
 * wpe_ai_live_step - One heartbeat: does the silence need a word or an ask?
 * @l: the request's state; @in: the phase, the silence and the settings.
 *
 * What the user gets: the notice at the moment the silence is long enough
 * and never before, a fresh ask of the server every fifteen seconds while
 * it stands, and a silence that ends (a byte came, the phase moved on)
 * forgotten, so the next one is told again.
 * Return: a set of WPE_AI_LIVE_DO_* bits.
 */
int wpe_ai_live_step(wpe_ai_live *l, const wpe_ai_live_in *in)
{
 if (!lv_phase_counts(in->phase)) {
  lv_begin_episode(l, in->phase);
  return WPE_AI_LIVE_DO_NOTHING;
 }
 if (in->phase != l->phase || in->silence_ms < l->last_silence_ms)
  lv_begin_episode(l, in->phase);
 l->last_silence_ms = in->silence_ms;
 if (!l->noticed) {
  if (in->silence_ms < lv_due_ms(l, in))
   return WPE_AI_LIVE_DO_NOTHING;
  l->noticed = 1;
 }
 if (!l->written)
  return lv_first_notice(l, in);
 return lv_standing_notice(l, in);
}

void wpe_ai_live_probe_sent(wpe_ai_live *l, long now_ms)
{
 l->probe_busy = 1;
 l->probe_at_ms = now_ms;
}

/**
 * wpe_ai_live_probe_answer - Take what an ask of the server found.
 * @l: the state; @v: the finding.
 *
 * Return: 1 when the notice row on the pane must be written (again): the
 * first answer of a silence whose row waited for it, or an answer that
 * differs from the verdict the row states.
 */
int wpe_ai_live_probe_answer(wpe_ai_live *l, const wpe_ai_live_verdict *v)
{
 l->probe_busy = 0;
 l->found = *v;
 l->answered = 1;
 if (!l->noticed)
  return 0;
 return !l->written || v->verdict != l->shown;
}

void wpe_ai_live_notice_written(wpe_ai_live *l)
{
 l->written = 1;
 l->shown = l->found.verdict;
 l->notices++;
}

void wpe_ai_live_probe_cancelled(wpe_ai_live *l)
{
 l->probe_busy = 0;
}

/**
 * wpe_ai_live_keep_waiting - The user (or the policy) chooses to wait on.
 * @l: the request's state.
 *
 * What the user gets: Alt-G W puts the notice away for one more notice time.
 * The request is not touched and nothing ends; the server is asked again and
 * the notice returns, with what it now reports, if the silence still lasts.
 */
void wpe_ai_live_keep_waiting(wpe_ai_live *l)
{
 long silence = l->last_silence_ms;
 lv_begin_episode(l, l->phase);
 l->defer_ms = silence;
 l->kept++;
}

/**
 * wpe_ai_live_notice_stands - Is the user being told about a long wait?
 * @l: the request's state.
 *
 * The keys of the notice (Alt-G W, Alt-G L) are offered exactly while its row
 * is the last word on the pane.
 * Return: 1 while a notice row stands.
 */
int wpe_ai_live_notice_stands(const wpe_ai_live *l)
{
 return l->written;
}

/**
 * lv_policy_may_retry - May the retry policy send the turn again for this silence?
 * @in: what the policy is told.
 *
 * Not while the model is loading or busy with another (a shorter prompt does
 * not make a load faster), and before the first byte only once the editor has
 * measured how long a prompt of this size takes and that time has passed: a
 * first turn has nothing to fold.
 */
static int lv_policy_may_retry(const wpe_ai_live_policy_in *in)
{
 if (in->verdict == WPE_AI_LIVE_LOADING || in->verdict == WPE_AI_LIVE_BUSY_OTHER)
  return 0;
 if (in->phase == WPE_AI_LIVE_PHASE_AWAITING)
  return in->expected_ms > 0 && in->silence_ms >= in->expected_ms;
 return 1;
}

/**
 * lv_policy_retry_act - What the retry policy does at a notice.
 * @in: what the policy is told.
 */
static int lv_policy_retry_act(const wpe_ai_live_policy_in *in)
{
 if (!lv_policy_may_retry(in))
  return WPE_AI_LIVE_ACT_KEEP;
 if (in->retry == WPE_AI_LIVE_RETRY_SPENT)
  return WPE_AI_LIVE_ACT_END;
 if (in->retry == WPE_AI_LIVE_RETRY_NOW)
  return WPE_AI_LIVE_ACT_RETRY;
 return WPE_AI_LIVE_ACT_KEEP;
}

/**
 * wpe_ai_live_policy_act - What AIStallPolicy does at a notice.
 * @in: the policy, the phase, what the server reported and whether a retry is open.
 *
 * What the user gets: a run nobody watches is not left to hang on a stalled
 * server, and one that is only slow is not cut short.  "ask" leaves the
 * choice to the person at the keys; "wait" keeps waiting; "cancel" ends the
 * request at the notice; "retry" sends the turn again with less context while
 * that can help, ends the run when the retries are used up, and waits when a
 * shorter prompt cannot help (the model is loading or busy with another).
 * Return: WPE_AI_LIVE_ACT_*.
 */
int wpe_ai_live_policy_act(const wpe_ai_live_policy_in *in)
{
 if (in->phase == WPE_AI_LIVE_PHASE_PROCESS)
  return WPE_AI_LIVE_ACT_NONE;
 switch (in->policy) {
 case WPE_AI_LIVE_POLICY_WAIT:
  return WPE_AI_LIVE_ACT_KEEP;
 case WPE_AI_LIVE_POLICY_CANCEL:
  return WPE_AI_LIVE_ACT_END;
 case WPE_AI_LIVE_POLICY_RETRY:
  return lv_policy_retry_act(in);
 default:
  return WPE_AI_LIVE_ACT_NONE;
 }
}

/**
 * wpe_ai_live_policy_stop_text - The line that says the policy ended the request.
 * @policy: WPE_AI_LIVE_POLICY_*; @peer: host:port, or NULL; @silence_s: how long the server was
 * silent; @retries: how many retries the run made; @buf, @n: the line.
 *
 * The line names the key, so the user who reads it knows what to change.
 */
void wpe_ai_live_policy_stop_text(int policy, const char *peer, long silence_s, int retries,
                                  char *buf, size_t n)
{
 const char *from = peer && *peer ? peer : "the server";
 if (policy == WPE_AI_LIVE_POLICY_RETRY)
  wpe_fmt_shown(buf, n, "no answer from %s after %d retries with less context, silent for %lds (AIStallPolicy)",
                from, retries, silence_s);
 else
  wpe_fmt_shown(buf, n, "no answer from %s for %lds: cancelled by AIStallPolicy", from, silence_s);
}

/* ----- the verdicts ------------------------------------------------------- */

int wpe_ai_live_same_model(const char *loaded, const char *wanted)
{
 size_t ll, wl;
 if (!loaded || !wanted || !*loaded || !*wanted)
  return 0;
 if (!strcmp(loaded, wanted))
  return 1;
 ll = strlen(loaded);
 wl = strlen(wanted);
 if (!strchr(wanted, ':') && ll == wl + strlen(LV_LATEST) &&
     !strncmp(loaded, wanted, wl) && !strcmp(loaded + wl, LV_LATEST))
  return 1;
 if (!strchr(loaded, ':') && wl == ll + strlen(LV_LATEST) &&
     !strncmp(wanted, loaded, ll) && !strcmp(wanted + ll, LV_LATEST))
  return 1;
 return 0;
}

/**
 * lv_entry_name - The name an entry of the server's list answers to.
 * @it: one entry; @key: "name" or "model".
 * Return: its text, or NULL.
 */
static const char *lv_entry_name(struct json_object *it, const char *key)
{
 struct json_object *v;
 if (!json_object_object_get_ex(it, key, &v) || json_object_get_type(v) != json_type_string)
  return NULL;
 return json_object_get_string(v);
}

/**
 * lv_entry_is_ours - Does this listed model stand for the one the request named?
 * @it: one entry; @model: the request's model.
 */
static int lv_entry_is_ours(struct json_object *it, const char *model)
{
 return wpe_ai_live_same_model(lv_entry_name(it, "name"), model) ||
        wpe_ai_live_same_model(lv_entry_name(it, "model"), model);
}

/**
 * lv_entry_gpu_pct - How much of a listed model sits on the GPU.
 * @it: one entry.
 * Return: the share in percent, or WPE_AI_LIVE_PCT_UNKNOWN when the entry
 * does not give both sizes.
 */
static int lv_entry_gpu_pct(struct json_object *it)
{
 struct json_object *sz, *vr;
 long long size, vram;
 if (!json_object_object_get_ex(it, "size", &sz) ||
     !json_object_object_get_ex(it, "size_vram", &vr))
  return WPE_AI_LIVE_PCT_UNKNOWN;
 size = json_object_get_int64(sz);
 vram = json_object_get_int64(vr);
 if (size <= 0 || vram < 0)
  return WPE_AI_LIVE_PCT_UNKNOWN;
 if (vram >= size)
  return (int)LV_PERCENT;
 /* In floating point: a size near the top of a 64-bit count must not overflow
    the product. */
 return (int)((double)vram * (double)LV_PERCENT / (double)size);
}

/**
 * lv_set - Fill a verdict.
 */
static void lv_set(wpe_ai_live_verdict *out, int verdict, int pct)
{
 out->verdict = verdict;
 out->pct = pct;
}

/**
 * wpe_ai_live_parse_ps - Read the server's list of loaded models into a verdict.
 * @body: the answer to GET /api/ps; @model: the model the request named;
 * @out: the finding.
 *
 * What the user gets: a slow turn is explained by what the server says, not
 * guessed.  Our model listed is WORKING with its GPU share; nothing listed is
 * LOADING; only other models listed is BUSY_OTHER; anything that is not the
 * documented shape is UNKNOWN, never a reason to end the request.
 */
void wpe_ai_live_parse_ps(const char *body, const char *model, wpe_ai_live_verdict *out)
{
 struct json_object *o, *arr, *it;
 int i, len;
 lv_set(out, WPE_AI_LIVE_UNKNOWN, WPE_AI_LIVE_PCT_UNKNOWN);
 o = body ? json_tokener_parse(body) : NULL;
 if (!o)
  return;
 if (!json_object_object_get_ex(o, "models", &arr) || json_object_get_type(arr) != json_type_array) {
  json_object_put(o);
  return;
 }
 len = (int)json_object_array_length(arr);
 lv_set(out, len > 0 ? WPE_AI_LIVE_BUSY_OTHER : WPE_AI_LIVE_LOADING, WPE_AI_LIVE_PCT_UNKNOWN);
 for (i = 0; i < len; i++) {
  it = json_object_array_get_idx(arr, i);
  if (json_object_get_type(it) == json_type_object && lv_entry_is_ours(it, model)) {
   lv_set(out, WPE_AI_LIVE_WORKING, lv_entry_gpu_pct(it));
   break;
  }
 }
 json_object_put(o);
}

/**
 * wpe_ai_live_answer_verdict - The verdict of an ask, whatever way it ended.
 * @how: WPE_AI_LIVE_ANS_*; @status: the HTTP status, 0 when none came;
 * @body: the body; @model: the request's model; @out: the finding.
 *
 * A refused connect is GONE: nobody listens at the address, and the request
 * ends as a transport error.  Everything else is UNKNOWN: a probe that timed
 * out (a busy machine can miss a three second probe), a connection accepted
 * and then closed, a refusal status or a body of another shape say nothing
 * of whether the server still serves the request.
 */
void wpe_ai_live_answer_verdict(int how, int status, const char *body,
                                const char *model, wpe_ai_live_verdict *out)
{
 lv_set(out, WPE_AI_LIVE_UNKNOWN, WPE_AI_LIVE_PCT_UNKNOWN);
 if (how == WPE_AI_LIVE_ANS_REFUSED) {
  lv_set(out, WPE_AI_LIVE_GONE, WPE_AI_LIVE_PCT_UNKNOWN);
  return;
 }
 if (how == WPE_AI_LIVE_ANS_DONE && status == 200)
  wpe_ai_live_parse_ps(body, model, out);
}

const char *wpe_ai_live_verdict_name(int verdict)
{
 switch (verdict) {
 case WPE_AI_LIVE_WORKING:    return "working";
 case WPE_AI_LIVE_LOADING:    return "loading";
 case WPE_AI_LIVE_BUSY_OTHER: return "busy-other";
 case WPE_AI_LIVE_GONE:       return "gone";
 default:                     return "unknown";
 }
}

/* ----- the learned prompt speed ------------------------------------------- */

void wpe_ai_live_rate_reset(void)
{
 WPE_FMT_SHOWN(g_rate_model, "%s", "");
 g_rate_tps = 0;
}

/**
 * lv_clamped_rate - A prompt speed held to the range a machine can have.
 * @tps: tokens per second.
 */
static long lv_clamped_rate(long long tps)
{
 if (tps < WPE_AI_LIVE_RATE_MIN_TPS)
  return WPE_AI_LIVE_RATE_MIN_TPS;
 if (tps > WPE_AI_LIVE_RATE_MAX_TPS)
  return WPE_AI_LIVE_RATE_MAX_TPS;
 return (long)tps;
}

/**
 * wpe_ai_live_learn - Teach the prompt speed of a model from a finished turn.
 * @model: the model; @prompt_tokens: what the server read; @prompt_ms: the
 * time it took; @load_ms: the time the server spent loading the model.
 *
 * What the user gets: after a first turn the waiting line says how long a
 * prompt of this size usually takes.  A turn that loaded the model, read a
 * tiny prompt or reported no time teaches nothing: its figure would be the
 * load, or noise.  The speed moves a part at a time and stays in range.
 */
void wpe_ai_live_learn(const char *model, long prompt_tokens, long prompt_ms, long load_ms)
{
 long tps;
 if (!model || !*model || strlen(model) >= sizeof g_rate_model)
  return;
 if (prompt_tokens < WPE_AI_LIVE_LEARN_MIN_TOKENS || prompt_ms <= 0 ||
     load_ms > WPE_AI_LIVE_LEARN_MAX_LOAD_MS)
  return;
 if (prompt_tokens > WPE_AI_LIVE_LEARN_MAX_TOKENS || prompt_ms > WPE_AI_LIVE_LEARN_MAX_MS)
  return;                /* a wrong figure: it must not move the notice */
 tps = lv_clamped_rate((long long)prompt_tokens * LV_MS_PER_S / prompt_ms);
 if (strcmp(g_rate_model, model) || g_rate_tps <= 0) {
  WPE_FMT_SHOWN(g_rate_model, "%s", model);
  g_rate_tps = tps;
  return;
 }
 g_rate_tps = lv_clamped_rate((g_rate_tps * LV_RATE_OLD + tps) / (LV_RATE_OLD + 1));
}

long wpe_ai_live_expected_ms(const char *model, long prompt_tokens)
{
 long long ms;
 if (!model || strcmp(g_rate_model, model) || g_rate_tps <= 0 || prompt_tokens <= 0)
  return 0;
 if (prompt_tokens > WPE_AI_LIVE_LEARN_MAX_TOKENS)
  prompt_tokens = WPE_AI_LIVE_LEARN_MAX_TOKENS;
 ms = (long long)prompt_tokens * LV_MS_PER_S / g_rate_tps;
 if (ms > WPE_AI_LIVE_LEARN_MAX_MS)
  ms = WPE_AI_LIVE_LEARN_MAX_MS;       /* what a 32-bit long can hold, and a day is already a wrong figure */
 return (long)ms;
}

/* ----- the words ---------------------------------------------------------- */

/**
 * lv_tokens_text - A token count the way the user reads it: "~800" or "~31k".
 * @tokens: the count; @buf, @n: the text.
 */
static void lv_tokens_text(long tokens, char *buf, size_t n)
{
 if (tokens < LV_K)
  wpe_fmt_shown(buf, n, "~%ld", tokens);
 else
  wpe_fmt_shown(buf, n, "~%ldk", (tokens + LV_K / 2) / LV_K);
}

/**
 * lv_gpu_words - What the server says about a model it has loaded.
 * @v: the view; @buf, @n: the text.
 */
static void lv_gpu_words(const wpe_ai_live_view *v, char *buf, size_t n)
{
 const char *name = v->model && *v->model ? v->model : "the model";
 if (v->found.pct == WPE_AI_LIVE_PCT_UNKNOWN)
  wpe_fmt_shown(buf, n, "%s loaded", name);
 else if (v->found.pct >= LV_PERCENT)
  wpe_fmt_shown(buf, n, "%s loaded, %d%% GPU", name, v->found.pct);
 else
  wpe_fmt_shown(buf, n, "%s loaded, %d%% GPU: slow", name, v->found.pct);
}

/**
 * lv_server_words - What the server reports, in a few words.
 * @v: the view; @buf, @n: the text.
 *
 * Empty when nothing was learned yet (the first ask has not answered).
 */
static void lv_server_words(const wpe_ai_live_view *v, char *buf, size_t n)
{
 wpe_fmt_shown(buf, n, "%s", "");
 if (v->is_process)
  return;
 if (v->is_test) {
  wpe_fmt_shown(buf, n, "test backend");
  return;
 }
 switch (v->found.verdict) {
 case WPE_AI_LIVE_WORKING:
  lv_gpu_words(v, buf, n);
  break;
 case WPE_AI_LIVE_LOADING:
  wpe_fmt_shown(buf, n, "loading the model");
  break;
 case WPE_AI_LIVE_BUSY_OTHER:
  wpe_fmt_shown(buf, n, "another model is loaded, not this one");
  break;
 default:
  wpe_fmt_shown(buf, n, "connection open, server silent");
  break;
 }
}

/**
 * lv_silence_words - What is silent and for how long.
 * @v: the view; @buf, @n: the text.
 */
static void lv_silence_words(const wpe_ai_live_view *v, char *buf, size_t n)
{
 if (v->phase == WPE_AI_LIVE_PHASE_STREAMING)
  wpe_fmt_shown(buf, n, "stream stopped for %lds", v->silence_s);
 else if (v->phase == WPE_AI_LIVE_PHASE_PROCESS)
  wpe_fmt_shown(buf, n, "%s is working (process alive) %lds",
                v->process_name ? v->process_name : "the claude CLI", v->silence_s);
 else
  wpe_fmt_shown(buf, n, "no answer for %lds", v->silence_s);
}

/**
 * lv_add_part - Append one part to a line, with the separator.
 * @buf, @n: the line; @part: the words, skipped when empty.
 */
static void lv_add_part(char *buf, size_t n, const char *part)
{
 size_t used = strlen(buf);
 if (!*part)
  return;
 if (used)
  wpe_fmt_shown(buf + used, n - used, LV_SEP "%s", part);
 else
  wpe_fmt_shown(buf, n, "%s", part);
}

/**
 * lv_limit_words - When a request that has no first byte yet ends by itself.
 * @v: the view; @buf, @n: the text.
 *
 * The notice ends nothing, and the answer deadline still stands; saying so
 * keeps the user from reading "keep waiting" as "waiting is free".
 */
static void lv_limit_words(const wpe_ai_live_view *v, char *buf, size_t n)
{
 wpe_fmt_shown(buf, n, "%s", "");
 if (v->phase == WPE_AI_LIVE_PHASE_AWAITING && v->answer_limit_s > 0)
  wpe_fmt_shown(buf, n, "ends at %ds (AIAnswerTimeout)", v->answer_limit_s);
}

/**
 * lv_key_words - The keys after Alt-G the user has while the notice stands.
 * @v: the view; @buf, @n: the text ("" when none is on offer).
 *
 * The keys are named as the key table spells them (the caller reads them
 * there), so a rebinding changes the notice with it; a key that is not on
 * offer is not named.
 */
static void lv_key_words(const wpe_ai_live_view *v, char *buf, size_t n)
{
 char part[LV_PART_MAX];
 wpe_fmt_shown(buf, n, "%s", "");
 if (v->keep_key && *v->keep_key) {
  WPE_FMT_SHOWN(part, "%s keep waiting", v->keep_key);
  lv_add_part(buf, n, part);
 }
 if (v->retry_key && *v->retry_key) {
  WPE_FMT_SHOWN(part, "%s retry with less context", v->retry_key);
  lv_add_part(buf, n, part);
 }
}

/**
 * wpe_ai_live_notice_text - The notice row the user reads when a wait runs long.
 * @v: what is known; @buf, @n: the row.
 *
 * "[agent] no answer for 48s | qwen3:27b loaded, 100% GPU | expected ~40s |
 * ends at 600s (AIAnswerTimeout) | <key> keep waiting | Esc cancel".  It says what is silent, what
 * the server reports, how long a prompt of this size usually takes, when the
 * editor itself would end the wait, and the key the user has.  A command-line
 * backend gets the same row with its process.
 */
void wpe_ai_live_notice_text(const wpe_ai_live_view *v, char *buf, size_t n)
{
 char part[LV_PART_MAX];
 lv_silence_words(v, part, sizeof part);
 wpe_fmt_shown(buf, n, "%s %s", v->prefix ? v->prefix : "[AI]", part);
 lv_server_words(v, part, sizeof part);
 lv_add_part(buf, n, part);
 WPE_FMT_SHOWN(part, "%s", "");
 if (v->expected_s > 0)
  WPE_FMT_SHOWN(part, "expected ~%lds", v->expected_s);
 lv_add_part(buf, n, part);
 lv_limit_words(v, part, sizeof part);
 lv_add_part(buf, n, part);
 lv_key_words(v, part, sizeof part);
 lv_add_part(buf, n, part);
 lv_add_part(buf, n, "Esc cancel");
}

/**
 * wpe_ai_live_wait_words - The words the waiting line carries after its seconds.
 * @v: what is known; @buf, @n: the words ("" when there is nothing to add).
 *
 * Before the first byte: "model reading the prompt (~31k tokens)", with
 * "usually 40s" once earlier turns measured the speed; while connecting or
 * sending, what the editor is doing; once a notice stands, what the server
 * reported, so the line the user watches agrees with the notice above it.
 */
void wpe_ai_live_wait_words(const wpe_ai_live_view *v, char *buf, size_t n)
{
 char part[LV_PART_MAX], tok[LV_PART_MAX / 2];
 wpe_fmt_shown(buf, n, "%s", "");
 if (v->phase == WPE_AI_LIVE_PHASE_CONNECTING) {
  WPE_FMT_SHOWN(part, "connecting to %s", v->peer ? v->peer : "the server");
  lv_add_part(buf, n, part);
 } else if (v->phase == WPE_AI_LIVE_PHASE_SENDING) {
  lv_add_part(buf, n, "sending the request");
 } else if (v->phase == WPE_AI_LIVE_PHASE_AWAITING) {
  if (v->tokens > 0) {
   lv_tokens_text(v->tokens, tok, sizeof tok);
   WPE_FMT_SHOWN(part, "model reading the prompt (%s tokens)", tok);
  } else {
   WPE_FMT_SHOWN(part, "model reading the prompt");
  }
  lv_add_part(buf, n, part);
  if (v->expected_s > 0) {
   WPE_FMT_SHOWN(part, "usually %lds", v->expected_s);
   lv_add_part(buf, n, part);
  }
 }
 if (v->noticed) {
  lv_server_words(v, part, sizeof part);
  lv_add_part(buf, n, part);
 }
}
