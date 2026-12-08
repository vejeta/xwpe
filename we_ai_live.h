/* we_ai_live.h -- what the editor says while it waits for a model.
 *
 * A local model may keep the user waiting for a long time and be perfectly
 * well: it reads a large prompt, it loads from disk, it serves another
 * client first.  No fixed number tells that apart from a dead server, so the
 * editor does not end the wait by the clock.  It tells the user what it
 * knows instead: the phase of the request, how long the server has been
 * silent, what the server itself reports (Ollama's /api/ps), and how long a
 * prompt of this size usually takes once earlier turns have been measured.
 *
 * This owner holds the decisions and the words, and no editor state: the
 * phase table, the notice thresholds, the reading of an /api/ps answer into
 * a verdict, the learned prompt speed of the model, and the lines the user
 * reads.  It takes plain numbers and names, so each figure here is checked
 * by a unit test.  It never waits, never opens a socket and never draws;
 * the stream's facts come in through the accessors of we_ai.c, the probe is
 * started by we_ai.c, and the pane is written by we_ai_ui.c.
 */
#ifndef WE_AI_LIVE_H
#define WE_AI_LIVE_H

#include <stddef.h>

/* ----- the phases of a request -------------------------------------------- */
enum {
 WPE_AI_LIVE_PHASE_NONE = 0,  /* no request in flight                        */
 WPE_AI_LIVE_PHASE_CONNECTING,/* the connect or the handshake is not done    */
 WPE_AI_LIVE_PHASE_SENDING,   /* the request is going out                    */
 WPE_AI_LIVE_PHASE_AWAITING,  /* sent; the first byte of the answer not yet  */
 WPE_AI_LIVE_PHASE_STREAMING, /* the answer is coming                        */
 WPE_AI_LIVE_PHASE_PROCESS    /* a command-line backend: its child runs      */
};

/* ----- what a probe of the server can say --------------------------------- */
enum {
 WPE_AI_LIVE_UNKNOWN = 0,     /* the server could not be asked, or said nothing usable */
 WPE_AI_LIVE_WORKING,         /* the model is loaded: it is reading or answering        */
 WPE_AI_LIVE_LOADING,         /* nothing is loaded yet: the model is being loaded       */
 WPE_AI_LIVE_BUSY_OTHER,      /* another model holds the server                         */
 WPE_AI_LIVE_GONE             /* nobody answers at the address                          */
};

/* How an ask of the server ended, as the answer reader names it (the HTTP
 * layer's own names stay in we_ai.c). */
enum {
 WPE_AI_LIVE_ANS_DONE = 0,    /* a whole answer came                         */
 WPE_AI_LIVE_ANS_REFUSED,     /* the connect was refused: nothing listens there */
 WPE_AI_LIVE_ANS_BROKEN,      /* any other failure (closed without an answer, a send or
                                 handshake that failed): says nothing of the server */
 WPE_AI_LIVE_ANS_TIMED_OUT    /* the answer did not come in time             */
};

/* Seconds of silence before the user is told: before the first byte of the
 * answer (the prompt may be long), and inside an answer (a healthy gap is
 * a few tens of milliseconds). */
#define WPE_AI_LIVE_NOTICE_FIRST_S   15
#define WPE_AI_LIVE_NOTICE_STREAM_S  10
/* How often the server is asked again while a notice stands, and how long
 * one ask may take (a busy machine can miss a probe; that says nothing). */
#define WPE_AI_LIVE_PROBE_EVERY_MS   15000L
#define WPE_AI_LIVE_PROBE_DEADLINE_MS 3000
/* The GPU share shown when the server did not say how big the model is. */
#define WPE_AI_LIVE_PCT_UNKNOWN      (-1)
/* The learned prompt speed: the least a turn must have read to teach it,
 * the most load time a turn may have had, and the range it may take. */
#define WPE_AI_LIVE_LEARN_MIN_TOKENS 512L
#define WPE_AI_LIVE_LEARN_MAX_LOAD_MS 1000L
#define WPE_AI_LIVE_RATE_MIN_TPS     5L
#define WPE_AI_LIVE_RATE_MAX_TPS     50000L
/* The most a turn may report and still teach: a prompt of a hundred million
 * tokens or a day of reading is a wrong figure, not a measurement. */
#define WPE_AI_LIVE_LEARN_MAX_TOKENS 100000000L
#define WPE_AI_LIVE_LEARN_MAX_MS     86400000L
/* Room for one line of words (the notice is wrapped by the pane). */
#define WPE_AI_LIVE_LINE_MAX         400

/* What the probe found. */
typedef struct {
 int verdict;                 /* WPE_AI_LIVE_*                               */
 int pct;                     /* share of the model on the GPU, or WPE_AI_LIVE_PCT_UNKNOWN */
} wpe_ai_live_verdict;

/* The state of one request's waiting: when the notice came, what the probe
 * found, what the pane already shows.  Cleared at every new request. */
typedef struct {
 int  phase;                  /* the phase the figures below belong to        */
 long last_silence_ms;        /* the silence at the last step: bytes came when it falls */
 int  noticed;                /* this silence has crossed its threshold       */
 int  written;                /* the notice row is on the pane                */
 int  answered;               /* a probe answered for this silence            */
 int  probe_busy;             /* an ask of the server is in flight            */
 long probe_at_ms;            /* when the last ask went, -1 when none         */
 wpe_ai_live_verdict found;   /* what the last ask found                      */
 int  shown;                  /* the verdict the notice row on the pane states */
 int  notices;                /* notice rows written for this request         */
 long defer_ms;               /* the silence the user chose to keep waiting through: the next
                                 notice is one notice time after it, 0 = none chosen   */
 int  kept;                   /* times the user (or the policy) chose to keep waiting  */
} wpe_ai_live;

/* What one step of the heartbeat is told. */
typedef struct {
 int  phase;                  /* WPE_AI_LIVE_PHASE_*                          */
 long silence_ms;             /* since the request was sent, or the last byte */
 long now_ms;                 /* the caller's steady clock                    */
 int  notice_key_s;           /* AIStallNotice in seconds, 0 = the built-in pair */
 long expected_ms;            /* what a prompt this size usually takes, 0 = not learned */
 int  can_ask;                /* the backend can be asked what it is doing    */
} wpe_ai_live_in;

/* What the step asks the caller to do (a bit set). */
#define WPE_AI_LIVE_DO_NOTHING 0
#define WPE_AI_LIVE_DO_PROBE   1   /* start one ask of the server                 */
#define WPE_AI_LIVE_DO_NOTICE  2   /* write the notice row                        */

/* What the words are told. */
typedef struct {
 const char *prefix;          /* "[agent]" or "[AI]"                          */
 int         phase;
 long        silence_s;
 wpe_ai_live_verdict found;
 const char *model;           /* the model the request named                  */
 const char *peer;            /* host:port of the server, or NULL             */
 long        tokens;          /* the prompt, estimated; 0 = not shown         */
 long        expected_s;      /* what it usually takes, 0 = not learned       */
 int         answer_limit_s;  /* AIAnswerTimeout, 0 = not named               */
 int         is_test;         /* the deterministic test backend               */
 int         is_process;      /* a command-line backend                       */
 const char *process_name;    /* what the process is called in the notice, NULL = "the claude CLI" */
 int         noticed;         /* the notice row stands: add the server's words to the line */
 const char *keep_key;        /* the key that keeps waiting as the key table names it, NULL = not offered */
 const char *retry_key;       /* the key that retries with less context, NULL = not offered */
} wpe_ai_live_view;

/* ----- what the editor does by itself when nobody answers the notice ------- */
/* AIStallPolicy: ask (the default) leaves the choice to the user, wait keeps
 * waiting at every notice, retry asks again with less context where that can
 * help and keeps waiting where it cannot, cancel ends the request. */
enum {
 WPE_AI_LIVE_POLICY_ASK = 0,
 WPE_AI_LIVE_POLICY_WAIT,
 WPE_AI_LIVE_POLICY_RETRY,
 WPE_AI_LIVE_POLICY_CANCEL
};

/* Whether a retry with less context is open to this request. */
enum {
 WPE_AI_LIVE_RETRY_NEVER = 0, /* not for this kind of task or backend: nothing to fold   */
 WPE_AI_LIVE_RETRY_LATER,     /* could be, not now: nothing to fold yet, a box is open   */
 WPE_AI_LIVE_RETRY_NOW,       /* offered                                                  */
 WPE_AI_LIVE_RETRY_SPENT      /* the run has used every retry it may                      */
};

/* What the policy decides at a notice. */
enum {
 WPE_AI_LIVE_ACT_NONE = 0,    /* leave the choice to the user                  */
 WPE_AI_LIVE_ACT_KEEP,        /* keep waiting: look again one notice time later */
 WPE_AI_LIVE_ACT_RETRY,       /* send the turn again with less context          */
 WPE_AI_LIVE_ACT_END          /* end the request, naming the policy             */
};

/* What the policy is told at a notice. */
typedef struct {
 int  policy;                 /* WPE_AI_LIVE_POLICY_*                          */
 int  phase;                  /* WPE_AI_LIVE_PHASE_*                           */
 int  verdict;                /* what the server reported, WPE_AI_LIVE_*        */
 int  retry;                  /* WPE_AI_LIVE_RETRY_*                           */
 long silence_ms;             /* how long the server has been silent           */
 long expected_ms;            /* what a prompt this size usually takes, 0 = not learned */
} wpe_ai_live_policy_in;

/** Forget one request's waiting and start the next clean. */
void wpe_ai_live_reset(wpe_ai_live *l);
/** The seconds of silence after which the notice comes, for a phase. */
long wpe_ai_live_threshold_ms(int phase, int notice_key_s, long expected_ms);
/** One heartbeat step: what the caller must do now (WPE_AI_LIVE_DO_*). */
int  wpe_ai_live_step(wpe_ai_live *l, const wpe_ai_live_in *in);
/** The caller started an ask of the server. */
void wpe_ai_live_probe_sent(wpe_ai_live *l, long now_ms);
/** The ask ended: what it found.  Return: 1 when the notice row must be written again. */
int  wpe_ai_live_probe_answer(wpe_ai_live *l, const wpe_ai_live_verdict *v);
/** The caller wrote the notice row for the verdict now held. */
void wpe_ai_live_notice_written(wpe_ai_live *l);
/** The request ends: the notice is over and nothing is in flight any more. */
void wpe_ai_live_probe_cancelled(wpe_ai_live *l);
/** The user keeps waiting: the next notice comes one notice time after now. */
void wpe_ai_live_keep_waiting(wpe_ai_live *l);
/** Does a notice row stand for the request (the keys it names are on offer)? */
int  wpe_ai_live_notice_stands(const wpe_ai_live *l);
/** What AIStallPolicy decides at a notice (WPE_AI_LIVE_ACT_*). */
int  wpe_ai_live_policy_act(const wpe_ai_live_policy_in *in);
/** The words of the line that ends a request by the policy. */
void wpe_ai_live_policy_stop_text(int policy, const char *peer, long silence_s, int retries,
                                  char *buf, size_t n);

/** The verdict of an answer to the server's list of loaded models. */
void wpe_ai_live_parse_ps(const char *body, const char *model, wpe_ai_live_verdict *out);
/** The verdict of an ask that ended as @how (WPE_AI_LIVE_ANS_*) with @status. */
void wpe_ai_live_answer_verdict(int how, int status, const char *body,
                                const char *model, wpe_ai_live_verdict *out);
/** Does a loaded model's name stand for the model the request named? */
int  wpe_ai_live_same_model(const char *loaded, const char *wanted);
/** The word the trace uses for a verdict. */
const char *wpe_ai_live_verdict_name(int verdict);

/** Teach the prompt speed of @model from a finished turn. */
void wpe_ai_live_learn(const char *model, long prompt_tokens, long prompt_ms, long load_ms);
/** What a prompt of @prompt_tokens usually takes on @model, ms; 0 when not learned. */
long wpe_ai_live_expected_ms(const char *model, long prompt_tokens);
/** Forget the learned speed (a test). */
void wpe_ai_live_rate_reset(void);

/** The words after the seconds on the waiting line. */
void wpe_ai_live_wait_words(const wpe_ai_live_view *v, char *buf, size_t n);
/** The notice row: what is silent, what the server says, and the keys. */
void wpe_ai_live_notice_text(const wpe_ai_live_view *v, char *buf, size_t n);

#endif /* WE_AI_LIVE_H */
