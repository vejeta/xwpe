/* we_ai_diff.c - minimal line diff (LCS) for the AI Edit preview: renders the
 * change from text a -> text b as a unified list of ' '/'-'/'+' lines.
 * Editor-free and self-contained (unit-testable).
 * Compiled only under --enable-ai (WPE_AI). */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef WPE_AI

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "we_ai.h"
#include "we_testseam.h"

#define AI_DIFF_MAX_LINES 4000   /* LCS is O(n*m); fall back beyond this        */
#define AI_SPLIT_LINES_START 64  /* the lines a split holds before it grows      */
#define AI_SEG_ROOM_START 8      /* the lines or segments an array holds first   */

/* tests only: 0, or how many allocations from now the first refusal is */
static int diff_fail_from = 0;
/* tests only: whether the run's own fault (the seam "diff") was taken up yet */
static int diff_seam_taken = 0;

/**
 * wpe_ai_diff_test_fail_allocs - From the @n-th allocation of the diff owner on, every one fails
 * (0: none fails).
 *
 * Only the C test calls it: it proves that a diff short of memory at any point is answered as
 * none, never as a diff that lacks lines, so no box shows part of a change and no caller writes it.
 */
void wpe_ai_diff_test_fail_allocs(int n)
{
 diff_fail_from = n;
}

/**
 * diff_seam_take - Arm the refusals a test run of the editor asked for, once (XWPE_TEST_FAULT=diff:N).
 *
 * Only a test run with the seams' guard on arms anything: a row then sees what each caller of the
 * diff says and does when the diff answers no memory, in the running editor.
 */
static void diff_seam_take(void)
{
 int from;
 if (diff_seam_taken) return;
 diff_seam_taken = 1;
 from = wpe_test_fault_count(WPE_TEST_FAULT_DIFF);
 if (from > 0 && diff_fail_from == 0) diff_fail_from = from;
}

/** diff_alloc_refused - Is this allocation the one the test made fail (or one after it)? */
static int diff_alloc_refused(void)
{
 diff_seam_take();
 if (diff_fail_from == 0) return 0;
 if (diff_fail_from > 1) {
  diff_fail_from--;
  return 0;
 }
 return 1;
}

/** diff_malloc - malloc, or NULL when the test refuses it. */
static void *diff_malloc(size_t n)
{
 if (diff_alloc_refused()) return NULL;
 return malloc(n);
}

/** diff_calloc - calloc, or NULL when the test refuses it. */
static void *diff_calloc(size_t n, size_t size)
{
 if (diff_alloc_refused()) return NULL;
 return calloc(n, size);
}

/** diff_realloc - realloc, or NULL (the block kept) when the test refuses it. */
static void *diff_realloc(void *p, size_t n)
{
 if (diff_alloc_refused()) return NULL;
 return realloc(p, n);
}

/** diff_strdup - strdup, or NULL when the test refuses it. */
static char *diff_strdup(const char *s)
{
 if (diff_alloc_refused()) return NULL;
 return strdup(s);
}

/* How two lines are compared: byte for byte, or as a window's line against a
 * model's reply. */
typedef int (*ai_line_eq)(const char *a, const char *b);

/* Are two lines the same bytes?  For two texts that will be written as they
 * are (a file on disk and what a tool writes over it), so a change of line
 * ending is a change the user sees. */
static int ai_lines_equal(const char *a, const char *b)
{
 return strcmp(a, b) == 0;
}

/* Are two lines the same line, a window's (a) and a model's reply (b)?  They
 * are when they differ at most by a carriage return at the end of either.
 * The text of a window keeps the carriage return of a line that had one (it
 * is text there), and a reply is cleaned of the CR of its CR LF breaks, so
 * the line the reply leaves alone must not show as a change; the unchanged
 * part of a segment is taken from the window's side, so it keeps its
 * carriage return. */
static int ai_lines_same(const char *a, const char *b)
{
 while (*a && *a == *b) { a++; b++; }
 if (*a == *b) return 1;
 return (*a == '\r' && a[1] == '\0' && *b == '\0') ||
        (*b == '\r' && b[1] == '\0' && *a == '\0');
}

/**
 * wpe_ai_split_lines - Split a text into its lines, each without its newline.
 * @t: the text (NULL is an empty one); @lines_out: receives the malloc'd array of malloc'd lines.
 *
 * Shared with the editor side, which lays a completion out as one hunk from the text around the
 * cursor without running the diff.  What the user gets: a text that cannot be held whole for want
 * of memory gives no lines at all, never its first lines alone, so nothing is shown or written
 * with its end missing.
 * Return: the count, or WPE_AI_DIFF_NO_MEMORY with *lines_out NULL.
 */
int wpe_ai_split_lines(const char *t, char ***lines_out)
{
 int cap = AI_SPLIT_LINES_START, n = 0;
 char **lines = diff_malloc(cap * sizeof *lines);
 const char *p = t;

 *lines_out = NULL;
 if (!lines) return WPE_AI_DIFF_NO_MEMORY;
 if (!p) p = "";
 while (*p) {
  const char *nl = strchr(p, '\n');
  size_t len = nl ? (size_t)(nl - p) : strlen(p);
  char *ln;
  if (n == cap) {
   char **nb = diff_realloc(lines, 2 * cap * sizeof *lines);
   if (!nb) goto fail;
   lines = nb;
   cap *= 2;
  }
  ln = diff_malloc(len + 1);
  if (!ln) goto fail;
  memcpy(ln, p, len);
  ln[len] = '\0';
  lines[n++] = ln;
  if (!nl) break;
  p = nl + 1;
 }
 *lines_out = lines;
 return n;
fail:
 wpe_ai_free_lines(lines, n);
 return WPE_AI_DIFF_NO_MEMORY;
}

void wpe_ai_free_lines(char **lines, int n)
{
 int i;
 for (i = 0; i < n; i++) free(lines[i]);
 free(lines);
}

static int ai_out(char **buf, size_t *len, size_t *cap, char pfx, const char *s)
{
 size_t sl = strlen(s), need = *len + sl + 3;
 if (need > *cap) {
  size_t nc = *cap ? *cap : 512;
  char *nb;
  while (need > nc) nc *= 2;
  nb = diff_realloc(*buf, nc);
  if (!nb) return -1;
  *buf = nb; *cap = nc;
 }
 (*buf)[(*len)++] = pfx;
 memcpy(*buf + *len, s, sl);
 *len += sl;
 (*buf)[(*len)++] = '\n';
 (*buf)[*len] = '\0';
 return 0;
}

/**
 * ai_text_lines - How many lines split_lines makes of a text.
 * @t: the text.  Return: its newlines, plus one for a last line that has none.
 */
static int ai_text_lines(const char *t)
{
 int n = 0;
 size_t len = strlen(t);

 while (*t) {
  if (*t == '\n') n++;
  t++;
 }
 if (len > 0 && t[-1] != '\n') n++;
 return n;
}

/**
 * wpe_ai_diff_is_large - Does wpe_ai_diff give up on these two texts, answering one summary line?
 * @a/@b: the old and the new text; @old_lines/@new_lines: receive their line counts (may be NULL).
 * Return: 1 when either has more lines than the line diff takes, else 0.
 *
 * What the user gets: a caller that shows the diff to the user can tell a diff that is a line-by-line
 * view from the one-line notice of a change too big to compare, and treat the second as unshown.
 */
int wpe_ai_diff_is_large(const char *a, const char *b, int *old_lines, int *new_lines)
{
 int na = ai_text_lines(a), nb = ai_text_lines(b);

 if (old_lines) *old_lines = na;
 if (new_lines) *new_lines = nb;
 return na > AI_DIFF_MAX_LINES || nb > AI_DIFF_MAX_LINES;
}

/** The text a changed or kept last line is followed by when its text had no newline (git's own words). */
#define AI_DIFF_NO_NEWLINE_ROW "\\"
#define AI_DIFF_NO_NEWLINE_TEXT " No newline at end of file"

/**
 * ai_text_ends_bare - Is the last line of a text one that has no newline?
 * @t: the text.  Return: 1 for a text whose last byte is not a newline, 0 for an empty text or one that ends in one.
 */
static int ai_text_ends_bare(const char *t)
{
 size_t len = strlen(t);

 return len > 0 && t[len - 1] != '\n';
}

/** Two texts, split in lines, and whether the last line of each has no newline: what the diff compares. */
typedef struct {
 char **la, **lb;
 int na, nb;
 int a_bare, b_bare;
} ai_diff_pair;

/**
 * ai_pair_same - Are line i of the old text and line j of the new one the same line?
 * @p: the two texts; @i/@j: the lines.
 *
 * Same bytes, and both or neither lacking the newline: a line that only gains or loses its final
 * newline is a change, as git sees it.
 */
static int ai_pair_same(const ai_diff_pair *p, int i, int j)
{
 int a_last_bare = p->a_bare && i == p->na - 1;
 int b_last_bare = p->b_bare && j == p->nb - 1;

 return ai_lines_equal(p->la[i], p->lb[j]) && a_last_bare == b_last_bare;
}

/**
 * ai_pair_emit - Write one line of the diff, and git's marker after a last line that has no newline.
 * @p: the two texts; @pfx: ' ', '-' or '+'; @i/@j: the line on the old side and on the new (the one that
 * @pfx names is written); the out/len/cap triple is the output.
 * Return: 0, or -1 when a line could not be added for want of memory.
 */
static int ai_pair_emit(const ai_diff_pair *p, char pfx, int i, int j, char **out, size_t *len, size_t *cap)
{
 int bare, failed;

 if (pfx == '+') {
  failed = ai_out(out, len, cap, pfx, p->lb[j]);
  bare = p->b_bare && j == p->nb - 1;
 } else {
  failed = ai_out(out, len, cap, pfx, p->la[i]);
  bare = p->a_bare && i == p->na - 1;
 }
 if (bare && ai_out(out, len, cap, AI_DIFF_NO_NEWLINE_ROW[0], AI_DIFF_NO_NEWLINE_TEXT) != 0) failed = -1;
 return failed;
}

/**
 * wpe_ai_diff - The change from one text to another as ' ', '-' and '+' lines.
 * @a/@b: the old and the new text.
 *
 * What the user gets: the review shows every changed line, or, when memory runs short at any
 * point, no diff at all, never one that stops part way and reads as the whole change.
 * Return: a malloc'd text, or NULL when memory is short.
 */
char *wpe_ai_diff(const char *a, const char *b)
{
 ai_diff_pair p;
 int i, j, failed = 0;
 int *dp = NULL;
 char *out = NULL;
 size_t olen = 0, ocap = 0;

 p.na = wpe_ai_split_lines(a, &p.la);
 p.nb = wpe_ai_split_lines(b, &p.lb);
 p.a_bare = ai_text_ends_bare(a);
 p.b_bare = ai_text_ends_bare(b);
 if (p.na < 0 || p.nb < 0) {
  wpe_ai_free_lines(p.la, p.na);
  wpe_ai_free_lines(p.lb, p.nb);
  return NULL;
 }

 /* Guard against pathological sizes: emit a compact summary instead of LCS. */
 if (p.na > AI_DIFF_MAX_LINES || p.nb > AI_DIFF_MAX_LINES) {
  char summary[128];
  snprintf(summary, sizeof summary,
           "(large change: %d lines -> %d lines; accept to apply)", p.na, p.nb);
  ai_out(&out, &olen, &ocap, ' ', summary);
  wpe_ai_free_lines(p.la, p.na);
  wpe_ai_free_lines(p.lb, p.nb);
  return out ? out : NULL;
 }

 /* LCS length table: dp[i][j] over (na+1)*(nb+1). */
 dp = diff_calloc((size_t)(p.na + 1) * (p.nb + 1), sizeof *dp);
 if (!dp) { wpe_ai_free_lines(p.la, p.na); wpe_ai_free_lines(p.lb, p.nb); return NULL; }
#define DP(I, J) dp[(size_t)(I) * (p.nb + 1) + (J)]
 for (i = p.na - 1; i >= 0; i--)
  for (j = p.nb - 1; j >= 0; j--) {
   if (ai_pair_same(&p, i, j)) DP(i, j) = DP(i + 1, j + 1) + 1;
   else DP(i, j) = DP(i + 1, j) >= DP(i, j + 1) ? DP(i + 1, j) : DP(i, j + 1);
  }

 i = j = 0;
 while (!failed && i < p.na && j < p.nb) {
  if (ai_pair_same(&p, i, j)) { failed = ai_pair_emit(&p, ' ', i, j, &out, &olen, &ocap); i++; j++; }
  else if (DP(i + 1, j) >= DP(i, j + 1)) { failed = ai_pair_emit(&p, '-', i, j, &out, &olen, &ocap); i++; }
  else { failed = ai_pair_emit(&p, '+', i, j, &out, &olen, &ocap); j++; }
 }
 while (!failed && i < p.na) { failed = ai_pair_emit(&p, '-', i, j, &out, &olen, &ocap); i++; }
 while (!failed && j < p.nb) { failed = ai_pair_emit(&p, '+', i, j, &out, &olen, &ocap); j++; }
#undef DP

 free(dp);
 wpe_ai_free_lines(p.la, p.na);
 wpe_ai_free_lines(p.lb, p.nb);
 if (failed) {
  free(out);
  return NULL;
 }
 if (!out) out = diff_strdup("");    /* identical texts => empty diff */
 return out;
}

/* ----- structured segments (per-hunk accept/reject) --------------------- */

/**
 * ai_seg_push - Add a copy of one line to one side of a segment.
 * @arr/@n/@cap: the side's lines, their count and room; @s: the line.
 * Return: 0, or -1 when memory is short (the side is as it was).
 */
static int ai_seg_push(char ***arr, int *n, int *cap, const char *s)
{
 char *copy;

 if (*n == *cap) {
  int want = *cap ? *cap * 2 : AI_SEG_ROOM_START;
  char **grown = diff_realloc(*arr, (size_t)want * sizeof **arr);
  if (!grown) return -1;
  *arr = grown;
  *cap = want;
 }
 copy = diff_strdup(s);
 if (!copy) return -1;
 (*arr)[(*n)++] = copy;
 return 0;
}

/**
 * ai_seg_push_all - Add a copy of every line of a text to one side of a segment.
 * Return: 0, or -1 when memory is short.
 */
static int ai_seg_push_all(char ***arr, int *n, int *cap, char **lines, int count)
{
 int k;

 for (k = 0; k < count; k++)
  if (ai_seg_push(arr, n, cap, lines[k]) != 0) return -1;
 return 0;
}

/** ai_seg_drop - Let go of the lines of a segment that is not kept. */
static void ai_seg_drop(wpe_ai_seg *seg)
{
 wpe_ai_free_lines(seg->a, seg->an);
 wpe_ai_free_lines(seg->b, seg->bn);
}

/**
 * ai_segs_add - Keep one finished segment at the end of the list.
 * @segs/@ns/@cap: the list, its count and room; @seg: the segment, owned by the list from here
 * on, or let go of when memory is short.
 * Return: 0, or -1 when memory is short.
 */
static int ai_segs_add(wpe_ai_seg **segs, int *ns, int *cap, wpe_ai_seg *seg)
{
 if (*ns == *cap) {
  int want = *cap ? *cap * 2 : AI_SEG_ROOM_START;
  wpe_ai_seg *grown = diff_realloc(*segs, (size_t)want * sizeof **segs);
  if (!grown) {
   ai_seg_drop(seg);
   return -1;
  }
  *segs = grown;
  *cap = want;
 }
 (*segs)[(*ns)++] = *seg;
 return 0;
}

/**
 * ai_segs_whole - The one change hunk of two texts too long to compare: every old line, every new.
 * Return: 0, or -1 when memory is short.
 */
static int ai_segs_whole(char **la, int na, char **lb, int nb, wpe_ai_seg **segs, int *ns, int *scap)
{
 wpe_ai_seg seg;
 int acap = 0, bcap = 0;

 memset(&seg, 0, sizeof seg);
 seg.is_change = 1;
 if (ai_seg_push_all(&seg.a, &seg.an, &acap, la, na) != 0 ||
     ai_seg_push_all(&seg.b, &seg.bn, &bcap, lb, nb) != 0) {
  ai_seg_drop(&seg);
  return -1;
 }
 return ai_segs_add(segs, ns, scap, &seg);
}

/**
 * ai_segs_walk - Cut two texts into kept and changed segments by their table of common lines.
 * @la/@na, @lb/@nb: the lines; @same: how lines compare; @dp: the table, (na+1) by (nb+1).
 * Return: 0, or -1 when memory is short.
 */
static int ai_segs_walk(char **la, int na, char **lb, int nb, ai_line_eq same, const int *dp,
                        wpe_ai_seg **segs, int *ns, int *scap)
{
 int i = 0, j = 0;
#define DP(I, J) dp[(size_t)(I) * (nb + 1) + (J)]
 while (i < na || j < nb) {
  wpe_ai_seg seg;
  int acap = 0, bcap = 0, failed = 0;
  memset(&seg, 0, sizeof seg);
  if (i < na && j < nb && same(la[i], lb[j])) {
   seg.is_change = 0;
   while (!failed && i < na && j < nb && same(la[i], lb[j])) {
    failed = ai_seg_push(&seg.a, &seg.an, &acap, la[i]); i++; j++;
   }
  } else {
   seg.is_change = 1;
   while (!failed && (i < na || j < nb) && !(i < na && j < nb && same(la[i], lb[j]))) {
    if (j >= nb || (i < na && DP(i + 1, j) >= DP(i, j + 1))) {
     failed = ai_seg_push(&seg.a, &seg.an, &acap, la[i]); i++;
    } else {
     failed = ai_seg_push(&seg.b, &seg.bn, &bcap, lb[j]); j++;
    }
   }
  }
  if (failed) {
   ai_seg_drop(&seg);
   return -1;
  }
  if (ai_segs_add(segs, ns, scap, &seg) != 0) return -1;
 }
#undef DP
 return 0;
}

/**
 * ai_diff_segments_by - The segments of two texts, lines compared by @same.
 *
 * What the user gets: the hunks of the whole change, or, when memory runs short at any point,
 * none and the failure said, so no review shows part of a change and no accept writes a text
 * cut short.
 * Return: the segment count with *out malloc'd, or WPE_AI_DIFF_NO_MEMORY with *out NULL.
 */
static int ai_diff_segments_by(const char *a, const char *b, ai_line_eq same,
                               wpe_ai_seg **out)
{
 char **la, **lb;
 int na, nb, i, j, failed;
 int *dp = NULL;
 wpe_ai_seg *segs = NULL;
 int ns = 0, scap = 0;

 *out = NULL;
 na = wpe_ai_split_lines(a, &la);
 nb = wpe_ai_split_lines(b, &lb);
 if (na < 0 || nb < 0) {
  failed = -1;
 } else if (na > AI_DIFF_MAX_LINES || nb > AI_DIFF_MAX_LINES) {
  /* Pathological size: one all-encompassing change hunk (skip the O(n*m) LCS). */
  failed = ai_segs_whole(la, na, lb, nb, &segs, &ns, &scap);
 } else {
  dp = diff_calloc((size_t)(na + 1) * (nb + 1), sizeof *dp);
  failed = dp ? 0 : -1;
 }
 if (dp) {
#define DP(I, J) dp[(size_t)(I) * (nb + 1) + (J)]
  for (i = na - 1; i >= 0; i--)
   for (j = nb - 1; j >= 0; j--) {
    if (same(la[i], lb[j])) DP(i, j) = DP(i + 1, j + 1) + 1;
    else DP(i, j) = DP(i + 1, j) >= DP(i, j + 1) ? DP(i + 1, j) : DP(i, j + 1);
   }
#undef DP
  failed = ai_segs_walk(la, na, lb, nb, same, dp, &segs, &ns, &scap);
  free(dp);
 }
 wpe_ai_free_lines(la, na);
 wpe_ai_free_lines(lb, nb);
 if (failed) {
  wpe_ai_segs_free(segs, ns);
  return WPE_AI_DIFF_NO_MEMORY;
 }
 *out = segs;
 return ns;
}

/**
 * wpe_ai_diff_segments - The hunks between two texts, line by line, byte for
 * byte.
 *
 * For a file on disk and what a tool writes over it: a line whose carriage
 * return the tool adds or takes away is a change, so the user sees it in the
 * box before allowing the write.
 */
int wpe_ai_diff_segments(const char *a, const char *b, wpe_ai_seg **out)
{
 return ai_diff_segments_by(a, b, ai_lines_equal, out);
}

/**
 * wpe_ai_diff_reply_segments - The hunks between a window's text and a
 * model's reply for it.
 *
 * A line that differs only by a carriage return at its end is the same line,
 * and the unchanged part is the window's, so accepting an edit does not
 * change a line the model left alone.  The cost: an Edit cannot remove such
 * a stray carriage return.
 */
int wpe_ai_diff_reply_segments(const char *window, const char *reply, wpe_ai_seg **out)
{
 return ai_diff_segments_by(window, reply, ai_lines_same, out);
}

void wpe_ai_segs_free(wpe_ai_seg *segs, int n)
{
 int i, k;
 if (!segs) return;
 for (i = 0; i < n; i++) {
  for (k = 0; k < segs[i].an; k++) free(segs[i].a[k]);
  free(segs[i].a);
  for (k = 0; k < segs[i].bn; k++) free(segs[i].b[k]);
  free(segs[i].b);
 }
 free(segs);
}

/**
 * ai_replace_count - How many times does a text hold the old text, not overlapping?
 * @text/@old_text: the file and the text to find (not empty).
 * Return: the count, scanning left to right as the replacement does.
 */
static size_t ai_replace_count(const char *text, const char *old_text)
{
 size_t n = 0, len = strlen(old_text);
 const char *p = text;
 while ((p = strstr(p, old_text)) != NULL) { n++; p += len; }
 return n;
}

/**
 * wpe_ai_replace_size - How many bytes the text of a replacement needs, or that it cannot be sized.
 * @tlen/@olen/@nlen: lengths of the file, the old text and the new text; @times: places replaced.
 * @size: out, the bytes to allocate, the end mark included.
 *
 * What the user gets: a huge Edit (a one-letter old text replaced everywhere by a long new text on
 * a 32-bit machine) is refused as out of memory, never written past the end of a short block.
 * Every multiply and add is tested before it happens.
 * Return: 1 and *size set, or 0 when the size does not fit in a size_t or the counts do not fit the text.
 */
int wpe_ai_replace_size(size_t tlen, size_t olen, size_t nlen, size_t times, size_t *size)
{
 size_t kept, added;
 if (times > 0 && olen > tlen / times) return 0;
 kept = tlen - times * olen;
 if (nlen > 0 && times > (SIZE_MAX - kept) / nlen) return 0;
 added = times * nlen;
 if (kept + added == SIZE_MAX) return 0;
 *size = kept + added + 1;
 return 1;
}

/**
 * ai_replace_build - Put the new text in place of every found old text, left to right.
 * @text/@old_text/@new_text: as for wpe_ai_text_replace; @times: how many places to replace.
 * Return: the new malloc'd text, or NULL when memory is short or the size does not fit.  The new
 * text is never searched again, and no write goes past the size that was allocated.
 */
static char *ai_replace_build(const char *text, const char *old_text, const char *new_text, size_t times)
{
 size_t olen = strlen(old_text), nlen = strlen(new_text), tlen = strlen(text), size, room;
 char *out, *w;
 const char *p = text, *hit;
 if (!wpe_ai_replace_size(tlen, olen, nlen, times, &size)) return NULL;
 out = malloc(size);
 if (!out) return NULL;
 w = out;
 room = size - 1;
 while (times-- > 0 && (hit = strstr(p, old_text)) != NULL) {
  size_t gap = (size_t)(hit - p);
  if (gap > room || nlen > room - gap) { free(out); return NULL; }
  memcpy(w, p, gap); w += gap;
  memcpy(w, new_text, nlen); w += nlen;
  room -= gap + nlen;
  p = hit + olen;
 }
 if (strlen(p) > room) { free(out); return NULL; }
 memcpy(w, p, strlen(p) + 1);
 return out;
}

/**
 * wpe_ai_text_replace - The text a file becomes when an engine's Edit replaces one text by another.
 * @text: the file as it is; @old_text/@new_text: what the request says; @all: replace every place;
 * @times: out, how many places held the old text; @out: out, the new text (malloc'd), set only on DONE.
 *
 * What the user gets: the box of a hosted Edit shows the very text the engine will write, so what
 * is approved is what lands.  The replacement is literal (no pattern, no `$&`), left to right, and
 * the new text is not searched again.  An old text that is not there, or is there more than once
 * without @all, or is empty on a file that has text, gives no new text: the request is refused,
 * never guessed.  An empty old text on an empty file gives the new text (a file that is created).
 * A replacement that would change more than @changed_max bytes (0 means no limit) is refused
 * before its text is made, so a one-letter old text replaced everywhere by a long text cannot
 * ask the editor for a box of any size.
 * Return: WPE_AI_REPLACE_DONE, _ABSENT, _MANY, _NOTHING, _NO_MEMORY or _TOO_BIG.
 */
enum wpe_ai_replace wpe_ai_text_replace(const char *text, const char *old_text,
                                        const char *new_text, int all, size_t changed_max,
                                        size_t *times, char **out)
{
 size_t n;
 if (times) *times = 0;
 if (!old_text[0]) {
  if (text[0]) return WPE_AI_REPLACE_NOTHING;
  *out = strdup(new_text);
  if (!*out) return WPE_AI_REPLACE_NO_MEMORY;
  if (times) *times = 1;
  return WPE_AI_REPLACE_DONE;
 }
 n = ai_replace_count(text, old_text);
 if (times) *times = n;
 if (n == 0) return WPE_AI_REPLACE_ABSENT;
 if (n > 1 && !all) return WPE_AI_REPLACE_MANY;
 if (changed_max && n > changed_max / (strlen(old_text) + strlen(new_text))) return WPE_AI_REPLACE_TOO_BIG;
 *out = ai_replace_build(text, old_text, new_text, n);
 return *out ? WPE_AI_REPLACE_DONE : WPE_AI_REPLACE_NO_MEMORY;
}

/**
 * wpe_ai_replacement_expands - Could an engine that replaces by pattern turn this new text into another?
 * @new_text: the text an Edit puts in place of the old one.
 *
 * What the user gets: a request whose new text holds `$&`, "$`", `$'` or `$$` is refused with its
 * reason, because an engine that expands them would write text the box never showed.
 * Return: 1 when one of the four is in it, else 0.
 */
int wpe_ai_replacement_expands(const char *new_text)
{
 const char *p = new_text;
 while ((p = strchr(p, '$')) != NULL) {
  if (p[1] == '&' || p[1] == '`' || p[1] == '\'' || p[1] == '$') return 1;
  p++;
 }
 return 0;
}

#endif /* WPE_AI */

typedef int wpe_ai_diff_translation_unit;
