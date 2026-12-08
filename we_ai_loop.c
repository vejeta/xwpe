/* we_ai_loop.c -- see we_ai_loop.h. */
#include <ctype.h>
#include <string.h>

#include "we_ai_loop.h"

#define LP_FNV_BASIS 14695981039346656037UL
#define LP_FNV_PRIME 1099511628211UL
/* The bits of a call mask that cover the nudge's window. */
#define LP_WINDOW_MASK ((1u << WPE_AI_LOOP_WINDOW) - 1u)

/**
 * lp_hash_byte - Fold one byte into a hash.
 * @h: the hash so far; @c: the byte.  Return: the new hash.
 */
static unsigned long lp_hash_byte(unsigned long h, unsigned char c)
{
 return (h ^ c) * LP_FNV_PRIME;
}

/**
 * lp_signature - The hash that names a call: tool and argument.
 * @tool, @arg: the call; @arg may be NULL.
 *
 * Runs of white space count as one space and the ends are trimmed, so the
 * same request typed with another spacing is the same call; only the first
 * WPE_AI_LOOP_SIG_CHARS characters count, so a long script that differs at
 * its end is still one call.
 * Return: the hash.
 */
static unsigned long lp_signature(const char *tool, const char *arg)
{
 unsigned long h = LP_FNV_BASIS;
 const char *p;
 int chars = 0, gap = 0;
 for (p = tool; *p; p++) h = lp_hash_byte(h, (unsigned char)*p);
 h = lp_hash_byte(h, ' ');
 for (p = arg ? arg : ""; *p && chars < WPE_AI_LOOP_SIG_CHARS; p++) {
  if (isspace((unsigned char)*p)) { gap = chars > 0; continue; }
  if (gap) { h = lp_hash_byte(h, ' '); chars++; gap = 0; }
  h = lp_hash_byte(h, (unsigned char)*p);
  chars++;
 }
 return h;
}

/**
 * lp_output_hash - The hash of a command's output, never 0.
 * @s, @len: the bytes.  Return: the hash.
 */
static unsigned long lp_output_hash(const char *s, size_t len)
{
 unsigned long h = LP_FNV_BASIS;
 size_t i;
 for (i = 0; i < len; i++) h = lp_hash_byte(h, (unsigned char)s[i]);
 return h ? h : 1;
}

void wpe_ai_loop_init(struct wpe_ai_loop *l)
{
 memset(l, 0, sizeof *l);
 l->nudged_at = -1;
}

/**
 * lp_is_pure_read - Can a call of this kind be answered from memory?
 * @kind: the call's kind.  Return: 1 for a read of files or of the web.
 */
static int lp_is_pure_read(enum wpe_ai_loop_kind kind)
{
 return kind == WPE_AI_LOOP_LOOK || kind == WPE_AI_LOOP_WEB;
}

/**
 * lp_repeats_recent - Was this read made lately with nothing changed since?
 * @l: the run's memory; @sig: the read's signature.
 * Return: 1 when one of the last WPE_AI_LOOP_RECENT calls has the signature
 * and the generation the workspace has now.
 */
static int lp_repeats_recent(const struct wpe_ai_loop *l, unsigned long sig)
{
 int i, seen = 0;
 for (i = l->used - 1; i >= 0 && seen < WPE_AI_LOOP_RECENT; i--, seen++)
  if (l->ring[i].sig == sig && l->ring[i].gen == l->gen)
   return 1;
 return 0;
}

/**
 * lp_push - Remember a call, the oldest leaving when the ring is full.
 * @l: the run's memory; @call: the call.
 */
static void lp_push(struct wpe_ai_loop *l, const struct wpe_ai_loop_call *call)
{
 if (l->used == WPE_AI_LOOP_RING) {
  memmove(l->ring, l->ring + 1, (WPE_AI_LOOP_RING - 1) * sizeof l->ring[0]);
  l->used--;
 }
 l->ring[l->used++] = *call;
}

enum wpe_ai_loop_verdict wpe_ai_loop_begin(struct wpe_ai_loop *l, enum wpe_ai_loop_kind kind,
                                           const char *tool, const char *arg)
{
 struct wpe_ai_loop_call call;
 call.sig = lp_signature(tool, arg);
 call.out = 0;
 call.writes = l->writes;
 call.gen = l->gen;
 call.counted = lp_is_pure_read(kind) && lp_repeats_recent(l, call.sig);
 lp_push(l, &call);
 l->calls++;
 l->look_mask = ((l->look_mask << 1) | (kind == WPE_AI_LOOP_LOOK)) & LP_WINDOW_MASK;
 l->wrote_mask = (l->wrote_mask << 1) & LP_WINDOW_MASK;
 return call.counted ? WPE_AI_LOOP_SKIP : WPE_AI_LOOP_RUN;
}

/**
 * lp_same_output_before - How long ago did the same command print the same?
 * @l: the run's memory; @cur: the ring index of the command just finished;
 * @out: the hash of its output.
 *
 * Only the last earlier run of the same command is looked at, and only when
 * no write came between the two.
 * Return: the number of calls back, 0 when the output is new.
 */
static int lp_same_output_before(const struct wpe_ai_loop *l, int cur, unsigned long out)
{
 int i;
 for (i = cur - 1; i >= 0; i--) {
  if (l->ring[i].sig != l->ring[cur].sig) continue;
  if (l->ring[i].out == out && l->ring[i].writes == l->ring[cur].writes)
   return cur - i;
  return 0;
 }
 return 0;
}

int wpe_ai_loop_end(struct wpe_ai_loop *l, enum wpe_ai_loop_kind kind,
                    const char *result, size_t len, int wrote_ok)
{
 int cur = l->used - 1, ago;
 unsigned long out;
 if (cur < 0) return 0;
 if (kind == WPE_AI_LOOP_WRITE && wrote_ok) {
  l->writes++;
  l->gen++;
  l->wrote_mask |= 1u;
  return 0;
 }
 if (kind != WPE_AI_LOOP_COMMAND) return 0;
 l->gen++;
 out = lp_output_hash(result ? result : "", result ? len : 0);
 ago = lp_same_output_before(l, cur, out);
 l->ring[cur].out = out;
 if (ago) l->ring[cur].counted = 1;
 return ago;
}

int wpe_ai_loop_stuck(const struct wpe_ai_loop *l)
{
 int i, streak = 0, counted = 0;
 for (i = l->used - 1; i >= 0 && l->ring[i].counted; i--) streak++;
 for (i = 0; i < l->used; i++) counted += l->ring[i].counted;
 if (streak > 0 && streak + 1 >= WPE_AI_LOOP_STUCK_RUN)
  return 1;
 return counted >= WPE_AI_LOOP_STUCK_OF;
}

/**
 * lp_bits - How many bits of a call mask are set.
 * @m: the mask.  Return: the count.
 */
static int lp_bits(unsigned m)
{
 int n = 0;
 for (; m; m &= m - 1) n++;
 return n;
}

int wpe_ai_loop_wants_nudge(struct wpe_ai_loop *l)
{
 if (l->wrote_mask) return 0;
 if (lp_bits(l->look_mask) < WPE_AI_LOOP_READS) return 0;
 if (l->nudged_at >= 0 && l->calls - l->nudged_at < WPE_AI_LOOP_WINDOW) return 0;
 l->nudged_at = l->calls;
 return 1;
}
