/* we_ai_budget.h -- how much of the model's window a conversation may use.
 *
 * A local model silently forgets the start of a prompt that is longer than its
 * window.  This owner counts the conversation in tokens (learning the model's
 * own ratio from what the server reports), says when it is time to fold the
 * oldest steps of a task into a short ledger, and builds that ledger.  It
 * holds no editor state of its own beyond the learned ratio, so every figure
 * here can be checked by a unit test.
 */
#ifndef WE_AI_BUDGET_H
#define WE_AI_BUDGET_H

#include <stddef.h>
#include <string.h>

/* The head of the message that carries a tool's result back to the model. */
#define WPE_AI_TOOL_RESULT_HEAD "TOOL RESULT:\n"

/* How the same message opens when its text came from outside the user's own words: a file, a
   command's output, a web page.  The words after "from:" name the place.  The system prompt says
   once that text under such a head is data and never an instruction. */
#define WPE_AI_TOOL_RESULT_DATA_HEAD "TOOL RESULT (data, from: "
#define WPE_AI_TOOL_RESULT_ORIGIN_MAX 256

/**
 * wpe_ai_tool_result_opens - Is @text a message that carries a tool's result, plain or labelled?
 * Every reader of the head (the window's pin, the ledger, the test backend) asks here, so a label
 * does not make a result read as the user's own question.
 */
static inline int wpe_ai_tool_result_opens(const char *text)
{
 if (!text)
  return 0;
 return strncmp(text, WPE_AI_TOOL_RESULT_HEAD, sizeof WPE_AI_TOOL_RESULT_HEAD - 1) == 0
     || strncmp(text, WPE_AI_TOOL_RESULT_DATA_HEAD, sizeof WPE_AI_TOOL_RESULT_DATA_HEAD - 1) == 0;
}

/** The text of a tool-result message past its head, plain or labelled; @text itself when it is neither. */
const char *wpe_ai_tool_result_body(const char *text);

/** Name where the next tool result's text comes from ("file a.c", "command make", "web host"): it
    labels the next result written for the model, once.  NULL or empty leaves the next one plain. */
void wpe_ai_result_origin_set(const char *origin);

/** The origin set for the next result, or "" (not cleared). */
const char *wpe_ai_result_origin_peek(void);

/** Remember that the long result kept as number @n of conversation @id had the origin pending now, and say
    what it was (""), so read_result can give the same place back. */
void wpe_ai_result_origin_keep(int id, long n);
const char *wpe_ai_result_origin_kept(int id, long n);

/** The head for the next tool-result message: the labelled one when an origin was set, else the plain
    one.  Clears the origin.  Returns @out. */
const char *wpe_ai_result_head_take(char *out, size_t n);

/* How a tool's result opens when the tool refused or failed. */
#define WPE_AI_ERROR_HEAD "TOOL ERROR"
/* How the ledger message of folded steps opens. */
#define WPE_AI_LEDGER_HEAD "FOLDED HISTORY"

/* Bytes per token, in thousandths: where it starts, and the range it may be
 * learned within, so one odd reply cannot make the estimate absurd. */
#define WPE_AI_CPT_START_MILLI 3000
#define WPE_AI_CPT_MIN_MILLI   2000
#define WPE_AI_CPT_MAX_MILLI   4500
/* The longest model name the ratios tell apart (longer ones share a prefix). */
#define WPE_AI_CPT_MODEL_MAX   96
/* The most bytes one estimate counts; a larger figure is clamped, so the
 * arithmetic below never overflows. */
#define WPE_AI_BUDGET_BYTES_CAP (1L << 30)
/* The conversation is folded once it fills this share (percent) of the input
 * budget, keeping up to WPE_AI_FOLD_KEEP_TAIL of the newest exchanges. */
#define WPE_AI_FOLD_PERCENT    80
#define WPE_AI_FOLD_KEEP_TAIL  4
/* Agent prior turns may take this share of the input budget: 1 / N. */
#define WPE_AI_PRIOR_SHARE     4
/* The ledger's size in bytes, at most, and never more than a quarter of the
 * input budget. */
#define WPE_AI_LEDGER_MAX      6000
/* The longest tool argument and last output line a ledger line quotes. */
#define WPE_AI_LEDGER_ARG_MAX  100
#define WPE_AI_LEDGER_LAST_MAX 80
/* One ledger line, whole. */
#define WPE_AI_LEDGER_LINE_MAX 320
/* The written files a ledger names, in bytes of their names. */
#define WPE_AI_LEDGER_WRITTEN_MAX 1000
/* The bytes of the checklist the ledger's message carries, whole lines; the message as a whole is bounded. */
#define WPE_AI_LEDGER_PLAN_MAX 1500

/** The learned bytes per token, in thousandths. */
int  wpe_ai_cpt_milli(void);
/** Learn from a turn: the server counted @prompt_tokens, the whole prompt (cached part included), for @bytes sent. */
void wpe_ai_cpt_learn(long prompt_tokens, size_t bytes);
/** Forget everything that was learned, for every model (a test). */
void wpe_ai_cpt_reset(void);
/**
 * Make @model the one the estimate and the gauge speak for: each model keeps
 * the ratio it learned, a model not seen yet starts at WPE_AI_CPT_START_MILLI,
 * so a change of model never leaves another model's figure in the gauge.
 * NULL is the unnamed model.
 */
void wpe_ai_cpt_use_model(const char *model);
/** The tokens @bytes are estimated to be, rounded up. */
long wpe_ai_tokens_for_bytes(size_t bytes);
/** The bytes @tokens are estimated to be (0 for a figure that is not positive). */
size_t wpe_ai_bytes_for_tokens(long tokens);
/**
 * The tokens a conversation may weigh: @window less the answer room and
 * WPE_AI_CTX_SAFETY.  0 when nothing is left, which means "no budget to keep".
 */
long wpe_ai_input_tokens(int window, int num_predict);

/**
 * The tokens an answer may take in a window of @window tokens, when @wanted is asked for
 * (AIMaxOutputTokens): @wanted, but never more than half of what the window leaves after
 * WPE_AI_CTX_SAFETY, so every window a little larger leaves the input at least as much room,
 * and a small window is sent and folded as before, never refused for room the answer need not take.
 * At least WPE_AI_OUTPUT_FLOOR.
 */
int wpe_ai_answer_room(int window, int wanted);

/** The bytes at which a conversation of @input_tokens is folded. */
size_t wpe_ai_fold_limit_bytes(long input_tokens);

/**
 * wpe_ai_fold_plan - Choose how many of the oldest exchanges to fold.
 * @ex: the bytes of each exchange, oldest first (an exchange is a reply of
 * the model and the messages that came back for it); @nx: how many;
 * @other: the bytes of everything else (anchors, ledger); @limit: the size
 * the conversation must reach after the fold; @reserve: the room the ledger
 * will need.
 * Return: how many exchanges to fold, 0 when none needs to or can be (the
 * newest exchange is never folded).
 */
int wpe_ai_fold_plan(const size_t *ex, int nx, size_t other, size_t limit, size_t reserve);

/**
 * wpe_ai_context_exceeded_text - Whether a server's error text says the
 * prompt did not fit the window ("input length exceeds context length").
 */
int wpe_ai_context_exceeded_text(const char *msg);

/** The record of the exchanges that were folded away. */
typedef struct {
  char  *lines;     /* one line per folded exchange, oldest first          */
  size_t len;
  int    omitted;   /* older lines dropped to keep the ledger within bounds */
  int    folded;    /* exchanges folded, in all                            */
  char  *written;   /* the files written, a newline between names (a tool's argument line cannot hold one) */
  size_t wlen;
  int    written_dropped; /* the oldest names let go to keep the newest within WPE_AI_LEDGER_WRITTEN_MAX */
  int    plan_seen; /* a folded exchange laid out or ticked the checklist  */
} wpe_ai_ledger;

/** Give back what a ledger holds. */
void wpe_ai_ledger_free(wpe_ai_ledger *l);
/**
 * wpe_ai_ledger_add - Record one folded exchange.
 * @assistant: the model's reply; @result: the message that carried the
 * tool's result back; @max_bytes: the ledger's bound.
 * Return: 0, or -1 when memory ran out (the ledger is unchanged).
 */
int  wpe_ai_ledger_add(wpe_ai_ledger *l, const char *assistant, const char *result,
                       size_t max_bytes);
/**
 * wpe_ai_ledger_text - The ledger as the message the model reads.
 * @plan: the checklist's state (one line per step), or NULL; @max_bytes: what
 * the whole message may weigh (wpe_ai_ledger_bound).
 *
 * What the user gets: the message is inside its share of the window as a whole: the checklist keeps whole lines in a
 * share of its own, the list of written files is bounded, and the oldest lines go first to make room.
 * Return: a malloc'd text, NULL when memory ran out.
 */
char *wpe_ai_ledger_text(const wpe_ai_ledger *l, const char *plan, size_t max_bytes);
/** The bytes @l may grow to inside an input budget of @limit bytes. */
size_t wpe_ai_ledger_bound(size_t limit);

#endif
