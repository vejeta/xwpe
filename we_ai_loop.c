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
 * same request typed with another spacing is the same call.  @limit is how
 * many characters count (0: all of them): a command counts its first
 * WPE_AI_LOOP_SIG_CHARS, so a long script that differs at its end is still
 * one call (its output is compared too); a read counts every character, so a
 * long path and the range after it are told apart.
 * Return: the hash.
 */
static unsigned long lp_signature(const char *tool, const char *arg, int limit)
{
 unsigned long h = LP_FNV_BASIS;
 const char *p;
 int chars = 0, gap = 0;
 for (p = tool; *p; p++) h = lp_hash_byte(h, (unsigned char)*p);
 h = lp_hash_byte(h, ' ');
 for (p = arg ? arg : ""; *p && (!limit || chars < limit); p++) {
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

unsigned long wpe_ai_loop_stamp(unsigned long seed, const void *bytes, size_t n)
{
 const unsigned char *p = bytes;
 unsigned long h = seed ? seed : LP_FNV_BASIS;
 size_t i;
 for (i = 0; i < n; i++) h = lp_hash_byte(h, p[i]);
 return h ? h : 1;
}

/**
 * lp_subject_hash - The hash that names the file a read is about.
 * @subject: the path, or NULL.  Return: the hash, 0 for no subject.
 */
static unsigned long lp_subject_hash(const char *subject)
{
 if (!subject || !*subject) return 0;
 return wpe_ai_loop_stamp(0, subject, strlen(subject));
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
 * @l: the run's memory; @sig: the read's signature; @stamp: the state of the
 * files it looks at, 0 when unknown.
 * Return: 1 when one of the last WPE_AI_LOOP_RECENT calls has the signature,
 * the generation the workspace has now and the same stamp.
 */
static int lp_repeats_recent(const struct wpe_ai_loop *l, unsigned long sig, unsigned long stamp)
{
 int i, seen = 0;
 for (i = l->used - 1; i >= 0 && seen < WPE_AI_LOOP_RECENT; i--, seen++)
  if (l->ring[i].sig == sig && l->ring[i].gen == l->gen && l->ring[i].stamp == stamp)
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
 return wpe_ai_loop_begin_read(l, kind, tool, arg, NULL, 0);
}

enum wpe_ai_loop_verdict wpe_ai_loop_begin_read(struct wpe_ai_loop *l, enum wpe_ai_loop_kind kind,
                                                const char *tool, const char *arg,
                                                const char *subject, unsigned long stamp)
{
 struct wpe_ai_loop_call call;
 int known = stamp != 0 || kind != WPE_AI_LOOP_LOOK;
 call.sig = lp_signature(tool, arg, kind == WPE_AI_LOOP_COMMAND ? WPE_AI_LOOP_SIG_CHARS : 0);
 call.stamp = stamp;
 call.subject = lp_subject_hash(subject);
 if (!call.subject && !known) call.subject = call.sig ? call.sig : 1;
 call.out = 0;
 call.writes = l->writes;
 call.gen = l->gen;
 call.counted = lp_is_pure_read(kind) && known && lp_repeats_recent(l, call.sig, stamp);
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

void wpe_ai_loop_note_write(struct wpe_ai_loop *l)
{
 l->writes++;
 l->gen++;
 l->wrote_mask |= 1u;
}

/**
 * lp_same_text_before - How long ago was this file read with this very text?
 * @l: the run's memory; @cur: the ring index of the read just finished;
 * @out: the hash of its text.
 *
 * Only the last WPE_AI_LOOP_RECENT calls are looked at, and only reads of the
 * same file with no write and no command between: another range of a file
 * that shows other lines is new, and so is a file that changed.
 * Return: the number of calls back, 0 when the text is new.
 */
static int lp_same_text_before(const struct wpe_ai_loop *l, int cur, unsigned long out)
{
 int i, seen = 0;
 for (i = cur - 1; i >= 0 && seen < WPE_AI_LOOP_RECENT; i--, seen++)
  if (l->ring[i].subject == l->ring[cur].subject && l->ring[i].out == out &&
      l->ring[i].gen == l->ring[cur].gen)
   return cur - i;
 return 0;
}

/**
 * lp_read_end - Close a read: say whether it showed the text of an earlier one.
 * @l: the run's memory; @cur: the ring index of the read; @result, @len: its text.
 * Return: the number of calls back the same text was shown, 0 when it is new
 * or the read is not about one file.
 */
static int lp_read_end(struct wpe_ai_loop *l, int cur, const char *result, size_t len)
{
 unsigned long out;
 int ago;
 if (!l->ring[cur].subject || !result) return 0;
 out = lp_output_hash(result, len);
 ago = lp_same_text_before(l, cur, out);
 l->ring[cur].out = out;
 if (ago) l->ring[cur].counted = 1;
 return ago;
}

int wpe_ai_loop_end(struct wpe_ai_loop *l, enum wpe_ai_loop_kind kind,
                    const char *result, size_t len, int wrote_ok)
{
 int cur = l->used - 1, ago;
 unsigned long out;
 if (cur < 0) return 0;
 if (kind == WPE_AI_LOOP_WRITE && wrote_ok) {
  wpe_ai_loop_note_write(l);
  return 0;
 }
 if (lp_is_pure_read(kind)) return lp_read_end(l, cur, result, len);
 if (kind != WPE_AI_LOOP_COMMAND) return 0;
 l->gen++;
 if (!result) return 0;
 out = lp_output_hash(result, len);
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
