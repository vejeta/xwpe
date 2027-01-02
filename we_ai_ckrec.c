/* we_ai_ckrec.c -- the checkpoint's record of what it knows about each path.

   See we_ai_ckrec.h.  One record holds both moments, the checkpoint (then)
   and the review or the revert (now).  The same walk fills both, so a
   refusal or a bound after the run is on record like one before it, and a
   verdict is made from the two states and from the identity of the object,
   never from "the name is not in the before list". */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "we_ai_ckrec.h"
#include "we_ai_lines.h"
#include "we_ai_ownnames.h"
#include "we_ai_path.h"
#include "we_shown.h"
#include "we_fmt.h"

/** The noun of the read owner's sentences for what the walk opens. */
#define CK_READ_WHAT "file"
/** The most a held file is read back for the review (as the before image). */
#define CK_TEXT_MAX 4000000
/** The step the entry arrays grow by. */
#define CK_GROW_FIRST 64
/** Room for the counts of the review's last line: four of them with their words. */
#define CK_LAST_PARTS_MAX 160

/** What is known about one name at one moment.  A new entry knows nothing. */
typedef enum { CK_UNKNOWN, CK_ABSENT, CK_LISTED, CK_HELD } CkState;

/** How far a folder was read. */
typedef enum { CK_F_NONE, CK_F_LISTED, CK_F_CUT, CK_F_REFUSED, CK_F_ABSENT, CK_F_UNREAD } CkFolder;

/** What a folder that was silent at the checkpoint said when the review asked it again. */
typedef enum { CK_NOT_ASKED, CK_ANSWERS, CK_NO_ANSWER } CkAnswer;

/** What a folder's state says about a name that the folder did not list. */
typedef enum { CK_UNDER_ABSENT, CK_UNDER_MOVED, CK_UNDER_UNSAID } CkUnder;

typedef struct {
 char    *path;
 CkState  state;
 WpeCkWhy why;            /* UNKNOWN: why the name was not reached */
 int      is_folder;
 CkFolder folder;         /* a folder: how far it was read */
 int      silent;         /* a folder that did not answer: nothing at or below it is looked at */
 CkAnswer answer;         /* silent at the checkpoint: what it said when this review asked it */
 int      hidden;         /* a source of identity only: never a row */
 int      ignored;        /* a file git ignores: present and known, never a row */
 int      root_link;      /* a watched root: it was a link at the checkpoint */
 int      claimed_visible;/* the judge: a listed name now holds this object */
 const char *hidden_to;   /* the judge: a hidden name now holds this object */
 int      image;          /* HELD: the before image's number */
 int      claimed;        /* the judge: an object seen under this name was found elsewhere */
 int      claimed_proven; /* the judge: a listed name proved the object is this one; once set, kept */
 int      declared;       /* the editor knew of a write to this path (wpe_ckrec_declare) */
 int      told_after;     /* declared: the write was learned of afterwards, no look was taken */
 int      declared_absent;/* declared: the name was not there when the write was about to happen */
 WpeSeen  declared_seen;  /* declared with a look: the look taken just before the write */
 int      late;           /* HELD: the image was taken at the first write, not at the checkpoint */
 WpeCkText text;         /* HELD: the digest of the image's bytes, when the caller gave it */
 WpeSeen  seen;
 char    *leads_to;       /* a link: where it leads, malloc'd; NULL when it could not be read */
} CkEntry;

/** What a tool (git) said of the text the checkpoint holds for one path. */
typedef enum { CK_TOOL_NOT_ASKED, CK_TOOL_HAS_TEXT, CK_TOOL_NO_FILE, CK_TOOL_NO_ANSWER,
               CK_TOOL_TOO_LARGE } CkToolSaid;

/** The texts known of one path, apart from the entries of the two sides: a path with texts and
    no entry is still judged as before, so this table never changes a verdict. */
typedef struct {
 char       *path;
 CkToolSaid  tool;
 WpeCkText   then;       /* tool == CK_TOOL_HAS_TEXT: the text the tool holds */
 WpeCkText   wrote;      /* the text the run's own last write left */
 WpeCkText   maybe;      /* a text the writer may have left, see wpe_ckrec_may_have_written */
 char        reason[WPE_PATH_MSG_MAX]; /* CK_TOOL_NO_ANSWER: why the tool did not answer */
} CkTexts;

/** One copy a write of the run kept beside a file. */
typedef struct {
 char       *bak;
 char       *of;
 WpeCkOld    why;
 WpeCkSource from;
 char        reason[WPE_PATH_MSG_MAX];
} CkKept;

/** The permission bits the checkpoint saw on one folder. */
typedef struct {
 char   *path;
 mode_t  bits;
} CkFolderBits;

/** A file the user's own Save wrote during the run, with the look taken just after it. */
typedef struct {
 char    *path;
 WpeSeen  seen;
 WpeCkText text;      /* the text it left */
 int      over;       /* a save of his wrote over a file that was not as the checkpoint holds it */
} CkUserSave;

/** One moment's names, in the order they came, and the same names in path order. */
typedef struct {
 CkEntry *e;
 int      n, cap;
 int     *order;          /* indexes into e, sorted by path */
 int      counted;        /* files that count against the bound */
 int      hidden_counted;
 int      hidden_noted;   /* the hidden cap note was made */
 int      bound_noted;    /* the bound note was made */
 WpeCkWhy cause;          /* why nothing at all was reached, when that is so */
} CkSide;

/** An object by its device and number. */
typedef struct { unsigned long long dev, ino; } CkObject;

/** A name of the checkpoint's under the key it shares with its other spellings (wpe_path_fold_key). */
typedef struct { char *key, *name; } CkFolded;
/** Names, ordered by key when one is looked for. */
typedef struct { CkFolded *v; int n, cap, in_order; } CkFoldList;
/** Does the disk take two spellings for one name? */
typedef enum { CK_NAMES_UNASKED, CK_NAMES_ONE, CK_NAMES_APART } CkNames;

struct WpeCkRecord {
 WpeCkAsk      ask;
 WpeSeenMoment began;       /* the run comes after it: what was made before is not the run's work */
 CkSide        side[2];
 char         *tool_root[2]; /* the folder a tool listed, so a listed name's folders are known */
 char         *held_root;    /* the workspace folder: the caller holds it open and checks it itself */
 WpeCkNote    *notes[2];    /* the places not reached, one list per side */
 int           nnotes[2], notes_cap[2];
 WpeCkVerdict *v;
 int           nv;
 int           judged;
 int           unsaid;     /* paths nobody can say anything about */
 const char  **quiet;      /* the last judge: quiet names (git ignores them) that were changed */
 int           nquiet, quiet_cap;
 CkTexts      *texts;      /* the texts known per path (the old-text question) */
 int           ntexts, texts_cap;
 CkKept       *kept;       /* the copies the run's writes kept beside files */
 int           nkept, kept_cap;
 CkUserSave   *saves;      /* the files the user's own Save wrote during the run */
 int           nsaves, saves_cap;
 CkFolderBits *bits;       /* the permission bits the checkpoint saw on folders, whatever lists them */
 int           nbits, bits_cap;
 CkObject     *objects;    /* while the judge runs: ck_objects_list, NULL until it is asked for */
 int           nobjects;
 CkNames       one_names;
 CkFoldList    folded;     /* the checkpoint's names, filled when a name it does not know comes */
 int           folded_of;  /* how many names the checkpoint had then */
 CkFoldList    tracked;    /* git's tracked names after the run, on such a disk */
 CkFoldList    on_disk;   /* how the disk spelled each name at the checkpoint, where it takes two spellings for one */
};

/* ---- the spelling of a path ---------------------------------------------- */

/**
 * ckrec_spell - The one spelling of a path in the record.
 * @in: a path as a caller has it; @out/@sz: the result.
 * Return: 0, or -1 when it does not fit.
 *
 * Runs of "/" fold into one and a trailing "/" goes, so "dir//name" and
 * "dir/name" are one entry and the same file is never in the record twice.
 */
static int ckrec_spell(const char *in, char *out, size_t sz)
{
 size_t w = 0;
 int slash = 0;
 for (; *in; in++) {
  if (*in == '/' && slash) continue;
  if (w + 1 >= sz) return -1;
  out[w++] = *in;
  slash = *in == '/';
 }
 while (w > 1 && out[w - 1] == '/') w--;
 out[w] = '\0';
 return 0;
}

/**
 * ckrec_parent - Cut a spelled path down to its folder.
 * @p: the path, changed in place.
 * Return: 1 when a folder is left, 0 at the top.
 */
static int ckrec_parent(char *p)
{
 char *sl = strrchr(p, '/');
 if (!sl || sl == p) return 0;
 *sl = '\0';
 return 1;
}

/** ckrec_strdup - A copy of a string, NULL when memory ran out (the record never aborts). */
static char *ckrec_strdup(const char *s)
{
 size_t n = strlen(s) + 1;
 char *d = malloc(n);
 if (d) memcpy(d, s, n);
 return d;
}

/* ---- one side's entries ---------------------------------------------------- */

static CkSide *ck_side(WpeCkRecord *r, WpeCkSide s) { return &r->side[s]; }

/**
 * ck_locate - Find a path among a side's entries by bisection.
 * @s: the side; @path: spelled; @pos: receives where it would go in `order`.
 * Return: the entry's index, or -1.
 */
static int ck_locate(const CkSide *s, const char *path, int *pos)
{
 int lo = 0, hi = s->n - 1;
 while (lo <= hi) {
  int mid = (lo + hi) / 2, c = strcmp(path, s->e[s->order[mid]].path);
  if (c == 0) { if (pos) *pos = mid; return s->order[mid]; }
  if (c < 0) hi = mid - 1; else lo = mid + 1;
 }
 if (pos) *pos = lo;
 return -1;
}

/** ck_find - The entry of a spelled path on one side, or NULL: how every rule asks "what is known of this name". */
static CkEntry *ck_find(WpeCkRecord *r, WpeCkSide side, const char *path)
{
 CkSide *s = ck_side(r, side);
 int i = ck_locate(s, path, NULL);
 return i < 0 ? NULL : &s->e[i];
}

/** ck_grow - Make room for one more entry on a side; -1 when memory ran out. */
static int ck_grow(CkSide *s)
{
 CkEntry *ne;
 int *no, cap;
 if (s->n < s->cap) return 0;
 cap = s->cap ? s->cap * 2 : CK_GROW_FIRST;
 ne = realloc(s->e, (size_t)cap * sizeof *ne);
 if (!ne) return -1;
 s->e = ne;
 no = realloc(s->order, (size_t)cap * sizeof *no);
 if (!no) return -1;
 s->order = no;
 s->cap = cap;
 return 0;
}

/**
 * ck_put - Make an entry for a path, or find the one that is there.
 * @r: the record; @side: which moment; @path: spelled; @created: receives 1
 * when the entry is new.
 * Return: the entry, NULL when memory ran out.
 */
static CkEntry *ck_put(WpeCkRecord *r, WpeCkSide side, const char *path, int *created)
{
 CkSide *s = ck_side(r, side);
 CkEntry *e;
 int pos, i = ck_locate(s, path, &pos);
 if (created) *created = 0;
 if (i >= 0) return &s->e[i];
 if (ck_grow(s) != 0) return NULL;
 e = &s->e[s->n];
 memset(e, 0, sizeof *e);
 e->path = ckrec_strdup(path);
 if (!e->path) return NULL;
 e->image = WPE_CK_NO_IMAGE;
 memmove(&s->order[pos + 1], &s->order[pos], (size_t)(s->n - pos) * sizeof *s->order);
 s->order[pos] = s->n;
 s->n++;
 if (created) *created = 1;
 return e;
}

/** ck_side_free - Forget everything one side saw (a new checkpoint, or a review that starts again). */
static void ck_side_free(CkSide *s)
{
 int i;
 for (i = 0; i < s->n; i++) {
  free(s->e[i].path);
  free(s->e[i].leads_to);
 }
 free(s->e);
 free(s->order);
 memset(s, 0, sizeof *s);
}

/** Is a state one that holds an object the checkpoint looked at? */
static int ck_seen_state(const CkEntry *e)
{
 return e->state == CK_HELD || e->state == CK_LISTED;
}

/** Are two looks the same object, as far as anyone can prove it is another? */
static int ck_not_other(const CkEntry *a, const CkEntry *b)
{
 if (!wpe_seen_known(&a->seen) || !wpe_seen_known(&b->seen)) return 1;
 return wpe_seen_judge(&a->seen, &b->seen) != WPE_SEEN_OTHER;
}

/* ---- notes ---------------------------------------------------------------- */

/** ck_say_trace - One line for the run's trace, through the caller's sink (none in a unit test). */
static void ck_say_trace(const WpeCkRecord *r, const char *fmt, const char *arg)
{
 char line[WPE_PATH_SIZE + 120];
 if (!r->ask.trace) return;
 WPE_FMT_SHOWN(line, fmt, arg);
 r->ask.trace(line);
}

/**
 * ck_note_is_kept - Does this side already hold a note of the same cause for the same place?
 * @r: the record; @side: which moment; @why: the cause; @where: the place.
 *
 * What the user gets: two questions put to git about one place, both refused, are one sentence in
 * the review and not the same sentence twice.
 */
static int ck_note_is_kept(const WpeCkRecord *r, WpeCkSide side, WpeCkWhy why, const char *where)
{
 int i;
 for (i = 0; i < r->nnotes[side]; i++)
  if (r->notes[side][i].why == why && strcmp(r->notes[side][i].where, where) == 0) return 1;
 return 0;
}

/**
 * ck_note - Keep one place that was not reached.
 * @r: the record; @side: which moment; @why: the cause; @where: the place;
 * @reason: the words of the refusal, or NULL; @count: for a bound, the files.
 * A second note of the same side, cause and place is not kept.
 */
static void ck_note(WpeCkRecord *r, WpeCkSide side, WpeCkWhy why, const char *where,
                    const char *reason, int count)
{
 WpeCkNote *n;
 if (ck_note_is_kept(r, side, why, where ? where : "")) return;
 if (r->nnotes[side] == r->notes_cap[side]) {
  int cap = r->notes_cap[side] ? r->notes_cap[side] * 2 : 8;
  WpeCkNote *nn = realloc(r->notes[side], (size_t)cap * sizeof *nn);
  if (!nn) return;
  r->notes[side] = nn;
  r->notes_cap[side] = cap;
 }
 n = &r->notes[side][r->nnotes[side]];
 memset(n, 0, sizeof *n);
 n->where = ckrec_strdup(where ? where : "");
 if (!n->where) return;
 n->side = side;
 n->why = why;
 n->count = count;
 if (reason) WPE_FMT_SHOWN(n->reason, "%s", reason);
 r->nnotes[side]++;
}

/** ck_note_refusal - A note for a place the system or the read owner refused, with their words as the reason. */
static void ck_note_refusal(WpeCkRecord *r, WpeCkSide side, const char *where, const WpeReadOutcome *o)
{
 char reason[WPE_PATH_MSG_MAX];
 (void)wpe_read_reason(reason, sizeof reason, o);
 ck_note(r, side, WPE_CK_WHY_REFUSED, where, reason, 0);
}

/* ---- the walk -------------------------------------------------------------- */

/* ---- one name in two spellings -------------------------------------------
   A disk can take "Notes.txt" and "notes.txt" for one name, and an accent written in one piece or in two (macOS).
   What the run wrote under the other spelling is the user's file then, not a new one beside a removed one: after the
   run each name is in the record as the checkpoint had it. */

static int ck_folded_cmp(const void *a, const void *b)
{
 const CkFolded *x = a, *y = b;
 return strcmp(x->key, y->key);
}

/** ck_fold_forget - Let go of a list of names. */
static void ck_fold_forget(CkFoldList *l)
{
 int i;
 for (i = 0; i < l->n; i++) {
  free(l->v[i].key);
  free(l->v[i].name);
 }
 free(l->v);
 memset(l, 0, sizeof *l);
}

/** ck_fold_add - One more name of the list.  Without memory it is left out: that name then has the run's spelling. */
static void ck_fold_add(CkFoldList *l, const char *name)
{
 char key[WPE_PATH_SIZE];
 CkFolded f;

 if (l->n == l->cap) {
  int cap = l->cap ? l->cap * 2 : CK_GROW_FIRST;
  CkFolded *v = realloc(l->v, (size_t)cap * sizeof *v);
  if (!v) return;
  l->v = v;
  l->cap = cap;
 }
 wpe_path_fold_key(name, key, sizeof key);
 f.key = ckrec_strdup(key);
 f.name = ckrec_strdup(name);
 if (!f.key || !f.name) {
  free(f.key);
  free(f.name);
  return;
 }
 l->v[l->n++] = f;
 l->in_order = 0;
}

/** ck_is_one_way - Do two paths lead to one entry through the same folders?  One through a link in a folder's place does not. */
static int ck_is_one_way(const char *a, const char *b)
{
 char x[WPE_PATH_SIZE], y[WPE_PATH_SIZE];
 const char *p = a, *q = b;

 while (*p && *q) {
  p += 1 + strcspn(p + 1, "/");
  q += 1 + strcspn(q + 1, "/");
  if (WPE_FMT_WHOLE(x, "%.*s", (int)(p - a), a) != WPE_FMT_OK || WPE_FMT_WHOLE(y, "%.*s", (int)(q - b), b) != WPE_FMT_OK) return 0;
  if (strcmp(x, y) != 0 && !wpe_seen_one_entry(AT_FDCWD, x, y)) return 0;
 }
 return !*p && !*q;
}

/* How many names of one key are asked for one name: all names in an alphabet without ASCII letters share theirs, and
   each question is a look at the disk.  One beyond them is reviewed as a removed file and a new one. */
#define CK_FOLD_ASKS 64

/** ck_fold_first - The first name of the list that shares @p's key; @n receives how many do. */
static int ck_fold_first(CkFoldList *l, const char *p, int *n)
{
 char key[WPE_PATH_SIZE];
 int lo = 0, hi = l->n;

 if (!l->in_order && l->n > 1) qsort(l->v, (size_t)l->n, sizeof *l->v, ck_folded_cmp);
 l->in_order = 1;
 wpe_path_fold_key(p, key, sizeof key);
 while (lo < hi) {
  int mid = (lo + hi) / 2;
  if (strcmp(l->v[mid].key, key) < 0) lo = mid + 1; else hi = mid;
 }
 for (*n = 0; lo + *n < l->n && strcmp(l->v[lo + *n].key, key) == 0; ) ++*n;
 return lo;
}

/** ck_fold_has - Is this very spelling in the list? */
static int ck_fold_has(CkFoldList *l, const char *p)
{
 int n, first = ck_fold_first(l, p, &n), i;

 for (i = first; i < first + n; i++) if (strcmp(l->v[i].name, p) == 0) return 1;
 return 0;
}

/**
 * ck_fold_spell - Give a name the spelling the list has for the entry it leads to; it stays when the list has it, or none.
 * @l: the names; @p/@sz: the path, changed in place.
 * Return: 0, or -1 when it does not fit.
 */
static int ck_fold_spell(CkFoldList *l, char *p, size_t sz)
{
 int n, first = ck_fold_first(l, p, &n), i;

 if (ck_fold_has(l, p)) return 0;
 for (i = first; i < first + n && i < first + CK_FOLD_ASKS; i++)
  if (ck_is_one_way(l->v[i].name, p)) return wpe_fmt_whole(p, sz, "%s", l->v[i].name) == WPE_FMT_OK ? 0 : -1;
 return 0;
}

/** ck_fold_spell_parts - Give each part of a spelled path the list's spelling.  @p/@sz: changed in place.  Return: 0, or -1. */
static int ck_fold_spell_parts(CkFoldList *l, char *p, size_t sz)
{
 char his[WPE_PATH_SIZE] = "", longer[WPE_PATH_SIZE];
 const char *at;
 size_t part;

 for (at = p; *at; at += part) {
  part = 1 + strcspn(at + 1, "/");
  if (WPE_FMT_WHOLE(longer, "%s%.*s", his, (int)part, at) != WPE_FMT_OK) return -1;
  if (ck_fold_spell(l, longer, sizeof longer) != 0 || WPE_FMT_WHOLE(his, "%s", longer) != WPE_FMT_OK) return -1;
 }
 return wpe_fmt_whole(p, sz, "%s", his) == WPE_FMT_OK ? 0 : -1;
}

/** ck_folded_list - The checkpoint's names, files and folders, for as long as no name joins them. */
static CkFoldList *ck_folded_list(WpeCkRecord *r)
{
 const CkSide *then = ck_side(r, WPE_CK_THEN);
 int i, n = then->n + r->nbits;

 if (r->folded_of == n) return &r->folded;
 ck_fold_forget(&r->folded);
 for (i = 0; i < then->n; i++) ck_fold_add(&r->folded, then->e[i].path);
 for (i = 0; i < r->nbits; i++) ck_fold_add(&r->folded, r->bits[i].path);
 r->folded_of = n;
 return &r->folded;
}

/**
 * ck_one_names_ask - Does the disk of a name there take another spelling of it for the same?  Asked until one name can tell.
 * @p: a name the checkpoint saw, spelled; not the workspace itself, which its parent's disk would answer for.
 */
static void ck_one_names_ask(WpeCkRecord *r, const char *p)
{
 char other[WPE_PATH_SIZE];
 WpeSeen seen;

 if (r->one_names != CK_NAMES_UNASKED || (r->held_root && strcmp(r->held_root, p) == 0) ||
     wpe_path_other_case(p, other, sizeof other) != 0) return;
 if (wpe_seen_one_entry(AT_FDCWD, p, other)) r->one_names = CK_NAMES_ONE;
 else if (wpe_seen_look_name(p, 0, &seen) == 0 && wpe_seen_look_name(other, 0, &seen) != 0)
  r->one_names = CK_NAMES_APART;             /* where both are there, this name cannot tell: the next one is asked */
}

/** ck_names_forget - What the record knows of spellings is of an older checkpoint. */
static void ck_names_forget(WpeCkRecord *r)
{
 ck_fold_forget(&r->folded);
 ck_fold_forget(&r->on_disk);
 ck_fold_forget(&r->tracked);
 r->folded_of = 0;
 r->one_names = CK_NAMES_UNASKED;
}

/** ck_spells_again - Is a name of this moment to be spelled as the checkpoint had it?  Not where the disk tells spellings apart. */
static int ck_spells_again(WpeCkRecord *r, WpeCkSide side, const char *p)
{
 return r->one_names == CK_NAMES_ONE && side == WPE_CK_NOW && !ck_find(r, WPE_CK_THEN, p);
}

/**
 * ck_spell_leaf - Give a name found after the run the spelling the checkpoint had for it.
 * @r: the record; @side: the moment (the checkpoint's own names stay as they are);
 * @p/@sz: the path, its folder already spelled so; changed in place.
 * Return: 0, or -1 when it does not fit.
 */
static int ck_spell_leaf(WpeCkRecord *r, WpeCkSide side, char *p, size_t sz)
{
 return ck_spells_again(r, side, p) ? ck_fold_spell(ck_folded_list(r), p, sz) : 0;
}

/**
 * ck_spell_at - The one spelling of a path at a moment: after the run, each part of it as the checkpoint had it.
 * @r: the record; @side: the moment; @in: a path as a caller has it; @out/@sz: the result.
 * Return: 0, or -1 when it does not fit.
 */
static int ck_spell_at(WpeCkRecord *r, WpeCkSide side, const char *in, char *out, size_t sz)
{
 if (ckrec_spell(in, out, sz) != 0) return -1;
 return ck_spells_again(r, side, out) ? ck_fold_spell_parts(ck_folded_list(r), out, sz) : 0;
}

/** wpe_ckrec_on_disk - See we_ai_ckrec.h. */
void wpe_ckrec_on_disk(WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE];

 if (!r || ckrec_spell(path, p, sizeof p) != 0) return;
 ck_one_names_ask(r, p);
 if (r->one_names == CK_NAMES_ONE) ck_fold_add(&r->on_disk, p);
}

/** wpe_ckrec_disk_spelling - See we_ai_ckrec.h. */
int wpe_ckrec_disk_spelling(WpeCkRecord *r, const char *path, char *out, size_t sz)
{
 char *slash;

 if (!r || r->one_names != CK_NAMES_ONE || ckrec_spell(path, out, sz) != 0 || ck_fold_spell_parts(&r->on_disk, out, sz) != 0) return 0;
 while (!ck_fold_has(&r->on_disk, out)) {      /* the walk did not meet that part: nobody knows how it was spelled */
  if (!(slash = strrchr(out, '/')) || slash == out) return 0;
  *slash = '\0';
 }
 return 1;
}

/** wpe_ckrec_one_names - See we_ai_ckrec.h. */
int wpe_ckrec_one_names(const WpeCkRecord *r)
{
 return r && r->one_names == CK_NAMES_ONE;
}

/** wpe_ckrec_tracked - See we_ai_ckrec.h. */
void wpe_ckrec_tracked(WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE];

 if (wpe_ckrec_one_names(r) && ckrec_spell(path, p, sizeof p) == 0) ck_fold_add(&r->tracked, p);
}

/** ck_bits_find - The index of a spelled path in the folders' bits, or -1. */
static int ck_bits_find(const WpeCkRecord *r, const char *p)
{
 int i;
 for (i = 0; i < r->nbits; i++)
  if (strcmp(r->bits[i].path, p) == 0) return i;
 return -1;
}

/** wpe_ckrec_tracked_otherwise - See we_ai_ckrec.h. */
int wpe_ckrec_tracked_otherwise(WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE], gits[WPE_PATH_SIZE];

 if (!wpe_ckrec_one_names(r) || ck_spell_at(r, WPE_CK_NOW, path, p, sizeof p) != 0 || ck_find(r, WPE_CK_THEN, p)) return 0;
 if (path[0] && path[strlen(path) - 1] == '/' && ck_bits_find(r, p) < 0) return 0;      /* a repository where his file was */
 if (ckrec_spell(path, p, sizeof p) != 0 || ckrec_spell(path, gits, sizeof gits) != 0) return 0;
 return ck_fold_spell(&r->tracked, gits, sizeof gits) == 0 && strcmp(p, gits) != 0;
}

/** ck_bound - How many files a walk lists on one side: the caller's bound, or WPE_CK_WALK_MAX. */
static int ck_bound(const WpeCkRecord *r)
{
 return r->ask.bound > 0 ? r->ask.bound : WPE_CK_WALK_MAX;
}

/** The name of an entry below a folder, spelled. */
static int ck_join(const char *dir, const char *name, char *out, size_t sz)
{
 int at_top = dir[0] == '/' && dir[1] == '\0';
 if (wpe_fmt_whole(out, sz, "%s/%s", at_top ? "" : dir, name) != WPE_FMT_OK) return -1;
 return 0;
}

/** Does the now walk go into this folder?  Not into one the checkpoint could not read. */
static int ck_now_may_enter(WpeCkRecord *r, const char *path)
{
 CkEntry *t = ck_find(r, WPE_CK_THEN, path);
 if (!t || !t->is_folder) return 1;
 return t->folder == CK_F_LISTED || t->folder == CK_F_ABSENT;
}

/** Did the checkpoint know this name, as a file or a folder it looked at? */
static int ck_then_knows(WpeCkRecord *r, const char *path)
{
 CkEntry *t = ck_find(r, WPE_CK_THEN, path);
 return t && ck_seen_state(t);
}

/** ck_note_leads_to - Keep where a link leads: it is all that a link holds.  @is_link: 0 for anything else, which leads nowhere. */
static void ck_note_leads_to(CkEntry *e, int is_link)
{
 char place[WPE_PATH_SIZE];
 ssize_t len;

 free(e->leads_to);
 e->leads_to = NULL;
 if (!is_link) return;
 len = readlink(e->path, place, sizeof place);
 if (len <= 0 || (size_t)len >= sizeof place) return;
 e->leads_to = strndup(place, (size_t)len);
}

/** ck_is_same_link - Were both looks at a link that leads to the same place?  Then nothing changed for the user, although a new link may have been made. */
static int ck_is_same_link(const CkEntry *then, const CkEntry *now)
{
 return then->leads_to && now->leads_to && strcmp(then->leads_to, now->leads_to) == 0;
}

/**
 * ck_add_entry - Note one entry a folder listed.
 * @r/@side: the record and the moment; @path: spelled; @seen: its look;
 * @hidden: a source of identity only.
 * Return: the entry, NULL when memory ran out.
 */
static CkEntry *ck_add_entry(WpeCkRecord *r, WpeCkSide side, const char *path, const WpeSeen *seen,
                             int hidden)
{
 int created = 0;
 CkEntry *e = ck_put(r, side, path, &created);
 if (!e) return NULL;
 if (e->state == CK_HELD) return e;
 e->state = CK_LISTED;
 e->why = WPE_CK_WHY_NONE;
 e->seen = *seen;
 e->is_folder = wpe_seen_kind(seen) == S_IFDIR;
 e->hidden = hidden;
 ck_note_leads_to(e, wpe_seen_kind(seen) == S_IFLNK);
 if (created) r->judged = 0;
 return e;
}

/** ck_set_folder - Say how far a folder was read, so the judge knows what its silence means. */
static void ck_set_folder(WpeCkRecord *r, WpeCkSide side, const char *dir, CkFolder how)
{
 CkEntry *e = ck_find(r, side, dir);
 if (e) e->folder = how;
}

/** ck_set_silent - Mark a folder as one that did not answer. */
static void ck_set_silent(WpeCkRecord *r, WpeCkSide side, const char *dir)
{
 CkEntry *e = ck_find(r, side, dir);
 if (e) e->silent = 1;
}

/**
 * ck_folder_refused - Keep a folder the walk could not open.
 * @dir: the folder; @o: the read owner's refusal; @below: met while walking.
 *
 * A folder that is not there is absent, not unreached; anything else the
 * system or the owner refused is a note, and the folder's files are
 * "nobody can say".
 */
static void ck_folder_refused(WpeCkRecord *r, WpeCkSide side, const char *dir, const WpeReadOutcome *o,
                              int below)
{
 if (below && o->why == WPE_READ_IS_A_LINK)
  ck_say_trace(r, "walk refused a folder that became a link: %s", dir);
 if (wpe_read_outcome_missing(o)) { ck_set_folder(r, side, dir, CK_F_ABSENT); return; }
 ck_set_folder(r, side, dir, CK_F_REFUSED);
 if (o->why == WPE_READ_REFUSED_BY_SYSTEM && o->err == ETIMEDOUT)
  ck_set_silent(r, side, dir);
 ck_note_refusal(r, side, dir, o);
}

/** ck_is_silent - Did the folder @dir itself not answer the walk of @side? */
static int ck_is_silent(WpeCkRecord *r, WpeCkSide side, const char *dir)
{
 const CkEntry *e = ck_find(r, side, dir);
 return e && e->silent;
}

/**
 * ck_then_still_silent - Is the folder @dir, silent at the checkpoint, silent
 * now too?
 * @below: a name in it is judged; 0 when the folder itself is.
 *
 * What the user gets: a mount that was only slow, or that came back, keeps no
 * write of the run out of the review.  It is asked once a review, and only for
 * a name in it that the record knows.
 */
static int ck_then_still_silent(WpeCkRecord *r, const char *dir, int below)
{
 WpeReadAsk ask = WPE_READ_ASK_FOLDER(CK_READ_WHAT);
 CkEntry *e = ck_find(r, WPE_CK_THEN, dir);
 WpeReadOutcome ro;
 DIR *d;

 if (!e || !e->silent) return 0;
 if (!below) return 1;
 if (e->answer == CK_NOT_ASKED) {
  d = wpe_read_folder(dir, &ask, &ro);
  e->answer = d ? CK_ANSWERS : CK_NO_ANSWER;
  if (d) closedir(d);
 }
 return e->answer == CK_NO_ANSWER;
}

/**
 * ck_under_silent - Is @path, or a folder above it, one that does not answer?
 *
 * What the user gets: the review names a dead mount once and then leaves every
 * name in it alone, where one look at such a name would hold the editor.  A
 * folder dead before the run is listed by the checkpoint only.
 */
static int ck_under_silent(WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE];
 int below = 0;
 if (WPE_FMT_WHOLE(p, "%s", path) != WPE_FMT_OK) return 0;
 do {
  if (ck_is_silent(r, WPE_CK_NOW, p) || ck_then_still_silent(r, p, below)) return 1;
  below = 1;
 } while (ckrec_parent(p));
 return 0;
}

/** The bound was reached: say it once per side. */
static void ck_bound_reached(WpeCkRecord *r, WpeCkSide side, const char *root)
{
 CkSide *s = ck_side(r, side);
 if (s->bound_noted) return;
 s->bound_noted = 1;
 ck_note(r, side, WPE_CK_WHY_BOUND, root, NULL, s->counted);
}

static int ck_walk_dir(WpeCkRecord *r, WpeCkSide side, const char *dir, const char *root, int below);

/**
 * ck_hidden_cap_reached - Say once that hidden entries beyond the cap were not recorded.
 * @side: the moment; @path: the hidden entry that did not fit.
 *
 * A hidden entry only tells the judge which object a new name is; leaving
 * some out can make a renamed hidden file look new, so the review says so.
 */
static void ck_hidden_cap_reached(WpeCkRecord *r, WpeCkSide side, const char *path)
{
 CkSide *s = ck_side(r, side);
 char dir[WPE_PATH_SIZE];
 if (s->hidden_noted) return;
 s->hidden_noted = 1;
 /* a path too long for the array is noted as no place: the note still says
    that hidden entries were left out */
 if (WPE_FMT_WHOLE(dir, "%s", path) == WPE_FMT_OK)
  (void)ckrec_parent(dir);
 ck_note(r, side, WPE_CK_WHY_NOT_LISTED, dir, NULL, s->hidden_counted);
}

/** One entry of a folder the walk reads: a hidden one is kept as a source and never entered. */
static void ck_walk_hidden(WpeCkRecord *r, WpeCkSide side, const char *path, const WpeSeen *seen)
{
 CkSide *s = ck_side(r, side);
 CkEntry *e;
 if (s->hidden_counted >= ck_bound(r)) {
  ck_hidden_cap_reached(r, side, path);
  return;
 }
 e = ck_add_entry(r, side, path, seen, 1);
 if (!e) return;
 s->hidden_counted++;
 if (e->is_folder) e->folder = CK_F_UNREAD;
}

/** Does this entry count against the bound?  On the now side only a new name does. */
static int ck_counts(WpeCkRecord *r, WpeCkSide side, const char *path)
{
 return side == WPE_CK_THEN || !ck_then_knows(r, path);
}

/** The step the queue of subfolders grows by. */
#define CK_SUBS_FIRST 8

/**
 * ck_subs_push - Queue a subfolder to be entered once its folder's entries are read.
 * @subs/@nsubs/@scap: the queue; @path: the subfolder.
 */
static void ck_subs_push(char ***subs, int *nsubs, int *scap, const char *path)
{
 char **ns;
 if (*nsubs >= *scap) {
  int cap = *scap ? *scap * 2 : CK_SUBS_FIRST;
  ns = realloc(*subs, (size_t)cap * sizeof **subs);
  if (!ns) return;
  *subs = ns;
  *scap = cap;
 }
 (*subs)[*nsubs] = ckrec_strdup(path);
 if ((*subs)[*nsubs]) (*nsubs)++;
}

/** A file, a link or a folder of a folder being read: list it, and queue a folder. */
static void ck_walk_entry(WpeCkRecord *r, WpeCkSide side, const char *path, const WpeSeen *seen,
                          char ***subs, int *nsubs, int *scap)
{
 mode_t kind = wpe_seen_kind(seen);
 CkSide *s = ck_side(r, side);
 if (kind == S_IFDIR) {
  if (!ck_add_entry(r, side, path, seen, 0)) return;
  ck_subs_push(subs, nsubs, scap, path);
  return;
 }
 if (kind != S_IFREG && kind != S_IFLNK) return;
 if (ck_counts(r, side, path)) s->counted++;
 (void)ck_add_entry(r, side, path, seen, 0);
}

/** Go into the subfolders of a folder, or mark them cut when the walk stopped. */
static int ck_walk_subs(WpeCkRecord *r, WpeCkSide side, const char *root, char **subs, int nsubs,
                        int stopped)
{
 int k;
 if (nsubs > 0 && r->ask.before_enter) r->ask.before_enter();
 for (k = 0; k < nsubs; k++) {
  if (stopped) { ck_set_folder(r, side, subs[k], CK_F_CUT); continue; }
  if (side == WPE_CK_NOW && !ck_now_may_enter(r, subs[k])) {
   ck_set_folder(r, side, subs[k], CK_F_UNREAD);
   continue;
  }
  if (ck_walk_dir(r, side, subs[k], root, 1)) stopped = 1;
 }
 return stopped;
}

/**
 * ck_walk_dir - List a folder and everything below it, as far as the bound allows.
 * @dir: spelled; @root: the watched folder the walk began at; @below: met
 * while walking (a link at its name is refused, never entered).
 * Return: 1 when the bound stopped the walk.
 *
 * What the user gets: a file the run makes in a deeper folder is found; a
 * folder that cannot be read is on record with the reason, and so is one the
 * bound cut, and one that lists its names but lets nobody look at them (mode
 * 0400): its files are not taken for removed.  A folder's own entries are read before any subfolder, so a
 * deep tree spends the bound below it and not the files beside the open one.
 */
static int ck_walk_dir(WpeCkRecord *r, WpeCkSide side, const char *dir, const char *root, int below)
{
 WpeReadAsk ask = below ? WPE_READ_ASK_FOLDER_ENTRY(CK_READ_WHAT) : WPE_READ_ASK_FOLDER(CK_READ_WHAT);
 WpeReadOutcome ro;
 DIR *d = wpe_read_folder(dir, &ask, &ro);
 struct dirent *de;
 char **subs = NULL;
 int nsubs = 0, scap = 0, stopped = 0, refused = 0, k;
 if (!d) { ck_folder_refused(r, side, dir, &ro, below); return 0; }
 while ((de = readdir(d))) {
  char path[WPE_PATH_SIZE];
  WpeSeen seen;
  if (ck_side(r, side)->counted >= ck_bound(r)) { stopped = 1; break; }
  if (wpe_own_is_dot_entry(de->d_name)) continue;
  if (wpe_read_entry_look(d, de->d_name, &seen) != 0) {
   if (errno != ENOENT) refused = errno;      /* a name that is there and cannot be looked at; ENOENT: it went meanwhile */
   continue;
  }
  if (ck_join(dir, de->d_name, path, sizeof path) != 0 || ck_spell_leaf(r, side, path, sizeof path) != 0) continue;
  if (wpe_own_is_hidden(dir, de->d_name)) { ck_walk_hidden(r, side, path, &seen); continue; }
  ck_walk_entry(r, side, path, &seen, &subs, &nsubs, &scap);
 }
 closedir(d);
 ck_set_folder(r, side, dir, stopped ? CK_F_CUT : CK_F_LISTED);
 if (stopped) ck_bound_reached(r, side, root);
 else if (refused) {
  wpe_read_outcome_errno(&ro, refused);
  ck_folder_refused(r, side, dir, &ro, below);
 }
 stopped = ck_walk_subs(r, side, root, subs, nsubs, stopped);
 for (k = 0; k < nsubs; k++) free(subs[k]);
 free(subs);
 return stopped;
}

/**
 * ck_unlooked - Keep a name whose look failed as a place nobody reached.
 * @e: its entry; @path: the name; @err: the errno the look gave.
 *
 * A record with no look is no identity: it must never stand for an object, so
 * the entry is UNKNOWN and the review says why.
 */
static void ck_unlooked(WpeCkRecord *r, WpeCkSide side, CkEntry *e, const char *path, int err)
{
 WpeReadOutcome o;
 wpe_read_outcome_errno(&o, err);
 e->state = CK_UNKNOWN;
 e->why = WPE_CK_WHY_REFUSED;
 ck_note_refusal(r, side, path, &o);
}

/**
 * ck_look_folder_entry - Make the entry of a folder, with its look.
 * @path: spelled; @follow: look through a link at the name; @how: how far the
 * folder was read (CK_F_NONE until a walk sets it).
 * Return: the entry, NULL when memory ran out.  A failed look gives an UNKNOWN
 * entry with a note, never a LISTED one with an empty look.
 */
static CkEntry *ck_look_folder_entry(WpeCkRecord *r, WpeCkSide side, const char *path, int follow,
                                     CkFolder how)
{
 WpeSeen seen;
 CkEntry *e;
 if (wpe_seen_look_name(path, follow, &seen) != 0) {
  int err = errno;
  e = ck_put(r, side, path, NULL);
  if (!e) return NULL;
  e->is_folder = 1;
  e->folder = how;
  if (!ck_seen_state(e)) ck_unlooked(r, side, e, path, err);
  return e;
 }
 e = ck_add_entry(r, side, path, &seen, 0);
 if (!e) return NULL;
 e->is_folder = 1;
 e->folder = how;
 return e;
}

/** ck_root_is_link - Is a watched root a link at this moment? */
static int ck_root_is_link(const char *root)
{
 struct stat st;
 return lstat(root, &st) == 0 && S_ISLNK(st.st_mode);
}

/**
 * ck_root_still_the_one - After the run, is a watched root the folder the checkpoint walked?
 * @root: spelled.
 * Return: 0 when a link, or another folder, took its place; 1 otherwise.
 *
 * What the user gets: a watched folder outside the workspace that the run
 * replaced by a link is not walked as if it were the one the checkpoint saw,
 * so a revert never takes away a file of whatever the link leads to.
 */
static int ck_root_still_the_one(WpeCkRecord *r, const char *root)
{
 CkEntry *then = ck_find(r, WPE_CK_THEN, root);
 WpeSeen seen;
 if (r->held_root && !strcmp(r->held_root, root)) return 1;
 if (!then || !then->is_folder) return 1;
 if (ck_root_is_link(root) != then->root_link) return 0;
 if (!wpe_seen_known(&then->seen) || wpe_seen_look_name(root, 1, &seen) != 0) return 1;
 return wpe_seen_judge(&then->seen, &seen) != WPE_SEEN_OTHER;
}

/**
 * ck_tool_name_is_own - Does a name a tool listed lie below a name the editor made?
 * @r: the record; @side: the moment; @p: the spelled path.
 * @whole: 1 to ask about every component, @p's last name included (a folder
 * the walk is about to enter); 0 to ask about the folders above it (a file,
 * whose own name is the leaf check's).
 * Return: 1 when some component below the tool's folder is hidden by the
 * owner of the editor's own names; 0 with no tool folder or a name outside it.
 */
static int ck_tool_name_is_own(const WpeCkRecord *r, WpeCkSide side, const char *p, int whole)
{
 const char *root = r->tool_root[side];
 if (!root) return 0;
 return wpe_own_listed_passes(root, p, whole);
}

/**
 * ck_admit_tool_name - May the record take a name a tool listed?
 * @r: the record; @side: the moment; @p: the spelled path; @whole: as for
 * ck_tool_name_is_own.
 * Return: 1 to take the name, 0 when it lies below a name the editor made.
 *
 * What the user gets: the one door every name a tool lists comes in through.
 * What the editor keeps in its own folders is never an entry, a row or a note
 * of the run, even one a tool lists and the run has since removed.
 */
static int ck_admit_tool_name(const WpeCkRecord *r, WpeCkSide side, const char *p, int whole)
{
 return !ck_tool_name_is_own(r, side, p, whole);
}

/**
 * wpe_ckrec_walk - Fill one side from a watched folder.
 * @r: the record; @side: the checkpoint or the review; @folder: the root.
 *
 * What the user gets: the same walk before and after the run, so a refusal or
 * a bound met after the run is on record like one before it.  A folder the
 * scope names is opened as the user wrote it (a link is followed); the folders
 * met below it are not followed.  Nothing is returned: every outcome is a
 * note or an entry.
 */
void wpe_ckrec_walk(WpeCkRecord *r, WpeCkSide side, const char *folder)
{
 char root[WPE_PATH_SIZE];
 CkEntry *e;
 if (ckrec_spell(folder, root, sizeof root) != 0) return;
 if (!ck_admit_tool_name(r, side, root, 1)) return;
 if (side == WPE_CK_NOW && !ck_root_still_the_one(r, root)) {
  wpe_ckrec_unreached(r, WPE_CK_NOW, WPE_CK_WHY_ROOT_REPLACED, root, NULL);
  return;
 }
 e = ck_look_folder_entry(r, side, root, 1, CK_F_NONE);
 if (e && side == WPE_CK_THEN) e->root_link = ck_root_is_link(root);
 (void)ck_walk_dir(r, side, root, root, 0);
}

/** wpe_ckrec_silent_folder - The folder @folder does not answer: named, and left alone (we_ai_ckrec.h). */
void wpe_ckrec_silent_folder(WpeCkRecord *r, WpeCkSide side, const char *folder)
{
 char dir[WPE_PATH_SIZE];
 WpeReadOutcome o;
 CkEntry *e;

 if (ck_spell_at(r, side, folder, dir, sizeof dir) != 0) return;
 if (!ck_admit_tool_name(r, side, dir, 1)) return;
 e = ck_find(r, side, dir);
 if (!e) e = ck_put(r, side, dir, NULL);          /* git's lists name no folder */
 if (e) e->is_folder = 1;
 memset(&o, 0, sizeof o);
 o.why = WPE_READ_REFUSED_BY_SYSTEM;
 o.err = ETIMEDOUT;
 ck_folder_refused(r, side, dir, &o, 0);
}

/* ---- the other ways a side is filled --------------------------------------- */

/**
 * wpe_ckrec_hold_root - Name the watched folder the caller holds open and checks itself.
 * @r: the record; @root: the workspace folder, as it is walked.
 *
 * Every other watched root is checked here after the run: one that a link or
 * another folder took the place of is not walked.  The workspace folder is
 * held by descriptor by the caller, whose check also lets a workspace reached
 * through the user's own link keep working when that link is retargeted.
 */
void wpe_ckrec_began_with(WpeCkRecord *r, const WpeSeen *then)
{
 wpe_seen_moment_of_birth(&r->began, then);
}

void wpe_ckrec_began_by(WpeCkRecord *r, const WpeSeenMoment *work)
{
 if (!wpe_seen_moment_known(&r->began)) r->began = *work;
}

void wpe_ckrec_hold_root(WpeCkRecord *r, const char *root)
{
 char p[WPE_PATH_SIZE];
 free(r->held_root);
 r->held_root = ckrec_spell(root, p, sizeof p) == 0 ? ckrec_strdup(p) : NULL;
}

/**
 * wpe_ckrec_new - Make the record of one checkpoint.
 * @ask: the bound, the trace sink and the test seam the walks use (copied).
 * Return: the record, NULL when memory ran out (the checkpoint is then not taken).
 */
WpeCkRecord *wpe_ckrec_new(const WpeCkAsk *ask)
{
 WpeCkRecord *r = calloc(1, sizeof *r);
 if (!r) return NULL;
 r->ask = *ask;
 wpe_seen_moment_now(&r->began);
 return r;
}

/** ck_free_notes - Forget the places one side could not reach. */
static void ck_free_notes(WpeCkRecord *r, WpeCkSide side)
{
 int i;
 for (i = 0; i < r->nnotes[side]; i++) free(r->notes[side][i].where);
 free(r->notes[side]);
 r->notes[side] = NULL;
 r->nnotes[side] = r->notes_cap[side] = 0;
}

/** ck_drop_verdicts - Forget the last judge, so the next question judges again. */
static void ck_drop_verdicts(WpeCkRecord *r)
{
 free(r->v);
 r->v = NULL;
 r->nv = 0;
 r->judged = 0;
 r->unsaid = 0;
 free(r->quiet);
 r->quiet = NULL;
 r->nquiet = r->quiet_cap = 0;
}

/** ck_texts_forget - Forget every path's texts (a new checkpoint, or the end of the record). */
static void ck_texts_forget(WpeCkRecord *r)
{
 int i;
 for (i = 0; i < r->ntexts; i++) free(r->texts[i].path);
 free(r->texts);
 r->texts = NULL;
 r->ntexts = r->texts_cap = 0;
}

/** ck_saves_forget - Forget the user's own saves of the run. */
static void ck_saves_forget(WpeCkRecord *r)
{
 int i;
 for (i = 0; i < r->nsaves; i++) free(r->saves[i].path);
 free(r->saves);
 r->saves = NULL;
 r->nsaves = r->saves_cap = 0;
}

/** ck_saves_find - The index of a spelled path in the user's saves of the run, or -1. */
static int ck_saves_find(const WpeCkRecord *r, const char *p)
{
 int i;
 for (i = 0; i < r->nsaves; i++)
  if (strcmp(r->saves[i].path, p) == 0) return i;
 return -1;
}

/** ck_bits_forget - Forget the folders' bits (a new checkpoint, or the end of the record). */
static void ck_bits_forget(WpeCkRecord *r)
{
 int i;
 for (i = 0; i < r->nbits; i++) free(r->bits[i].path);
 free(r->bits);
 r->bits = NULL;
 r->nbits = r->bits_cap = 0;
}

/** ck_kept_forget - Forget the copies the run's writes kept (a new checkpoint, or the end of the record). */
static void ck_kept_forget(WpeCkRecord *r)
{
 int i;
 for (i = 0; i < r->nkept; i++) {
  free(r->kept[i].bak);
  free(r->kept[i].of);
 }
 free(r->kept);
 r->kept = NULL;
 r->nkept = r->kept_cap = 0;
}

/**
 * wpe_ckrec_free - Let go of a record: both moments, the notes and the last verdicts.
 * @r: the record, or NULL.
 */
void wpe_ckrec_free(WpeCkRecord *r)
{
 if (!r) return;
 ck_texts_forget(r);
 ck_kept_forget(r);
 ck_saves_forget(r);
 ck_bits_forget(r);
 ck_names_forget(r);
 ck_side_free(&r->side[WPE_CK_THEN]);
 ck_side_free(&r->side[WPE_CK_NOW]);
 ck_free_notes(r, WPE_CK_THEN);
 ck_free_notes(r, WPE_CK_NOW);
 free(r->v);
 free(r->quiet);
 free(r->held_root);
 free(r->tool_root[WPE_CK_THEN]);
 free(r->tool_root[WPE_CK_NOW]);
 free(r);
}

/**
 * wpe_ckrec_then_image - Record a file the checkpoint holds a before image of.
 * @r: the record; @path: the file; @image: the number of its image; @seen: the
 * look the image was read under; @text: the digest of the image's bytes, or NULL.
 */
void wpe_ckrec_then_image(WpeCkRecord *r, const char *path, int image, const WpeSeen *seen,
                          const WpeCkText *text)
{
 char p[WPE_PATH_SIZE];
 CkEntry *e;
 if (ckrec_spell(path, p, sizeof p) != 0) return;
 e = ck_put(r, WPE_CK_THEN, p, NULL);
 if (!e) return;
 e->state = CK_HELD;
 e->why = WPE_CK_WHY_NONE;
 e->image = image;
 e->seen = *seen;
 memset(&e->text, 0, sizeof e->text);
 if (text) e->text = *text;
 e->is_folder = 0;
 r->judged = 0;
}

/**
 * wpe_ckrec_then_asked - Record a name the checkpoint asked for and did not read.
 * @o: the refusal: a name that is not there is absent, any other refusal is
 * a place nobody reached.
 */
void wpe_ckrec_then_asked(WpeCkRecord *r, const char *path, const WpeReadOutcome *o)
{
 char p[WPE_PATH_SIZE];
 CkEntry *e;
 if (ckrec_spell(path, p, sizeof p) != 0) return;
 e = ck_put(r, WPE_CK_THEN, p, NULL);
 if (!e || ck_seen_state(e)) return;
 if (wpe_read_outcome_missing(o)) { e->state = CK_ABSENT; return; }
 e->state = CK_UNKNOWN;
 e->why = WPE_CK_WHY_REFUSED;
 r->judged = 0;
}

/* ---- what the checkpoint knows of a path about to be written ---------------- */

static const char *ck_why_words(WpeCkWhy why);
static CkUnder ck_under_state(const CkEntry *folder, WpeCkWhy *why);

/** Why a THEN entry that holds no look cannot say anything: its own cause, or "nobody reads that place". */
static WpeCkWhy ck_unread_why(const CkEntry *e)
{
 return e->why != WPE_CK_WHY_NONE ? e->why : WPE_CK_WHY_NOT_LISTED;
}

/**
 * ck_then_of_entry - What one THEN entry says about its own path.
 * @e: the entry; @seen: receives its look (LISTED); @why: receives the cause (UNREAD).
 */
static WpeCkThen ck_then_of_entry(const CkEntry *e, WpeSeen *seen, WpeCkWhy *why)
{
 switch (e->state) {
 case CK_HELD:    *seen = e->seen; return WPE_CK_THEN_HELD;
 case CK_LISTED:  *seen = e->seen; return WPE_CK_THEN_LISTED;
 case CK_ABSENT:  return WPE_CK_THEN_ABSENT;
 case CK_UNKNOWN: break;
 }
 *why = ck_unread_why(e);
 return WPE_CK_THEN_UNREAD;
}

static CkEntry *ck_known_object(WpeCkRecord *r, const CkEntry *now, int *absent);

/**
 * ck_then_object - The checkpoint's entry for the object a look is of, under another name.
 * @p: the spelled path the look was taken at; @now: the look of the file as it is now.
 * Return: the entry of a plain file the checkpoint saw that is that object, NULL when the
 * checkpoint saw no such object.
 *
 * The same question the judge asks of a name it did not list, put to one look: the judge's own
 * function answers it, so the door and the review cannot differ about which object is which.  The
 * review's side is read only to choose between two names of one object.
 */
static CkEntry *ck_then_object(WpeCkRecord *r, const char *p, const WpeSeen *now)
{
 CkEntry probe;
 int absent = 0;
 memset(&probe, 0, sizeof probe);
 probe.path = (char *)p;
 probe.state = CK_LISTED;
 probe.seen = *now;
 return ck_known_object(r, &probe, &absent);
}

/**
 * ck_then_under - What the folders the checkpoint read say about a name it has no entry for.
 * @p: spelled; @why: receives the cause when nobody looked.
 *
 * The nearest folder the checkpoint knew decides: read to the end, the name was not there; cut,
 * refused or never read, nobody can say.  No folder of the checkpoint at all is "not listed".
 */
static WpeCkThen ck_then_under(WpeCkRecord *r, const char *p, WpeCkWhy *why)
{
 char anc[WPE_PATH_SIZE];
 if (WPE_FMT_WHOLE(anc, "%s", p) != WPE_FMT_OK) {
  *why = WPE_CK_WHY_NOT_LISTED;
  return WPE_CK_THEN_UNREAD;
 }
 while (ckrec_parent(anc)) {
  CkEntry *t = ck_find(r, WPE_CK_THEN, anc);
  if (t && t->is_folder)
   return ck_under_state(t, why) == CK_UNDER_ABSENT ? WPE_CK_THEN_ABSENT : WPE_CK_THEN_UNREAD;
 }
 *why = WPE_CK_WHY_NOT_LISTED;
 return WPE_CK_THEN_UNREAD;
}

/**
 * wpe_ckrec_then_of - What the checkpoint knows of a path that is about to be written.
 * @r: the record; @path: the file; @now: its look as it is now, or NULL; @seen: receives the
 * checkpoint's look (LISTED); @why: receives the cause (UNREAD).
 * Return: HELD (a copy is kept), LISTED (looked at, no copy), ABSENT (it was not there) or UNREAD.
 *
 * What the user gets: the door that copies a file before the assistant writes it and the review
 * that calls a file new answer from the same facts, for every name the run did not move.  A file
 * the run moved and then writes is the object the checkpoint saw, found by its identity, so its
 * old text is copied or the write is said, and it is never mistaken for a file the run made.
 * What the review saw is not used: it is empty or stale when a write is about to happen.
 */
WpeCkThen wpe_ckrec_then_of(WpeCkRecord *r, const char *path, const WpeSeen *now, WpeSeen *seen,
                            WpeCkWhy *why)
{
 char p[WPE_PATH_SIZE];
 CkEntry *e;
 *why = WPE_CK_WHY_NONE;
 if (ckrec_spell(path, p, sizeof p) != 0) {
  *why = WPE_CK_WHY_NOT_LISTED;
  return WPE_CK_THEN_UNREAD;
 }
 e = ck_find(r, WPE_CK_THEN, p);
 if (e) return ck_then_of_entry(e, seen, why);
 if (now && wpe_seen_known(now)) {
  e = ck_then_object(r, p, now);
  if (e) return ck_then_of_entry(e, seen, why);
 }
 return ck_then_under(r, p, why);
}

/**
 * ck_declare_look - Keep what the editor saw of a file at the moment a write to it was learned of.
 * @e: the entry; @at_write: the look, NULL (told afterwards), or a look that is not known (absent).
 */
static void ck_declare_look(CkEntry *e, const WpeSeen *at_write)
{
 if (!at_write) { e->told_after = 1; return; }
 if (!wpe_seen_known(at_write)) { e->declared_absent = 1; return; }
 e->declared_seen = *at_write;
}

/**
 * wpe_ckrec_declare - The editor knew of a write to a path it holds no copy of.
 * @r: the record; @path: the file; @at_write: the look just before the write, NULL when the
 * editor was told after it, a look that is not known when the name was not there.
 *
 * What the user gets: a file the checkpoint did not look at, or looked at and could not copy, is
 * not silent at the review: the judge says it changed, with no copy, so the write is never
 * counted as "the run changed nothing" and never as a file the run made.  A file with a copy
 * needs no declaration.  The first declaration of a path is the one kept.
 */
void wpe_ckrec_declare(WpeCkRecord *r, const char *path, const WpeSeen *at_write)
{
 char p[WPE_PATH_SIZE];
 CkEntry *e;
 int created = 0;
 if (ckrec_spell(path, p, sizeof p) != 0) return;
 e = ck_put(r, WPE_CK_THEN, p, &created);
 if (!e || e->state == CK_HELD || e->state == CK_ABSENT || e->declared) return;
 if (created) e->why = WPE_CK_WHY_NOT_LISTED;
 e->declared = 1;
 ck_declare_look(e, at_write);
 r->judged = 0;
}

/**
 * wpe_ckrec_declared - Did the editor already say that a write to this path has no copy?
 * @r: the record; @path: the file.
 * Return: 1 after wpe_ckrec_declare took the path, 0 otherwise.
 *
 * What the user gets: the pane says once per file that a write could not be copied, not once per
 * write, and a file that was already given up on is not copied again from a later, changed state.
 */
int wpe_ckrec_declared(WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE];
 CkEntry *e;
 if (ckrec_spell(path, p, sizeof p) != 0) return 0;
 e = ck_find(r, WPE_CK_THEN, p);
 return e && e->declared;
}

/**
 * wpe_ckrec_then_image_late - Record the copy of a file the checkpoint never looked at.
 * @r: the record; @path: the file; @image: the number of its copy; @seen: the look it was read
 * under; @text: the digest of the copy's bytes, or NULL; @why: why the checkpoint did not look at it.
 *
 * What the user gets: the copy is from before the assistant's first write to the file, not from
 * the checkpoint, and the review says so in a note, so it is never told as "everything is back".
 */
void wpe_ckrec_then_image_late(WpeCkRecord *r, const char *path, int image, const WpeSeen *seen,
                               const WpeCkText *text, WpeCkWhy why)
{
 char p[WPE_PATH_SIZE];
 CkEntry *e;
 int already;
 if (ckrec_spell(path, p, sizeof p) != 0) return;
 wpe_ckrec_then_image(r, p, image, seen, text);
 e = ck_find(r, WPE_CK_THEN, p);
 if (!e) return;
 already = e->late;
 e->late = 1;
 if (!already) ck_note(r, WPE_CK_THEN, WPE_CK_WHY_LATE_COPY, p, ck_why_words(why), 0);
}

/**
 * wpe_ckrec_tool_begin - A tool is about to list a folder: remember which one.
 * @side: the moment; @folder: the folder the tool lists.
 *
 * So that each name it lists also records the folders it stands in below
 * @folder, with their looks: a folder the run renames is the same object
 * under its new name, and the files in it are judged through it.
 */
void wpe_ckrec_tool_begin(WpeCkRecord *r, WpeCkSide side, const char *folder)
{
 char p[WPE_PATH_SIZE];
 if (ckrec_spell(folder, p, sizeof p) != 0) return;
 free(r->tool_root[side]);
 r->tool_root[side] = ckrec_strdup(p);
}

/**
 * ck_in_tool_root - Is a spelled path below the folder a tool listed?
 * @root: the tool's folder, spelled; @path: the path, spelled.
 * Return: 1 when @path is inside @root, at any depth, 0 for @root itself and for a sibling whose
 * name only starts with it.
 */
static int ck_in_tool_root(const char *root, const char *path)
{
 size_t rl = strlen(root);
 if (strlen(path) <= rl || strncmp(path, root, rl) != 0) return 0;
 return rl > 0 && (root[rl - 1] == '/' || path[rl] == '/');
}

/**
 * ck_add_tool_parents - Record the folders a listed name stands in, up to the tool's folder.
 * @side: the moment; @path: the listed name, spelled.
 *
 * A folder the tool lists a name in is read to the end: a name it did not list
 * is not there.
 */
static void ck_add_tool_parents(WpeCkRecord *r, WpeCkSide side, const char *path)
{
 char anc[WPE_PATH_SIZE];
 const char *root = r->tool_root[side];
 if (!root) return;
 if (WPE_FMT_WHOLE(anc, "%s", path) != WPE_FMT_OK) return;
 while (ckrec_parent(anc) && ck_in_tool_root(root, anc)) {
  if (ck_find(r, side, anc)) return;
  if (!ck_look_folder_entry(r, side, anc, 0, CK_F_LISTED)) return;
 }
}

/**
 * ck_listed_is_hidden - Is a name a tool listed one the editor made, in its folder?
 * @p: the spelled path.
 * Return: 1 when the owner of the editor's own names says so.
 */
static int ck_listed_is_hidden(const char *p)
{
 char dir[WPE_PATH_SIZE];
 const char *leaf = strrchr(p, '/');

 if (!leaf) return wpe_own_is_hidden(".", p);
 if (leaf == p) return wpe_own_is_hidden("/", leaf + 1);
 if (WPE_FMT_WHOLE(dir, "%.*s", (int)(leaf - p), p) != WPE_FMT_OK) return 0;
 return wpe_own_is_hidden(dir, leaf + 1);
}

/** ck_listed_unlooked - A listed name that cannot be looked at: UNKNOWN, with its note. */
static void ck_listed_unlooked(WpeCkRecord *r, WpeCkSide side, const char *path, int err)
{
 CkEntry *e = ck_put(r, side, path, NULL);
 if (e) ck_unlooked(r, side, e, path, err);
}

/**
 * wpe_ckrec_listed - Record a name a tool listed, looked at where it stands.
 * @side: the moment; @path: the name.
 *
 * A name with no look would make every new file look like it: the look is the
 * identity.  A look that fails keeps the name as a place nobody reached.
 */
void wpe_ckrec_listed(WpeCkRecord *r, WpeCkSide side, const char *path)
{
 char p[WPE_PATH_SIZE];
 WpeSeen seen;
 if (ck_spell_at(r, side, path, p, sizeof p) != 0) return;
 if (!ck_admit_tool_name(r, side, p, 0)) return;
 if (wpe_seen_look_name(p, 0, &seen) != 0) {
  ck_listed_unlooked(r, side, p, errno);
  return;
 }
 (void)ck_add_entry(r, side, p, &seen, ck_listed_is_hidden(p));
 ck_add_tool_parents(r, side, p);
}

/** wpe_ckrec_listed_ignored - A file git ignores: present and known, but never a row. */
void wpe_ckrec_listed_ignored(WpeCkRecord *r, WpeCkSide side, const char *path)
{
 char p[WPE_PATH_SIZE];
 CkEntry *e;
 wpe_ckrec_listed(r, side, path);
 if (ck_spell_at(r, side, path, p, sizeof p) != 0) return;
 e = ck_find(r, side, p);
 if (e) e->ignored = 1;
}

/** wpe_ckrec_complete - A tool listed this folder to its end: what it did not list is not there. */
void wpe_ckrec_complete(WpeCkRecord *r, WpeCkSide side, const char *folder)
{
 char p[WPE_PATH_SIZE];
 if (ckrec_spell(folder, p, sizeof p) != 0) return;
 (void)ck_look_folder_entry(r, side, p, 1, CK_F_LISTED);
}

/** wpe_ckrec_unread - A folder a tool ignored: nobody read what is in it. */
void wpe_ckrec_unread(WpeCkRecord *r, WpeCkSide side, const char *folder)
{
 char p[WPE_PATH_SIZE];
 if (ck_spell_at(r, side, folder, p, sizeof p) != 0) return;
 if (!ck_admit_tool_name(r, side, p, 1)) return;
 if (!ck_look_folder_entry(r, side, p, 0, CK_F_UNREAD)) return;
 ck_add_tool_parents(r, side, p);
}

/** wpe_ckrec_then_begin - The checkpoint starts again: forget what a failed try recorded. */
void wpe_ckrec_then_begin(WpeCkRecord *r)
{
 ck_names_forget(r);
 ck_side_free(&r->side[WPE_CK_THEN]);
 ck_free_notes(r, WPE_CK_THEN);
 free(r->tool_root[WPE_CK_THEN]);
 r->tool_root[WPE_CK_THEN] = NULL;
 ck_texts_forget(r);
 ck_kept_forget(r);
 ck_saves_forget(r);
 ck_bits_forget(r);
 ck_drop_verdicts(r);
}

/** wpe_ckrec_now_begin - The review starts again: forget what the last look at "now" found. */
void wpe_ckrec_now_begin(WpeCkRecord *r)
{
 CkSide *then = ck_side(r, WPE_CK_THEN);
 int i;

 for (i = 0; i < then->n; i++) then->e[i].answer = CK_NOT_ASKED;
 ck_fold_forget(&r->tracked);
 ck_side_free(&r->side[WPE_CK_NOW]);
 ck_free_notes(r, WPE_CK_NOW);
 free(r->tool_root[WPE_CK_NOW]);
 r->tool_root[WPE_CK_NOW] = NULL;
 ck_drop_verdicts(r);
}

/**
 * wpe_ckrec_unreached - Keep a place a side could not reach, and why.
 * @side: the moment; @why: the cause; @where: the place; @o: the read
 * owner's refusal, or NULL (a tool's failure has its own words in @where).
 */
void wpe_ckrec_unreached(WpeCkRecord *r, WpeCkSide side, WpeCkWhy why, const char *where,
                         const WpeReadOutcome *o)
{
 char reason[WPE_PATH_MSG_MAX];
 reason[0] = '\0';
 if (o) (void)wpe_read_reason(reason, sizeof reason, o);
 ck_side(r, side)->cause = why;
 ck_note(r, side, why, where, reason, 0);
}

/**
 * wpe_ckrec_take_unreached - The places the checkpoint of @from could not reach
 * are places of @to's checkpoint too.
 *
 * What the user gets: the review of a run that was cut off names the folder
 * nobody looked at, as the review of a run that ended does.
 */
void wpe_ckrec_take_unreached(WpeCkRecord *to, const WpeCkRecord *from)
{
 const WpeCkNote *n = from->notes[WPE_CK_THEN];
 int i;

 for (i = 0; i < from->nnotes[WPE_CK_THEN]; i++)
  ck_note(to, WPE_CK_THEN, n[i].why, n[i].where, n[i].reason, n[i].count);
}

int wpe_ckrec_stopped(const WpeCkRecord *r, WpeCkSide side)
{
 int i, most = 0;

 for (i = 0; i < r->nnotes[side]; i++)
  if (r->notes[side][i].why == WPE_CK_WHY_BOUND && r->notes[side][i].count > most) most = r->notes[side][i].count;
 return most;
}

void wpe_ckrec_stopped_then(WpeCkRecord *r, WpeCkSide side, const char *root, int count)
{
 if (count > 0) ck_note(r, side, WPE_CK_WHY_BOUND, root, NULL, count);
}

/** wpe_ckrec_image_lost - A before image the checkpoint cannot read back. */
void wpe_ckrec_image_lost(WpeCkRecord *r, const char *path, const WpeReadOutcome *o)
{
 wpe_ckrec_unreached(r, WPE_CK_THEN, WPE_CK_WHY_IMAGE_LOST, path, o);
}

/* ---- where the text a write replaces is held ---------------------------------- */

/** ck_same_text - Are two texts the same bytes?  The one place two digests are compared. */
static int ck_same_text(const WpeCkText *a, const WpeCkText *b)
{
 if (!a->known || !b->known) return 0;
 return strcmp(a->hex, b->hex) == 0;
}

/** ck_texts_find - The texts table's entry of a spelled path, or NULL. */
static CkTexts *ck_texts_find(WpeCkRecord *r, const char *path)
{
 int i;
 for (i = 0; i < r->ntexts; i++)
  if (strcmp(r->texts[i].path, path) == 0) return &r->texts[i];
 return NULL;
}

/** ck_texts_put - The texts table's entry of a spelled path, made when it is new; NULL when memory ran out. */
static CkTexts *ck_texts_put(WpeCkRecord *r, const char *path)
{
 CkTexts *t = ck_texts_find(r, path);
 if (t) return t;
 if (r->ntexts == r->texts_cap) {
  int cap = r->texts_cap ? r->texts_cap * 2 : CK_GROW_FIRST;
  CkTexts *nt = realloc(r->texts, (size_t)cap * sizeof *nt);
  if (!nt) return NULL;
  r->texts = nt;
  r->texts_cap = cap;
 }
 t = &r->texts[r->ntexts];
 memset(t, 0, sizeof *t);
 t->path = ckrec_strdup(path);
 if (!t->path) return NULL;
 r->ntexts++;
 return t;
}

/**
 * wpe_ckrec_then_text - Keep the text a tool (git) holds for a path, in the form `r` writes back.
 * @r: the record; @path: the file; @t: the digest of that text.
 *
 * What the user gets: the door can tell a file the run left as it was (nothing to copy) from a
 * file somebody edited, in a git checkpoint where the editor holds no image.  A text that is not
 * known records nothing, and the next answer then keeps a copy.
 */
void wpe_ckrec_then_text(WpeCkRecord *r, const char *path, const WpeCkText *t)
{
 char p[WPE_PATH_SIZE];
 CkTexts *x;
 if (!t || !t->known || ckrec_spell(path, p, sizeof p) != 0) return;
 x = ck_texts_put(r, p);
 if (!x) return;
 x->tool = CK_TOOL_HAS_TEXT;
 x->then = *t;
}

/**
 * wpe_ckrec_then_no_text - Keep that the tool was asked for a path's text and gave none.
 * @r: the record; @path: the file; @why: WPE_CK_WHY_NONE when its commit has no such file, any
 * other cause when the tool did not answer.
 *
 * What the user gets: a file git does not hold is said as "not there when the run began", and a
 * question git never answered is said as "could not be compared", each with its own words.
 */
void wpe_ckrec_then_no_text(WpeCkRecord *r, const char *path, WpeCkWhy why, const char *reason)
{
 char p[WPE_PATH_SIZE];
 CkTexts *x;
 if (ckrec_spell(path, p, sizeof p) != 0) return;
 x = ck_texts_put(r, p);
 if (!x) return;
 x->tool = why == WPE_CK_WHY_NONE ? CK_TOOL_NO_FILE : CK_TOOL_NO_ANSWER;
 memset(&x->then, 0, sizeof x->then);
 WPE_FMT_SHOWN(x->reason, "%s", why == WPE_CK_WHY_NONE || !reason ? "" : reason);
}

/**
 * wpe_ckrec_then_too_large - Keep that the tool's text of a path is over what the editor copies.
 * @r: the record; @path: the file.
 *
 * What the user gets: a file git holds that is too large for `r` to put back is said as "no copy"
 * at every later write of it, and git is not asked about it again.
 */
void wpe_ckrec_then_too_large(WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE];
 CkTexts *x;
 if (ckrec_spell(path, p, sizeof p) != 0) return;
 x = ck_texts_put(r, p);
 if (!x) return;
 x->tool = CK_TOOL_TOO_LARGE;
 memset(&x->then, 0, sizeof x->then);
 WPE_FMT_SHOWN(x->reason, "%s", "");
}

/**
 * wpe_ckrec_old_reason - The words the tool gave for not answering about a path.
 * @r: the record; @path: the file.
 * Return: the reason, "" when there is none (the record's own string, valid until it changes).
 *
 * What the user gets: a later write of a file git could not be asked about says the same cause as
 * the first one, from the record, and does not ask git again.
 */
const char *wpe_ckrec_old_reason(WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE];
 const CkTexts *x;
 if (ckrec_spell(path, p, sizeof p) != 0) return "";
 x = ck_texts_find(r, p);
 return x ? x->reason : "";
}

/**
 * wpe_ckrec_wrote - Keep the text the run's own last write left at a path.
 * @r: the record; @path: the file; @after: the digest of that text, or not known to forget it.
 *
 * What the user gets: the run's second write over its own first text keeps no copy of it, and the
 * same file after somebody else changed it is told apart by its bytes, not by a clock.
 */
void wpe_ckrec_wrote(WpeCkRecord *r, const char *path, const WpeCkText *after)
{
 char p[WPE_PATH_SIZE];
 CkTexts *x;
 if (ckrec_spell(path, p, sizeof p) != 0) return;
 x = ck_texts_put(r, p);
 if (!x) return;
 memset(&x->wrote, 0, sizeof x->wrote);
 memset(&x->maybe, 0, sizeof x->maybe);
 if (after && after->known) x->wrote = *after;
}

/**
 * wpe_ckrec_may_have_written - A text the writer may have left at a path, which is not known.
 * @r: the record; @path: the file; @text: the digest of that text.
 *
 * What the user gets: a copy kept of those bytes is not said to be a change somebody else made,
 * since the writer may have left them itself.
 */
void wpe_ckrec_may_have_written(WpeCkRecord *r, const char *path, const WpeCkText *text)
{
 char p[WPE_PATH_SIZE];
 CkTexts *x;
 if (ckrec_spell(path, p, sizeof p) != 0) return;
 x = ck_texts_put(r, p);
 if (x && text) x->maybe = *text;
}

int wpe_ckrec_is_wrote(WpeCkRecord *r, const char *path, const char *hex)
{
 char p[WPE_PATH_SIZE];
 WpeCkText asked;
 const CkTexts *x;

 if (ckrec_spell(path, p, sizeof p) != 0 || (x = ck_texts_find(r, p)) == NULL) return 0;
 memset(&asked, 0, sizeof asked);
 asked.known = hex[0] != '\0' && WPE_FMT_WHOLE(asked.hex, "%s", hex) == WPE_FMT_OK;
 return ck_same_text(&x->wrote, &asked);
}

/** What one old-text question has found so far. */
typedef struct {
 WpeCkRecord     *r;
 const char      *p;        /* the path, spelled */
 const WpeSeen   *look;     /* the file as it is now, or NULL */
 const WpeCkText *now;      /* its bytes' digest */
 CkEntry         *then;     /* the checkpoint's entry for the path, or for the object, or NULL */
 CkTexts         *texts;    /* the texts table's entry of the path, or NULL */
 WpeCkOld         old;
 WpeCkSource      from;
} CkOld;

/** ck_old_say - Settle the question with one answer; always 1, so a step can return it. */
static int ck_old_say(CkOld *q, WpeCkOld old, WpeCkSource from)
{
 q->old = old;
 q->from = from;
 return 1;
}

/** ck_old_unreadable - Step 1: the file's bytes could not be digested, or nothing is there. */
static int ck_old_unreadable(CkOld *q)
{
 if (q->now->known) return 0;
 if (q->look && !wpe_seen_known(q->look)) return ck_old_say(q, WPE_CK_OLD_NOTHING, WPE_CK_FROM_IMAGE);
 return ck_old_say(q, WPE_CK_OLD_NO_COPY, WPE_CK_FROM_IMAGE);
}

/** ck_old_is_own - Step 2: the file is the text the run's own last write left. */
static int ck_old_is_own(CkOld *q)
{
 if (!q->texts || !ck_same_text(&q->texts->wrote, q->now)) return 0;
 return ck_old_say(q, WPE_CK_OLD_OWN, WPE_CK_FROM_IMAGE);
}

/** ck_old_in_image - Step 3: the checkpoint holds an image of the file; is it this text? */
static int ck_old_in_image(CkOld *q)
{
 if (!q->then || q->then->state != CK_HELD) return 0;
 if (ck_same_text(&q->then->text, q->now)) return ck_old_say(q, WPE_CK_OLD_HELD, WPE_CK_FROM_IMAGE);
 return ck_old_say(q, WPE_CK_OLD_EDITED, WPE_CK_FROM_IMAGE);
}

/** ck_old_in_tool_text - Step 4: the tool gave the checkpoint's text; is it this text? */
static int ck_old_in_tool_text(CkOld *q)
{
 if (!q->texts || q->texts->tool != CK_TOOL_HAS_TEXT) return 0;
 if (ck_same_text(&q->texts->then, q->now)) return ck_old_say(q, WPE_CK_OLD_HELD, WPE_CK_FROM_TOOL);
 return ck_old_say(q, WPE_CK_OLD_EDITED, WPE_CK_FROM_TOOL);
}

/** ck_old_tool_said_none - Step 5: the tool was asked and gave no text. */
static int ck_old_tool_said_none(CkOld *q)
{
 if (!q->texts) return 0;
 if (q->texts->tool == CK_TOOL_NO_FILE) return ck_old_say(q, WPE_CK_OLD_MADE, WPE_CK_FROM_TOOL);
 if (q->texts->tool == CK_TOOL_TOO_LARGE) return ck_old_say(q, WPE_CK_OLD_NO_COPY, WPE_CK_FROM_TOOL);
 if (q->texts->tool == CK_TOOL_NO_ANSWER) return ck_old_say(q, WPE_CK_OLD_NOT_CHECKED, WPE_CK_FROM_TOOL);
 return 0;
}

/**
 * ck_old_not_held - Steps 6 and 7: nothing holds this file's text; why not?
 *
 * A name the checkpoint asked for and found absent, or a folder it read to the end, says the
 * file was not there (MADE), unless a tool's list covers the folder: the tool holds a text for
 * every file it tracks, so it is asked first (ASK_TOOL).  A file the checkpoint looked at without
 * a copy, or never read, is NO_COPY.
 */
static int ck_old_not_held(CkOld *q)
{
 WpeCkWhy why;
 const char *root = q->r->tool_root[WPE_CK_THEN];
 if (q->then && q->then->state == CK_ABSENT) return ck_old_say(q, WPE_CK_OLD_MADE, WPE_CK_FROM_IMAGE);
 if (q->then) return ck_old_say(q, WPE_CK_OLD_NO_COPY, WPE_CK_FROM_IMAGE);
 if (ck_then_under(q->r, q->p, &why) == WPE_CK_THEN_UNREAD)
  return ck_old_say(q, WPE_CK_OLD_NO_COPY, WPE_CK_FROM_IMAGE);
 if (root && ck_in_tool_root(root, q->p)) return ck_old_say(q, WPE_CK_OLD_ASK_TOOL, WPE_CK_FROM_TOOL);
 return ck_old_say(q, WPE_CK_OLD_MADE, WPE_CK_FROM_IMAGE);
}

/** ck_old_whose - Last step: a text said to be somebody else's may be the writer's own. */
static void ck_old_whose(CkOld *q)
{
 if (q->old != WPE_CK_OLD_EDITED && q->old != WPE_CK_OLD_MADE) return;
 if (q->texts && ck_same_text(&q->texts->maybe, q->now)) q->old = WPE_CK_OLD_UNSURE;
}

/**
 * wpe_ckrec_old_text - Where is the text that a write to a path is about to replace?
 * @r: the record; @path: the file; @look: its look as it is now (not known: no file is there; NULL:
 * the caller has none); @now: the digest of its bytes (not known: unreadable); @from: receives who
 * holds the checkpoint's text, or NULL.
 * Return: NOTHING (no file), HELD (the checkpoint holds this very text), OWN (the run's own last
 * write left it), EDITED (the checkpoint holds an older text), MADE (not there at the checkpoint),
 * NO_COPY (the checkpoint has no copy), NOT_CHECKED (the tool did not answer), ASK_TOOL (a tool
 * holds the checkpoint's text and must be asked first) or UNSURE (EDITED or MADE, but the bytes are
 * ones the writer may have left, see wpe_ckrec_may_have_written).
 *
 * What the user gets: an assistant write leaves no .bak beside a file whose old text `r` can put
 * back, and keeps one beside a file whose text nothing else holds.  The answer is by the bytes,
 * never by a clock, so a file that was touched and not changed is not called edited, and a same
 * size write in the same tick is not called the run's own.
 */
WpeCkOld wpe_ckrec_old_text(WpeCkRecord *r, const char *path, const WpeSeen *look,
                            const WpeCkText *now, WpeCkSource *from)
{
 static const WpeCkText not_known;
 char p[WPE_PATH_SIZE];
 CkOld q;
 memset(&q, 0, sizeof q);
 q.old = WPE_CK_OLD_NO_COPY;
 q.from = WPE_CK_FROM_IMAGE;
 if (from) *from = q.from;
 if (ckrec_spell(path, p, sizeof p) != 0) return q.old;
 q.r = r;
 q.p = p;
 q.look = look;
 q.now = now ? now : &not_known;
 q.then = ck_find(r, WPE_CK_THEN, p);
 if (!q.then && look && wpe_seen_known(look)) q.then = ck_then_object(r, p, look);
 q.texts = ck_texts_find(r, p);
 if (!ck_old_unreadable(&q) && !ck_old_is_own(&q) && !ck_old_in_image(&q) &&
     !ck_old_in_tool_text(&q) && !ck_old_tool_said_none(&q))
  (void)ck_old_not_held(&q);
 ck_old_whose(&q);
 if (from) *from = q.from;
 return q.old;
}

/** ck_kept_is_of - Is this copy one of the old text of the file with this spelled name? */
static int ck_kept_is_of(const CkKept *k, const char *path) { return strcmp(k->of, path) == 0; }

/** ck_kept_find - The kept list's entry of a spelled copy name, or NULL. */
static CkKept *ck_kept_find(WpeCkRecord *r, const char *bak)
{
 int i;
 for (i = 0; i < r->nkept; i++)
  if (strcmp(r->kept[i].bak, bak) == 0) return &r->kept[i];
 return NULL;
}

/** ck_kept_make - A new, empty entry at the end of the kept list; NULL when memory ran out. */
static CkKept *ck_kept_make(WpeCkRecord *r)
{
 CkKept *k;
 if (r->nkept == r->kept_cap) {
  int cap = r->kept_cap ? r->kept_cap * 2 : CK_GROW_FIRST;
  CkKept *nk = realloc(r->kept, (size_t)cap * sizeof *nk);
  if (!nk) return NULL;
  r->kept = nk;
  r->kept_cap = cap;
 }
 k = &r->kept[r->nkept];
 memset(k, 0, sizeof *k);
 return k;
}

/**
 * wpe_ckrec_kept_row_note_of - The words a review row adds for every copy kept of a file's old text.
 * @r: the record; @path: a file as the review names it; @out/@n: receive " (kept: u.c.ai-bak, u.c.2.ai-bak)".
 * Return: the bytes written, 0 (and @out empty) when no copy was kept of the file.
 *
 * What the user gets: at the moment of pressing `r` the row names EVERY copy of text of that file the
 * run kept (two edits of yours in one run are in two copies), each by its own name beside the file.
 */
int wpe_ckrec_kept_row_note_of(WpeCkRecord *r, const char *path, char *out, size_t n)
{
 char p[WPE_PATH_SIZE];
 WpeFmtText t;
 size_t len = 0;
 int i, found = 0;
 if (n == 0) return 0;
 if (!path || ckrec_spell(path, p, sizeof p) != 0) {
  (void)wpe_fmt_shown(out, n, "%s", "");
  return 0;
 }
 wpe_fmt_begin_shown(&t, out, n);
 wpe_fmt_add(&t, " (kept: ");
 for (i = 0; i < r->nkept; i++) {
  const char *leaf;
  if (!ck_kept_is_of(&r->kept[i], p)) continue;
  leaf = strrchr(r->kept[i].bak, '/');
  wpe_fmt_add(&t, "%s%s", found ? ", " : "", leaf ? leaf + 1 : r->kept[i].bak);
  found++;
 }
 wpe_fmt_add(&t, ")");
 if (wpe_fmt_end(&t, &len) == WPE_FMT_FAILED || !found) {
  (void)wpe_fmt_shown(out, n, "%s", "");
  return 0;
 }
 return (int)len;
}

/**
 * wpe_ckrec_kept - Keep that a write of the run left a copy of a file's old text beside it.
 * @r: the record; @bak: the copy; @of_path: the file it is the old text of; @why/@from: what the
 * old-text question answered; @reason: the words of NOT_CHECKED, or NULL.
 *
 * What the user gets: the review and the revert leave the copy alone (it is the user's text, not
 * the run's work), and the pane says once where it is.  A copy listed again is the same entry with
 * the newer answer.
 */
void wpe_ckrec_kept(WpeCkRecord *r, const char *bak, const char *of_path, WpeCkOld why,
                    WpeCkSource from, const char *reason)
{
 char pb[WPE_PATH_SIZE], pf[WPE_PATH_SIZE];
 CkKept *k;
 char *of;
 if (!bak || !bak[0] || ckrec_spell(bak, pb, sizeof pb) != 0) return;
 if (ckrec_spell(of_path ? of_path : "", pf, sizeof pf) != 0) return;
 of = ckrec_strdup(pf);
 if (!of) return;
 k = ck_kept_find(r, pb);
 if (k) free(k->of);
 else {
  k = ck_kept_make(r);
  if (k) k->bak = ckrec_strdup(pb);
  if (!k || !k->bak) { free(of); return; }
  r->nkept++;
 }
 k->of = of;
 k->why = why;
 k->from = from;
 WPE_FMT_SHOWN(k->reason, "%s", reason ? reason : "");
}

/**
 * wpe_ckrec_kept_file - The file a kept copy is the old text of.
 * @r: the record; @bak: a name as the write owner spelled it.
 * Return: the file's path (the record's own string), NULL when @bak is not a kept copy.
 */
const char *wpe_ckrec_kept_file(WpeCkRecord *r, const char *bak)
{
 char p[WPE_PATH_SIZE];
 CkKept *k;
 if (!bak || ckrec_spell(bak, p, sizeof p) != 0) return NULL;
 k = ck_kept_find(r, p);
 return k ? k->of : NULL;
}

/**
 * wpe_ckrec_kept_is - Is this name a copy that a write of the run kept?
 * @r: the record; @name: a file as the review or the revert names it.
 * Return: 1 when it is.
 *
 * What the user gets: the copies an assistant write leaves beside your files are not listed as
 * new files of the run, are not offered for removal and are never taken away by a revert.  Only
 * the exact names a write reported are meant, never a name that merely ends in .bak.
 */
int wpe_ckrec_kept_is(WpeCkRecord *r, const char *name)
{
 return wpe_ckrec_kept_file(r, name) != NULL;
}

/**
 * wpe_ckrec_folder_bits - The checkpoint saw this folder with these permission bits.
 * @r: the record; @path: the folder; @bits: its permission and special bits.
 *
 * What the user gets: a folder the run removes comes back with its own bits, whether or not the
 * checkpoint's list of files (git's) names anything in it.  The bits are kept apart from the
 * entries, so they never make a folder gone; that one was there is read from them only where the list
 * could not name it (ck_settle_empty_folders).
 */
void wpe_ckrec_folder_bits(WpeCkRecord *r, const char *path, mode_t bits)
{
 char p[WPE_PATH_SIZE];
 CkFolderBits *b;
 if (!r || ckrec_spell(path, p, sizeof p) != 0) return;
 if (r->nbits == r->bits_cap) {
  int cap = r->bits_cap ? r->bits_cap * 2 : CK_GROW_FIRST;
  CkFolderBits *nb = realloc(r->bits, (size_t)cap * sizeof *nb);
  if (!nb) return;
  r->bits = nb;
  r->bits_cap = cap;
 }
 b = &r->bits[r->nbits];
 b->path = ckrec_strdup(p);
 if (!b->path) return;
 b->bits = bits & 07777;
 r->nbits++;
 wpe_ckrec_on_disk(r, p);
}

/**
 * wpe_ckrec_user_saved - The user's own Save wrote this file during the run.
 * @r: the record; @path: the file; @after: the look taken just after the write.
 *
 * What the user gets: a save of his own is not the assistant's change, the editor made it and knows
 * it; the review does not list the file for as long as it is still what that save left.  A later
 * write of the run makes it another look, and the file is listed again.
 */
void wpe_ckrec_user_saved(WpeCkRecord *r, const char *path, const WpeSeen *after)
{
 char p[WPE_PATH_SIZE];
 CkUserSave *s;
 int i;
 if (!r || !after || ckrec_spell(path, p, sizeof p) != 0) return;
 i = ck_saves_find(r, p);
 if (i >= 0) {
  if (wpe_seen_judge_untouched(&r->saves[i].seen, after) != WPE_SEEN_SAME) r->saves[i].text.known = 0;
  r->saves[i].seen = *after;
  return;
 }
 if (r->nsaves == r->saves_cap) {
  int cap = r->saves_cap ? r->saves_cap * 2 : CK_GROW_FIRST;
  CkUserSave *ns = realloc(r->saves, (size_t)cap * sizeof *ns);
  if (!ns) return;
  r->saves = ns;
  r->saves_cap = cap;
 }
 s = &r->saves[r->nsaves];
 memset(s, 0, sizeof *s);
 s->path = ckrec_strdup(p);
 if (!s->path) return;
 s->seen = *after;
 r->nsaves++;
}

/** ck_save_of - His save of a path in this run, or NULL. */
static CkUserSave *ck_save_of(const WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE];
 int i;
 if (!r || ckrec_spell(path, p, sizeof p) != 0) return NULL;
 i = ck_saves_find(r, p);
 return i >= 0 ? &r->saves[i] : NULL;
}

/** wpe_ckrec_saved_over - His save wrote over a change (we_ai_ckrec.h). */
void wpe_ckrec_saved_over(WpeCkRecord *r, const char *path)
{
 CkUserSave *s = ck_save_of(r, path);
 if (s) s->over = 1;
}

/** wpe_ckrec_saved_over_is - Did a save of his write over a change (we_ai_ckrec.h)? */
int wpe_ckrec_saved_over_is(WpeCkRecord *r, const char *path)
{
 const CkUserSave *s = ck_save_of(r, path);
 return s && s->over;
}

/**
 * wpe_ckrec_user_saved_is - Is this file still what the user's own Save left?
 * @path: the file; @now: the look at it now.
 * Return: 1 when the user saved it during the run and it has not been written since.
 */
int wpe_ckrec_user_saved_is(WpeCkRecord *r, const char *path, const WpeSeen *now)
{
 char p[WPE_PATH_SIZE];
 int i;
 if (!r || !now || ckrec_spell(path, p, sizeof p) != 0) return 0;
 i = ck_saves_find(r, p);
 return i >= 0 && wpe_seen_judge_untouched(&r->saves[i].seen, now) == WPE_SEEN_SAME;
}

/** wpe_ckrec_user_saved_text - The digest of the text his last save of a path left (we_ai_ckrec.h). */
void wpe_ckrec_user_saved_text(WpeCkRecord *r, const char *path, const char *hex)
{
 CkUserSave *s = ck_save_of(r, path);
 if (!s) return;
 s->text.known = hex[0] != '\0' && WPE_FMT_WHOLE(s->text.hex, "%s", hex) == WPE_FMT_OK;
}

/** wpe_ckrec_user_saved_asks_text - Can only its bytes tell whether a file is as he saved it (we_ai_ckrec.h)? */
int wpe_ckrec_user_saved_asks_text(WpeCkRecord *r, const char *path, const WpeSeen *now)
{
 const CkUserSave *s = ck_save_of(r, path);
 return s && s->text.known && wpe_seen_known(now);
}

/**
 * wpe_ckrec_user_saved_still - Is a file that was touched since his save still the text he saved?
 * @now: the look taken before the text was read; @text: the digest of the text.
 *
 * What the user gets: a command that sets the bits of a file he saved, or gives it another name beside its own,
 * does not make his text the run's, which r would take back.
 * Return: 1 when it is; the file as it stands is then what his save left.
 */
int wpe_ckrec_user_saved_still(WpeCkRecord *r, const char *path, const WpeSeen *now, const WpeCkText *text)
{
 CkUserSave *s = ck_save_of(r, path);
 if (!s || !ck_same_text(&s->text, text)) return 0;
 s->seen = *now;
 return 1;
}

/* ---- the checkpoint's side as lines ------------------------------------------
   A line is a letter and its words (we_ai_lines.h).  The letters: c the side's counts, t the folder a tool
   listed, n a place not reached, b a folder's permission bits, e a name, k a copy a write kept beside a file,
   u a file the user's own save wrote. */

/** The largest number of an image or a count that is read. */
#define CK_LINE_COUNT_MAX 100000000LL

/** In a line, the state of a folder that was refused because it did not answer: behind the last CkFolder. */
#define CK_LINE_F_SILENT (CK_F_UNREAD + 1)

/**
 * ck_in_folder - The next word as how far the folder of @e was read.
 *
 * What the user gets: an editor that reads the checkpoint of one that was
 * ended still knows which mount was dead, and does not sleep in it.
 */
static void ck_in_folder(WpeLine *l, CkEntry *e)
{
 int how = (int)wpe_line_number(l, CK_F_NONE, CK_LINE_F_SILENT);

 e->silent = (how == CK_LINE_F_SILENT);
 e->folder = e->silent ? CK_F_REFUSED : (CkFolder)how;
}

/** ck_out_entry - The line of one name. */
static void ck_out_entry(WpeFmtText *t, const CkEntry *e)
{
 wpe_fmt_add(t, "e");
 wpe_line_add_number(t, e->state);
 wpe_line_add_number(t, e->why);
 wpe_line_add_number(t, e->is_folder);
 wpe_line_add_number(t, e->silent ? CK_LINE_F_SILENT : (int)e->folder);
 wpe_line_add_number(t, e->hidden);
 wpe_line_add_number(t, e->ignored);
 wpe_line_add_number(t, e->root_link);
 wpe_line_add_number(t, e->image);
 wpe_line_add_number(t, e->declared);
 wpe_line_add_number(t, e->told_after);
 wpe_line_add_number(t, e->declared_absent);
 wpe_line_add_number(t, e->late);
 wpe_line_add_word(t, e->text.known ? e->text.hex : "");
 wpe_line_add_look(t, &e->seen);
 wpe_line_add_look(t, &e->declared_seen);
 wpe_line_add_word(t, e->path);
 if (e->leads_to) wpe_line_add_word(t, e->leads_to);
 wpe_fmt_add(t, "\n");
}

/** ck_out_kept - The line of one kept copy. */
static void ck_out_kept(WpeFmtText *t, const CkKept *k)
{
 wpe_fmt_add(t, "k");
 wpe_line_add_number(t, k->why);
 wpe_line_add_number(t, k->from);
 wpe_line_add_word(t, k->reason);
 wpe_line_add_word(t, k->bak);
 wpe_line_add_word(t, k->of);
 wpe_fmt_add(t, "\n");
}

/** ck_out_save - The line of one save of the user's. */
static void ck_out_save(WpeFmtText *t, const CkUserSave *s)
{
 wpe_fmt_add(t, s->over ? "U" : "u");
 wpe_line_add_look(t, &s->seen);
 wpe_line_add_word(t, s->path);
 wpe_fmt_add(t, "\n");
}

/** ck_out_side - The lines that belong to no single name: the counts, the tool's folder, the places not reached, the bits. */
static void ck_out_side(WpeFmtText *t, const WpeCkRecord *r)
{
 const CkSide *s = &r->side[WPE_CK_THEN];
 int i;

 wpe_fmt_add(t, "c");
 wpe_line_add_number(t, s->counted);
 wpe_line_add_number(t, s->hidden_counted);
 wpe_line_add_number(t, s->hidden_noted);
 wpe_line_add_number(t, s->bound_noted);
 wpe_line_add_number(t, s->cause);
 wpe_fmt_add(t, "\n");
 if (r->tool_root[WPE_CK_THEN]) {
  wpe_fmt_add(t, "t");
  wpe_line_add_word(t, r->tool_root[WPE_CK_THEN]);
  wpe_fmt_add(t, "\n");
 }
 for (i = 0; i < r->nnotes[WPE_CK_THEN]; i++) {
  const WpeCkNote *n = &r->notes[WPE_CK_THEN][i];

  wpe_fmt_add(t, "n");
  wpe_line_add_number(t, n->why);
  wpe_line_add_number(t, n->count);
  wpe_line_add_word(t, n->reason);
  wpe_line_add_word(t, n->where);
  wpe_fmt_add(t, "\n");
 }
 for (i = 0; i < r->nbits; i++) {
  wpe_fmt_add(t, "b");
  wpe_line_add_number(t, r->bits[i].bits);
  wpe_line_add_word(t, r->bits[i].path);
  wpe_fmt_add(t, "\n");
 }
}

/**
 * wpe_ckrec_then_lines - All the checkpoint knows, as lines (we_ai_ckrec.h).
 *
 * What the user gets: an editor that is ended in the middle of the assistant's work, by a logout or the power,
 * leaves on disk what the next one needs to say what the work changed.
 */
char *wpe_ckrec_then_lines(const WpeCkRecord *r)
{
 const CkSide *s = &r->side[WPE_CK_THEN];
 WpeFmtText t;
 int i;

 wpe_fmt_begin_heap(&t);
 ck_out_side(&t, r);
 for (i = 0; i < s->n; i++) ck_out_entry(&t, &s->e[i]);
 for (i = 0; i < r->nkept; i++) ck_out_kept(&t, &r->kept[i]);
 for (i = 0; i < r->nsaves; i++) ck_out_save(&t, &r->saves[i]);
 return wpe_fmt_end_heap(&t, NULL);
}

/** wpe_ckrec_path_lines - What is known of one path now, as lines (we_ai_ckrec.h). */
char *wpe_ckrec_path_lines(WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE];
 WpeFmtText t;
 const CkEntry *e;
 int i;

 if (ckrec_spell(path, p, sizeof p) != 0) return NULL;
 wpe_fmt_begin_heap(&t);
 e = ck_find(r, WPE_CK_THEN, p);
 if (e) ck_out_entry(&t, e);
 for (i = 0; i < r->nkept; i++)
  if (ck_kept_is_of(&r->kept[i], p)) ck_out_kept(&t, &r->kept[i]);
 i = ck_saves_find(r, p);
 if (i >= 0) ck_out_save(&t, &r->saves[i]);
 return wpe_fmt_end_heap(&t, NULL);
}

/** ck_in_number - The next word as a number between @least and @most. */
static int ck_in_number(WpeLine *l, long long least, long long most) { return (int)wpe_line_number(l, least, most); }

/** ck_in_yes - The next word as 0 or 1. */
static int ck_in_yes(WpeLine *l) { return ck_in_number(l, 0, 1); }

/** ck_in_digest - The next word as a text's digest, or as none. */
static void ck_in_digest(WpeLine *l, WpeCkText *t)
{
 memset(t, 0, sizeof *t);
 wpe_line_digest(l, t->hex);
 t->known = t->hex[0] != '\0';
}

/** ck_take_entry - A name's line. */
static int ck_take_entry(WpeCkRecord *r, WpeLine *l)
{
 CkEntry in, *e;
 const char *path, *leads_to;
 char *own;

 memset(&in, 0, sizeof in);
 in.state = (CkState)ck_in_number(l, CK_UNKNOWN, CK_HELD);
 in.why = (WpeCkWhy)ck_in_number(l, WPE_CK_WHY_NONE, WPE_CK_WHY_BITS);
 in.is_folder = ck_in_yes(l);
 ck_in_folder(l, &in);
 in.hidden = ck_in_yes(l);
 in.ignored = ck_in_yes(l);
 in.root_link = ck_in_yes(l);
 in.image = ck_in_number(l, WPE_CK_NO_IMAGE, CK_LINE_COUNT_MAX);
 in.declared = ck_in_yes(l);
 in.told_after = ck_in_yes(l);
 in.declared_absent = ck_in_yes(l);
 in.late = ck_in_yes(l);
 ck_in_digest(l, &in.text);
 wpe_line_look(l, &in.seen);
 wpe_line_look(l, &in.declared_seen);
 path = wpe_line_path(l);
 leads_to = l->at < l->n ? wpe_line_word(l) : NULL;      /* a link's line alone has one word more */
 if (!wpe_line_whole(l) || (in.state == CK_HELD) != (in.image != WPE_CK_NO_IMAGE)) return -1;
 if (leads_to && (wpe_seen_kind(&in.seen) != S_IFLNK || !leads_to[0] || strlen(leads_to) >= WPE_PATH_SIZE)) return -1;
 e = ck_put(r, WPE_CK_THEN, path, NULL);
 if (!e) return -1;
 own = e->path;
 free(e->leads_to);
 *e = in;
 e->path = own;
 if (!leads_to) return 0;
 e->leads_to = strdup(leads_to);
 return e->leads_to ? 0 : -1;
}

/** ck_take_kept - A kept copy's line. */
static int ck_take_kept(WpeCkRecord *r, WpeLine *l)
{
 WpeCkOld why = (WpeCkOld)ck_in_number(l, WPE_CK_OLD_NOTHING, WPE_CK_OLD_UNSURE);
 WpeCkSource from = (WpeCkSource)ck_in_number(l, WPE_CK_FROM_IMAGE, WPE_CK_FROM_TOOL);
 const char *reason = wpe_line_word(l), *bak = wpe_line_path(l), *of = wpe_line_path(l);

 if (!wpe_line_whole(l)) return -1;
 wpe_ckrec_kept(r, bak, of, why, from, reason);
 return 0;
}

/** ck_take_save - The line of a save of the user's; @over: it wrote over a change. */
static int ck_take_save(WpeCkRecord *r, WpeLine *l, int over)
{
 WpeSeen seen;
 const char *path;

 wpe_line_look(l, &seen);
 path = wpe_line_path(l);
 if (!wpe_line_whole(l)) return -1;
 wpe_ckrec_user_saved(r, path, &seen);
 if (over) wpe_ckrec_saved_over(r, path);
 return 0;
}

/** ck_take_counts - The line of the side's counts. */
static int ck_take_counts(WpeCkRecord *r, WpeLine *l)
{
 CkSide *s = ck_side(r, WPE_CK_THEN);
 int counted = ck_in_number(l, 0, CK_LINE_COUNT_MAX), hidden = ck_in_number(l, 0, CK_LINE_COUNT_MAX);
 int hidden_noted = ck_in_yes(l), bound_noted = ck_in_yes(l);
 int cause = ck_in_number(l, WPE_CK_WHY_NONE, WPE_CK_WHY_BITS);

 if (!wpe_line_whole(l)) return -1;
 s->counted = counted;
 s->hidden_counted = hidden;
 s->hidden_noted = hidden_noted;
 s->bound_noted = bound_noted;
 s->cause = (WpeCkWhy)cause;
 return 0;
}

/** ck_take_note - The line of a place that was not reached.  The place may be words and not a name. */
static int ck_take_note(WpeCkRecord *r, WpeLine *l)
{
 WpeCkWhy why = (WpeCkWhy)ck_in_number(l, WPE_CK_WHY_NONE, WPE_CK_WHY_BITS);
 int count = ck_in_number(l, 0, CK_LINE_COUNT_MAX);
 const char *reason = wpe_line_word(l), *where = wpe_line_word(l);

 if (!wpe_line_whole(l)) return -1;
 ck_note(r, WPE_CK_THEN, why, where, reason, count);
 return 0;
}

/** ck_take_folder - The line of the tool's folder (@bits 0) or of a folder's permission bits. */
static int ck_take_folder(WpeCkRecord *r, WpeLine *l, int bits)
{
 int mode = bits ? ck_in_number(l, 0, 07777) : 0;
 const char *path = wpe_line_path(l);

 if (!wpe_line_whole(l)) return -1;
 if (bits) wpe_ckrec_folder_bits(r, path, (mode_t)mode);
 else wpe_ckrec_tool_begin(r, WPE_CK_THEN, path);
 return 0;
}

/** ck_take_words - Give a line's words to the reader of its letter. */
static int ck_take_words(WpeCkRecord *r, WpeLine *l)
{
 const char *letter = wpe_line_word(l);

 if (strlen(letter) != 1) return -1;
 switch (letter[0]) {
 case 'e': return ck_take_entry(r, l);
 case 'k': return ck_take_kept(r, l);
 case 'u': return ck_take_save(r, l, 0);
 case 'U': return ck_take_save(r, l, 1);
 case 'c': return ck_take_counts(r, l);
 case 'n': return ck_take_note(r, l);
 case 'b': return ck_take_folder(r, l, 1);
 case 't': return ck_take_folder(r, l, 0);
 }
 return -1;
}

/** wpe_ckrec_take_line - Take one line of the text back (we_ai_ckrec.h). */
int wpe_ckrec_take_line(WpeCkRecord *r, const char *root, const char *as, const char *line)
{
 WpeLine l;
 int rc = -1;

 if (wpe_line_begin(&l, root, as, line) == 0) rc = ck_take_words(r, &l);
 wpe_line_end(&l);
 if (rc == 0) r->judged = 0;
 return rc;
}

/** wpe_ckrec_change_device - The disk of the workspace has another number since the restart (we_ai_ckrec.h). */
void wpe_ckrec_change_device(WpeCkRecord *r, dev_t from, dev_t to)
{
 CkSide *s = ck_side(r, WPE_CK_THEN);
 int i;

 for (i = 0; i < s->n; i++) {
  wpe_seen_disk_renumber(&s->e[i].seen, from, to);
  wpe_seen_disk_renumber(&s->e[i].declared_seen, from, to);
 }
 for (i = 0; i < r->nsaves; i++) wpe_seen_disk_renumber(&r->saves[i].seen, from, to);
 r->judged = 0;
}

/* ---- the judge ------------------------------------------------------------- */

/** What the rules decided about one name present now. */
typedef struct {
 WpeCkVerdictKind kind;
 WpeCkVerdictKind object;     /* REPLACED: what the object now at the name is */
 WpeCkWhy         why;
 CkEntry         *from;
 int              number_came_back;   /* MAYBE_COPY: see WpeCkVerdict */
 int              holds_older;        /* a folder: something older than the run came in it */
 int              was_there;          /* a folder: the checkpoint noted the bits of one at this path */
} CkCall;

/** Is the name present now?  An entry the now side asked for and found absent is not. */
static int ck_present_now(WpeCkRecord *r, const char *path)
{
 CkEntry *n = ck_find(r, WPE_CK_NOW, path);
 return n && ck_seen_state(n);
}

/** Is the object seen under this then name gone from that name now? */
static int ck_absent_now(WpeCkRecord *r, const CkEntry *t)
{
 CkEntry *n = ck_find(r, WPE_CK_NOW, t->path);
 if (!n || !ck_seen_state(n)) return 1;
 return !ck_not_other(t, n);
}

/** ck_is_same_and_untouched - Is an entry the object of an older one, with the date and the size it had? */
static int ck_is_same_and_untouched(const CkEntry *then, const CkEntry *now)
{
 return ck_seen_state(now) && wpe_seen_known(&then->seen) && wpe_seen_known(&now->seen) && then->is_folder == now->is_folder &&
        ck_not_other(then, now) && wpe_seen_same_text_stamps(&then->seen, &now->seen);
}

/**
 * ck_folder_is_another - Is this folder a new one that took the number of a folder the run removed?
 * @then: a folder the checkpoint saw; @now: a folder at another name, with its number.
 *
 * What the user gets: where the file system keeps no birth time that proves (OpenBSD, ext3), a folder the run removed
 * is told as removed with what was in it, and not as "moved" to a folder the run made.  A moved folder keeps its date
 * while no name in it comes or goes, and with a name more or less it still has something of what was in it.  One that
 * was not read to its end can have had anything in it, so it counts as the same.
 * Return: 1 when nothing speaks for a move.
 */
static int ck_folder_is_another(WpeCkRecord *r, const CkEntry *then, const CkEntry *now)
{
 const CkSide *s = ck_side(r, WPE_CK_THEN);
 size_t top = strlen(then->path);
 char at[WPE_PATH_SIZE];
 const CkEntry *held;
 int i;

 if (then->folder != CK_F_LISTED || wpe_seen_judge_proved(&then->seen, &now->seen) == WPE_SEEN_SAME) return 0;
 if (wpe_seen_same_text_stamps(&then->seen, &now->seen)) return 0;
 for (i = 0; i < s->n; i++) {
  const CkEntry *e = &s->e[i];

  if (!ck_in_tool_root(then->path, e->path) || !ck_seen_state(e)) continue;
  if (ck_join(now->path, e->path + top + 1, at, sizeof at) != 0) return 0;
  held = ck_find(r, WPE_CK_NOW, at);
  if (held && ck_is_same_and_untouched(e, held)) return 0;
 }
 return 1;
}

/**
 * ck_known_object - Find the then entry that is the object this name holds now.
 * @now: an entry present now; @absent: receives 1 when that then name no
 * longer holds the object.
 * Return: the then entry, NULL when the checkpoint saw no such object.
 *
 * The choice is the same on every system: a name that no longer holds the
 * object first, then the first in path order.  An UNSURE judge counts as
 * known (safe: the file is kept and said), which keeps a renamed file alive.
 * An identity the birth time contradicts does not: the file is another one
 * that took a removed object's number, so the name it would have answered for
 * is told as removed.  A record with no look is never the object.
 */
static CkEntry *ck_known_object(WpeCkRecord *r, const CkEntry *now, int *absent)
{
 CkSide *s = ck_side(r, WPE_CK_THEN);
 CkEntry *best = NULL;
 int best_absent = 0, i;
 if (!wpe_seen_known(&now->seen)) return NULL;
 for (i = 0; i < s->n; i++) {
  CkEntry *t = &s->e[s->order[i]];
  int abs;
  if (!ck_seen_state(t) || !wpe_seen_known(&t->seen)) continue;
  if (t->is_folder != now->is_folder || !strcmp(t->path, now->path)) continue;
  if (wpe_seen_judge_contradicted(&t->seen, &now->seen) == WPE_SEEN_OTHER) continue;
  if (t->is_folder && ck_folder_is_another(r, t, now)) continue;
  abs = ck_absent_now(r, t);
  if (!best || (abs && !best_absent)) { best = t; best_absent = abs; }
 }
 *absent = best_absent;
 return best;
}

/** ck_object_still_named - Does a name the checkpoint listed still hold the object this name holds now? */
static int ck_object_still_named(WpeCkRecord *r, const CkEntry *now)
{
 CkSide *s = ck_side(r, WPE_CK_THEN);
 int i;
 for (i = 0; i < s->n; i++) {
  const CkEntry *t = &s->e[i];
  if (ck_seen_state(t) && ck_not_other(t, now) && !ck_absent_now(r, t)) return 1;
 }
 return 0;
}

/**
 * ck_number_may_have_come_back - Can this file be a new one that took a removed file's number?
 * @known: the then entry ck_known_object gave for @now, a name that no longer holds the object.
 *
 * What the user gets: where the file system keeps no birth time that proves (OpenBSD, ext3), a file the run removed
 * is told as removed, and not as "moved" to whichever new file was given its number.  A rename leaves the size and
 * the time of the text alone, so a file that has both is the moved one.  With another text nobody can say: it is
 * kept, in case it is his file, renamed and changed.
 * Return: 1 when nobody can say.
 */
static int ck_number_may_have_come_back(WpeCkRecord *r, const CkEntry *known, const CkEntry *now)
{
 if (now->is_folder || wpe_seen_same_text_stamps(&known->seen, &now->seen)) return 0;
 if (wpe_seen_judge_proved(&known->seen, &now->seen) == WPE_SEEN_SAME) return 0;
 return !ck_object_still_named(r, now);   /* a number that is still in use was not given to another file */
}

/** The answer for a name below a folder the checkpoint knew, by how far it read it. */
static CkUnder ck_under_state(const CkEntry *folder, WpeCkWhy *why)
{
 switch (folder->folder) {
 case CK_F_LISTED:  return CK_UNDER_ABSENT;
 case CK_F_ABSENT:  return CK_UNDER_ABSENT;
 case CK_F_CUT:     *why = WPE_CK_WHY_BOUND;      return CK_UNDER_UNSAID;
 case CK_F_REFUSED: *why = WPE_CK_WHY_REFUSED;    return CK_UNDER_UNSAID;
 case CK_F_UNREAD:  *why = WPE_CK_WHY_NOT_LISTED; return CK_UNDER_UNSAID;
 case CK_F_NONE:    break;
 }
 *why = WPE_CK_WHY_NOT_LISTED;
 return CK_UNDER_UNSAID;
}

/**
 * ck_under_moved - A name below a folder that moved: was it there, under the old folder?
 * @t: the then folder that is now @anc; @anc: the folder now; @path: the name.
 */
static CkUnder ck_under_moved(WpeCkRecord *r, const CkEntry *t, const char *anc, const char *path,
                              const CkEntry **from, WpeCkWhy *why)
{
 char old[WPE_PATH_SIZE];
 CkEntry *e;
 if (ck_join(t->path, path + strlen(anc) + 1, old, sizeof old) != 0) return CK_UNDER_UNSAID;
 e = ck_find(r, WPE_CK_THEN, old);
 if (e && ck_seen_state(e)) { *from = e; return CK_UNDER_MOVED; }
 return ck_under_state(t, why);
}

/**
 * ck_judge_under - Was a name that is not in the checkpoint's list there then, below its folders?
 * @path: spelled; @from/@why: receive the then entry, or the cause.
 *
 * Goes up the folders of the name as they are now.  The nearest one that the
 * checkpoint knew (by identity, or by name when it asked and found it
 * absent) decides: read to the end, the name was absent; cut, refused or
 * never read, nobody can say.  A folder that moved is looked for under its
 * old name.
 */
static CkUnder ck_judge_under(WpeCkRecord *r, const char *path, const CkEntry **from, WpeCkWhy *why)
{
 char anc[WPE_PATH_SIZE];
 if (WPE_FMT_WHOLE(anc, "%s", path) != WPE_FMT_OK) {
  *why = WPE_CK_WHY_NOT_LISTED;
  return CK_UNDER_UNSAID;
 }
 while (ckrec_parent(anc)) {
  CkEntry *t = ck_find(r, WPE_CK_THEN, anc), *n = ck_find(r, WPE_CK_NOW, anc);
  int absent;
  if (t && t->is_folder) {
   /* only a folder read to the end can say a name was not in it: one that was
      cut, refused or never read keeps its cause whatever it holds now */
   if (t->folder == CK_F_LISTED && n && !ck_not_other(t, n)) return CK_UNDER_ABSENT;
   return ck_under_state(t, why);
  }
  if (!t && n && n->is_folder) {
   CkEntry *m = ck_known_object(r, n, &absent);
   if (m && m->is_folder) return ck_under_moved(r, m, anc, path, from, why);
  }
 }
 *why = WPE_CK_WHY_NOT_LISTED;
 return CK_UNDER_UNSAID;
}

/** ck_has_more_names - Did an object have more than @n names when it was looked at?  It says nothing of which object it is. */
static int ck_has_more_names(const WpeSeen *s, int n)
{
 return wpe_seen_nlink(s) > (nlink_t)n;
}

static int ck_object_cmp(const void *a, const void *b)
{
 const CkObject *x = a, *y = b;
 if (x->dev != y->dev) return x->dev < y->dev ? -1 : 1;
 return x->ino == y->ino ? 0 : x->ino < y->ino ? -1 : 1;
}

/** ck_objects_list - The objects with more than one name that the look saw, one entry for each name it saw, in order. */
static void ck_objects_list(WpeCkRecord *r)
{
 CkSide *s = ck_side(r, WPE_CK_NOW);
 int i;
 r->objects = malloc(((size_t)s->n + 1) * sizeof *r->objects);
 r->nobjects = 0;
 for (i = 0; r->objects && i < s->n; i++) {
  const CkEntry *e = &s->e[i];
  if (!ck_seen_state(e) || e->is_folder || !wpe_seen_known(&e->seen) || !ck_has_more_names(&e->seen, 1)) continue;
  (void)wpe_seen_object_key(&e->seen, &r->objects[r->nobjects].dev, &r->objects[r->nobjects].ino);
  r->nobjects++;
 }
 if (r->nobjects > 1) qsort(r->objects, (size_t)r->nobjects, sizeof *r->objects, ck_object_cmp);
}

/**
 * ck_is_named_elsewhere - Has a file that came in a name in a place the look did not see?
 *
 * What the user gets: r clears an install that was linked from a store, and leaves a file whose every name the run
 * moved in or made here.  Names the look saw are counted, for r takes them all.
 * Return: 1 when it has one; 0 when it has none, for a folder, and without memory to count.
 */
static int ck_is_named_elsewhere(WpeCkRecord *r, const CkEntry *now)
{
 CkObject one;
 int i, lo = 0, hi, here = 0;
 if (now->is_folder || !ck_has_more_names(&now->seen, 1)) return 0;
 if (!r->objects) ck_objects_list(r);
 if (!r->objects || !wpe_seen_object_key(&now->seen, &one.dev, &one.ino)) return 0;
 for (hi = r->nobjects; lo < hi; ) {      /* the first entry of the object */
  int mid = (lo + hi) / 2;
  if (ck_object_cmp(&r->objects[mid], &one) < 0) lo = mid + 1; else hi = mid;
 }
 for (i = lo; i < r->nobjects && ck_object_cmp(&r->objects[i], &one) == 0; i++) here++;
 return ck_has_more_names(&now->seen, here);
}

/** Rules two and three for a present object that is not what the checkpoint listed under its name. */
static void ck_judge_object(WpeCkRecord *r, const CkEntry *now, CkCall *c)
{
 const CkEntry *from = NULL;
 int absent = 0;
 CkEntry *known = ck_known_object(r, now, &absent);
 if (known) {
  c->kind = absent ? WPE_CK_MOVED : WPE_CK_LINKED;
  c->from = known;
  c->number_came_back = absent && ck_number_may_have_come_back(r, known, now);
  if (c->number_came_back) c->kind = WPE_CK_MAYBE_COPY;
  return;
 }
 switch (ck_judge_under(r, now->path, &from, &c->why)) {
 case CK_UNDER_MOVED:  c->kind = WPE_CK_MOVED; c->from = (CkEntry *)from; return;
 /* A file older than the run came from a place the checkpoint did not look at: it has no known old name.  While it
    still has one there, the run linked it (a package tool does, from its store), and only this name is the run's. */
 case CK_UNDER_ABSENT:
  c->kind = wpe_seen_made_before(&now->seen, &r->began) && !ck_is_named_elsewhere(r, now) ? WPE_CK_MOVED : WPE_CK_CREATED;
  return;
 case CK_UNDER_UNSAID: c->kind = WPE_CK_CANNOT_SAY; return;
 }
}

/**
 * ck_judge_same_object - J1: a file the checkpoint listed and holds no copy of, still the same object.
 * @then: the LISTED entry; @now: the entry present now, a plain file of the same kind.
 *
 * What the user gets: a file the run rewrote in place (by a command, a hook, an engine's own
 * shell) is a row "changed, no copy", where it used to be silent.  The comparison is the
 * kernel's status-change time and the size, which no call lets a program set back.  It says
 * more than the bytes: chmod, a second name or a rewrite of the same bytes are changes too.
 * A look that is not known on either side cannot be compared, and is said so.
 */
static void ck_judge_same_object(const CkEntry *then, const CkEntry *now, CkCall *c)
{
 c->kind = WPE_CK_STAYED;
 if (now->is_folder) return;      /* a folder's time changes with every name made in it */
 if (!wpe_seen_known(&then->seen) || !wpe_seen_known(&now->seen)) {
  c->kind = WPE_CK_CANNOT_SAY;
  c->why = WPE_CK_WHY_NOT_LISTED;
  return;
 }
 if (wpe_seen_judge_untouched(&then->seen, &now->seen) != WPE_SEEN_SAME)
  c->kind = WPE_CK_CHANGED_NO_COPY;
}

/** Is this THEN entry one the editor knew of a write to, and that holds no look of the checkpoint's? */
static int ck_declared_unread(const CkEntry *then)
{
 return then->declared && then->state == CK_UNKNOWN;
}

/**
 * ck_judge_declared_present - J2 and J3: a write the editor knew of, to a file nobody looked at, present now.
 * @then: the declared entry; @now: the look of the file as it is now.
 * Return: CHANGED_NO_COPY, or STAYED when the look taken just before the write still holds.
 *
 * What the user gets: a file that the editor was told of (or saw written) with no copy to put
 * back is a row, whether the writer reported it afterwards (J3), looked at it first (J2), or
 * found it absent and made it (J2, absent look: it is said as changed because nobody can prove
 * the run made it).
 */
static WpeCkVerdictKind ck_judge_declared_present(const CkEntry *then, const WpeSeen *now)
{
 if (then->told_after || then->declared_absent) return WPE_CK_CHANGED_NO_COPY;
 if (wpe_seen_judge_untouched(&then->declared_seen, now) == WPE_SEEN_SAME) return WPE_CK_STAYED;
 return WPE_CK_CHANGED_NO_COPY;
}

/** Rule one and then the rest, for one name that is present now. */
static void ck_judge_present(WpeCkRecord *r, const CkEntry *now, CkCall *c)
{
 CkEntry *then = ck_find(r, WPE_CK_THEN, now->path);
 memset(c, 0, sizeof *c);
 if (then && ck_declared_unread(then) && !now->is_folder) {
  c->kind = ck_judge_declared_present(then, &now->seen);
  return;
 }
 if (then && then->state == CK_UNKNOWN) { c->kind = WPE_CK_CANNOT_SAY; c->why = then->why; return; }
 if (then && ck_seen_state(then)) {
  int same_kind = then->is_folder == now->is_folder;
  if (then->state == CK_HELD || ck_is_same_link(then, now)) { c->kind = WPE_CK_STAYED; return; }
  if (same_kind && ck_not_other(then, now)) { ck_judge_same_object(then, now, c); return; }
  ck_judge_object(r, now, c);
  c->object = c->kind;
  c->kind = WPE_CK_REPLACED;
  return;
 }
 ck_judge_object(r, now, c);
}

/**
 * ck_now_reached - Did the now side read the folder this name would be in?
 * @path: spelled; @why: receives the cause when it did not.
 */
static int ck_now_reached(WpeCkRecord *r, const char *path, WpeCkWhy *why)
{
 char anc[WPE_PATH_SIZE];
 if (WPE_FMT_WHOLE(anc, "%s", path) != WPE_FMT_OK) {
  *why = WPE_CK_WHY_NOT_LISTED;
  return 0;
 }
 while (ckrec_parent(anc)) {
  CkEntry *n = ck_find(r, WPE_CK_NOW, anc);
  if (!n || !n->is_folder) continue;
  switch (n->folder) {
  case CK_F_LISTED: return 1;
  case CK_F_ABSENT: return 1;
  case CK_F_CUT:     *why = WPE_CK_WHY_BOUND;      return 0;
  case CK_F_REFUSED: *why = WPE_CK_WHY_REFUSED;    return 0;
  case CK_F_UNREAD:  *why = WPE_CK_WHY_NOT_LISTED; return 0;
  case CK_F_NONE:    break;
  }
 }
 *why = ck_side(r, WPE_CK_NOW)->cause != WPE_CK_WHY_NONE ? ck_side(r, WPE_CK_NOW)->cause
                                                       : WPE_CK_WHY_NOT_LISTED;
 return 0;
}

/**
 * ck_maybe_copy - A new object as large as a removed name the checkpoint holds no copy of.
 * @now: a CREATED file; @from: receives that name.
 *
 * The rename the identity cannot see (across file systems, or on one with no
 * stable numbers) leaves a new object of the old size.  A different size
 * proves the object is not a byte copy of it.  Only a way to keep a file, never
 * a proof that the file is new.
 */
static CkEntry *ck_maybe_copy(WpeCkRecord *r, const CkEntry *now)
{
 CkSide *s = ck_side(r, WPE_CK_THEN);
 WpeCkWhy why;
 int i;
 for (i = 0; i < s->n; i++) {
  CkEntry *t = &s->e[s->order[i]];
  if (t->state != CK_LISTED || t->is_folder || t->claimed) continue;
  if (!wpe_seen_known(&t->seen) || wpe_seen_size(&t->seen) != wpe_seen_size(&now->seen)) continue;
  if (!ck_absent_now(r, t) || !ck_now_reached(r, t->path, &why)) continue;
  return t;
 }
 return NULL;
}

/** Where the folder a name was in stands now. */
static WpeCkFolderNow ck_folder_now(const char *path)
{
 char anc[WPE_PATH_SIZE];
 WpeSeen seen;
 int direct = 1;
 /* a path too long to look at is a folder nobody can show to be there */
 if (WPE_FMT_WHOLE(anc, "%s", path) != WPE_FMT_OK) return WPE_CK_FOLDER_GONE;
 while (ckrec_parent(anc)) {
  if (wpe_seen_look_name(anc, 1, &seen) == 0) {
   if (wpe_seen_kind(&seen) != S_IFDIR) return WPE_CK_FOLDER_IS_A_FILE;
   return direct ? WPE_CK_FOLDER_THERE : WPE_CK_FOLDER_GONE;
  }
  if (errno == ENOTDIR) return WPE_CK_FOLDER_IS_A_FILE;
  direct = 0;
 }
 return WPE_CK_FOLDER_GONE;
}

/** Fill the part of a verdict every kind shares. */
static void ck_verdict_base(WpeCkVerdict *v, WpeCkVerdictKind kind, const CkEntry *e)
{
 memset(v, 0, sizeof *v);
 v->kind = kind;
 v->path = e->path;
 v->image = e->state == CK_HELD ? e->image : WPE_CK_NO_IMAGE;
 v->is_folder = e->is_folder;
}

/**
 * ck_unsaid_without_note - Is this a path nobody can say anything about, in a place no note names?
 * @v: a verdict.
 *
 * A path in a folder that was refused, cut or replaced is covered by that
 * folder's note, which says it once for every path in it.  A place the walk
 * does not read by design (below a hidden or an ignored folder) has no note,
 * so each path found there is counted as unseen and has its own sentence.
 */
static int ck_unsaid_without_note(const WpeCkVerdict *v)
{
 return v->kind == WPE_CK_CANNOT_SAY && v->why == WPE_CK_WHY_NOT_LISTED;
}

/**
 * ck_verdict_of_a_link - The name was a link when the run began: where it led is known, so nothing is "no copy".
 *
 * What the user gets: r makes their link again, whatever the run put in its place.  A folder there stays a doubt.
 */
static void ck_verdict_of_a_link(WpeCkRecord *r, WpeCkVerdict *v)
{
 int there = v->kind == WPE_CK_CHANGED_NO_COPY || v->kind == WPE_CK_REPLACED;

 if (v->is_folder || (!there && v->kind != WPE_CK_REMOVED_NO_COPY) || !wpe_ckrec_link_then(r, v->path)) return;
 v->kind = there ? WPE_CK_STAYED : WPE_CK_REMOVED;
 v->was_link = 1;
}

/** ck_push_verdict - Add one verdict to the list being built; -1 when memory ran out. */
static int ck_push_verdict(WpeCkRecord *r, int *cap, const WpeCkVerdict *v)
{
 if (r->nv == *cap) {
  int nc = *cap ? *cap * 2 : CK_GROW_FIRST;
  WpeCkVerdict *nv = realloc(r->v, (size_t)nc * sizeof *nv);
  if (!nv) return -1;
  r->v = nv;
  *cap = nc;
 }
 r->v[r->nv] = *v;
 ck_verdict_of_a_link(r, &r->v[r->nv++]);
 if (ck_unsaid_without_note(v)) r->unsaid++;
 return 0;
}

/** The verdict of a present name that is not STAYED. */
static void ck_verdict_of_call(const CkCall *c, const CkEntry *now, WpeCkVerdict *v)
{
 ck_verdict_base(v, c->kind, now);
 v->why = c->why;
 v->from = c->from ? c->from->path : NULL;
 v->object = c->object;
 v->number_came_back = c->number_came_back;
}

/**
 * ck_claim - A name now holds the object the checkpoint saw under @then.
 * @then: the entry of the old name; @now: the entry that holds the object.
 *
 * The old name is then not "removed": it is moved, or it is a hidden name the
 * review never lists (the old name then gets its own verdict).  Kept with it
 * is how sure that is, which is what the user gains: a claim the identity
 * proved is the object itself under a new name, and one it could not prove may
 * be a number the file system gave back to a file the run made.  Proved is the
 * identity owner's word, not this one's: only a birth time both looks carry
 * proves it, so on a system that keeps none (OpenBSD, ext3, most FUSE) no
 * claim is proved, however much the two looks agree.
 *
 * Several names can claim one old name: a second name of the same object, a
 * hidden name beside a visible one, or a name below a folder that moved, which
 * the review reads as a move of the same old name and proves nothing about.
 * The proof is then gathered and never overwritten, so what the user gets is
 * the surest answer those names can give, and a last claimer that proved
 * nothing cannot take away the proof an earlier one had.  A hidden claimer is
 * left out of the proof because it is not the name that answers for the old
 * one: the old name goes silent only for a name the review lists, so only that
 * name's proof is an answer.
 */
static void ck_claim(CkEntry *then, const CkEntry *now)
{
 then->claimed = 1;
 if (now->hidden) {
  if (!then->hidden_to) then->hidden_to = now->path;
  return;
 }
 then->claimed_visible = 1;
 if (wpe_seen_judge_proved(&then->seen, &now->seen) == WPE_SEEN_SAME) then->claimed_proven = 1;
}

/**
 * ck_judge_now_names - The first pass: every name present now.
 * @calls: one per now entry, in the order of `order`.
 *
 * Rule 2 marks the then names whose object was found elsewhere, so that
 * rule 4 and the removals know which names are not removed but moved.
 */
static void ck_judge_now_names(WpeCkRecord *r, CkCall *calls)
{
 CkSide *s = ck_side(r, WPE_CK_NOW);
 int i;
 for (i = 0; i < s->n; i++) {
  CkEntry *e = &s->e[s->order[i]];
  CkCall *c = &calls[i];
  memset(c, 0, sizeof *c);
  if (!ck_seen_state(e)) { c->kind = WPE_CK_STAYED; continue; }
  ck_judge_present(r, e, c);
  if (c->from && c->kind != WPE_CK_CREATED && !c->number_came_back) ck_claim(c->from, e);
 }
 for (i = 0; i < s->n; i++) {
  CkEntry *e = &s->e[s->order[i]];
  CkCall *c = &calls[i];
  CkEntry *t;
  if (c->kind != WPE_CK_CREATED || e->is_folder) continue;
  t = ck_maybe_copy(r, e);
  if (t) { c->kind = WPE_CK_MAYBE_COPY; c->from = t; }
 }
}

/** ck_is_from_nowhere_known - Did an object older than the run come to this name, from no place the checkpoint listed? */
static int ck_is_from_nowhere_known(const CkCall *c)
{
 return c->kind == WPE_CK_MOVED && !c->from;
}

/** ck_mark_folders_over - Every folder the name @path is in holds something older than the run. */
static void ck_mark_folders_over(WpeCkRecord *r, const char *path, CkCall *calls)
{
 char par[WPE_PATH_SIZE];
 int pos;
 if (WPE_FMT_WHOLE(par, "%s", path) != WPE_FMT_OK) return;
 while (ckrec_parent(par)) {
  if (ck_locate(ck_side(r, WPE_CK_NOW), par, &pos) < 0) continue;
  if (calls[pos].holds_older) return;      /* and so do the folders over it */
  calls[pos].holds_older = 1;
 }
}

/**
 * ck_mark_folders_there - Mark the folders whose bits the checkpoint noted: each was at its path before the run.
 *
 * One pass over the bits with a bisection each, for a project has as many as it has folders.
 */
static void ck_mark_folders_there(WpeCkRecord *r, CkCall *calls)
{
 int i, pos;
 for (i = 0; i < r->nbits; i++)
  if (ck_locate(ck_side(r, WPE_CK_NOW), r->bits[i].path, &pos) >= 0) calls[pos].was_there = 1;
}

/**
 * ck_settle_empty_folders - Which folders older than the run, and not in a tool's list, were there all the time?
 * @calls: what the rules said of each name present now.
 *
 * git names files, so a folder that was empty, or had only tracked files in it, is not in the checkpoint's list.  One
 * whose bits the checkpoint noted was there.  Of the others (that walk has a bound) one that holds nothing older was
 * there, empty.  A folder nobody read counts as something older: git's list of ignored names has the empty ones too,
 * so it was not there.  A walk lists every folder, so what it says of them stands.
 *
 * What the user gets: a file the run writes into such a folder is a new file, an older file it moves there is named
 * itself, and his folder is not called moved here.
 */
static void ck_settle_empty_folders(WpeCkRecord *r, CkCall *calls)
{
 CkSide *s = ck_side(r, WPE_CK_NOW);
 const char *root = r->tool_root[WPE_CK_THEN];
 int i;
 if (!root) return;
 ck_mark_folders_there(r, calls);
 for (i = 0; i < s->n; i++) {
  const CkEntry *e = &s->e[s->order[i]];
  if (!ck_is_from_nowhere_known(&calls[i]) || (e->is_folder && e->folder == CK_F_LISTED)) continue;
  if (e->is_folder) calls[i].holds_older = 1;
  ck_mark_folders_over(r, e->path, calls);
 }
 for (i = 0; i < s->n; i++) {
  const CkEntry *e = &s->e[s->order[i]];
  if (!e->is_folder || !ck_is_from_nowhere_known(&calls[i]) || !ck_in_tool_root(root, e->path)) continue;
  if (calls[i].was_there || !calls[i].holds_older) calls[i].kind = WPE_CK_STAYED;
 }
}

/** Does the folder verdict of @e's folder say the folder moved, so it acts for the file? */
static int ck_under_moved_folder(WpeCkRecord *r, const CkEntry *e, const CkCall *calls)
{
 char par[WPE_PATH_SIZE];
 int pos;
 if (WPE_FMT_WHOLE(par, "%s", e->path) != WPE_FMT_OK) return 0;
 if (!ckrec_parent(par)) return 0;
 if (ck_locate(ck_side(r, WPE_CK_NOW), par, &pos) < 0) return 0;
 return calls[pos].kind == WPE_CK_MOVED;
}

/**
 * ck_is_own_name - Is this a name the editor made or keeps for itself?
 * @e: an entry.
 *
 * What the user gets: the editor's own files (its .git folder, its places, the trace it was
 * asked for, the files it made) are never a row and never named, whatever the run did.
 */
static int ck_is_own_name(const CkEntry *e)
{
 return e->hidden;
}

/**
 * ck_is_quiet - Is this a file git ignores that the review does not list as a row?
 * @r: the record; @e: an entry.
 *
 * What the user gets: a build rewrites ignored files by the hundred, so they are named in one
 * sentence, not listed.  A file the editor itself was told it wrote is the exception: it is an
 * ordinary row, so the user is never told a write was quiet when the editor saw it happen.
 */
static int ck_is_quiet(WpeCkRecord *r, const CkEntry *e)
{
 CkEntry *then = ck_find(r, WPE_CK_THEN, e->path);
 if (!e->ignored) return 0;
 return !(then && then->declared);
}

/** ck_quiet_push - Keep the name of a quiet file that was changed; memory running out drops it. */
static void ck_quiet_push(WpeCkRecord *r, const CkEntry *e)
{
 if (r->nquiet == r->quiet_cap) {
  int cap = r->quiet_cap ? r->quiet_cap * 2 : CK_GROW_FIRST;
  const char **nq = realloc(r->quiet, (size_t)cap * sizeof *nq);
  if (!nq) return;
  r->quiet = nq;
  r->quiet_cap = cap;
 }
 r->quiet[r->nquiet++] = e->path;
}

/**
 * ck_note_quiet - A quiet file has a verdict: keep its name when it says the file was written.
 * @c: the call made for the entry.
 */
static void ck_note_quiet(WpeCkRecord *r, const CkEntry *e, const CkCall *c)
{
 if (e->is_folder) return;
 if (c->kind == WPE_CK_CHANGED_NO_COPY || c->kind == WPE_CK_REPLACED) ck_quiet_push(r, e);
}

/** Emit the verdicts of the names present now. */
static int ck_emit_present(WpeCkRecord *r, const CkCall *calls, int *cap)
{
 CkSide *s = ck_side(r, WPE_CK_NOW);
 int i;
 for (i = 0; i < s->n; i++) {
  CkEntry *e = &s->e[s->order[i]];
  const CkCall *c = &calls[i];
  WpeCkVerdict v;
  if (ck_is_own_name(e) || !ck_seen_state(e) || c->kind == WPE_CK_STAYED) continue;
  if (ck_under_silent(r, e->path)) continue;
  if (ck_is_quiet(r, e)) { ck_note_quiet(r, e, c); continue; }
  ck_verdict_of_call(c, e, &v);
  if (c->kind == WPE_CK_MOVED && !e->is_folder) v.under_folder = ck_under_moved_folder(r, e, calls);
  if (ck_push_verdict(r, cap, &v) != 0) return -1;
 }
 return 0;
}

/**
 * ck_under_replaced_root - Is a path below a watched root that the run replaced?
 * @path: spelled.
 *
 * What the user gets: a file whose folder a link or another folder took the
 * place of is not the file the checkpoint copied, so it is never read, diffed
 * or written over, even though a file by that name is there now.  The
 * workspace folder is not judged here: the caller holds it open and its own
 * revert refuses to write or remove through a replaced one, and says why.
 */
static int ck_under_replaced_root(const WpeCkRecord *r, const char *path)
{
 int i;
 for (i = 0; i < r->nnotes[WPE_CK_NOW]; i++) {
  const WpeCkNote *n = &r->notes[WPE_CK_NOW][i];
  size_t l = strlen(n->where);
  if (n->why != WPE_CK_WHY_ROOT_REPLACED) continue;
  if (r->held_root && !strcmp(r->held_root, n->where)) continue;   /* the caller's own check refuses it */
  if (!strncmp(path, n->where, l) && path[l] == '/') return 1;
 }
 return 0;
}

/**
 * ck_held_verdict - What became of a file the checkpoint holds an image of.
 * @t: the then entry.
 *
 * Asked by name when the walk did not list it, so it does not depend on the
 * walk: gone is REMOVED, refused is NOT_READABLE_NOW, there is STAYED (the
 * caller diffs it against the image).
 */
static void ck_held_verdict(WpeCkRecord *r, const CkEntry *t, WpeCkVerdict *v)
{
 WpeSeen seen;
 ck_verdict_base(v, WPE_CK_STAYED, t);
 if (ck_under_replaced_root(r, t->path)) {
  v->kind = WPE_CK_CANNOT_SAY;
  v->why = WPE_CK_WHY_ROOT_REPLACED;
  return;
 }
 if (ck_present_now(r, t->path)) return;
 if (wpe_seen_look_name(t->path, 0, &seen) == 0) return;
 if (errno == ENOENT || errno == ENOTDIR) {
  v->kind = WPE_CK_REMOVED;
  v->folder_now = ck_folder_now(t->path);
  return;
 }
 v->kind = WPE_CK_NOT_READABLE_NOW;
 v->why = WPE_CK_WHY_REFUSED;
 wpe_read_outcome_errno(&v->read, errno);
}

/** What became of a listed name that is not present now: removed, or nobody can say. */
static void ck_gone_verdict(WpeCkRecord *r, const CkEntry *t, WpeCkVerdict *v)
{
 WpeCkWhy why = WPE_CK_WHY_NONE;
 ck_verdict_base(v, WPE_CK_REMOVED_NO_COPY, t);
 if (!ck_now_reached(r, t->path, &why)) {
  v->kind = WPE_CK_CANNOT_SAY;
  v->why = why;
  return;
 }
 if (ck_side(r, WPE_CK_NOW)->bound_noted) {
  v->kind = WPE_CK_CANNOT_SAY;
  v->why = WPE_CK_WHY_BOUND;
  return;
 }
 if (t->is_folder) v->kind = WPE_CK_REMOVED;
}

/** ck_hidden_verdict - A listed name whose object is now under a hidden name: a row for the old name. */
static void ck_hidden_verdict(const CkEntry *t, WpeCkVerdict *v)
{
 ck_verdict_base(v, WPE_CK_MOVED_HIDDEN, t);
 v->from = t->hidden_to;
}

/**
 * ck_claim_stands - Does a claim answer for this name, so the name needs no verdict of its own?
 * @r: the record; @t: the then entry another name now holds the object of.
 *
 * What the user gets: a name the checkpoint listed is never silent.  A claim
 * the identity proved (a birth time both looks carried) is the object itself
 * under a new name, and it stands whatever the review did.  A claim the
 * identity could not prove, in a review the bound cut, may be a number the
 * file system gave back to a file the run made: the review then never read far
 * enough to tell a move from a removal, so the name is answered by the rule for
 * a name that is not there now, which says CANNOT_SAY with the bound's cause.
 * A review read to its end keeps the move, which is the direction that keeps a
 * renamed file alive.
 * Return: 1 when the claim answers for the name, 0 when the name needs its own answer.
 */
static int ck_claim_stands(WpeCkRecord *r, const CkEntry *t)
{
 if (t->claimed_proven) return 1;
 return !ck_side(r, WPE_CK_NOW)->bound_noted;
}

/** How a name the editor declared a write to is answered when the walk of the review did not list it. */
typedef enum { CK_BY_NAME_NOT_HERE, CK_BY_NAME_VERDICT, CK_BY_NAME_SILENT } CkByName;

/**
 * ck_declared_by_name_applies - Is this a declared entry the review's walk does not answer for?
 * @t: a THEN entry.
 *
 * Those are a declared file nobody looked at (any place), and a declared file the checkpoint
 * listed in a place the review's walk did not reach (outside the workspace, a folder nobody
 * reads).  A name the walk lists is judged with the names present now.
 */
static int ck_declared_by_name_applies(WpeCkRecord *r, const CkEntry *t)
{
 WpeCkWhy why;
 if (!t->declared || ck_present_now(r, t->path) || ck_is_own_name(t)) return 0;
 if (t->state == CK_UNKNOWN) return 1;
 return t->state == CK_LISTED && !t->is_folder && !ck_now_reached(r, t->path, &why);
}

/**
 * ck_judge_by_name_present - J4, the name is there: what the one look says of it.
 * @t: the declared entry; @fresh: the look taken now.
 * Return: the kind the declared write gives, STAYED for nothing to say.
 *
 * A file the checkpoint listed is compared with that look as in the walk (J1), another object
 * under the name is REPLACED; a file nobody looked at is compared with the look taken at the write.
 */
static WpeCkVerdictKind ck_judge_by_name_present(const CkEntry *t, const WpeSeen *fresh)
{
 if (t->state == CK_UNKNOWN) return ck_judge_declared_present(t, fresh);
 if (wpe_seen_judge(&t->seen, fresh) == WPE_SEEN_OTHER) return WPE_CK_REPLACED;
 if (wpe_seen_judge_untouched(&t->seen, fresh) == WPE_SEEN_SAME) return WPE_CK_STAYED;
 return WPE_CK_CHANGED_NO_COPY;
}

/**
 * ck_judge_by_name_gone - J4, the name is not there: what became of a declared write's file.
 * @t: the declared entry.
 * Return: REMOVED_NO_COPY, or STAYED when the name was absent at the write and still is.
 */
static WpeCkVerdictKind ck_judge_by_name_gone(const CkEntry *t)
{
 if (t->state == CK_UNKNOWN && t->declared_absent) return WPE_CK_STAYED;
 return WPE_CK_REMOVED_NO_COPY;
}

/**
 * ck_declared_by_name - J4: the verdict of a declared file that the review's walk does not list.
 * @t: a THEN entry; @v: receives the verdict.
 * Return: VERDICT with @v filled, SILENT for nothing to say, NOT_HERE when the entry is not one.
 *
 * What the user gets: a file the assistant wrote outside the workspace, or in a place nobody
 * reads, is answered by one look at its name: changed, removed, or a path nobody can say
 * anything about (its look failed for a reason other than "not there").
 */
static CkByName ck_declared_by_name(WpeCkRecord *r, const CkEntry *t, WpeCkVerdict *v)
{
 WpeSeen fresh;
 WpeCkVerdictKind kind;
 if (!ck_declared_by_name_applies(r, t)) return CK_BY_NAME_NOT_HERE;
 ck_verdict_base(v, WPE_CK_CANNOT_SAY, t);
 v->why = WPE_CK_WHY_NOT_LISTED;
 v->image = WPE_CK_NO_IMAGE;
 if (wpe_seen_look_name(t->path, 0, &fresh) == 0) {
  kind = ck_judge_by_name_present(t, &fresh);
 } else if (errno == ENOENT || errno == ENOTDIR) {
  kind = ck_judge_by_name_gone(t);
 } else {
  return CK_BY_NAME_VERDICT;
 }
 if (kind == WPE_CK_STAYED) return CK_BY_NAME_SILENT;
 v->kind = kind;
 v->why = WPE_CK_WHY_NONE;
 v->is_folder = 0;
 if (kind == WPE_CK_REPLACED) v->object = WPE_CK_CANNOT_SAY;
 return CK_BY_NAME_VERDICT;
}

/** Emit what became of the names the checkpoint knew that are not present now. */
static int ck_emit_then_names(WpeCkRecord *r, int *cap)
{
 CkSide *s = ck_side(r, WPE_CK_THEN);
 int i;
 for (i = 0; i < s->n; i++) {
  CkEntry *t = &s->e[s->order[i]];
  WpeCkVerdict v;
  CkByName by_name;
  if (ck_under_silent(r, t->path)) continue;
  by_name = ck_declared_by_name(r, t, &v);
  if (by_name == CK_BY_NAME_SILENT) continue;
  if (by_name == CK_BY_NAME_VERDICT) {
   if (ck_push_verdict(r, cap, &v) != 0) return -1;
   continue;
  }
  if (!ck_seen_state(t)) continue;
  if (t->state == CK_HELD) ck_held_verdict(r, t, &v);
  else if (ck_is_own_name(t) || ck_is_quiet(r, t) || ck_present_now(r, t->path)) continue;
  else if (t->claimed && t->claimed_visible && ck_claim_stands(r, t)) continue;
  else if (t->claimed && !t->claimed_visible) ck_hidden_verdict(t, &v);
  else ck_gone_verdict(r, t, &v);
  if (ck_push_verdict(r, cap, &v) != 0) return -1;
 }
 return 0;
}

/** ck_verdict_cmp - Order verdicts by path, so the review lists them the same way on every system. */
static int ck_verdict_cmp(const void *a, const void *b)
{
 return strcmp(((const WpeCkVerdict *)a)->path, ((const WpeCkVerdict *)b)->path);
}

/**
 * wpe_ckrec_judge_all - Judge every path the two moments know.
 * @r: the record; @v: receives the verdicts, sorted by path.
 * Return: how many verdicts.
 *
 * What the user gets: one answer per path, from the object and from how far
 * each side read, in the same order on every system.  A name the checkpoint
 * held an image of is always answered, so a removed or unreadable file is a
 * row and not a silence.
 */
int wpe_ckrec_judge_all(WpeCkRecord *r, const WpeCkVerdict **v)
{
 CkSide *now = ck_side(r, WPE_CK_NOW), *then = ck_side(r, WPE_CK_THEN);
 CkCall *calls;
 int cap = 0, i;
 if (r->judged) { *v = r->v; return r->nv; }
 ck_drop_verdicts(r);
 for (i = 0; i < then->n; i++) {
  then->e[i].claimed = 0;
  then->e[i].claimed_visible = 0;
  then->e[i].claimed_proven = 0;
  then->e[i].hidden_to = NULL;
 }
 calls = calloc((size_t)now->n + 1, sizeof *calls);
 if (!calls) { *v = NULL; return 0; }
 ck_judge_now_names(r, calls);
 ck_settle_empty_folders(r, calls);
 free(r->objects);
 r->objects = NULL;
 if (ck_emit_present(r, calls, &cap) != 0 || ck_emit_then_names(r, &cap) != 0) {
  free(calls);
  ck_drop_verdicts(r);
  *v = NULL;
  return 0;
 }
 free(calls);
 if (r->nv > 1) qsort(r->v, (size_t)r->nv, sizeof *r->v, ck_verdict_cmp);
 r->judged = 1;
 *v = r->v;
 return r->nv;
}

/** wpe_ckrec_verdict_of - The verdict of one path, from the last judge. */
int wpe_ckrec_verdict_of(WpeCkRecord *r, const char *path, WpeCkVerdict *v)
{
 const WpeCkVerdict *all;
 char p[WPE_PATH_SIZE];
 int n, lo, hi;
 if (ckrec_spell(path, p, sizeof p) != 0) return 0;
 n = wpe_ckrec_judge_all(r, &all);
 lo = 0; hi = n - 1;
 while (lo <= hi) {
  int mid = (lo + hi) / 2, c = strcmp(p, all[mid].path);
  if (c == 0) { *v = all[mid]; return 1; }
  if (c < 0) hi = mid - 1; else lo = mid + 1;
 }
 return 0;
}

/**
 * ck_is_the_last_of_his - Is the one name left an older file's, whose other name went?
 * @looked: the look after the run; @fresh: the look just made.
 *
 * What the user gets: a file that was linked in from outside stays when its other name is cleared away, for then the
 * name in the project is all there is of it.  A birth only the kernel sets says by itself that the file is older than
 * the run.  One its owner can move says so where the look after the run still saw the other name, so two names the
 * run made itself both go as before.
 */
static int ck_is_the_last_of_his(const WpeCkRecord *r, const WpeSeen *looked, const WpeSeen *fresh)
{
 if (ck_has_more_names(fresh, 1)) return 0;
 if (wpe_seen_made_before(fresh, &r->began)) return 1;
 return ck_has_more_names(looked, 1) && wpe_seen_birth_lies_before(fresh, &r->began);
}

/**
 * ckrec_may_remove - The one judgement behind both questions of removal.
 * @dirfd/@leaf: the open folder and name to look at, or -1 and NULL to look at @path by name.
 */
static int ckrec_may_remove(WpeCkRecord *r, const char *path, WpeCkVerdict *v, int dirfd, const char *leaf)
{
 char p[WPE_PATH_SIZE];
 CkEntry *now;
 WpeSeen fresh;
 int looked;
 if (ckrec_spell(path, p, sizeof p) != 0) return 0;
 if (!wpe_ckrec_verdict_of(r, p, v)) return 0;
 if (v->kind != WPE_CK_CREATED || v->is_folder) return 0;
 now = ck_find(r, WPE_CK_NOW, p);
 if (!now) return 0;
 if (leaf) looked = wpe_seen_look_at(dirfd, leaf, 0, &fresh);
 else looked = wpe_seen_look_name(p, 0, &fresh);
 if (looked != 0) return 0;
 if (ck_is_the_last_of_his(r, &now->seen, &fresh)) return 0;
 return wpe_seen_judge(&now->seen, &fresh) == WPE_SEEN_SAME;
}

int wpe_ckrec_is_older_than_run(const WpeCkRecord *r, const WpeSeen *look)
{
 return wpe_seen_made_before(look, &r->began);
}

int wpe_ckrec_birth_before_run(const WpeCkRecord *r, const WpeSeen *look)
{
 return wpe_seen_birth_lies_before(look, &r->began);
}

int wpe_ckrec_text_before_run(const WpeCkRecord *r, const WpeSeen *look)
{
 return wpe_seen_text_lies_before(look, &r->began);
}

/** wpe_ckrec_written_in_run - Was the object of this look changed after the run began (we_ai_ckrec.h)? */
int wpe_ckrec_written_in_run(const WpeCkRecord *r, const WpeSeen *look)
{
 return wpe_seen_known(look) && !wpe_seen_changed_no_later(look, &r->began);
}

int wpe_ckrec_is_linked_in(WpeCkRecord *r, const char *path)
{
 WpeCkVerdict v;
 CkEntry *now;
 if (!wpe_ckrec_verdict_of(r, path, &v) || v.kind != WPE_CK_CREATED) return 0;
 now = ck_find(r, WPE_CK_NOW, v.path);
 return now && wpe_seen_made_before(&now->seen, &r->began);
}

/**
 * wpe_ckrec_may_remove - May a revert take this name away?
 * @path: the file; @v: receives its verdict.
 *
 * What the user gets: a file is taken away only when the record proved the run
 * made it, and a fresh look at the name still finds the object the review
 * judged.  A file that was there, moved, linked, replaced, or that nobody
 * can say anything about stays.  "Not in the before list" is not a verdict.
 * Return: 1 when it may be taken away.
 */
int wpe_ckrec_may_remove(WpeCkRecord *r, const char *path, WpeCkVerdict *v)
{
 return ckrec_may_remove(r, path, v, -1, NULL);
}

/**
 * wpe_ckrec_may_remove_at - May a revert take away this name, looked at in an open folder?
 * @path: the file; @dirfd: its folder, open (opened below the workspace without following a
 * link); @leaf: its name there; @v: receives its verdict.
 *
 * What the user gets: as wpe_ckrec_may_remove, but the fresh look is made in the folder the revert
 * opened, so a folder swapped for a link since is not the place that was judged.
 * Return: 1 when it may be taken away.
 */
int wpe_ckrec_may_remove_at(WpeCkRecord *r, const char *path, int dirfd, const char *leaf, WpeCkVerdict *v)
{
 return ckrec_may_remove(r, path, v, dirfd, leaf);
}

/** wpe_ckrec_name_taken - See we_ai_ckrec.h. */
void wpe_ckrec_name_taken(WpeCkRecord *r, const WpeSeen *before, int held)
{
 CkSide *s;
 int i;
 if (!r || !ck_has_more_names(before, 1)) return;
 s = ck_side(r, WPE_CK_NOW);
 for (i = 0; i < s->n; i++) {
  CkEntry *e = &s->e[i];
  WpeSeen after;
  if (e->is_folder || wpe_seen_judge_untouched(&e->seen, before) != WPE_SEEN_SAME) continue;
  if (wpe_seen_look_name(e->path, 0, &after) != 0 || !wpe_seen_only_lost_a_name(&e->seen, before, &after, held))
   continue;
  e->seen = after;
 }
}

/**
 * wpe_ckrec_then_mode - The permission bits the checkpoint saw on a folder or file.
 * @path: the name; @mode: receives the bits (the permission and special bits only).
 *
 * What the user gets: a folder a revert makes again gets the bits it had.
 * Return: 1 when the checkpoint saw the name and knew its bits.
 */
int wpe_ckrec_then_mode(WpeCkRecord *r, const char *path, mode_t *mode)
{
 char p[WPE_PATH_SIZE];
 CkEntry *t;
 int i;
 if (ck_spell_at(r, WPE_CK_NOW, path, p, sizeof p) != 0) return 0;
 i = ck_bits_find(r, p);
 if (i >= 0) { *mode = r->bits[i].bits; return 1; }
 t = ck_find(r, WPE_CK_THEN, p);
 if (!t || !wpe_seen_known(&t->seen)) return 0;
 *mode = wpe_seen_mode(&t->seen) & 07777;
 return 1;
}

/** wpe_ckrec_folder_then - See we_ai_ckrec.h. */
int wpe_ckrec_folder_then(WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE];

 return ck_spell_at(r, WPE_CK_NOW, path, p, sizeof p) == 0 && ck_bits_find(r, p) >= 0;
}

/** wpe_ckrec_link_then - See we_ai_ckrec.h. */
const char *wpe_ckrec_link_then(WpeCkRecord *r, const char *path)
{
 char p[WPE_PATH_SIZE];
 CkEntry *t;
 if (ckrec_spell(path, p, sizeof p) != 0) return NULL;
 t = ck_find(r, WPE_CK_THEN, p);
 if (!t || t->state != CK_LISTED || t->hidden || ck_under_replaced_root(r, p)) return NULL;
 return t->leads_to;
}

/** wpe_ckrec_may_restore - May a revert put a copy back at this name?  Gives the image's number. */
int wpe_ckrec_may_restore(WpeCkRecord *r, const char *path, int *image)
{
 char p[WPE_PATH_SIZE];
 CkEntry *t;
 if (ckrec_spell(path, p, sizeof p) != 0) return 0;
 t = ck_find(r, WPE_CK_THEN, p);
 if (!t || t->state != CK_HELD || ck_under_replaced_root(r, p)) return 0;
 *image = t->image;
 return 1;
}

/**
 * wpe_ckrec_unseen - How many places the review could not see.
 * Return: the notes of both moments and the paths nobody can say anything
 * about.  Zero is the only value that lets the review say it saw everything.
 */
int wpe_ckrec_unseen(WpeCkRecord *r)
{
 const WpeCkVerdict *all;
 if (wpe_ckrec_judge_all(r, &all) < 0) return 0;
 return r->nnotes[WPE_CK_THEN] + r->nnotes[WPE_CK_NOW] + r->unsaid;
}

/** Is this a name git ignores: a listed file, or a folder the tool listed whole and nobody read? */
static int ck_is_ignored_name(const CkEntry *e)
{
 return e->ignored || (e->is_folder && e->folder == CK_F_UNREAD);
}

/**
 * wpe_ckrec_ignored_made - The names git ignores that are there now and were not at the checkpoint.
 * @r: the record; @names: receives an array of the names, owned by the record, valid until the
 * next fill (the caller frees the array itself, never the names); NULL when there are none.
 * Return: how many, or -1 when memory ran out.
 *
 * What the user gets: a log or a build folder the run made and the review lists nowhere (git
 * ignores it) can still be named, so its absence from the rows is never taken for "the run
 * made nothing else".  An ignored file that already existed is not named: its bytes are not
 * kept, so a change to it cannot be told.
 */
int wpe_ckrec_ignored_made(WpeCkRecord *r, const char ***names)
{
 CkSide *s = ck_side(r, WPE_CK_NOW);
 const char **list = NULL;
 int i, n = 0;

 *names = NULL;
 list = malloc((size_t)(s->n ? s->n : 1) * sizeof *list);
 if (!list) return -1;
 for (i = 0; i < s->n; i++) {
  const CkEntry *e = &s->e[s->order[i]];

  if (!ck_is_ignored_name(e) || e->hidden || !ck_seen_state(e) || ck_then_knows(r, e->path)) continue;
  list[n++] = e->path;
 }
 if (n == 0) {
  free(list);
  return 0;
 }
 *names = list;
 return n;
}

/**
 * wpe_ckrec_quiet_changed - The files git ignores that the run changed, which the review does not list.
 * @r: the record; @names: receives an array of the names, owned by the caller (free the array,
 * never the names), valid until the next fill; NULL when there are none.
 * Return: how many, or -1 when memory ran out.
 *
 * What the user gets: a log, a cache or a local setting that a command rewrote in place, and that
 * git ignores, is named in one sentence, so a review with no rows is never read as "the run changed
 * nothing".  A file the editor itself was told it wrote is a row instead, and the editor's own
 * names are never here.  Paths another owner already puts in a row are that caller's to leave out.
 */
int wpe_ckrec_quiet_changed(WpeCkRecord *r, const char ***names)
{
 const WpeCkVerdict *all;
 const char **list;
 *names = NULL;
 if (wpe_ckrec_judge_all(r, &all) < 0) return 0;
 if (r->nquiet == 0) return 0;
 list = malloc((size_t)r->nquiet * sizeof *list);
 if (!list) return -1;
 memcpy(list, r->quiet, (size_t)r->nquiet * sizeof *list);
 *names = list;
 return r->nquiet;
}

/** ckrec_by_image - qsort order of pointers to entries: the before image's number. */
static int ckrec_by_image(const void *a, const void *b)
{
 const CkEntry *x = *(CkEntry *const *)a, *y = *(CkEntry *const *)b;

 return (x->image > y->image) - (x->image < y->image);
}

static int ck_names_of(WpeCkRecord *r, char ***names, CkState state);

/**
 * wpe_ckrec_held_names - The files the checkpoint holds a before image of, in the order of the images.
 * @names: receives the malloc'd list (each name malloc'd too; the caller frees them); NULL when there is none.
 * Return: how many, 0 for none, -1 when memory is short.
 *
 * What the user gets: the one record names each file once, whichever way its name was spelled, so the list
 * the checkpoint's folder keeps (what a drop of it would take the copies of) never counts a file twice.
 */
int wpe_ckrec_held_names(WpeCkRecord *r, char ***names)
{
 return ck_names_of(r, names, CK_HELD);
}

/** wpe_ckrec_link_names - See we_ai_ckrec.h. */
int wpe_ckrec_link_names(WpeCkRecord *r, char ***names)
{
 return ck_names_of(r, names, CK_LISTED);
}

/** ck_names_of - The names of the entries with an image (@state CK_HELD), or of the links alone (CK_LISTED).  Return: as wpe_ckrec_held_names. */
static int ck_names_of(WpeCkRecord *r, char ***names, CkState state)
{
 CkSide *s = &r->side[WPE_CK_THEN];
 CkEntry **held;
 char **list;
 int i, n = 0;

 *names = NULL;
 held = malloc((size_t)(s->n > 0 ? s->n : 1) * sizeof *held);
 if (!held) return -1;
 for (i = 0; i < s->n; i++)
  if (s->e[i].state == state && (state == CK_HELD || s->e[i].leads_to) && !s->e[i].hidden && !s->e[i].is_folder && s->e[i].path) held[n++] = &s->e[i];
 if (n == 0) { free(held); return 0; }
 qsort(held, (size_t)n, sizeof *held, ckrec_by_image);
 list = calloc((size_t)n, sizeof *list);
 if (!list) { free(held); return -1; }
 for (i = 0; i < n; i++) {
  list[i] = strdup(held[i]->path);
  if (!list[i]) {
   while (i-- > 0) free(list[i]);
   free(list);
   free(held);
   return -1;
  }
 }
 free(held);
 *names = list;
 return n;
}

/**
 * wpe_ckrec_whole - Did the review see everything?
 * Return: 1 only when no place was left unseen: the one condition for saying
 * "ALL changes reverted" or "no files changed".
 */
int wpe_ckrec_whole(WpeCkRecord *r)
{
 return wpe_ckrec_unseen(r) == 0;
}

/** wpe_ckrec_verdict_kept - See we_ai_ckrec.h. */
WpeCkVerdict wpe_ckrec_verdict_kept(WpeCkVerdictKind kind, const char *path, int image)
{
 WpeCkVerdict v;

 memset(&v, 0, sizeof v);
 v.kind = kind;
 v.path = path;
 v.image = image;
 return v;
}

/**
 * wpe_ckrec_kind_is_kept - Is this a kind of verdict that r leaves where the run put it?
 * @kind: a verdict's kind.
 *
 * What the user gets: a file the run moved, linked, replaced or removed with no
 * copy to put back is kept and said, never overwritten or taken away by a
 * guess.  The review counts these separately from files it could not put back.
 */
int wpe_ckrec_kind_is_kept(WpeCkVerdictKind kind)
{
 switch (kind) {
 case WPE_CK_MOVED: case WPE_CK_MOVED_HIDDEN: case WPE_CK_LINKED: case WPE_CK_MAYBE_COPY:
 case WPE_CK_REPLACED: case WPE_CK_REMOVED_NO_COPY: case WPE_CK_CHANGED_NO_COPY:
 case WPE_CK_CHANGED_SINCE: case WPE_CK_DOUBT: case WPE_CK_MISSING: case WPE_CK_BITS_DOUBT:
 case WPE_CK_SAVED_BY_YOU:
  return 1;
 case WPE_CK_STAYED: case WPE_CK_CREATED: case WPE_CK_REMOVED: case WPE_CK_NOT_READABLE_NOW:
 case WPE_CK_CANNOT_SAY: case WPE_CK_BITS:
  return 0;
 }
 return 0;
}

/** wpe_ckrec_kind_asks - Does the file-by-file review ask about it though r leaves it? (we_ai_ckrec.h) */
int wpe_ckrec_kind_asks(WpeCkVerdictKind kind)
{
 return kind == WPE_CK_DOUBT || kind == WPE_CK_MISSING || kind == WPE_CK_BITS_DOUBT;
}

/**
 * wpe_ckrec_notes - The places one side could not reach.
 * @side: the moment; @notes: receives the record's own list.
 * Return: how many.  The notes are the only way to read what was left unseen,
 * so nothing a fill could not do can be thrown away by its caller.
 */
/**
 * wpe_ckrec_kind_is_gone - Is the path of a verdict of this kind not there now?
 * @kind: a verdict's kind.
 *
 * What the user gets: a row about a file that is gone (removed, or moved to a
 * hidden name) is in Messages but never in the list Alt-T steps, so a jump
 * does not open an empty window under the old name.
 */
int wpe_ckrec_kind_is_gone(WpeCkVerdictKind kind)
{
 switch (kind) {
 case WPE_CK_REMOVED: case WPE_CK_REMOVED_NO_COPY: case WPE_CK_MOVED_HIDDEN: case WPE_CK_MISSING:
  return 1;
 case WPE_CK_STAYED: case WPE_CK_CREATED: case WPE_CK_MOVED: case WPE_CK_LINKED:
 case WPE_CK_MAYBE_COPY: case WPE_CK_REPLACED: case WPE_CK_CHANGED_NO_COPY:
 case WPE_CK_NOT_READABLE_NOW: case WPE_CK_CANNOT_SAY: case WPE_CK_CHANGED_SINCE: case WPE_CK_DOUBT:
 case WPE_CK_BITS: case WPE_CK_BITS_DOUBT: case WPE_CK_SAVED_BY_YOU:
  return 0;
 }
 return 0;
}

int wpe_ckrec_notes(const WpeCkRecord *r, WpeCkSide side, const WpeCkNote **notes)
{
 *notes = r->notes[side];
 return r->nnotes[side];
}

/* ---- a held file as it is now ---------------------------------------------- */

/** The then entry that holds image number @image. */
static CkEntry *ck_find_image(WpeCkRecord *r, int image)
{
 CkSide *s = ck_side(r, WPE_CK_THEN);
 int i;
 for (i = 0; i < s->n; i++)
  if (s->e[i].state == CK_HELD && s->e[i].image == image) return &s->e[i];
 return NULL;
}

/** A held file that could not be read: gone, or refused. */
static void ck_now_failed(const CkEntry *t, const WpeReadOutcome *o, WpeCkVerdict *v)
{
 ck_verdict_base(v, WPE_CK_NOT_READABLE_NOW, t);
 v->why = WPE_CK_WHY_REFUSED;
 v->read = *o;
 if (wpe_read_outcome_missing(o) || (o->why == WPE_READ_REFUSED_BY_SYSTEM && o->err == ENOTDIR)) {
  v->kind = WPE_CK_REMOVED;
  v->why = WPE_CK_WHY_NONE;
  v->folder_now = ck_folder_now(t->path);
 }
}

/**
 * wpe_ckrec_now_text - A file the checkpoint holds an image of, as it is now.
 * @image: the image's number; @len: receives the byte count; @v: receives the verdict.
 * Return: the bytes, or NULL with @v saying removed or not readable.
 *
 * The one reader of "now" for such a file, so a file the run removed or made
 * unreadable is told as that and never as "unchanged".
 */
char *wpe_ckrec_now_text(WpeCkRecord *r, int image, size_t *len, WpeCkVerdict *v)
{
 CkEntry *t = ck_find_image(r, image);
 WpeSeen named;
 WpeReadAsk ask;
 WpeReadOutcome o;
 char *text;
 *len = 0;
 if (!t) {
  memset(v, 0, sizeof *v);
  v->kind = WPE_CK_CANNOT_SAY;
  v->image = image;
  return NULL;
 }
 if (ck_under_replaced_root(r, t->path)) {
  ck_verdict_base(v, WPE_CK_CANNOT_SAY, t);
  v->why = WPE_CK_WHY_ROOT_REPLACED;
  return NULL;
 }
 if (wpe_seen_look_name(t->path, 0, &named) != 0) {
  wpe_read_outcome_errno(&o, errno);
  ck_now_failed(t, &o, v);
  return NULL;
 }
 ask = WPE_READ_ASK_JUDGED(CK_READ_WHAT, CK_TEXT_MAX, WPE_READ_CUT, &named);
 text = wpe_read_text(t->path, &ask, len, &o);
 if (!text) { ck_now_failed(t, &o, v); return NULL; }
 ck_verdict_base(v, WPE_CK_STAYED, t);
 return text;
}

/* ---- the words ------------------------------------------------------------- */

/**
 * wpe_ckrec_row_text - The short words after "path:line:" in the Messages window for a verdict.
 * @v: the verdict.
 * Return: the text, NULL for a verdict that has no row.  Short enough for the
 * 38 columns the docked pane leaves.
 */
const char *wpe_ckrec_row_text(const WpeCkVerdict *v)
{
 switch (v->kind) {
 case WPE_CK_STAYED:           return v->was_link ? WPE_CK_ROW_LINK : NULL;
 case WPE_CK_CREATED:          return "[AI] new file";
 case WPE_CK_REMOVED:          return "[AI] removed";
 case WPE_CK_REMOVED_NO_COPY:  return "[AI] removed, no copy";
 case WPE_CK_MOVED:            return "[AI] moved here";
 case WPE_CK_MOVED_HIDDEN:     return "[AI] now hidden";
 case WPE_CK_LINKED:           return "[AI] second name";
 case WPE_CK_MAYBE_COPY:       return "[AI] new, kept";
 case WPE_CK_REPLACED:         return "[AI] replaced, no copy";
 case WPE_CK_CHANGED_NO_COPY:  return "[AI] changed, no copy";
 case WPE_CK_NOT_READABLE_NOW: return "[AI] not readable now";
 case WPE_CK_CANNOT_SAY:       return NULL;
 case WPE_CK_CHANGED_SINCE:    return "[AI] changed since";
 case WPE_CK_DOUBT:            return "[AI] by it or by you";
 case WPE_CK_MISSING:          return "[AI] missing";
 case WPE_CK_BITS: case WPE_CK_BITS_DOUBT: return "[AI] mode changed";      /* its row says which (wpe_ckrec_bits_row) */
 case WPE_CK_SAVED_BY_YOU:     return "[AI] saved by you";
 }
 return NULL;
}

/** The cause of a path nobody can say anything about, in words. */
static const char *ck_why_words(WpeCkWhy why)
{
 switch (why) {
 case WPE_CK_WHY_NONE:          return "it was not reached";
 case WPE_CK_WHY_REFUSED:       return "its folder could not be read";
 case WPE_CK_WHY_BOUND:         return "the walk stopped before it";
 case WPE_CK_WHY_NOT_LISTED:    return "nobody reads that place";
 case WPE_CK_WHY_ROOT_REPLACED: return "the workspace folder was replaced";
 case WPE_CK_WHY_TOOL:          return "git could not list it";
 case WPE_CK_WHY_IMAGE_LOST:    return "its copy cannot be read";
 case WPE_CK_WHY_LATE_COPY:     return "it was copied at the first write";
 case WPE_CK_WHY_SANDBOX:       return "the sandbox that holds git could not be started";
 case WPE_CK_WHY_STOPPED:       return "you stopped the review";
 case WPE_CK_WHY_BITS:          return "not all permission bits were looked at";
 }
 return "it was not reached";
}

/**
 * ck_say - Write one sentence of the review into the caller's room.
 * @out/@n: the room; @fmt: the sentence.
 * Return: the bytes written, 0 when nothing could be said.
 *
 * What the user gets: a path or a reason too long for the pane's line is cut
 * where a character ends and ends in "...", so a sentence never shows half a
 * letter and never runs past its room.
 */
static int ck_say(char *out, size_t n, const char *fmt, ...) WPE_FMT_PRINTF(3, 4);
static int ck_say(char *out, size_t n, const char *fmt, ...)
{
 va_list ap;
 int said;
 if (n == 0) return 0;
 va_start(ap, fmt);
 said = wpe_fmt_vshown(out, n, fmt, ap);
 va_end(ap);
 if (said == WPE_FMT_FAILED) out[0] = '\0';
 return (int)strlen(out);
}

/** ck_sentence_removed - The pane sentence for a removed file, never promising a copy back where its folder is gone. */
static int ck_sentence_removed(char *out, size_t n, const WpeCkVerdict *v)
{
 switch (v->folder_now) {
 case WPE_CK_FOLDER_THERE:
  return ck_say(out, n,"removed by the run: %s. r puts it back.", v->path);
 case WPE_CK_FOLDER_GONE:
  return ck_say(out, n,"removed by the run: %s, and its folder is gone too. r cannot put it back.",
                  v->path);
 case WPE_CK_FOLDER_IS_A_FILE:
  return ck_say(out, n,"removed by the run: %s, and its folder is now a file. r cannot put it back.",
                  v->path);
 }
 return 0;
}

/** ck_sentence_unreadable - The pane sentence for a held file that cannot be read now, with the system's reason. */
static int ck_sentence_unreadable(char *out, size_t n, const WpeCkVerdict *v)
{
 char reason[WPE_PATH_MSG_MAX];
 (void)wpe_read_reason(reason, sizeof reason, &v->read);
 return ck_say(out, n,"cannot be read now: %s: %s. Whether the run changed it is not known. "
                 "r puts the checkpoint's copy back.", v->path, reason);
}

/**
 * ck_sentence_replaced - The pane sentence for a name another object took, naming where that object came from.
 *
 * What the user gets: when a file or folder the checkpoint listed was moved
 * over a name that already held another, the sentence names the old name, so
 * no name the checkpoint listed goes unmentioned.  The row text has no room
 * for a path, and MOVED does not name its source there either.
 */
static int ck_sentence_replaced(char *out, size_t n, const WpeCkVerdict *v)
{
 if (!v->from && (v->is_folder || v->object == WPE_CK_MOVED))
  return ck_say(out, n,"%s was replaced by something older than the run, which the run moved here, and the "
                  "checkpoint holds no copy of the old one. r leaves it.", v->path);
 if (v->is_folder)
  return ck_say(out, n,"%s, a folder, was replaced by the folder %s, which the run moved here. "
                  "r leaves it.", v->path, v->from);
 switch (v->object) {
 case WPE_CK_MOVED:
  return ck_say(out, n,"%s was replaced by %s, which the run moved here, and the checkpoint holds "
                  "no copy of the old one. r leaves it.", v->path, v->from);
 case WPE_CK_LINKED:
  return ck_say(out, n,"%s was replaced by a second name of %s, added by the run, and the "
                  "checkpoint holds no copy of the old one. r leaves it.", v->path, v->from);
 case WPE_CK_STAYED: case WPE_CK_CREATED: case WPE_CK_REMOVED: case WPE_CK_REMOVED_NO_COPY:
 case WPE_CK_MOVED_HIDDEN: case WPE_CK_MAYBE_COPY: case WPE_CK_REPLACED:
 case WPE_CK_CHANGED_NO_COPY: case WPE_CK_NOT_READABLE_NOW: case WPE_CK_CANNOT_SAY:
 case WPE_CK_CHANGED_SINCE: case WPE_CK_DOUBT: case WPE_CK_MISSING: case WPE_CK_BITS: case WPE_CK_BITS_DOUBT:
 case WPE_CK_SAVED_BY_YOU:
  break;
 }
 return ck_say(out, n,"%s was replaced by another file, and the checkpoint holds no copy of the "
                 "old one. r leaves it.", v->path);
}

/**
 * ck_verdict_has_no_sentence - Does this verdict need no sentence in the pane?
 *
 * A folder's verdict says nothing in the pane except a move, and a replaced
 * folder whose old name is known: that old name was listed, so it is named.
 */
static int ck_verdict_has_no_sentence(const WpeCkVerdict *v)
{
 if (!v->is_folder)
  return 0;
 if (v->kind == WPE_CK_MOVED)
  return 0;
 if (v->kind == WPE_CK_REPLACED && v->from != NULL)
  return 0;
 return 1;
}

/**
 * wpe_ckrec_sentence - The sentence the pane says for one verdict.
 * @out/@n: the buffer; @v: the verdict.
 * Return: the bytes written (cut with "..." when the room is short); 0 for a
 * verdict that needs no sentence.
 */
int wpe_ckrec_sentence(char *out, size_t n, const WpeCkVerdict *v)
{
 const char *from = v->from ? v->from : "";
 if (ck_verdict_has_no_sentence(v)) {
  if (n) out[0] = '\0';
  return 0;
 }
 switch (v->kind) {
 case WPE_CK_STAYED:  case WPE_CK_CREATED:
  if (n) out[0] = '\0';
  return 0;
 case WPE_CK_REMOVED:          return ck_sentence_removed(out, n, v);
 case WPE_CK_REMOVED_NO_COPY:
  return ck_say(out, n,"removed by the run: %s. The checkpoint holds no copy of it, so r cannot "
                  "put it back.", v->path);
 case WPE_CK_MOVED:
  if (!v->from)
   return ck_say(out, n,"moved here by the run: %s. It is older than the run and came from a place the checkpoint "
                   "did not look at. r leaves it where it is.", v->path);
  return ck_say(out, n,"moved by the run: %s is now %s. r leaves it where it is.", from, v->path);
 case WPE_CK_MOVED_HIDDEN:
  return ck_say(out, n,"moved by the run: %s is now %s, a hidden name the review does not list. "
                  "r leaves it where it is.", v->path, from);
 case WPE_CK_LINKED:
  return ck_say(out, n,"%s is a second name of %s, added by the run. r leaves it.", v->path, from);
 case WPE_CK_MAYBE_COPY:
  if (v->number_came_back)
   return ck_say(out, n,"%s is new, or it is %s, renamed and changed by the run: this file system does not tell "
                   "which. r keeps it.", v->path, from);
  return ck_say(out, n,"%s is new, and it is as large as %s, which the run removed and the "
                  "checkpoint holds no copy of. r keeps it.", v->path, from);
 case WPE_CK_REPLACED:        return ck_sentence_replaced(out, n, v);
 case WPE_CK_CHANGED_NO_COPY:
  return ck_say(out, n,"changed during the run: %s. The checkpoint holds no copy of it, so r cannot "
                  "put it back.", v->path);
 case WPE_CK_NOT_READABLE_NOW: return ck_sentence_unreadable(out, n, v);
 case WPE_CK_CHANGED_SINCE:
  return ck_say(out, n,"%s is not as the run left it: it was changed since. r leaves it.", v->path);
 case WPE_CK_SAVED_BY_YOU:
  return ck_say(out, n,"%s was changed during the run and saved by you. r leaves it as you saved it.", v->path);
 case WPE_CK_DOUBT:
  return ck_say(out, n,"%s was changed by the run or by you: nothing shows which. r leaves it, f asks.", v->path);
 case WPE_CK_MISSING:
  return ck_say(out, n,"%s is missing: removed by the run or by you. r leaves it so, f asks.", v->path);
 case WPE_CK_BITS:
  return ck_say(out, n,"the permission bits of %s were changed. r puts them back.", v->path);
 case WPE_CK_BITS_DOUBT:
  return ck_say(out, n,"the permission bits of %s were changed by the run or by you: the editor ended in the middle "
                  "of the run. r leaves them, f asks.", v->path);
 case WPE_CK_CANNOT_SAY:
  if (!ck_unsaid_without_note(v)) {      /* the folder's note says it once for every path in it */
   if (n) out[0] = '\0';
   return 0;
  }
  return ck_say(out, n,"cannot say what the run did to %s: %s.", v->path, ck_why_words(v->why));
 }
 return 0;
}

/**
 * wpe_ckrec_note_sentence - The sentence the pane says for one place that was not reached.
 * @out/@n: the buffer; @note: the note.
 * Return: the bytes written (cut with "..." when the room is short).
 */
int wpe_ckrec_note_sentence(char *out, size_t n, const WpeCkNote *note)
{
 int then = note->side == WPE_CK_THEN;
 switch (note->why) {
 case WPE_CK_WHY_NONE:
  break;
 case WPE_CK_WHY_REFUSED:
  if (then)
   return ck_say(out, n,"not watched: %s: %s. What the run makes or removes in it is not listed, "
                   "and r keeps it.", note->where, note->reason);
  return ck_say(out, n,"not seen after the run: %s: %s. What the run made or removed in it is not "
                  "listed, and r keeps it.", note->where, note->reason);
 case WPE_CK_WHY_BOUND:
  if (then)
   return ck_say(out, n,"the snapshot watches %d files under %s; a file the run creates beyond "
                   "them is unseen", note->count, note->where);
  return ck_say(out, n,"the review saw %d new files under %s and stopped; more new files are not "
                  "listed, and r keeps them", note->count, note->where);
 case WPE_CK_WHY_NOT_LISTED:
  return ck_say(out, n,"not read: %s. What the run did in it is not listed, and r keeps it.",
                  note->where);
 case WPE_CK_WHY_ROOT_REPLACED:
  return ck_say(out, n,"the workspace folder was replaced since the checkpoint; nothing in it is "
                  "listed, restored or taken away");
 case WPE_CK_WHY_TOOL:
  return ck_say(out, n,"git could not list %s after the run. New files are not listed, and r "
                  "keeps them.", note->where);
 case WPE_CK_WHY_IMAGE_LOST:
  return ck_say(out, n,"the checkpoint's copy of %s cannot be read: %s. r cannot put it back.",
                  note->where, note->reason);
 case WPE_CK_WHY_LATE_COPY:
  return ck_say(out, n,"the checkpoint did not look at %s (%s): its copy is from before the "
                  "assistant's first write to it, and r puts that text back.", note->where,
                  note->reason);
 case WPE_CK_WHY_SANDBOX:
  return ck_say(out, n,"the sandbox that holds git could not be started on this system, so git "
                  "was not read for %s after the run. What it would have shown is not listed, "
                  "and r keeps it.", note->where);
 case WPE_CK_WHY_STOPPED:
  return ck_say(out, n,"you stopped the review before git listed %s. New files are not listed, "
                  "and r keeps them.", note->where);
 case WPE_CK_WHY_BITS:
  return ck_say(out, n,"the permission bits of some files under %s were not looked at. A change of them is "
                  "not listed, and r keeps it.", note->where);
 }
 return ck_say(out, n,"not seen: %s", note->where);
}

/** The cause of a note, as one word of the trace. */
static const char *ck_why_word(WpeCkWhy why)
{
 switch (why) {
 case WPE_CK_WHY_NONE:          return "none";
 case WPE_CK_WHY_REFUSED:       return "refused";
 case WPE_CK_WHY_BOUND:         return "bound";
 case WPE_CK_WHY_NOT_LISTED:    return "unread";
 case WPE_CK_WHY_ROOT_REPLACED: return "root";
 case WPE_CK_WHY_TOOL:          return "tool";
 case WPE_CK_WHY_IMAGE_LOST:    return "image";
 case WPE_CK_WHY_LATE_COPY:     return "late";
 case WPE_CK_WHY_SANDBOX:       return "sandbox";
 case WPE_CK_WHY_STOPPED:       return "stopped";
 case WPE_CK_WHY_BITS:          return "bits";
 }
 return "none";
}

/**
 * wpe_ckrec_note_trace - The trace line of one note.
 * @stage: "checkpoint" or "changeset", the first word of the line.
 */
int wpe_ckrec_note_trace(char *out, size_t n, const WpeCkNote *note, const char *stage)
{
 if (note->why == WPE_CK_WHY_BOUND)
  return ck_say(out, n,"%s note bound seen=%d dir=%s", stage, note->count, note->where);
 return ck_say(out, n,"%s note %s %s", stage, ck_why_word(note->why), note->where);
}

/** wpe_ckrec_more_notes - The pane line that stands for the notes not shown. */
int wpe_ckrec_more_notes(char *out, size_t n, int more)
{
 return ck_say(out, n,"and %d more not seen (all of them are in the trace)", more);
}

/**
 * wpe_ckrec_header - The line the review opens with.
 * @changes: the rows; @unseen: the places not seen.
 */
int wpe_ckrec_bits_row(char *out, size_t n, int folder, unsigned was, unsigned now)
{
 return ck_say(out, n, "[AI] %smode %04o to %04o", folder ? "folder " : "", was, now);
}

/** wpe_ckrec_each_folder - Each folder whose bits the checkpoint saw (we_ai_ckrec.h). */
void wpe_ckrec_each_folder(WpeCkRecord *r, WpeCkFolderSay say, void *data)
{
 CkSide *then = ck_side(r, WPE_CK_THEN);
 int i;

 for (i = 0; i < r->nbits; i++)
  if (!ck_under_silent(r, r->bits[i].path)) say(r->bits[i].path, r->bits[i].bits, data);
 for (i = 0; i < then->n; i++)
  if (then->e[i].is_folder && !then->e[i].hidden && then->e[i].path && wpe_seen_known(&then->e[i].seen) &&
      !ck_under_silent(r, then->e[i].path))
   say(then->e[i].path, wpe_seen_mode(&then->e[i].seen) & 07777, data);
}

/** wpe_ckrec_bits_changed - The files whose two looks give other permission bits (we_ai_ckrec.h). */
void wpe_ckrec_bits_changed(WpeCkRecord *r, WpeCkBitsSay say, void *data)
{
 CkSide *now = ck_side(r, WPE_CK_NOW);
 int i;

 for (i = 0; i < now->n; i++) {
  const CkEntry *is = &now->e[i], *was;

  if (is->hidden || is->is_folder || !is->path || is->state != CK_LISTED || !wpe_seen_known(&is->seen)) continue;
  if (wpe_seen_kind(&is->seen) != S_IFREG) continue;      /* a link has no bits of its own */
  was = ck_find(r, WPE_CK_THEN, is->path);
  if (!was || (was->state != CK_LISTED && was->state != CK_HELD) || !wpe_seen_known(&was->seen)) continue;
  if (wpe_seen_kind(&was->seen) != S_IFREG || wpe_seen_mode(&was->seen) == wpe_seen_mode(&is->seen)) continue;
  say(is->path, wpe_seen_mode(&was->seen), wpe_seen_mode(&is->seen), data);
 }
}
int wpe_ckrec_cut_off_line(char *out, size_t n, int files)
{
 return ck_say(out, n, "[AI] the editor ended while the assistant worked: %d file%s changed", files, files == 1 ? "" : "s");
}
int wpe_ckrec_header(char *out, size_t n, int changes, int unseen)
{
 if (changes == 0 && unseen == 0)
  return ck_say(out, n,"=== AI changeset: no files changed ===");
 if (changes == 0)
  return ck_say(out, n,"=== AI changeset: no change seen, %d not seen ===", unseen);
 if (unseen == 0)
  return ck_say(out, n,"=== AI changeset: %d change%s (Alt-T / Alt-V to step) ===", changes,
                  changes == 1 ? "" : "s");
 return ck_say(out, n,"=== AI changeset: %d change%s, %d not seen (Alt-T / Alt-V to step) ===",
                 changes, changes == 1 ? "" : "s", unseen);
}

/** wpe_ckrec_more_sentences - The pane line that stands for the file sentences not shown. */
int wpe_ckrec_more_sentences(char *out, size_t n, int more)
{
 return ck_say(out, n,"and %d more like these (all of them are in the trace)", more);
}

/** wpe_ckrec_unseen_line - The Messages line that points at the notes in the pane. */
int wpe_ckrec_unseen_line(char *out, size_t n, int unseen)
{
 return ck_say(out, n,"[AI] %d not seen (the pane says why)", unseen);
}

#define CK_COMMIT_LINE_COLS 80    /* the line that names one commit stays within a terminal's width ... */
#define CK_SUBJECT_LEAST    12    /* ... but shows this much of the commit's subject */
#define CK_ID_SHOWN         7
#define CK_BRANCH_ROOM      300   /* a branch's name as it is shown: longer than a file system lets one part be */

/**
 * ck_commit_line - The line that names one commit, with as much of its subject as the row holds.
 * A subject is anybody's text: a control byte or a mark that turns the text round is written as an escape.
 */
static int ck_commit_line(char *out, size_t n, const char *made, const char *id, const char *subject)
{
 int l = ck_say(out, n, "[AI] 1 commit made %s stays: %s ", made, id), room = CK_COMMIT_LINE_COLS - l;
 char shown[CK_COMMIT_LINE_COLS + 1];

 if (room < CK_SUBJECT_LEAST) room = CK_SUBJECT_LEAST;
 wpe_shown_copy(shown, (size_t)room + 1, subject);
 return l + ck_say(out + l, n - (size_t)l, "%s", shown);
}

/** wpe_ckrec_commits_line - Under the review's head: the commits of the run, which r does not take back. */
int wpe_ckrec_commits_line(char *out, size_t n, int count, const char *const *ids, const char *subject, int printed)
{
 const char *made = printed ? "by the assistant" : "during the assistant's git work";

 if (count == 1)
  return ck_commit_line(out, n, made, ids[0], subject);
 if (count == 2)
  return ck_say(out, n, "[AI] 2 commits made %s stay: %s %s", made, ids[0], ids[1]);
 if (count == WPE_CK_COMMITS_NAMED)
  return ck_say(out, n, "[AI] %d commits made %s stay: %s %s %s", count, made, ids[0], ids[1], ids[2]);
 return ck_say(out, n, "[AI] %d commits made %s stay: %s %s %s and %d more", count, made, ids[0], ids[1],
               ids[2], count - WPE_CK_COMMITS_NAMED);
}

/** wpe_ckrec_branch_line - HEAD is not on the branch it was on at the checkpoint ("HEAD": on none). */
int wpe_ckrec_branch_line(char *out, size_t n, const char *was, const char *now, const char *head)
{
 char then_on[CK_BRANCH_ROOM], now_on[CK_BRANCH_ROOM];

 wpe_shown_copy(then_on, sizeof then_on, was);
 wpe_shown_copy(now_on, sizeof now_on, now);
 if (!*now)
  return ck_say(out, n, "[AI] HEAD is detached at %.*s, it was on %s", CK_ID_SHOWN, head, then_on);
 if (!*was)
  return ck_say(out, n, "[AI] HEAD is on %s now, it was detached at the checkpoint", now_on);
 return ck_say(out, n, "[AI] HEAD is on %s now, it was on %s at the checkpoint", now_on, then_on);
}

/** wpe_ckrec_moved_line - The branch names another commit than at the checkpoint, not only newer ones. */
int wpe_ckrec_moved_line(char *out, size_t n, const char *branch, const char *from, const char *to)
{
 char on[CK_BRANCH_ROOM];

 wpe_shown_copy(on, sizeof on, *branch ? branch : "HEAD");
 if (!*from)
  return ck_say(out, n, "[AI] %s had no commit at the checkpoint, it is at %.*s now", on, CK_ID_SHOWN, to);
 return ck_say(out, n, "[AI] %s moved from %.*s to %.*s while the assistant worked", on, CK_ID_SHOWN, from,
               CK_ID_SHOWN, to);
}

/** wpe_ckrec_stays_line - The last line of a whole revert when git keeps something of the run. */
int wpe_ckrec_stays_line(char *out, size_t n, int count, const char *first, int reset, WpeCkNoReset why)
{
 if (count == 1 && !reset && why == WPE_CK_NO_RESET_PUSHED)
  return ck_say(out, n, "[AI] files reverted; the commit %s stays: it may have been pushed", first);
 if (count > 1 && !reset && why == WPE_CK_NO_RESET_PUSHED)
  return ck_say(out, n, "[AI] files reverted; %d commits stay: they may have been pushed", count);
 if (count == 1 && !reset && why == WPE_CK_NO_RESET_UNSAID)
  return ck_say(out, n, "[AI] files reverted; commit %s stays: git did not say if it was pushed", first);
 if (count > 1 && !reset && why == WPE_CK_NO_RESET_UNSAID)
  return ck_say(out, n, "[AI] files reverted; %d commits stay: git did not say if they were pushed", count);
 if (count == 0)
  return ck_say(out, n, "[AI] files reverted; HEAD stays where git work left it (see above)");
 if (reset == 1)
  return ck_say(out, n, "[AI] files reverted; commit %s stays (git reset --soft HEAD~1 undoes it)", first);
 if (reset > 1)
  return ck_say(out, n, "[AI] files reverted; %d commits stay (git reset --soft HEAD~%d undoes them)", reset, reset);
 if (count == 1)
  return ck_say(out, n, "[AI] files reverted; the commit %s stays", first);
 return ck_say(out, n, "[AI] files reverted; %d commits stay (see above)", count);
}

/**
 * wpe_ckrec_last_line - The review's last line after a revert: only what is true.
 * @failed: files that could not be put back; @kept: files left where the run
 * put them; @unseen: places not seen; @saved: files left as he saved them.
 *
 * "ALL changes reverted" is said only when nothing failed, nothing was kept,
 * nothing of his own saving was left and nothing was left unseen.  A count
 * that is zero is not said.
 */
int wpe_ckrec_last_line(char *out, size_t n, int failed, int kept, int unseen, int saved)
{
 static const char *const words[] = { "not put back", "kept", "saved by you", "not seen" };
 const int count[] = { failed, kept, saved, unseen };
 WpeFmtText parts;
 char said[CK_LAST_PARTS_MAX];
 const char *comma = "";
 size_t i;

 if (failed == 0 && kept == 0 && unseen == 0 && saved == 0)
  return ck_say(out, n,"[AI] ALL changes reverted to the checkpoint");
 if (kept == 0 && unseen == 0 && saved == 0)
  return ck_say(out, n,"[AI] %d file%s not put back (the pane says why)", failed,
                  failed == 1 ? "" : "s");
 wpe_fmt_begin_shown(&parts, said, sizeof said);
 for (i = 0; i < sizeof count / sizeof count[0]; i++) {
  if (count[i] == 0) continue;
  wpe_fmt_add(&parts, "%s%d %s", comma, count[i], words[i]);
  comma = ", ";
 }
 if (wpe_fmt_end(&parts, NULL) != WPE_FMT_OK) return ck_say(out, n, "[AI] reverted; the rest is left (the pane says why)");
 return ck_say(out, n,"[AI] reverted; %s (the pane says why)", said);
}

int wpe_ckrec_last_line_closed(char *out, size_t n, const char *folder, int failed)
{
 if (failed == 0) return ck_say(out, n, "[AI] %s stays closed: what is in it was not put back", folder);
 return ck_say(out, n, "[AI] %s stays closed; %d not put back (the pane says why)", folder, failed);
}

/**
 * wpe_ckrec_snapshot_line - What a run without a checkpoint of git can bring back, in one short line.
 *
 * What the user gets: as the run starts, in the assistant's pane, they read that a file a command
 * changes is not copied, so they do not believe that r brings everything back.  It is true in a folder
 * without git and in a repository whose git failed to make the checkpoint.  It fits 60 columns.
 */
int wpe_ckrec_snapshot_line(char *out, size_t n)
{
 return ck_say(out, n,"No git checkpoint: files a command changes are not copied.");
}

/**
 * wpe_ckrec_private_folder_line - A folder a revert made again whose bits the checkpoint did not know.
 * @path: the folder.
 *
 * What the user gets: a folder brought back is not left 0700 without a word; the pane names it and says
 * it was made for its owner only, so they set its bits as they want.
 */
int wpe_ckrec_private_folder_line(char *out, size_t n, const char *path)
{
 return ck_say(out, n,"[AI] %s was made again for its owner only (0700): the checkpoint does not know "
                      "the bits it had.", path);
}

/** wpe_ckrec_asks_question - The question about a file that may be the run's doing or the user's (we_ai_ckrec.h). */
int wpe_ckrec_asks_question(char *out, size_t n, WpeCkVerdictKind kind, const char *shown)
{
 if (kind == WPE_CK_MISSING)
  return ck_say(out, n, "%s ?  y = gone  n = bring back  (removed by the run or by you)", shown);
 if (kind == WPE_CK_BITS_DOUBT)
  return ck_say(out, n, "%s ?  y = keep  n = revert  (its mode, by the run or by you)", shown);
 return ck_say(out, n, "%s ?  y = keep  n = revert  (changed by the run or by you)", shown);
}

/** wpe_ckrec_kept_question - The question of the file-by-file review for a file r will not touch. */
int wpe_ckrec_kept_question(char *out, size_t n, WpeCkVerdictKind kind, const char *shown)
{
 WpeCkVerdict v;
 const char *row;
 memset(&v, 0, sizeof v);
 v.kind = kind;
 row = wpe_ckrec_row_text(&v);
 return ck_say(out, n,"%s: %s; r leaves it. " WPE_CKREC_KEPT_ANSWER, shown, row ? row + 5 : "kept");
}

/**
 * wpe_ckrec_wrote_sentence - The pane line for a write the editor learned of after it happened.
 * @path: the file the writer reported.
 *
 * What the user gets: a hosted engine's edit that the editor could not copy first is said when it
 * is learned of, not only at the review.
 */
int wpe_ckrec_wrote_sentence(char *out, size_t n, const char *path)
{
 return ck_say(out, n,"%s was written with no copy in the checkpoint", path);
}

/** ck_sentence_edited - The pane line for an old text that is in no copy but the .bak, by who holds the checkpoint's text. */
static int ck_sentence_edited(char *out, size_t n, WpeCkSource from, const char *path, const char *bak)
{
 if (from == WPE_CK_FROM_TOOL)
  return ck_say(out, n, "%s is not as git's checkpoint holds it (changed during the run, or git "
                "keeps it in another form): its text before this write is in %s. r puts back git's copy.",
                path, bak);
 return ck_say(out, n, "%s was changed during the run, not by the assistant's own write: the text "
               "it had before this write is in %s. r puts back the text from the start of the run.",
               path, bak);
}

/**
 * wpe_ckrec_kept_sentence - The pane line for an old text a write kept in a .bak.
 * @out/@n: receive it; @why: the answer of wpe_ckrec_old_text; @from: who holds the checkpoint's
 * text; @path: the file; @bak: the copy; @reason: NOT_CHECKED's cause, or NULL.
 * Return: the bytes written, 0 for the answers that keep nothing.
 *
 * What the user gets: where the one text nobody else holds went, said once, in words that are
 * true whether the checkpoint is a set of copies or git's commit.  An answer that keeps no copy
 * (nothing there, held, the run's own, still to ask) says nothing.
 */
int wpe_ckrec_kept_sentence(char *out, size_t n, WpeCkOld why, WpeCkSource from, const char *path,
                            const char *bak, const char *reason)
{
 if (n == 0) return 0;
 (void)ck_say(out, n, "%s", "");
 switch (why) {
 case WPE_CK_OLD_NOTHING:
 case WPE_CK_OLD_HELD:
 case WPE_CK_OLD_OWN:
 case WPE_CK_OLD_ASK_TOOL:
  return 0;
 case WPE_CK_OLD_EDITED:
  return ck_sentence_edited(out, n, from, path, bak);
 case WPE_CK_OLD_UNSURE:
  return ck_say(out, n, "%s may hold the assistant's own text or a change of yours, it cannot be "
                "told: the text it had before this write is in %s.", path, bak);
 case WPE_CK_OLD_MADE:
  return ck_say(out, n, "%s was not there under this name when the run began: the text it had "
                "before this write is in %s.", path, bak);
 case WPE_CK_OLD_NO_COPY:
  return ck_say(out, n, "the checkpoint has no copy of %s: its old text is in %s; r cannot "
                "restore this file.", path, bak);
 case WPE_CK_OLD_NOT_CHECKED:
  return ck_say(out, n, "%s could not be compared with the checkpoint (%s): the text it had before "
                "this write is in %s.", path, reason ? reason : "no reason given", bak);
 }
 return 0;
}

/**
 * wpe_ckrec_kept_target_sentence - The refusal of a write that names a copy the run kept.
 * @path: the name the write named (the copy); @of: the file the copy is the old text of.
 *
 * What the user gets: the assistant cannot write over a copy the run kept, and the line says which
 * file's text it holds, without saying who wrote that text.
 */
int wpe_ckrec_kept_target_sentence(char *out, size_t n, const char *path, const char *of)
{
 return ck_say(out, n, "Cannot write %s: it holds an earlier text of %s, kept during this run, and "
               "is not overwritten.  Nothing was written.", path, of ? of : "a file");
}

/**
 * ck_unkept_advice - What to do about the cause a copy could not be made, as the end of a sentence.
 * @out/@n: receive " <advice>" or "" for a cause with none; @err: the errno; @bak: the copy's name;
 * @folder: the folder it goes into.
 *
 * What the user gets: room is asked for only when the disk is full (ENOSPC, EDQUOT, EFBIG), never
 * for a taken name, a closed folder or a name too long for the folder.
 */
static void ck_unkept_advice(char *out, size_t n, int err, const char *bak, const char *folder)
{
 (void)ck_say(out, n, "%s", "");
 if (err == ENOSPC || err == EDQUOT || err == EFBIG)
  (void)ck_say(out, n, " Free space in %s, then ask again.", folder);
 else if (err == EEXIST)
  (void)ck_say(out, n, " Move what is at %s aside, then ask again.", bak);
 else if (err == EACCES || err == EPERM || err == EROFS)
  (void)ck_say(out, n, " The folder %s takes no new file: make it writable, then ask again.", folder);
 else if (err == ENAMETOOLONG)
  (void)ck_say(out, n, " The name of its copy is too long for the folder %s: shorten the file's name, then ask again.", folder);
}

/**
 * wpe_ckrec_unkept_sentence - The pane line for a write refused because its old text has no copy.
 * @path: the file; @bak: the copy that could not be made; @reason: why in words; @err: the errno.
 *
 * What the user gets: nothing is written over a text that is in no file, and the line says what
 * failed and what to do for THAT cause: make room when the disk is full, move the file aside when
 * the name is taken, make the folder writable when it takes no new file, shorten the name when the
 * copy's name is too long (never naming a file that exists as the one too long: the name tried may
 * be a numbered one).  A cause with no advice of its own gets none, never advice for another cause.
 */
int wpe_ckrec_unkept_sentence(char *out, size_t n, const char *path, const char *bak,
                              const char *reason, int err)
{
 char folder[WPE_PATH_SIZE], advice[WPE_PATH_SIZE * 2];
 if (WPE_FMT_WHOLE(folder, "%s", bak) != WPE_FMT_OK || !ckrec_parent(folder))
  WPE_FMT_SHOWN(folder, "%s", "the folder of the file");
 ck_unkept_advice(advice, sizeof advice, err, bak, folder);
 return ck_say(out, n, "Cannot write %s: its text is in no copy and %s could not be made (%s). "
               "Nothing was written.%s",
               path, bak, reason ? reason : "no reason given", advice);
}

/** ck_quiet_add_names - Add the first names of the quiet list to a sentence; a cut list ends in " ...". */
static void ck_quiet_add_names(WpeFmtText *t, const char *const *names, int count)
{
 int shown = count < WPE_CK_NOTES_SHOWN ? count : WPE_CK_NOTES_SHOWN;
 int i;
 for (i = 0; i < shown; i++) {
  if (i > 0) wpe_fmt_add(t, ", ");
  wpe_fmt_add(t, "%s", names[i]);
 }
 if (count > shown) wpe_fmt_add(t, " ...");
}

/**
 * wpe_ckrec_quiet_sentence - The one sentence for files the review does not list and the run changed.
 * @names/@count: the names (git ignores them), as wpe_ckrec_quiet_changed gave them.
 * Return: the bytes written, 0 when nothing could be said.
 *
 * What the user gets: a rewritten log or cache that git ignores is named, the first few of them, so
 * "no rows" is never read as "nothing changed".  The rest are counted, not listed.
 */
int wpe_ckrec_quiet_sentence(char *out, size_t n, const char *const *names, int count)
{
 WpeFmtText t;
 size_t len = 0;
 if (n == 0) return 0;
 wpe_fmt_begin_shown(&t, out, n);
 if (count == 1)
  wpe_fmt_add(&t, "1 file the review does not list was changed during the run and has no copy: ");
 else
  wpe_fmt_add(&t, "%d files the review does not list were changed during the run and have no copy: ", count);
 ck_quiet_add_names(&t, names, count);
 if (wpe_fmt_end(&t, &len) == WPE_FMT_FAILED) return 0;
 return (int)len;
}
