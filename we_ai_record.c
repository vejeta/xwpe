/* we_ai_record.c -- the rules of a talk's record.  See we_ai_record.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "we_ai_record.h"
#include "we_fmt.h"

#define REC_SEP "; "

static char *rec_dup(const char *s)
{
 size_t n;
 char *p;

 if (!s) return NULL;
 n = strlen(s) + 1;
 p = malloc(n);
 if (p) memcpy(p, s, n);
 return p;
}

int wpe_rec_name_cmp(const char *a, const char *b)
{
 unsigned long long ta, tb;

 if (!a || !b) return (a != NULL) - (b != NULL);
 ta = strtoull(a, NULL, 16);
 tb = strtoull(b, NULL, 16);
 if (ta != tb) return ta < tb ? -1 : 1;
 return strcmp(a, b);
}

/* ---- a set whose members carry the name of the moment they were put in ---- */

/** set_add - Put @key in with @stamp: the greater stamp of the same key stays; a full set gives up its oldest. 0, or -1. */
static int set_add(char **k, char **at, int *n, int cap, const char *key, const char *stamp)
{
 int i, oldest = 0;
 char *kk, *ss;

 for (i = 0; i < *n; i++)
  if (!strcmp(k[i], key)) {
   if (wpe_rec_name_cmp(stamp, at[i]) <= 0) return 0;
   ss = rec_dup(stamp);
   if (!ss) return -1;
   free(at[i]); at[i] = ss;
   return 0;
  }
 kk = rec_dup(key);
 ss = rec_dup(stamp);
 if (!kk || !ss) { free(kk); free(ss); return -1; }
 if (*n < cap) { k[*n] = kk; at[*n] = ss; (*n)++; return 0; }
 for (i = 1; i < *n; i++) {
  int c = wpe_rec_name_cmp(at[i], at[oldest]);
  if (c < 0 || (c == 0 && strcmp(k[i], k[oldest]) < 0)) oldest = i;
 }
 {
  int c = wpe_rec_name_cmp(stamp, at[oldest]);
  if (c < 0 || (c == 0 && strcmp(key, k[oldest]) <= 0)) { free(kk); free(ss); return 0; }
 }
 free(k[oldest]); free(at[oldest]);
 k[oldest] = kk; at[oldest] = ss;
 return 0;
}

/** set_drop_before - Let go of the members put in before @cleared. */
static void set_drop_before(char **k, char **at, int *n, const char *cleared)
{
 int i, j = 0;

 if (!cleared) return;
 for (i = 0; i < *n; i++) {
  if (wpe_rec_name_cmp(at[i], cleared) < 0) { free(k[i]); free(at[i]); continue; }
  k[j] = k[i]; at[j] = at[i]; j++;
 }
 *n = j;
}

static void set_free(char **k, char **at, int *n)
{
 int i;

 for (i = 0; i < *n; i++) { free(k[i]); free(at[i]); }
 *n = 0;
}

static int set_has(char *const *k, int n, const char *key)
{
 int i;

 for (i = 0; key && i < n; i++)
  if (!strcmp(k[i], key)) return 1;
 return 0;
}

/** set_same - Do two sets hold the same keys with the same stamps? */
static int set_same(char *const *ka, char *const *aa, int na, char *const *kb, char *const *ab, int nb)
{
 int i, j;

 if (na != nb) return 0;
 for (i = 0; i < na; i++) {
  for (j = 0; j < nb; j++)
   if (!strcmp(ka[i], kb[j]) && !strcmp(aa[i], ab[j])) break;
  if (j == nb) return 0;
 }
 return 1;
}

void wpe_rec_free(WpeRec *r)
{
 int i;

 if (!r) return;
 for (i = 0; i < r->n; i++) { free(r->t[i].text); free(r->t[i].name); }
 free(r->t);
 free(r->cleared);
 set_free(r->words, r->words_at, &r->nwords);
 set_free(r->read, r->read_at, &r->nread);
 set_free(r->refused, r->refused_at, &r->nrefused);
 memset(r, 0, sizeof *r);
}

/** rec_turn_at - Where a turn named @name is, or would go, in the ordered turns; *@found says which. */
static int rec_turn_at(const WpeRec *r, const char *name, int *found)
{
 int lo = 0, hi = r->n;

 while (lo < hi) {
  int mid = (lo + hi) / 2, c = wpe_rec_name_cmp(r->t[mid].name, name);
  if (c == 0) { *found = 1; return mid; }
  if (c < 0) lo = mid + 1; else hi = mid;
 }
 *found = 0;
 return lo;
}

int wpe_rec_add_turn(WpeRec *r, int role, const char *text, const char *name)
{
 int at, found;
 WpeRecTurn *grown;
 char *t, *nm;

 if (r->cleared && wpe_rec_name_cmp(name, r->cleared) < 0) return 0;     /* born before the clear: it is gone already */
 at = rec_turn_at(r, name, &found);
 if (found) return 0;
 grown = realloc(r->t, (size_t)(r->n + 1) * sizeof *grown);
 if (!grown) return -1;
 r->t = grown;
 t = rec_dup(text ? text : "");
 nm = rec_dup(name);
 if (!t || !nm) { free(t); free(nm); return -1; }
 memmove(r->t + at + 1, r->t + at, (size_t)(r->n - at) * sizeof *r->t);
 r->t[at].role = role; r->t[at].text = t; r->t[at].name = nm;
 r->n++;
 return 0;
}

/** rec_apply_clear - Let go of everything the newest clear takes: the turns, the sources, the refusals and the word
 *  that are older than it. */
static void rec_apply_clear(WpeRec *r)
{
 int i, k = 0;

 if (!r->cleared) return;
 for (i = 0; i < r->n; i++) {
  if (wpe_rec_name_cmp(r->t[i].name, r->cleared) < 0) { free(r->t[i].text); free(r->t[i].name); continue; }
  r->t[k++] = r->t[i];
 }
 r->n = k;
 set_drop_before(r->read, r->read_at, &r->nread, r->cleared);
 set_drop_before(r->refused, r->refused_at, &r->nrefused, r->cleared);
 set_drop_before(r->words, r->words_at, &r->nwords, r->cleared);
}

int wpe_rec_clear(WpeRec *r, const char *name)
{
 char *nm;

 if (wpe_rec_name_cmp(name, r->cleared) > 0) {
  nm = rec_dup(name);
  if (!nm) return -1;
  free(r->cleared);
  r->cleared = nm;
 }
 rec_apply_clear(r);
 return 0;
}

/** read_add - Put a source in; when they no longer fit, all of them become the unknown mark: none is dropped quietly. */
static int read_add(WpeRec *r, const char *source, const char *at)
{
 int i, have = 0, unknown = !strcmp(source, WPE_AI_SESSION_READ_UNKNOWN);

 for (i = 0; i < r->nread; i++) {
  if (!strcmp(r->read[i], source)) have = 1;
  if (!strcmp(r->read[i], WPE_AI_SESSION_READ_UNKNOWN)) unknown = 1;
 }
 /* The unknown mark absorbs: once it is in the set, nothing but its stamp changes (the newest of all that it took in),
    so the result is the same in whatever order sources and marks come, and when joined twice. */
 if (unknown || (!have && r->nread >= WPE_REC_READ_MAX)) {
  char *newest = NULL;
  for (i = 0; i < r->nread; i++)
   if (!newest || wpe_rec_name_cmp(r->read_at[i], newest) > 0) newest = r->read_at[i];
  if (!newest || wpe_rec_name_cmp(at, newest) > 0) newest = (char *)at;
  at = rec_dup(newest);
  if (!at) return -1;
  set_free(r->read, r->read_at, &r->nread);
  source = WPE_AI_SESSION_READ_UNKNOWN;
  if (set_add(r->read, r->read_at, &r->nread, WPE_REC_READ_MAX, source, at) != 0) { free((char *)at); return -1; }
  free((char *)at);
  return 0;
 }
 return set_add(r->read, r->read_at, &r->nread, WPE_REC_READ_MAX, source, at);
}

int wpe_rec_note_read(WpeRec *r, const char *source, const char *at)
{
 if (!source || !*source) return 0;
 if (r->cleared && wpe_rec_name_cmp(at, r->cleared) < 0) return 0;
 return read_add(r, source, at);
}

int wpe_rec_note_reads(WpeRec *r, const char *text, const char *at)
{
 char *copy, *p;

 if (!text || !*text) return 0;
 if (!strcmp(text, WPE_AI_SESSION_READ_UNKNOWN)) return wpe_rec_note_read(r, text, at);
 copy = rec_dup(text);
 if (!copy) return -1;
 for (p = copy; *p; ) {
  size_t n = strcspn(p, ";");
  char *next = p + n;
  if (*next == ';') *next++ = 0;
  while (*next == ' ') next++;
  if (*p && wpe_rec_note_read(r, p, at) != 0) { free(copy); return -1; }
  p = next;
 }
 free(copy);
 return 0;
}

unsigned long long wpe_rec_wall_ms(void)
{
 struct timespec ts;

 clock_gettime(CLOCK_REALTIME, &ts);
 return (unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)(ts.tv_nsec / 1000000);
}

unsigned long long wpe_rec_file_ms(const char *path)
{
 struct stat st;

 if (stat(path, &st) != 0) return 0;
 return (unsigned long long)st.st_mtime * 1000ULL;
}

unsigned long long wpe_rec_greatest_time(const WpeRec *r)
{
 unsigned long long g = 0, t;
 int i;

#define REC_SEEN(name) do { if (name) { t = strtoull(name, NULL, 16); if (t > g) g = t; } } while (0)
 for (i = 0; i < r->n; i++) REC_SEEN(r->t[i].name);
 REC_SEEN(r->cleared);
 for (i = 0; i < r->nread; i++) REC_SEEN(r->read_at[i]);
 for (i = 0; i < r->nwords; i++) REC_SEEN(r->words_at[i]);
 for (i = 0; i < r->nrefused; i++) REC_SEEN(r->refused_at[i]);
#undef REC_SEEN
 return g;
}

void wpe_rec_name_after(unsigned long long seen, unsigned long long now, unsigned editor, unsigned count, char *out, size_t n)
{
 if (now <= seen) now = seen + 1;
 (void)wpe_fmt_shown(out, n, "%llx-%x-%x", now, editor, count);
}

void wpe_rec_name_new(const WpeRec *r, unsigned long long now, unsigned editor, unsigned count, char *out, size_t n)
{
 wpe_rec_name_after(wpe_rec_greatest_time(r), now, editor, count, out, n);
}

int wpe_rec_clear_gone(WpeRec *r, const char *last_seen)
{
 char name[WPE_REC_NAME_MAX];

 WPE_FMT_SHOWN(name, "%llx-0-0", (last_seen ? strtoull(last_seen, NULL, 16) : 0ULL) + 1);
 return wpe_rec_clear(r, name);
}

int wpe_rec_adopt(WpeRec *r, int n, const int *role, char *const *text, unsigned long long now, unsigned editor, unsigned *count)
{
 int i, j = 0;
 char name[WPE_REC_NAME_MAX];

 for (i = 0; i < n; i++) {
  int k;
  for (k = j; k < r->n; k++)                       /* the next turn of ours in order that says the same */
   if (r->t[k].role == role[i] && !strcmp(r->t[k].text, text[i])) break;
  if (k < r->n) { j = k + 1; continue; }
  wpe_rec_name_new(r, now, editor, ++*count, name, sizeof name);
  if (wpe_rec_add_turn(r, role[i], text[i], name) != 0) return -1;
 }
 return 0;
}

static int rec_cmp_str(const void *a, const void *b)
{
 return strcmp(*(char *const *)a, *(char *const *)b);
}

char *wpe_rec_read_text(const WpeRec *r)
{
 char *out, *keys[WPE_REC_READ_MAX];
 size_t used = 0;
 int i, n = 0;

 if (set_has(r->read, r->nread, WPE_AI_SESSION_READ_UNKNOWN)) return rec_dup(WPE_AI_SESSION_READ_UNKNOWN);
 for (i = 0; i < r->nread; i++) keys[n++] = r->read[i];
 if (!n) return NULL;
 qsort(keys, (size_t)n, sizeof *keys, rec_cmp_str);
 out = malloc(WPE_AI_SESSION_READ_MAX + 1);
 if (!out) return NULL;
 out[0] = 0;
 for (i = 0; i < n; i++) {
  size_t l = strlen(keys[i]), sep = used ? strlen(REC_SEP) : 0;
  if (used + sep + l >= WPE_AI_SESSION_READ_MAX) {       /* what does not fit is not left out quietly: it is not known what was read */
   free(out);
   return rec_dup(WPE_AI_SESSION_READ_UNKNOWN);
  }
  if (sep) { memcpy(out + used, REC_SEP, sep); used += sep; }
  memcpy(out + used, keys[i], l + 1);
  used += l;
 }
 if (!used) { free(out); return NULL; }
 return out;
}

int wpe_rec_set_word(WpeRec *r, const char *word, const char *born)
{
 if (!word || !*word) return 0;
 if (r->cleared && wpe_rec_name_cmp(born, r->cleared) < 0) return 0;
 return set_add(r->words, r->words_at, &r->nwords, WPE_REC_WORDS_MAX, word, born);
}

const char *wpe_rec_word(const WpeRec *r)
{
 int i, best = -1;

 for (i = 0; i < r->nwords; i++) {
  if (set_has(r->refused, r->nrefused, r->words[i])) continue;
  if (best < 0 || wpe_rec_name_cmp(r->words_at[i], r->words_at[best]) > 0) best = i;
 }
 return best < 0 ? NULL : r->words[best];
}

int wpe_rec_refuse(WpeRec *r, const char *word, const char *at)
{
 if (!word || !*word) return 0;
 if (r->cleared && wpe_rec_name_cmp(at, r->cleared) < 0) return 0;
 return set_add(r->refused, r->refused_at, &r->nrefused, WPE_REC_REFUSED_MAX, word, at);
}

int wpe_rec_ended(const WpeRec *r)
{
 return r->nrefused > 0 && !wpe_rec_word(r);
}

/** rec_trim - Keep the newest @max turns. */
static void rec_trim(WpeRec *r, int max)
{
 int drop, i;

 if (max <= 0 || r->n <= max) return;
 drop = r->n - max;
 for (i = 0; i < drop; i++) { free(r->t[i].text); free(r->t[i].name); }
 memmove(r->t, r->t + drop, (size_t)max * sizeof *r->t);
 r->n = max;
}

/** rec_join_sets - Put the sources and the refusals of @a and of @b into @out. 0, or -1. */
static int rec_join_sets(WpeRec *out, const WpeRec *a, const WpeRec *b)
{
 const WpeRec *src[2] = { a, b };
 int s, i;

 for (s = 0; s < 2; s++) {
  for (i = 0; i < src[s]->nread; i++)
   if (!(out->cleared && wpe_rec_name_cmp(src[s]->read_at[i], out->cleared) < 0) &&     /* what a clear took does not count for the bound */
       read_add(out, src[s]->read[i], src[s]->read_at[i]) != 0) return -1;
  for (i = 0; i < src[s]->nwords; i++)
   if (set_add(out->words, out->words_at, &out->nwords, WPE_REC_WORDS_MAX, src[s]->words[i], src[s]->words_at[i]) != 0) return -1;
  for (i = 0; i < src[s]->nrefused; i++)
   if (set_add(out->refused, out->refused_at, &out->nrefused, WPE_REC_REFUSED_MAX, src[s]->refused[i], src[s]->refused_at[i]) != 0) return -1;
 }
 return 0;
}

int wpe_rec_join(WpeRec *a, const WpeRec *b, int max_turns)
{
 WpeRec out;
 int i, j, c;

 memset(&out, 0, sizeof out);
 out.cleared = rec_dup(wpe_rec_name_cmp(a->cleared, b->cleared) >= 0 ? a->cleared : b->cleared);
 if ((a->cleared || b->cleared) && !out.cleared) goto fail;
 if (rec_join_sets(&out, a, b) != 0) goto fail;
 for (i = 0, j = 0; i < a->n || j < b->n; ) {
  const WpeRecTurn *x;
  c = i >= a->n ? 1 : j >= b->n ? -1 : wpe_rec_name_cmp(a->t[i].name, b->t[j].name);
  x = c <= 0 ? &a->t[i] : &b->t[j];
  if (wpe_rec_add_turn(&out, x->role, x->text, x->name) != 0) goto fail;
  if (c <= 0) i++;
  if (c >= 0) j++;
 }
 rec_apply_clear(&out);
 rec_trim(&out, max_turns);
 wpe_rec_free(a);
 *a = out;
 return 0;
fail:
 wpe_rec_free(&out);
 return -1;
}

int wpe_rec_equal(const WpeRec *a, const WpeRec *b)
{
 int i;

 if (a->n != b->n) return 0;
 if ((a->cleared || b->cleared) && (!a->cleared || !b->cleared || strcmp(a->cleared, b->cleared))) return 0;
 for (i = 0; i < a->n; i++)
  if (a->t[i].role != b->t[i].role || strcmp(a->t[i].text, b->t[i].text) || strcmp(a->t[i].name, b->t[i].name)) return 0;
 return set_same(a->read, a->read_at, a->nread, b->read, b->read_at, b->nread)
     && set_same(a->words, a->words_at, a->nwords, b->words, b->words_at, b->nwords)
     && set_same(a->refused, a->refused_at, a->nrefused, b->refused, b->refused_at, b->nrefused);
}
