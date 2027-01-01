/* we_ai_openrun.c -- the file that stands on disk while the assistant's run is open (we_ai_openrun.h). */
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "we_ai_ckrec.h"
#include "we_ai_gone.h"
#include "we_ai_lines.h"
#include "we_ai_openrun.h"
#include "we_fmt.h"
#include "we_runhash.h"
#include "we_seen.h"

/** The first line: what the file is, and its version. */
#define OPENRUN_NAME    "xwpe open run "
#define OPENRUN_VERSION "2"
/** The version before: the same, with no line about the run's work. */
#define OPENRUN_VERSION_UNDATED "1"
/** How far the clock may move against the time since the boot before it counts as set: more than one reading of the
    two apart, less than any step a user or a time service would make unnoticed. */
#define OPENRUN_CLOCK_SLACK_MS 100
/** The word of a boot nobody can name. */
#define OPENRUN_NO_BOOT "-"
/** How many times of work the first growth holds. */
#define OPENRUN_SPANS_FIRST 16
/** The longest an editor that answers says nothing while a command works: its line comes once a second, and one may
    be late on a busy machine. */
#define OPENRUN_SILENT_MAX_S 2
#define OPENRUN_NS_PER_S  1000000000L
/** The line that ends the head and the record's lines; what comes behind it was learned later. */
#define OPENRUN_HEAD_ENDS "="
/** The letter of the line about a Save that begins. */
#define OPENRUN_SAVING "z"
/** How many files the first growth holds. */
#define OPENRUN_CAP_FIRST 32
/** The longest name of a commit: a SHA-256, in hex. */
#define OPENRUN_REF_MAX 64
/** FNV-1a, for the table of the files by their names. */
#define OPENRUN_HASH_BEGIN 2166136261u
#define OPENRUN_HASH_STEP  16777619u
/** The list of what steers git: its first line, and how each entry's begins. */
#define OPENRUN_STEER_NAME "xwpe open run steer 1"
/** The line behind it when a part of the project was not looked at. */
#define OPENRUN_STEER_CUT "cut"

/** openrun_count_lines - How many line breaks a text has. */
static long openrun_count_lines(const char *text)
{
 long n = 0;

 for (; *text; text++) n += *text == '\n';
 return n;
}

/** openrun_add_head - The head's lines: the workspace, its look, the commit, how many lines of the record follow. */
static void openrun_add_head(WpeFmtText *t, const WpeOpenRun *o, long lines)
{
 wpe_fmt_add(t, OPENRUN_NAME OPENRUN_VERSION "\nr");
 wpe_line_add_word(t, o->root);
 wpe_line_add_word(t, o->as);
 wpe_line_add_look(t, &o->folder);
 wpe_fmt_add(t, "\n");
 if (o->ref) {
  wpe_fmt_add(t, "g");
  wpe_line_add_word(t, o->ref);
  wpe_line_add_word(t, o->alternate ? o->alternate : "");
  wpe_fmt_add(t, "\n");
 }
 wpe_fmt_add(t, "l");
 wpe_line_add_number(t, lines);
 wpe_fmt_add(t, "\n");
}

/** openrun_add_engine - The line about the hosted engine: its pid and its start, or 0 and nothing. */
static void openrun_add_engine(WpeFmtText *t, long pid, const char *start)
{
 wpe_fmt_add(t, "p");
 wpe_line_add_number(t, pid);
 wpe_line_add_word(t, pid ? start : "");
 wpe_fmt_add(t, "\n");
}

/** wpe_openrun_text - The file as it is first written (we_ai_openrun.h). */
char *wpe_openrun_text(const WpeOpenRun *o, const WpeCkRecord *r)
{
 char *record = wpe_ckrec_then_lines(r);
 WpeFmtText t;

 if (!record) return NULL;
 wpe_fmt_begin_heap(&t);
 openrun_add_head(&t, o, openrun_count_lines(record));
 wpe_fmt_add_bytes(&t, record, strlen(record));
 wpe_fmt_add(&t, OPENRUN_HEAD_ENDS "\n");
 if (o->engine) openrun_add_engine(&t, o->engine, o->engine_start);
 free(record);
 return wpe_fmt_end_heap(&t, NULL);
}

/** wpe_openrun_line - The line about one file's text (we_ai_openrun.h). */
char *wpe_openrun_line(WpeOpenRunSays says, const char *path, const char *sha)
{
 WpeFmtText t;

 wpe_fmt_begin_heap(&t);
 wpe_fmt_add(&t, "%c", (char)says);
 wpe_line_add_word(&t, sha);
 wpe_line_add_word(&t, path);
 wpe_fmt_add(&t, "\n");
 return wpe_fmt_end_heap(&t, NULL);
}

/** wpe_openrun_line_saving - The line about a Save that begins (we_ai_openrun.h). */
char *wpe_openrun_line_saving(const char *path)
{
 WpeFmtText t;

 wpe_fmt_begin_heap(&t);
 wpe_fmt_add(&t, OPENRUN_SAVING);
 wpe_line_add_word(&t, path);
 wpe_fmt_add(&t, "\n");
 return wpe_fmt_end_heap(&t, NULL);
}

/** wpe_openrun_line_engine - The line about the hosted engine (we_ai_openrun.h). */
char *wpe_openrun_line_engine(long pid, const char *start)
{
 WpeFmtText t;

 wpe_fmt_begin_heap(&t);
 openrun_add_engine(&t, pid, start);
 return wpe_fmt_end_heap(&t, NULL);
}

/** wpe_openrun_line_quiet - The line about the run's rest (we_ai_openrun.h). */
char *wpe_openrun_line_quiet(int quiet)
{
 WpeFmtText t;

 wpe_fmt_begin_heap(&t);
 wpe_fmt_add(&t, "q");
 wpe_line_add_number(&t, quiet);
 wpe_fmt_add(&t, "\n");
 return wpe_fmt_end_heap(&t, NULL);
}

/**
 * wpe_openrun_clock - The clock now (we_ai_openrun.h).
 *
 * A kernel may stamp a file that was looked at with the fine clock, a tick ahead of the coarse one: a file written
 * just before an end line would then read as younger than it.
 */
void wpe_openrun_clock(WpeOpenRunClock *c, WpeOpenRunWork work)
{
 memset(c, 0, sizeof *c);
 if (work == WPE_OPENRUN_BEGINS || clock_gettime(CLOCK_REALTIME, &c->at.moment_at) != 0) wpe_seen_moment_now(&c->at);
 c->off_ms = wpe_gone_off_ms();
}

/** wpe_openrun_line_work - The line about the run's work (we_ai_openrun.h). */
char *wpe_openrun_line_work(WpeOpenRunWork work, const WpeOpenRunClock *c)
{
 WpeFmtText t;
 char kind[2] = { (char)work, '\0' };

 wpe_fmt_begin_heap(&t);
 wpe_fmt_add(&t, "d");
 wpe_line_add_word(&t, kind);
 wpe_line_add_number(&t, (long long)c->at.moment_at.tv_sec);
 wpe_line_add_number(&t, (long long)c->at.moment_at.tv_nsec);
 wpe_line_add_number(&t, c->off_ms);
 wpe_line_add_word(&t, c->boot[0] ? c->boot : OPENRUN_NO_BOOT);
 wpe_fmt_add(&t, "\n");
 return wpe_fmt_end_heap(&t, NULL);
}

/** openrun_later - Is the moment @a after @b? */
static int openrun_later(const WpeSeenMoment *a, const WpeSeenMoment *b)
{
 if (a->moment_at.tv_sec != b->moment_at.tv_sec) return a->moment_at.tv_sec > b->moment_at.tv_sec;
 return a->moment_at.tv_nsec > b->moment_at.tv_nsec;
}

/** openrun_clock_was_set - Did the clock move against the time since the boot between these two readings? */
static int openrun_clock_was_set(long long then_ms, long long now_ms)
{
 return llabs(now_ms - then_ms) > OPENRUN_CLOCK_SLACK_MS;
}

/** openrun_span_new - Begin a time of work at @at.  Return: 0, or -1 out of memory. */
static int openrun_span_new(WpeOpenRun *o, const WpeSeenMoment *at)
{
 if (o->spans == o->span_cap) {
  int cap = o->span_cap ? o->span_cap * 2 : OPENRUN_SPANS_FIRST;
  WpeOpenRunSpan *span = realloc(o->span, (size_t)cap * sizeof *span);

  if (!span) return -1;
  o->span = span;
  o->span_cap = cap;
 }
 o->span[o->spans].from = o->span[o->spans].to = *at;
 o->spans++;
 o->at_work = 1;
 return 0;
}

/** wpe_openrun_work_note - A line about the work: its clock is judged, and the time of work begins or goes on. */
int wpe_openrun_work_note(WpeOpenRun *o, WpeOpenRunWork work, const WpeOpenRunClock *c)
{
 if (!o->boot[0]) {
  memcpy(o->boot, c->boot, sizeof o->boot);
  o->off_ms = c->off_ms;
 }
 if ((strcmp(c->boot, OPENRUN_NO_BOOT) == 0 && !o->living) || strcmp(c->boot, o->boot) != 0 ||
     openrun_clock_was_set(o->off_ms, c->off_ms))
  o->undated = 1;
 if (work == WPE_OPENRUN_BEGINS && !o->at_work) return openrun_span_new(o, &c->at);
 if (!o->at_work) return 0;              /* a line of a time whose beginning was never written dates nothing */
 if (work == WPE_OPENRUN_BEGINS && openrun_later(&o->span[o->spans - 1].from, &c->at)) {
  o->span[o->spans - 1].from = c->at;    /* a second tool, told late: it began before the one at work */
  return 0;
 }
 o->span[o->spans - 1].to = c->at;
 if (work == WPE_OPENRUN_ENDS) o->at_work = 0;
 return 0;
}

/** openrun_take_work - The line about the run's work. */
static int openrun_take_work(WpeOpenRun *o, WpeLine *l)
{
 const char *kind = wpe_line_word(l), *boot;
 WpeOpenRunClock c;

 memset(&c, 0, sizeof c);
 c.at.moment_at.tv_sec = (time_t)wpe_line_number(l, 0, LLONG_MAX);
 c.at.moment_at.tv_nsec = (long)wpe_line_number(l, 0, OPENRUN_NS_PER_S - 1);
 c.off_ms = wpe_line_number(l, LLONG_MIN, LLONG_MAX);
 boot = wpe_line_word(l);
 if (!wpe_line_whole(l) || strlen(kind) != 1 || !strchr("bae", kind[0]) || strlen(boot) >= sizeof c.boot) return -1;
 memcpy(c.boot, boot, strlen(boot) + 1);
 return wpe_openrun_work_note(o, (WpeOpenRunWork)kind[0], &c);
}

/** openrun_slot - Where a file's number stands in the table, or the free place it would get.  The table is never full. */
static size_t openrun_slot(const WpeOpenRun *o, const char *path)
{
 size_t h = OPENRUN_HASH_BEGIN, at;
 const char *p;

 for (p = path; *p; p++) h = (h ^ (unsigned char)*p) * OPENRUN_HASH_STEP;
 for (at = h % o->slots; o->slot[at]; at = (at + 1) % o->slots)
  if (strcmp(o->file[o->slot[at] - 1].path, path) == 0) break;
 return at;
}

/** openrun_find - What is known of a file's text, NULL when nothing is. */
static WpeOpenRunFile *openrun_find(const WpeOpenRun *o, const char *path)
{
 int number = o->slots ? o->slot[openrun_slot(o, path)] : 0;

 return number ? &o->file[number - 1] : NULL;
}

/** openrun_grow - Room for more files, and a table twice as large as they are.  Return: 0, or -1 out of memory. */
static int openrun_grow(WpeOpenRun *o)
{
 int cap = o->cap ? o->cap * 2 : OPENRUN_CAP_FIRST, i;
 WpeOpenRunFile *file = realloc(o->file, (size_t)cap * sizeof *file);
 int *slot;

 if (!file) return -1;
 o->file = file;
 slot = calloc((size_t)cap * 2, sizeof *slot);
 if (!slot) return -1;
 free(o->slot);
 o->slot = slot;
 o->slots = (size_t)cap * 2;
 o->cap = cap;
 for (i = 0; i < o->n; i++) slot[openrun_slot(o, file[i].path)] = i + 1;
 return 0;
}

/** openrun_put - The entry of a file, made when it is new; NULL out of memory. */
static WpeOpenRunFile *openrun_put(WpeOpenRun *o, const char *path)
{
 WpeOpenRunFile *f = openrun_find(o, path);

 if (f) return f;
 if (o->n == o->cap && openrun_grow(o) != 0) return NULL;
 f = &o->file[o->n];
 memset(f, 0, sizeof *f);
 f->path = strdup(path);
 if (!f->path) return NULL;
 o->slot[openrun_slot(o, path)] = ++o->n;
 return f;
}

/**
 * openrun_take_text - A line about a file's text.
 *
 * A save of the user's ends what the run left, and the other way round.  The text he saved, seen again by a
 * look at the end of a turn, is still his; the record @r is told of it.
 */
static int openrun_take_text(WpeOpenRun *o, WpeLine *l, WpeOpenRunSays says, WpeCkRecord *r)
{
 char sha[WPE_LINE_HEX];
 const char *path;
 WpeOpenRunFile *f;

 wpe_line_digest(l, sha);
 path = wpe_line_path(l);
 if (!wpe_line_whole(l) || !sha[0]) return -1;
 f = openrun_put(o, path);
 if (!f) return -1;
 if (says == WPE_OPENRUN_WROTE) o->quiet = 0;
 if (says == WPE_OPENRUN_SAVED) wpe_ckrec_user_saved_text(r, path, sha);
 if (says == WPE_OPENRUN_KEPT) {
  memcpy(f->kept, sha, sizeof f->kept);
  return 0;
 }
 f->saving = 0;
 if (says == WPE_OPENRUN_WROTE && strcmp(f->saved, sha) == 0) return 0;
 f->wrote[0] = f->saved[0] = '\0';
 memcpy(says == WPE_OPENRUN_WROTE ? f->wrote : f->saved, sha, sizeof sha);
 return 0;
}

/** openrun_take_saving - The line about a Save that begins. */
static int openrun_take_saving(WpeOpenRun *o, WpeLine *l)
{
 const char *path = wpe_line_path(l);
 WpeOpenRunFile *f = wpe_line_whole(l) ? openrun_put(o, path) : NULL;

 if (!f) return -1;
 f->saving = 1;
 return 0;
}

/** openrun_take_quiet - The line about the run's rest. */
static int openrun_take_quiet(WpeOpenRun *o, WpeLine *l)
{
 int quiet = (int)wpe_line_number(l, 0, WPE_OPENRUN_OVER);

 if (!wpe_line_whole(l)) return -1;
 o->quiet = quiet;
 return 0;
}

/** openrun_take_engine - The line about the hosted engine. */
static int openrun_take_engine(WpeOpenRun *o, WpeLine *l)
{
 long pid = (long)wpe_line_number(l, 0, INT_MAX);
 const char *start = wpe_line_word(l);

 if (!wpe_line_whole(l) || (pid != 0) != (start[0] != '\0')) return -1;
 free(o->engine_start);
 o->engine = pid;
 o->engine_start = pid ? strdup(start) : NULL;
 return pid && !o->engine_start ? -1 : 0;
}

/** openrun_take_later - A line behind the head: the run's own letters, else one of the record's. */
static int openrun_take_later(WpeOpenRun *o, const char *line, WpeCkRecord *r)
{
 WpeLine l;
 const char *letter = "";
 int rc;

 if (wpe_line_begin(&l, o->root, o->as, line) == 0) letter = wpe_line_word(&l);
 if (strcmp(letter, "w") == 0) rc = openrun_take_text(o, &l, WPE_OPENRUN_WROTE, r);
 else if (strcmp(letter, "s") == 0) rc = openrun_take_text(o, &l, WPE_OPENRUN_SAVED, r);
 else if (strcmp(letter, "y") == 0) rc = openrun_take_text(o, &l, WPE_OPENRUN_KEPT, r);
 else if (strcmp(letter, OPENRUN_SAVING) == 0) rc = openrun_take_saving(o, &l);
 else if (strcmp(letter, "p") == 0) rc = openrun_take_engine(o, &l);
 else if (strcmp(letter, "q") == 0) rc = openrun_take_quiet(o, &l);
 else if (strcmp(letter, "d") == 0) rc = openrun_take_work(o, &l);
 else rc = wpe_ckrec_take_line(r, o->root, o->as, line);
 wpe_line_end(&l);
 return rc;
}

/** openrun_ref_ok - Is this the name of a commit: hex digits, and not too many? */
static int openrun_ref_ok(const char *ref)
{
 size_t n = strlen(ref);

 return n > 0 && n <= OPENRUN_REF_MAX && strspn(ref, "0123456789abcdef") == n;
}

/** openrun_take_git - The head's line of a git checkpoint. */
static int openrun_take_git(WpeOpenRun *o, WpeLine *l)
{
 const char *ref = wpe_line_word(l), *alternate = wpe_line_word(l);

 if (!wpe_line_whole(l) || o->ref || !openrun_ref_ok(ref) || alternate[0] != '/') return -1;
 o->ref = strdup(ref);
 o->alternate = strdup(alternate);
 return o->ref && o->alternate ? 0 : -1;
}

/** openrun_take_root - The head's line of the workspace. */
static WpeOpenRunRead openrun_take_root(WpeOpenRun *o, WpeLine *l, const char *root)
{
 const char *word = wpe_line_word(l), *as = wpe_line_word(l);

 wpe_line_look(l, &o->folder);
 if (!wpe_line_whole(l) || !o->folder.known || word[0] != '/' || !wpe_line_path_below(as, as)) return WPE_OPENRUN_UNREADABLE;
 if (strcmp(word, root) != 0) return WPE_OPENRUN_OTHER_FOLDER;
 o->root = strdup(word);
 o->as = strdup(as);
 return o->root && o->as ? WPE_OPENRUN_READ : WPE_OPENRUN_UNREADABLE;
}

/** Where the reading of the text is. */
typedef struct {
 char *next;               /* the next line */
 long  record;             /* how many of the record's lines the head says follow, -1 before it said so */
} OpenRunAt;

/** openrun_next - The next whole line, ended in place; NULL when there is none (the rest is a line that was cut). */
static char *openrun_next(OpenRunAt *at)
{
 char *line = at->next, *end = strchr(line, '\n');

 if (!end) return NULL;
 *end = '\0';
 at->next = end + 1;
 return line;
}

/** openrun_read_head_line - One line of the head: the workspace first, then the commit, then the count that ends it. */
static WpeOpenRunRead openrun_read_head_line(WpeOpenRun *o, const char *line, const char *root, OpenRunAt *at)
{
 WpeLine l;
 WpeOpenRunRead got = WPE_OPENRUN_UNREADABLE;
 const char *letter = "";

 if (wpe_line_begin(&l, root, NULL, line) == 0) letter = wpe_line_word(&l);
 if (!o->root) {
  if (strcmp(letter, "r") == 0) got = openrun_take_root(o, &l, root);
 } else if (strcmp(letter, "g") == 0) {
  if (openrun_take_git(o, &l) == 0) got = WPE_OPENRUN_READ;
 } else if (strcmp(letter, "l") == 0) {
  at->record = (long)wpe_line_number(&l, 0, LONG_MAX);
  if (wpe_line_whole(&l)) got = WPE_OPENRUN_READ;
 }
 wpe_line_end(&l);
 return got;
}

/** openrun_read_head - The head. */
static WpeOpenRunRead openrun_read_head(WpeOpenRun *o, const char *root, OpenRunAt *at)
{
 WpeOpenRunRead got = WPE_OPENRUN_READ;

 while (got == WPE_OPENRUN_READ && at->record < 0) {
  const char *line = openrun_next(at);

  got = line ? openrun_read_head_line(o, line, root, at) : WPE_OPENRUN_UNREADABLE;
 }
 return got;
}

/** openrun_read_record - The record's lines, as many as the head said, and the line that ends them. */
static int openrun_read_record(const WpeOpenRun *o, WpeCkRecord *r, OpenRunAt *at)
{
 const char *line;

 for (; at->record > 0; at->record--) {
  line = openrun_next(at);
  if (!line || wpe_ckrec_take_line(r, o->root, o->as, line) != 0) return -1;
 }
 line = openrun_next(at);
 return line && strcmp(line, OPENRUN_HEAD_ENDS) == 0 ? 0 : -1;
}

/** openrun_read_all - The whole text, whose line breaks are cut in place. */
static WpeOpenRunRead openrun_read_all(WpeOpenRun *o, char *text, const char *root, WpeCkRecord *r)
{
 OpenRunAt at = { text, -1 };
 const char *line = openrun_next(&at);
 WpeOpenRunRead got;

 if (!line || strncmp(line, OPENRUN_NAME, sizeof OPENRUN_NAME - 1) != 0) return WPE_OPENRUN_UNREADABLE;
 if (strcmp(line + sizeof OPENRUN_NAME - 1, OPENRUN_VERSION) != 0 &&
     strcmp(line + sizeof OPENRUN_NAME - 1, OPENRUN_VERSION_UNDATED) != 0) return WPE_OPENRUN_OTHER_VERSION;
 got = openrun_read_head(o, root, &at);
 if (got != WPE_OPENRUN_READ) return got;
 if (openrun_read_record(o, r, &at) != 0) return WPE_OPENRUN_UNREADABLE;
 while ((line = openrun_next(&at)) != NULL)
  if (openrun_take_later(o, line, r) != 0) return WPE_OPENRUN_UNREADABLE;
 return WPE_OPENRUN_READ;
}

/** wpe_openrun_read - Read the file back (we_ai_openrun.h). */
WpeOpenRunRead wpe_openrun_read(WpeOpenRun *o, const char *text, const char *root, WpeCkRecord *r)
{
 char *own = strdup(text);
 WpeOpenRunRead got = WPE_OPENRUN_UNREADABLE;

 memset(o, 0, sizeof *o);
 if (own) got = openrun_read_all(o, own, root, r);
 free(own);
 return got;
}

/** wpe_openrun_is_the_runs - Did the run leave this text there? (we_ai_openrun.h) */
int wpe_openrun_is_the_runs(const WpeOpenRun *o, const char *path, const char *sha)
{
 const WpeOpenRunFile *f = openrun_find(o, path);

 return f && f->wrote[0] && strcmp(f->wrote, sha) == 0;
}

/** wpe_openrun_is_kept - Did the user say yes to this text? (we_ai_openrun.h) */
int wpe_openrun_is_kept(const WpeOpenRun *o, const char *path, const char *sha)
{
 const WpeOpenRunFile *f = openrun_find(o, path);

 return f && f->kept[0] && strcmp(f->kept, sha) == 0;
}

/** wpe_openrun_he_saved - Did the user save this file while the run worked? (we_ai_openrun.h) */
int wpe_openrun_he_saved(const WpeOpenRun *o, const char *path)
{
 const WpeOpenRunFile *f = openrun_find(o, path);

 return f && (f->saved[0] || f->saving);
}

/** wpe_openrun_gone_take - What the keepers said (we_ai_openrun.h). */
void wpe_openrun_gone_take(WpeOpenRun *o, const char *text, const char *run)
{
 WpeSeenMoment went, latest;
 WpeGone g;

 if (!o->spans || o->undated) return;
 wpe_gone_read(&g, text, run, o->boot);
 if (!g.has_editor || openrun_clock_was_set(o->off_ms, g.editor.off_ms)) return;
 went.moment_at = g.editor.at;
 latest = o->span[o->spans - 1].to;
 if (openrun_later(&latest, &went)) return;
 if (g.has_command && !openrun_clock_was_set(o->off_ms, g.command.off_ms)) {
  o->over.moment_at = g.command.at;
  o->has_over = 1;
 }
 latest.moment_at.tv_sec += OPENRUN_SILENT_MAX_S;
 if (o->at_work && !openrun_later(&went, &latest)) o->span[o->spans - 1].to = went;
}

/** wpe_openrun_gone_alone - The keepers' word about a run with no time of work (we_ai_openrun.h). */
void wpe_openrun_gone_alone(WpeOpenRun *o, const char *text, const char *run, const WpeOpenRunClock *now)
{
 WpeGone g;

 if (o->spans || o->undated || !now->boot[0]) return;
 wpe_gone_read(&g, text, run, now->boot);
 if (!g.has_editor || !g.has_command || openrun_clock_was_set(g.editor.off_ms, now->off_ms) ||
     openrun_clock_was_set(g.command.off_ms, now->off_ms)) return;
 o->over.moment_at = g.command.at;
 o->has_over = 1;
}

/** wpe_openrun_dates_count - May a change be dated against this run? (we_ai_openrun.h) */
int wpe_openrun_dates_count(const WpeOpenRun *o, const char *top, const WpeOpenRunClock *now)
{
 return o->spans && !o->undated && strcmp(now->boot, o->boot) == 0 && !openrun_clock_was_set(o->off_ms, now->off_ms) &&
        !openrun_later(&o->span[o->spans - 1].to, &now->at) && wpe_seen_disk_stamps_here(top);
}

/**
 * openrun_at_work - Was the object changed in a time of work, and its text stamped in that same one?
 *
 * What the user gets: a file he saved before a command or between two, which a later one only touched, is still his,
 * also one he put there with an old time (cp -p, a moved backup) or with the time of a file an earlier command wrote
 * (touch -r).  The price: what a command itself moved or copied with its old time, or what one command wrote and a
 * later one touched, is left for him to judge.
 */
static int openrun_at_work(const WpeOpenRun *o, const WpeSeen *s)
{
 int i;

 for (i = 0; i < o->spans; i++)
  if (wpe_seen_changed_within(s, &o->span[i].from, &o->span[i].to) &&
      wpe_seen_text_within(s, &o->span[i].from, &o->span[i].to)) return 1;
 return 0;
}

/** openrun_up - Cut a name to the folder that holds it.  Return: 1 while that is below @top, 0 when it is @top. */
static int openrun_up(char *name, size_t top)
{
 char *slash = strrchr(name, '/');

 if (slash) *slash = '\0';
 return strlen(name) > top;
}

/** openrun_on_disk - Is the object of @s on the disk @disk? */
static int openrun_on_disk(const WpeSeen *s, unsigned long long disk)
{
 unsigned long long dev, ino;

 return wpe_seen_object_key(s, &dev, &ino) && dev == disk;
}

/**
 * openrun_dated_name - The walk of wpe_openrun_dated on a name it may cut.
 *
 * The first thing that is there is what was changed: the file itself, or for a file that is gone the nearest
 * folder of its name.  Only that one has to be changed in a time of work; a folder above it only must not have
 * been changed after the last one.
 */
static int openrun_dated_name(const WpeOpenRun *o, char *name, size_t top, unsigned long long disk)
{
 const WpeSeenMoment *last = &o->span[o->spans - 1].to;
 WpeSeen s;
 int below = 1;

 while (wpe_seen_look_name(name, 0, &s) != 0) {
  if (errno != ENOENT || !below) return 0;
  below = openrun_up(name, top);
 }
 if (!openrun_on_disk(&s, disk) || !openrun_at_work(o, &s)) return 0;
 while (below && (below = openrun_up(name, top)) != 0)
  if (wpe_seen_look_name(name, 0, &s) != 0 || !openrun_on_disk(&s, disk) || !wpe_seen_changed_no_later(&s, last))
   return 0;
 return 1;
}

/** wpe_openrun_dated - Was it changed while the run was at work? (we_ai_openrun.h) */
int wpe_openrun_dated(const WpeOpenRun *o, const char *top, const char *path)
{
 unsigned long long disk, ino;
 WpeSeen s;
 char *name;
 int got;

 if (!o->spans || !wpe_line_path_below(path, top) || strcmp(path, top) == 0) return 0;
 if (wpe_seen_look_name(top, 0, &s) != 0 || !wpe_seen_object_key(&s, &disk, &ino)) return 0;
 name = strdup(path);
 got = name && openrun_dated_name(o, name, strlen(top), disk);
 free(name);
 return got;
}

/** wpe_openrun_way_is_folders - Is each name between the two a folder itself? (we_ai_openrun.h) */
int wpe_openrun_way_is_folders(const char *top, const char *path)
{
 size_t len = strlen(top);
 char *name, *slash;
 WpeSeen s;
 int got = 1;

 if (!wpe_line_path_below(path, top) || strlen(path) <= len) return 1;
 name = strdup(path);
 if (!name) return 0;
 for (slash = name + len; got && (slash = strchr(slash + 1, '/')) != NULL; *slash = '/') {
  *slash = '\0';
  got = wpe_seen_look_name(name, 0, &s) == 0 && S_ISDIR(wpe_seen_kind(&s));
 }
 free(name);
 return got;
}

/** wpe_openrun_changed_outside - Do the times of work show that it was not the run? (we_ai_openrun.h) */
int wpe_openrun_changed_outside(const WpeOpenRun *o, const WpeSeen *s)
{
 unsigned long long dev, ino;
 int i;

 if (!o->spans || !wpe_seen_object_key(s, &dev, &ino)) return 0;
 for (i = 0; i < o->spans; i++)
  if (wpe_seen_changed_within(s, &o->span[i].from, &o->span[i].to)) return 0;
 return 1;
}

/** wpe_openrun_same_folder - Is the workspace still that folder? (we_ai_openrun.h) */
int wpe_openrun_same_folder(WpeOpenRun *o, const WpeSeen *now, WpeCkRecord *r)
{
 dev_t was, is;

 if (!wpe_seen_same_but_disk(&o->folder, now, &was, &is)) return 0;
 if (was == is) return 1;
 wpe_ckrec_change_device(r, was, is);
 wpe_seen_disk_renumber(&o->folder, was, is);
 return 1;
}

/** wpe_openrun_steer_text - The digests of what steers git, as text (we_ai_openrun.h). */
char *wpe_openrun_steer_text(const WpeRunHashes *h)
{
 WpeFmtText t;
 size_t i;

 wpe_fmt_begin_heap(&t);
 wpe_fmt_add(&t, OPENRUN_STEER_NAME "\n");
 if (h->cut) wpe_fmt_add(&t, OPENRUN_STEER_CUT "\n");
 for (i = 0; i < h->n; i++) {
  wpe_fmt_add(&t, "h");
  wpe_line_add_number(&t, h->v[i].cls);
  wpe_line_add_number(&t, h->v[i].state);
  wpe_line_add_number(&t, (long long)h->v[i].size);
  wpe_line_add_word(&t, h->v[i].hex);
  wpe_line_add_word(&t, h->v[i].path);
  wpe_fmt_add(&t, "\n");
 }
 wpe_fmt_add(&t, OPENRUN_HEAD_ENDS "\n");
 return wpe_fmt_end_heap(&t, NULL);
}

/** openrun_steer_line - One entry of that list.  Its name may lie anywhere: it is compared and never opened by it. */
static int openrun_steer_line(WpeRunHashes *h, const char *line)
{
 WpeLine l;
 WpeRunHash e;
 int rc = -1;

 memset(&e, 0, sizeof e);
 if (wpe_line_begin(&l, "/", NULL, line) == 0 && strcmp(wpe_line_word(&l), "h") == 0) {
  e.cls = (WpeRunHashClass)wpe_line_number(&l, WPE_RUNHASH_MARKED, WPE_RUNHASH_STEERS);
  e.state = (WpeRunHashState)wpe_line_number(&l, WPE_RUNHASH_ABSENT, WPE_RUNHASH_UNCOMPARED);
  e.size = (unsigned long long)wpe_line_number(&l, 0, LLONG_MAX);
  wpe_line_digest(&l, e.hex);
  e.path = (char *)wpe_line_word(&l);
  if (wpe_line_whole(&l) && e.path[0] == '/') rc = wpe_runhash_add(h, &e);
 }
 wpe_line_end(&l);
 return rc;
}

/** wpe_openrun_steer_read - That list read back (we_ai_openrun.h). */
int wpe_openrun_steer_read(WpeRunHashes *h, const char *text)
{
 char *own = strdup(text), *line;
 OpenRunAt at = { own, -1 };
 int rc = -1;

 wpe_runhash_init(h);
 if (!own) return -1;
 line = openrun_next(&at);
 if (line && strcmp(line, OPENRUN_STEER_NAME) == 0) {
  line = openrun_next(&at);
  h->cut = line && strcmp(line, OPENRUN_STEER_CUT) == 0;
  if (h->cut) line = openrun_next(&at);
  while (line && strcmp(line, OPENRUN_HEAD_ENDS) != 0 && openrun_steer_line(h, line) == 0) line = openrun_next(&at);
  if (line && strcmp(line, OPENRUN_HEAD_ENDS) == 0) rc = 0;
 }
 free(own);
 if (rc != 0) wpe_runhash_free(h);
 return rc;
}

/** wpe_openrun_free - Let go of a run. */
void wpe_openrun_free(WpeOpenRun *o)
{
 int i;

 for (i = 0; i < o->n; i++) free(o->file[i].path);
 free(o->file);
 free(o->slot);
 free(o->root);
 free(o->as);
 free(o->ref);
 free(o->alternate);
 free(o->engine_start);
 free(o->span);
 memset(o, 0, sizeof *o);
}

/** wpe_openrun_written_since - See we_ai_openrun.h. */
int wpe_openrun_written_since(const char *path, time_t since)
{
 const char *slash = strrchr(path, '/');
 struct stat st;
 char *folder;
 int rc;

 if (lstat(path, &st) == 0) return st.st_ctime >= since;
 folder = slash ? strndup(path, (size_t)(slash - path)) : NULL;
 rc = !folder || stat(folder, &st) != 0 || st.st_ctime >= since;
 free(folder);
 return rc;
}
