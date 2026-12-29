/* we_gitset.c -- what differs between two texts of a repository's settings.  See we_gitset.h.
 *
 * The reader follows git's own, and where it is not sure it says so: a header, a key or a value git would not
 * take, and a line with a carriage return of its own, are kept as odd entries.  Each text is read once and
 * then looked at through a sorted view, so that a large one does not hold the editor.
 */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "we_fmt.h"
#include "we_gitscan.h"
#include "we_gitset.h"

#define SET_BLANKS     " \t\r"
#define SET_GAP        " \t"       /* between a header's name and its subsection */
#define SET_KEY_BYTES  "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-"
#define SET_HEAD_BYTES SET_KEY_BYTES "."
#define SET_BOM        "\xef\xbb\xbf"
#define SET_STRANGE    "(a line git may not read)"
#define SET_COMMENT    "(a comment)"    /* stands for a name, which always has a dot */
#define SET_SECTION_MAX 1024          /* a text with a longer header is not judged */
#define SET_NONE       ((size_t)-1)

/** One change, as set_tell gives it. */
typedef struct {
 const char *name;                /* as git names it: "remote.up.url" */
 const char *value;               /* as git reads it */
 int bare;                        /* a key with no "=", which git reads otherwise than an empty value */
 int gone;                        /* it was in the old text and is not in the new one */
 int odd;                         /* git may read another name or value, or none */
} WpeGitsetChange;

/** Hears one change; an answer other than 0 ends the walk and is returned. */
typedef int (*WpeGitsetFn)(const WpeGitsetChange *c, void *data);

/** One setting of a text. */
typedef struct {
 char *name;                      /* "section.key" or "section.sub.key" */
 char *value;
 int bare;
 int odd;
 size_t mate;                     /* the same setting in the other text, or SET_NONE */
} SetOne;

/** The settings of a text, in its order, and a sorted view of them. */
typedef struct {
 SetOne *v;
 SetOne **by_name;                /* by name, then as in the text */
 size_t n, cap;
 int failed;                      /* out of memory, or a text that is not judged */
} SetAll;

/** Where the reading of a text is. */
typedef struct {
 const char *at;
 char *section;                   /* "remote.up", or "" before the first header */
 int odd;                         /* git may read the header otherwise */
} SetRead;

static void set_free(SetAll *a)
{
 size_t i;

 for (i = 0; i < a->n; i++) {
  free(a->v[i].name);
  free(a->v[i].value);
 }
 free(a->v);
 free(a->by_name);
 memset(a, 0, sizeof *a);
}

/** set_room - The place for one more setting, or NULL out of memory. */
static SetOne *set_room(SetAll *a)
{
 if (a->n == a->cap) {
  const size_t more = a->cap ? 2 * a->cap : 32;
  SetOne *v = realloc(a->v, more * sizeof *v);

  if (!v) {
   a->failed = 1;
   return NULL;
  }
  a->v = v;
  a->cap = more;
 }
 return &a->v[a->n];
}

/** set_keep - Take @name and @value, which are owned from here on; NULL is one memory did not suffice for. */
static SetOne *set_keep(SetAll *a, char *name, char *value)
{
 SetOne *s = set_room(a);

 if (!s || !name || !value) {
  free(name);
  free(value);
  a->failed = 1;
  return NULL;
 }
 memset(s, 0, sizeof *s);
 s->name = name;
 s->value = value;
 s->mate = SET_NONE;
 a->n++;
 return s;
}

/** set_strange - Keep the @len bytes at @text, which git may not read, so that a change to them is asked. */
static void set_strange(SetAll *a, const char *text, size_t len)
{
 SetOne *s = set_keep(a, wpe_fmt_dup("%s", SET_STRANGE), wpe_fmt_dup_bytes(text, len));

 if (s)
  s->odd = 1;
}

/** set_comment - Keep the comment at @text, up to @end: git obeys none, but it is the user's text, and a change
 *  of it is told and asked as every other. */
static void set_comment(SetAll *a, const char *text, const char *end)
{
 while (end > text && strchr(SET_BLANKS, end[-1]))
  end--;
 (void)set_keep(a, wpe_fmt_dup("%s", SET_COMMENT), wpe_fmt_dup_bytes(text, (size_t)(end - text)));
}

/** set_lower - Write the first @n bytes of @text in small letters. */
static void set_lower(char *text, size_t n)
{
 size_t i;

 for (i = 0; i < n && text[i]; i++)
  text[i] = (char)tolower((unsigned char)text[i]);
}

/** set_quote_end - The quote that closes the subsection starting at @p, or where its line ends. */
static const char *set_quote_end(const char *p)
{
 for (; *p && *p != '"' && *p != '\n'; p++)
  if (*p == '\\' && p[1] && p[1] != '\n')
   p++;
 return p;
}

/** set_header - The section a header at the reading's place names, as "remote.up"; the place moves behind it.
 *  A header git would not take is kept as a strange line as well. */
static void set_header(SetRead *r, SetAll *a)
{
 const char *start = r->at, *p = start + 1;
 const size_t len = strcspn(p, "] \t\r\"\n"), gap = strspn(p + len, SET_GAP);
 const char *end = p + len + gap, *sub;
 char *section;
 int odd = !len || strspn(p, SET_HEAD_BYTES) < len;

 if (*end == '"') {
  sub = end + 1;
  end = set_quote_end(sub);
  if (!gap || *end != '"')
   odd = 1;
  section = wpe_fmt_dup("%.*s.%.*s", (int)len, p, (int)(end - sub), sub);
  if (section)
   set_lower(section, len);
  r->odd = memchr(sub, '\\', (size_t)(end - sub)) != NULL;
  end += *end == '"';
 } else {
  odd |= gap != 0;
  section = wpe_fmt_dup_bytes(p, len);
  if (section)
   set_lower(section, len);       /* the old spelling "[a.B]": all of it */
  r->odd = 0;
 }
 if (*end == ']')
  end++;
 else
  odd = 1;
 free(r->section);
 r->section = section;
 a->failed |= !section || strlen(section) > SET_SECTION_MAX;
 r->at = end;
 if (odd) {
  r->odd = 1;
  set_strange(a, start, strcspn(start, "\n"));
 }
}

/** set_value_end - The end of the value at @p, its further lines included.  A backslash continues a line,
 *  unless it stands in a comment. */
static const char *set_value_end(const char *p)
{
 int quoted = 0;

 for (; *p && *p != '\n'; p++) {
  if (*p == '\\' && p[1])
   p += p[1] == '\r' && p[2] == '\n' ? 2 : 1;
  else if (*p == '"')
   quoted = !quoted;
  else if (!quoted && (*p == '#' || *p == ';'))
   return p + strcspn(p, "\n");
 }
 return p;
}

/** set_escape - Read the backslash at @p: the byte it stands for goes to the end of @out, of @n bytes, none for
 *  a line that goes on.  @odd: set for one git does not know.  Return: the last byte it takes. */
static const char *set_escape(const char *p, char *out, size_t *n, int *odd)
{
 static const char letters[] = "ntb\"\\", bytes[] = "\n\t\b\"\\";
 const char *letter;

 if (p[1] == '\n')
  return p + 1;
 if (p[1] == '\r' && p[2] == '\n')
  return p + 2;
 letter = p[1] ? strchr(letters, p[1]) : NULL;
 out[(*n)++] = letter ? bytes[letter - letters] : '\\';
 *odd |= !letter;
 return letter ? p + 1 : p;
}

/** set_value - The value at the reading's place as git reads it: without its quotes, its escapes as the bytes
 *  they stand for, and no comment, which is kept in @a by itself.  The place moves behind it.
 *  Return: a text to free, or NULL. */
static char *set_value(SetRead *r, SetAll *a, int *odd)
{
 const char *p = r->at, *end = set_value_end(p);
 char *out = malloc((size_t)(end - p) + 1);
 size_t n = 0, kept = 0;                 /* what lies behind @kept is blanks at the end */
 int quoted = 0;

 r->at = end;
 if (!out)
  return NULL;
 for (; p < end && (quoted || (*p != '#' && *p != ';')); p++) {
  if (!quoted && strchr(SET_BLANKS, *p)) {
   if (n)
    out[n++] = *p;
   continue;
  }
  if (*p == '"')
   quoted = !quoted;
  else if (*p == '\\')
   p = set_escape(p, out, &n, odd);
  else
   out[n++] = *p;
  kept = n;
 }
 out[kept] = '\0';
 if (p < end)
  set_comment(a, p, end);
 *odd |= quoted;
 return out;
}

/** set_line - Take the header or the setting at the reading's place, which is no blank.  What is neither is
 *  kept too, as an odd one, so that nothing in a text is ever left out of the comparison. */
static void set_line(SetRead *r, SetAll *a)
{
 const char *key = r->at;
 char *name, *value;
 SetOne *s;
 size_t klen;
 int bare = 1, odd;

 if (*key == '[') {
  set_header(r, a);
  return;
 }
 if (*key == '#' || *key == ';') {
  r->at = key + strcspn(key, "\n");
  set_comment(a, key, r->at);
  return;
 }
 klen = strspn(key, SET_KEY_BYTES);
 odd = r->odd || !klen || !isalpha((unsigned char)*key);
 r->at = key + klen + strspn(key + klen, SET_BLANKS);
 if (*r->at == '=') {
  bare = 0;
  r->at++;
 } else if (*r->at && *r->at != '\n') {
  klen = 0;                       /* no line git writes */
  odd = 1;
 }
 name = wpe_fmt_dup("%s.%.*s", r->section, (int)klen, key);
 if (name)
  set_lower(name + strlen(r->section), klen + 1);
 value = set_value(r, a, &odd);
 s = set_keep(a, name, value);
 if (!s)
  return;
 s->bare = bare;
 s->odd = odd;
}

/** set_lone_returns - Keep each line of @text that has a carriage return of its own. */
static void set_lone_returns(const char *text, SetAll *a)
{
 const char *line, *p, *end;

 for (line = text; *line && !a->failed; line = *end ? end + 1 : end) {
  end = line + strcspn(line, "\n");
  for (p = line; (p = memchr(p, '\r', (size_t)(end - p))) != NULL; p++)
   if (p[1] != '\n') {
    set_strange(a, line, (size_t)(end - line));
    break;
   }
 }
}

/** set_by_name - qsort: by name, then in the order of the text. */
static int set_by_name(const void *x, const void *y)
{
 const SetOne *a = *(SetOne *const *)x, *b = *(SetOne *const *)y;
 const int c = strcmp(a->name, b->name);

 return c ? c : (a > b) - (a < b);
}

/** set_sort - A view of the settings of @a in the order of @by, or NULL out of memory. */
static SetOne **set_sort(SetAll *a, int (*by)(const void *, const void *))
{
 SetOne **view = malloc((a->n + 1) * sizeof *view);
 size_t i;

 if (!view)
  return NULL;
 for (i = 0; i < a->n; i++)
  view[i] = &a->v[i];
 qsort(view, a->n, sizeof *view, by);
 return view;
}

/** set_read - Every setting of @text.  Return: 0, or -1 when it cannot be judged (nothing to free). */
static int set_read(const char *text, SetAll *a)
{
 SetRead r;

 memset(a, 0, sizeof *a);
 if (strncmp(text, SET_BOM, strlen(SET_BOM)) == 0)
  text += strlen(SET_BOM);
 r.at = text;
 r.odd = 0;
 r.section = wpe_fmt_dup_bytes("", 0);
 a->failed = !r.section;
 set_lone_returns(text, a);
 while (!a->failed) {
  r.at += strspn(r.at, SET_BLANKS "\n");
  if (!*r.at)
   break;
  set_line(&r, a);
 }
 free(r.section);
 if (!a->failed && (a->by_name = set_sort(a, set_by_name)))
  return 0;
 set_free(a);
 return -1;
}

/** set_compare - How the settings @a and @b stand to each other by name, form and value. */
static int set_compare(const SetOne *a, const SetOne *b)
{
 int c = strcmp(a->name, b->name);

 if (!c)
  c = a->bare - b->bare;
 if (!c)
  c = a->odd - b->odd;
 return c ? c : strcmp(a->value, b->value);
}

/** set_by_setting - qsort: by name, form and value, then in the order of the text. */
static int set_by_setting(const void *x, const void *y)
{
 const SetOne *a = *(SetOne *const *)x, *b = *(SetOne *const *)y;
 const int c = set_compare(a, b);

 return c ? c : (a > b) - (a < b);
}

/** set_find - The first setting of @new like @as at the place @from or behind it, in the view @same, or
 *  SET_NONE. */
static size_t set_find(SetOne *const *same, const SetAll *new, const SetOne *as, size_t from)
{
 size_t low = 0, high = new->n;

 while (low < high) {
  const size_t mid = low + (high - low) / 2;
  const int c = set_compare(same[mid], as);

  if (c < 0 || (c == 0 && (size_t)(same[mid] - new->v) < from))
   low = mid + 1;
  else
   high = mid;
 }
 if (low == new->n || set_compare(same[low], as) != 0)
  return SET_NONE;
 return (size_t)(same[low] - new->v);
}

/** set_first - Where the first setting of the name @name is in the view by name of @a; @a->n when none is. */
static size_t set_first(const SetAll *a, const char *name)
{
 size_t low = 0, high = a->n;

 while (low < high) {
  const size_t mid = low + (high - low) / 2;

  if (strcmp(a->by_name[mid]->name, name) < 0)
   low = mid + 1;
  else
   high = mid;
 }
 return low < a->n && strcmp(a->by_name[low]->name, name) == 0 ? low : a->n;
}

/** set_last - The setting of the name @name that counts for git, the last one, or NULL. */
static SetOne *set_last(const SetAll *a, const char *name)
{
 size_t i = set_first(a, name);

 if (i == a->n)
  return NULL;
 while (i + 1 < a->n && strcmp(a->by_name[i + 1]->name, name) == 0)
  i++;
 return a->by_name[i];
}

/** set_changed_of - The first, or with @last the last, changed setting of the name @name in @a, or NULL. */
static const SetOne *set_changed_of(const SetAll *a, const char *name, int last)
{
 const SetOne *found = NULL;
 size_t i;

 for (i = set_first(a, name); i < a->n && strcmp(a->by_name[i]->name, name) == 0; i++) {
  if (a->by_name[i]->mate != SET_NONE)
   continue;
  if (!found || (last ? a->by_name[i] > found : a->by_name[i] < found))
   found = a->by_name[i];
 }
 return found;
}

/** set_pair -Pair the settings of the two texts name by name and in their order: what has no mate is a
 *  change.  Values that changed places therefore are one.  Return: 0, or -1 out of memory. */
static int set_pair(SetAll *old, SetAll *new)
{
 SetOne **same = set_sort(new, set_by_setting);
 size_t i, from = 0;

 if (!same)
  return -1;
 for (i = 0; i < old->n; i++) {
  SetOne *o = old->by_name[i];
  size_t j;

  if (i == 0 || strcmp(o->name, old->by_name[i - 1]->name) != 0)
   from = 0;
  j = set_find(same, new, o, from);
  if (j == SET_NONE)
   continue;
  o->mate = j;
  new->v[j].mate = (size_t)(o - old->v);
  from = j + 1;
 }
 free(same);
 return 0;
}

/** set_now_counts - A value that stood there before but counts only now, because another one was taken from
 *  behind it, is a change as well. */
static void set_now_counts(const SetAll *old, SetAll *new)
{
 size_t i;

 for (i = 0; i < new->n; i++) {
  SetOne *s = new->by_name[i];
  const SetOne *was;

  if (s->mate == SET_NONE || (i + 1 < new->n && strcmp(new->by_name[i + 1]->name, s->name) == 0))
   continue;
  was = set_last(old, s->name);
  if (was && (was->bare != s->bare || strcmp(was->value, s->value) != 0))
   s->mate = SET_NONE;
 }
}

/** set_is_include - Does @s bring in another file, whose settings count from that place on? */
static int set_is_include(const SetOne *s)
{
 return strncmp(s->name, "include.", 8) == 0 || strncmp(s->name, "includeif.", 10) == 0;
}

/** set_moved_includes -An include that changed places with a setting decides otherwise who has the last
 *  word, so it is a change.  Return: 0, or -1 out of memory. */
static int set_moved_includes(SetAll *old, SetAll *new)
{
 size_t *least = malloc((old->n + 1) * sizeof *least);
 size_t i, most = 0;

 if (!least)
  return -1;
 least[old->n] = SET_NONE;
 for (i = old->n; i-- > 0;)
  least[i] = old->v[i].mate < least[i + 1] ? old->v[i].mate : least[i + 1];
 for (i = 0; i < old->n; i++) {
  SetOne *o = &old->v[i];
  const size_t j = o->mate;

  if (j == SET_NONE)
   continue;
  if (set_is_include(o) && (most > j + 1 || least[i + 1] < j)) {
   if (new->v[j].mate == i)
    new->v[j].mate = SET_NONE;
   o->mate = SET_NONE;
  }
  if (j + 1 > most)
   most = j + 1;
 }
 free(least);
 return 0;
}

/** set_tell - Tell @fn every setting of @a that has no mate in the other text. */
static int set_tell(const SetAll *a, int gone, WpeGitsetFn fn, void *data)
{
 WpeGitsetChange c;
 size_t i;
 int told = 0;

 for (i = 0; i < a->n && !told; i++) {
  if (a->v[i].mate != SET_NONE)
   continue;
  c.name = a->v[i].name;
  c.value = a->v[i].value;
  c.bare = a->v[i].bare;
  c.odd = a->v[i].odd;
  c.gone = gone;
  told = fn(&c, data);
 }
 return told;
}

/** What the judges of one change look at. */
typedef struct {
 const SetAll *old, *new;
 const char *name, *value;        /* the setting the words set */
 int taken, given;                /* the changes of it so far: values that are gone, and new ones */
 const char *ended;               /* a branch that has no settings any more, "branch.old." of @ended_len bytes */
 size_t ended_len;
 const char *came;                /* the one branch its settings came back under, in the same form */
 size_t came_len;
 WpeGitsetChanged change_fn;      /* hears every change */
 WpeGitsetSaid name_fn;           /* hears the changed names */
 void *data;                      /* theirs */
} SetJudge;

/** set_part - The key of @name (behind its last dot), and the length of what lies between its first and last. */
static const char *set_part(const char *name, const char **sub, int *slen)
{
 const char *first = strchr(name, '.'), *last = strrchr(name, '.');

 *sub = first && first < last ? first + 1 : "";
 *slen = first && first < last ? (int)(last - first - 1) : 0;
 return last ? last + 1 : name;
}

/** set_names - Is there a setting @name in @a? */
static int set_names(const SetAll *a, const char *name)
{
 return set_first(a, name) < a->n;
}

/** set_names_remote - Do the settings of @a have a remote of the name @remote? */
static int set_names_remote(const SetAll *a, const char *remote)
{
 char *want = wpe_fmt_dup("remote.%s.url", remote);
 const int found = want && set_names(a, want);

 free(want);
 return found;
}

/** set_has_branch - Is there still a setting in @a of the branch whose settings begin with the @len bytes at
 *  @head ("branch.old.")?  One of the branch "old.er" is another's. */
static int set_has_branch(const SetAll *a, const char *head, size_t len)
{
 size_t low = 0, high = a->n;

 while (low < high) {
  const size_t mid = low + (high - low) / 2;

  if (strncmp(a->by_name[mid]->name, head, len) < 0)
   low = mid + 1;
  else
   high = mid;
 }
 for (; low < a->n && strncmp(a->by_name[low]->name, head, len) == 0; low++)
  if (!strchr(a->by_name[low]->name + len, '.'))
   return 1;
 return 0;
}

/** set_goes_with_branch - Is @c taken away because its branch has no settings at all any more?  @j keeps which
 *  branch that was: under another name its settings may come back. */
static int set_goes_with_branch(const WpeGitsetChange *c, const char *key, SetJudge *j)
{
 const size_t len = (size_t)(key - c->name);

 if (set_has_branch(j->new, c->name, len))
  return 0;
 j->ended = c->name;
 j->ended_len = len;
 return 1;
}

/** set_is_plain - Does @c name no program, now or for git's next run? */
static int set_is_plain(const WpeGitsetChange *c)
{
 const char *dot = strchr(c->name, '.'), *sub;
 char *flat;
 int slen, plain;

 if (c->odd || !dot)
  return !c->odd && strcmp(c->name, SET_COMMENT) == 0;
 flat = wpe_fmt_dup("%.*s.%s", (int)(dot - c->name), c->name, set_part(c->name, &sub, &slen));
 plain = flat && wpe_git_setting_is_plain(flat, c->bare ? "true" : c->value);
 free(flat);
 return plain;
}

/** set_is_the_new_name - Is the branch of @c, whose key is at @key, the one new name of the branch that is gone:
 *  one that had no settings before, and the only one its settings came to? */
static int set_is_the_new_name(const WpeGitsetChange *c, const char *key, SetJudge *j)
{
 const size_t len = (size_t)(key - c->name);

 if (j->came)
  return j->came_len == len && strncmp(j->came, c->name, len) == 0;
 if (set_has_branch(j->old, c->name, len))
  return 0;
 j->came = c->name;
 j->came_len = len;
 return 1;
}

/** set_was_the_ended - Had the branch that is gone this very setting, so that `git branch -m` brought it here? */
static int set_was_the_ended(const WpeGitsetChange *c, const char *key, SetJudge *j)
{
 char *name = j->ended && set_is_plain(c) ? wpe_fmt_dup("%.*s%s", (int)j->ended_len, j->ended, key) : NULL;
 const SetOne *was = name ? set_last(j->old, name) : NULL;

 free(name);
 return was && was->bare == c->bare && strcmp(was->value, c->value) == 0 && set_is_the_new_name(c, key, j);
}

/** set_is_tracking - Is @c a branch's tracking of a known remote, or the end of one, or what else is noted of a
 *  branch that is deleted or renamed (an editor's note of its base, its description)? */
static int set_is_tracking(const WpeGitsetChange *c, SetJudge *j)
{
 const char *sub, *key;
 int slen;

 key = set_part(c->name, &sub, &slen);
 if (strncmp(c->name, "branch.", 7) != 0 || !slen || c->odd)
  return 0;
 if (c->gone && set_goes_with_branch(c, key, j))
  return 1;
 if (strcmp(key, "remote") == 0)
  return c->gone || strcmp(c->value, ".") == 0 || set_names_remote(j->new, c->value) || set_was_the_ended(c, key, j);
 if (strcmp(key, "merge") == 0)
  return c->gone || strncmp(c->value, "refs/", 5) == 0;
 return strcmp(key, "rebase") == 0 || (!c->gone && set_was_the_ended(c, key, j));
}

/** set_untracked - Ends the walk at a change that is no tracking. */
static int set_untracked(const WpeGitsetChange *c, void *data)
{
 return !set_is_tracking(c, data);
}

/** set_same_name - Does @word name the setting @name as git reads names: the section and the key in any case,
 *  what lies between them letter for letter? */
static int set_same_name(const char *word, const char *name)
{
 const size_t len = strlen(name);
 const char *first = strchr(name, '.'), *last = strrchr(name, '.');
 size_t head, tail;

 if (strlen(word) != len || !first)
  return 0;
 head = (size_t)(first - name);
 tail = (size_t)(last - name);
 return strncasecmp(word, name, head) == 0 && memcmp(word + head, name + head, tail - head) == 0 &&
        strcasecmp(word + tail, name + tail) == 0;
}

/** set_words - Is the line @argv `git config [set] [--local] NAME VALUE`?  Return: where NAME is, or 0. */
static int set_words(int argc, char *const *argv)
{
 int i = 2;

 if (argc < 4 || strcmp(argv[1], "config") != 0)
  return 0;
 i += strcmp(argv[i], "set") == 0;
 i += strcmp(argv[i], "--local") == 0;
 return argc - i == 2 ? i : 0;
}

/** set_beside - Ends the walk at a change the words do not say. */
static int set_beside(const WpeGitsetChange *c, void *data)
{
 SetJudge *j = data;

 if (!set_same_name(j->name, c->name))
  return 1;
 if (c->gone)
  return j->taken++ > 0;
 return j->given++ > 0 || c->bare || strcmp(j->value, c->value) != 0 || !set_is_plain(c);
}

/** set_say_change - Name a change, with its value and whether it names a program. */
static int set_say_change(const WpeGitsetChange *c, void *data)
{
 const SetJudge *j = data;

 j->change_fn(c->name, c->bare ? NULL : c->value, c->gone, !c->gone && !set_is_plain(c), j->data);
 return 0;
}

/** set_judge - Walk the changes with @fn, which looks at both texts: what was taken away, then what was added. */
static int set_judge(const char *from, const char *to, SetJudge *j, WpeGitsetFn fn)
{
 SetAll old, new;
 int told = -1;

 if (set_read(from, &old) != 0)
  return -1;
 if (set_read(to, &new) != 0) {
  set_free(&old);
  return -1;
 }
 if (set_pair(&old, &new) == 0) {
  set_now_counts(&old, &new);
  if (set_moved_includes(&old, &new) == 0) {
   j->old = &old;
   j->new = &new;
   told = set_tell(&old, 1, fn, j);
   if (!told)
    told = set_tell(&new, 0, fn, j);
  }
 }
 set_free(&old);
 set_free(&new);
 return told;
}

/** set_say_name - One line a name: the value it has now, or else the first that was taken away. */
static int set_say_name(const WpeGitsetChange *c, void *data)
{
 const SetJudge *j = data;
 const SetOne *one = set_changed_of(c->gone ? j->old : j->new, c->name, !c->gone);
 int gone = 0;

 if (!one || one->name != c->name || (c->gone && set_changed_of(j->new, c->name, 1)))
  return 0;
 if (c->gone)
  gone = set_names(j->new, c->name) ? 1 : 2;
 j->name_fn(c->name, c->bare ? NULL : c->value, gone, j->data);
 return 0;
}

int wpe_gitset_changed_names(const char *from, const char *to, WpeGitsetSaid fn, void *data)
{
 SetJudge j;

 memset(&j, 0, sizeof j);
 j.name_fn = fn;
 j.data = data;
 return set_judge(from, to, &j, set_say_name);
}

int wpe_gitset_tracks(const char *from, const char *to)
{
 SetJudge j;

 memset(&j, 0, sizeof j);
 return set_judge(from, to, &j, set_untracked) == 0;
}

int wpe_gitset_changes(const char *from, const char *to, WpeGitsetChanged fn, void *data)
{
 SetJudge j;

 memset(&j, 0, sizeof j);
 j.change_fn = fn;
 j.data = data;
 return set_judge(from, to, &j, set_say_change);
}

int wpe_gitset_is_said(const char *from, const char *to, int argc, char *const *argv)
{
 const int at = set_words(argc, argv);
 SetJudge j;

 if (!at)
  return 0;
 memset(&j, 0, sizeof j);
 j.name = argv[at];
 j.value = argv[at + 1];
 return set_judge(from, to, &j, set_beside) == 0 && j.given == 1;
}
