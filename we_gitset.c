/* we_gitset.c -- what differs between two texts of a repository's settings.  See we_gitset.h.
 *
 * The reader follows git's own, and where it is not sure it says so: a header or a key git would not take,
 * and a line with a carriage return of its own, are kept as odd entries, which no words ever show.  Each
 * text is read once and then looked at through sorted views, so that a large one does not hold the editor.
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
#define SET_ODD_BYTES  "\"\\#;\n"      /* in a value: git may read another one than these bytes */
#define SET_BOM        "\xef\xbb\xbf"
#define SET_STRANGE    "(a line git may not read)"
#define SET_SECTION_MAX 1024           /* a text with a longer header is not judged, but asked */
#define SET_FETCH_FROM "+refs/heads/"
#define SET_FETCH_INTO ":refs/remotes/%.*s/"
#define SET_NONE       ((size_t)-1)
#define SET_LOOKS_MAX  1000            /* old settings of one value looked at for a change; behind them it is asked */

/** One change, as set_tell gives it. */
typedef struct {
 const char *name;                /* as git names it: "remote.up.url" */
 const char *value;               /* as the file writes it */
 int bare;                        /* a key with no "=", which git reads otherwise than an empty value */
 int gone;                        /* it was in the old text and is not in the new one */
 int odd;                         /* quotes, escapes, a comment beside it: git may read another value */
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
 int renewed;                     /* the first of its name in the new text, and one of the name has no mate */
} SetOne;

/** The settings of a text, in its order, and two sorted views of them. */
typedef struct {
 SetOne *v;
 SetOne **by_name;                /* by name, then as in the text */
 SetOne **by_value;               /* by value, then as in the text */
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
 free(a->by_value);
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

/** set_keep - Take @name, which is owned from here on, with the @len bytes of @value. */
static SetOne *set_keep(SetAll *a, char *name, const char *value, size_t len)
{
 SetOne *s = set_room(a);
 char *copy = wpe_fmt_dup_bytes(value, len);

 if (!s || !name || !copy) {
  free(name);
  free(copy);
  a->failed = 1;
  return NULL;
 }
 memset(s, 0, sizeof *s);
 s->name = name;
 s->value = copy;
 s->mate = SET_NONE;
 a->n++;
 return s;
}

/** set_strange - Keep the @len bytes at @text, which git may not read, so that a change to them is asked. */
static void set_strange(SetAll *a, const char *text, size_t len)
{
 SetOne *s = set_keep(a, wpe_fmt_dup("%s", SET_STRANGE), text, len);

 if (s)
  s->odd = 1;
}

/** set_add - Keep the setting @key of the reading's section with the @len bytes of @value. */
static SetOne *set_add(SetAll *a, const SetRead *r, const char *key, size_t klen, const char *value, size_t len)
{
 SetOne *s = set_keep(a, wpe_fmt_dup("%s.%.*s", r->section, (int)klen, key), value, len);
 char *p;

 if (!s)
  return NULL;
 for (p = s->name + strlen(r->section) + 1; *p; p++)
  *p = (char)tolower((unsigned char)*p);
 s->odd = r->odd || strpbrk(s->value, SET_ODD_BYTES) != NULL;
 return s;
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

/** set_line - Take the header or the setting at the reading's place, which is no blank.  What is neither is
 *  kept too, as an odd one, so that nothing in a text is ever left out of the comparison. */
static void set_line(SetRead *r, SetAll *a)
{
 const char *key = r->at, *value, *end;
 SetOne *s;
 size_t klen;
 int bare = 1, odd;

 if (*key == '[') {
  set_header(r, a);
  return;
 }
 if (*key == '#' || *key == ';') {
  r->at = key + strcspn(key, "\n");
  return;
 }
 klen = strspn(key, SET_KEY_BYTES);
 odd = !klen || !isalpha((unsigned char)*key);
 value = key + klen + strspn(key + klen, SET_BLANKS);
 if (*value == '=') {
  bare = 0;
  value += 1 + strspn(value + 1, SET_BLANKS);
 } else if (*value && *value != '\n') {
  klen = 0;                       /* no line git writes */
  odd = 1;
 }
 end = r->at = set_value_end(value);
 while (end > value && strchr(SET_BLANKS, end[-1]))
  end--;
 s = set_add(a, r, key, klen, value, (size_t)(end - value));
 if (!s)
  return;
 s->bare = bare;
 s->odd |= odd;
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

/** set_by_value - qsort: by value, then in the order of the text. */
static int set_by_value(const void *x, const void *y)
{
 const SetOne *a = *(SetOne *const *)x, *b = *(SetOne *const *)y;
 const int c = strcmp(a->value, b->value);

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
 if (!a->failed && (a->by_name = set_sort(a, set_by_name)) && (a->by_value = set_sort(a, set_by_value)))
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

/** set_mark_renewed - Mark each name of @new that has a changed setting, on its first one, so that the judge
 *  of one that is gone need not look at all of them. */
static void set_mark_renewed(SetAll *new)
{
 size_t i, first = 0;

 for (i = 0; i < new->n; i++) {
  if (strcmp(new->by_name[i]->name, new->by_name[first]->name) != 0)
   first = i;
  if (new->by_name[i]->mate == SET_NONE)
   new->by_name[first]->renewed = 1;
 }
}

/** set_is_renewed - Has a setting of the name @name another value in @new, or one more? */
static int set_is_renewed(const SetAll *new, const char *name)
{
 const size_t first = set_first(new, name);

 return first < new->n && new->by_name[first]->renewed;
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

/** set_tell_both - Tell @fn what was taken away, then what was added. */
static int set_tell_both(const SetAll *old, const SetAll *new, WpeGitsetFn fn, void *data)
{
 const int told = set_tell(old, 1, fn, data);

 return told ? told : set_tell(new, 0, fn, data);
}

/** What the judges of one change look at. */
typedef struct {
 const SetAll *old, *new;
 int argc;
 char *const *argv;
 WpeGitsetMore more_fn;           /* hears the changes nobody was shown, or NULL */
 void *more_data;
 int *more;                       /* set when there was one */
 WpeGitsetSaid name_fn;           /* hears the changed names */
 void *name_data;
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

/** set_is_tracking - Is @c a branch's tracking of a known remote, or the end of one? */
static int set_is_tracking(const WpeGitsetChange *c, const SetAll *new)
{
 const char *sub, *key;
 int slen;

 key = set_part(c->name, &sub, &slen);
 if (strncmp(c->name, "branch.", 7) != 0 || !slen || c->odd)
  return 0;
 if (strcmp(key, "remote") == 0)
  return c->gone || strcmp(c->value, ".") == 0 || set_names_remote(new, c->value);
 if (strcmp(key, "merge") == 0)
  return c->gone || strncmp(c->value, "refs/", 5) == 0;
 return strcmp(key, "rebase") == 0;
}

/** set_untracked - Ends the walk at a change that is no tracking. */
static int set_untracked(const WpeGitsetChange *c, void *data)
{
 return !set_is_tracking(c, ((const SetJudge *)data)->new);
}

/** set_word - Is the text of @len bytes at @text, letter for letter, one of the words the user saw? */
static int set_word(const SetJudge *j, const char *text, size_t len)
{
 int i;

 for (i = 0; i < j->argc; i++)
  if (strlen(j->argv[i]) == len && memcmp(j->argv[i], text, len) == 0)
   return 1;
 return 0;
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

/** set_named - Is one of the words the user saw the name @name? */
static int set_named(const SetJudge *j, const char *name)
{
 int i;

 for (i = 0; i < j->argc; i++)
  if (set_same_name(j->argv[i], name))
   return 1;
 return 0;
}

/** set_named_with - Do the words hold the name of @c and, somewhere behind it, its value? */
static int set_named_with(const SetJudge *j, const WpeGitsetChange *c)
{
 int i, named = 0;

 for (i = 0; i < j->argc; i++) {
  if (named && strcmp(j->argv[i], c->value) == 0)
   return 1;
  named |= set_same_name(j->argv[i], c->name);
 }
 return 0;
}

/** set_word_in - Is @word one of @list, which ends with NULL? */
static int set_word_in(const char *word, const char *const *list)
{
 for (; *list; list++)
  if (strcmp(word, *list) == 0)
   return 1;
 return 0;
}

/** set_word_is_given - Is @word one of the options of @list with its value behind a "="? */
static int set_word_is_given(const char *word, const char *const *list)
{
 const char *eq = strchr(word, '=');

 for (; eq && *list; list++)
  if (strlen(*list) == (size_t)(eq - word) && strncmp(word, *list, (size_t)(eq - word)) == 0)
   return 1;
 return 0;
}

/** set_config_at - Where the words of `config` begin in the git line @argv; 0 for another command, and for
 *  an option of git's that is not known, since its value could be taken for the command. */
static int set_config_at(int argc, char *const *argv)
{
 static const char *const valued[] = { "-C", "-c", "--git-dir", "--work-tree", "--namespace", "--config-env",
                                       NULL };
 static const char *const flags[] = { "-p", "--paginate", "-P", "--no-pager", "--bare", "--no-replace-objects",
                                      "--literal-pathspecs", "--no-optional-locks", NULL };
 int i;

 for (i = 1; i < argc && argv[i][0] == '-'; i++) {
  if (set_word_in(argv[i], valued))
   i++;
  else if (!set_word_in(argv[i], flags) && !set_word_is_given(argv[i], valued))
   return 0;
 }
 return i < argc && strcmp(argv[i], "config") == 0 ? i + 1 : 0;
}

/** What one option of `config` says about the setting the line sets. */
typedef enum { SET_OPTION_UNKNOWN, SET_OPTION_PLAIN, SET_OPTION_ADDS, SET_OPTION_ELSEWHERE } SetOption;

/** set_config_option - Read the option at argv[*@i] of `config`; *@i moves past a value of its own.
 *  An option that reads or takes away, an abbreviation and one that is not known are all _UNKNOWN. */
static SetOption set_config_option(int argc, char *const *argv, int *i)
{
 static const char *const flags[] = { "--local", "--replace-all", "--append", "--all", "--fixed-value", "--bool",
                                      "--int", "--bool-or-int", "--path", "--expiry-date", "--bool-or-str",
                                      "--no-type", "-z", "--null", "--includes", "--no-includes", NULL };
 static const char *const valued[] = { "--type", "--comment", "--value", NULL };
 static const char *const away[] = { "--global", "--system", "--worktree", NULL };
 static const char *const away_valued[] = { "-f", "--file", NULL };
 const char *word = argv[*i];

 if (strcmp(word, "--add") == 0)
  return SET_OPTION_ADDS;
 if (set_word_in(word, flags) || set_word_is_given(word, valued))
  return SET_OPTION_PLAIN;
 if (set_word_in(word, away) || set_word_is_given(word, away_valued))
  return SET_OPTION_ELSEWHERE;
 if (*i + 1 >= argc || (!set_word_in(word, valued) && !set_word_in(word, away_valued)))
  return SET_OPTION_UNKNOWN;
 ++*i;
 return set_word_in(word, valued) ? SET_OPTION_PLAIN : SET_OPTION_ELSEWHERE;
}

WpeGitsetSets wpe_gitset_words_set(int argc, char *const *argv, const char **name, const char **value)
{
 WpeGitsetSets sets = WPE_GITSET_SETS_HERE;
 int i = set_config_at(argc, argv), most = 3;    /* the name, the value and which value it replaces */

 if (!i)
  return WPE_GITSET_SETS_NONE;
 if (i < argc && strcmp(argv[i], "set") == 0) {  /* the subcommand only right behind `config` */
  i++;
  most = 2;
 }
 for (; i < argc && argv[i][0] == '-'; i++) {
  SetOption option;

  if (strcmp(argv[i], "--") == 0) {
   i++;
   break;
  }
  option = set_config_option(argc, argv, &i);
  if (option == SET_OPTION_UNKNOWN)
   return WPE_GITSET_SETS_NONE;
  if (option == SET_OPTION_ADDS)
   most = 2;
  else if (option == SET_OPTION_ELSEWHERE)
   sets = WPE_GITSET_SETS_ELSEWHERE;
 }
 if (argc - i < 2 || argc - i > most || !strchr(argv[i], '.'))
  return WPE_GITSET_SETS_NONE;                   /* behind the name git takes every word for what it is */
 *name = argv[i];
 *value = argv[i + 1];
 return sets;
}

/** set_words_set - Do the words set @c in the repository's settings: its name, to its value? */
static int set_words_set(const WpeGitsetChange *c, const SetJudge *j)
{
 const char *name, *value;

 return !c->bare && wpe_gitset_words_set(j->argc, j->argv, &name, &value) == WPE_GITSET_SETS_HERE &&
        set_same_name(name, c->name) && strcmp(value, c->value) == 0;
}

/** set_section_removed -Did the words say to remove the whole section @name lies in? */
static int set_section_removed(const SetJudge *j, const char *name)
{
 const char *last = strrchr(name, '.');
 int i;

 for (i = 0; last && i < j->argc; i++)
  if (strcmp(j->argv[i], "--remove-section") == 0 || strcmp(j->argv[i], "remove-section") == 0)
   return set_word(j, name, (size_t)(last - name));
 return 0;
}

/** set_is_tail - Is the submodule's name @sub what git calls one that comes from the address @url? */
static int set_is_tail(const char *url, const char *sub, size_t slen)
{
 static const char git[] = ".git";
 size_t len = strlen(url);

 while (len && url[len - 1] == '/')
  len--;
 if (len > strlen(git) && strncmp(url + len - strlen(git), git, strlen(git)) == 0)
  len -= strlen(git);
 return len > slen && url[len - slen - 1] == '/' && memcmp(url + len - slen, sub, slen) == 0;
}

/** set_same_kind -Do the two names differ at most in what lies between section and key: remote.A.url, remote.B.url? */
static int set_same_kind(const char *a, const char *b)
{
 const size_t head = strcspn(a, ".");

 return strcspn(b, ".") == head && memcmp(a, b, head) == 0 && strcmp(strrchr(a, '.'), strrchr(b, '.')) == 0;
}

/** set_was_there - Did the value of @c stand in the old text under its name, or under one of its kind that is
 *  taken away now: a renamed remote keeps its address?  The value of any other setting is news in this place. */
static int set_was_there(const WpeGitsetChange *c, const SetAll *old)
{
 size_t low = 0, high = old->n;
 int looks = 0;

 while (low < high) {
  const size_t mid = low + (high - low) / 2;

  if (strcmp(old->by_value[mid]->value, c->value) < 0)
   low = mid + 1;
  else
   high = mid;
 }
 for (; looks < SET_LOOKS_MAX && low < old->n && strcmp(old->by_value[low]->value, c->value) == 0; low++) {
  const SetOne *was = old->by_value[low];

  looks++;

  if (was->bare == c->bare &&
      (strcmp(was->name, c->name) == 0 ||
       (was->mate == SET_NONE && strchr(was->name, '.') && set_same_kind(was->name, c->name))))
   return 1;
 }
 return 0;
}

/** set_submodule_shown - Did the words show the submodule @sub: its name, or the address it takes its name from? */
static int set_submodule_shown(const SetJudge *j, const char *sub, int slen)
{
 char *name;
 const SetOne *url;

 if (set_word(j, sub, (size_t)slen))
  return 1;
 name = wpe_fmt_dup("submodule.%.*s.url", slen, sub);
 url = name ? set_last(j->new, name) : NULL;
 free(name);
 return url && set_word(j, url->value, strlen(url->value)) && set_is_tail(url->value, sub, (size_t)slen);
}

/** set_follows - Does git itself write @c beside what the words say of the same remote or submodule: a
 *  remote's fetch line, a submodule in use? */
static int set_follows(const WpeGitsetChange *c, const SetJudge *j, const char *sub, int slen, const char *key)
{
 char *into;
 int same;

 if (strncmp(c->name, "submodule.", 10) == 0)
  return strcmp(key, "active") == 0 && strcmp(c->value, "true") == 0 && set_submodule_shown(j, sub, slen);
 if (strncmp(c->name, "remote.", 7) != 0 || strcmp(key, "fetch") != 0 || !set_word(j, sub, (size_t)slen))
  return 0;
 into = wpe_fmt_dup(SET_FETCH_INTO, slen, sub);
 same = into && strncmp(c->value, SET_FETCH_FROM, strlen(SET_FETCH_FROM)) == 0 && strstr(c->value, into) != NULL;
 free(into);
 return same;
}

int wpe_gitset_name_careful(const char *name, const char *value)
{
 const char *dot = strchr(name, '.'), *sub;
 char *flat, *p;
 int slen, careful;

 if (!dot)
  return 0;
 flat = wpe_fmt_dup("%.*s.%s", (int)(dot - name), name, set_part(name, &sub, &slen));
 if (!flat)
  return 1;
 for (p = flat; *p; p++)
  *p = (char)tolower((unsigned char)*p);
 careful = !wpe_git_setting_is_plain(flat, value);
 free(flat);
 return careful;
}

/** set_is_plain - Does @c name no program, now or for git's next run? */
static int set_is_plain(const WpeGitsetChange *c)
{
 return !c->odd && strchr(c->name, '.') && !wpe_gitset_name_careful(c->name, c->bare ? "true" : c->value);
}

/**
 * set_place_shown - Did the words say where the value of @c goes?
 *
 * What the user gets: a yes to `git remote add up URL` gives that address to "up" and to no other remote.
 * A submodule takes its name from the address when the words give no path, and a renamed remote is
 * renamed where a branch pushes to it too.  An address to push to is one only behind --push.
 */
static int set_place_shown(const WpeGitsetChange *c, const SetJudge *j, const char *sub, int slen, const char *key)
{
 static const char push[] = "--push";

 if (strcmp(key, "pushdefault") == 0 || strcmp(key, "pushremote") == 0)
  return set_names_remote(j->new, c->value);
 if (!slen)
  return 0;
 if (strncmp(c->name, "submodule.", 10) == 0)
  return set_word(j, sub, (size_t)slen) || set_is_tail(c->value, sub, (size_t)slen);
 return strncmp(c->name, "remote.", 7) == 0 && set_word(j, sub, (size_t)slen) &&
        (strcmp(key, "pushurl") != 0 || set_word(j, push, strlen(push)));
}

/** set_gone_shown - Did the words show that @c is taken away: its name, its remote, its whole section, or a
 *  new value in its place, which is judged itself? */
static int set_gone_shown(const WpeGitsetChange *c, const SetJudge *j, const char *sub, int slen)
{
 return set_named(j, c->name) || (slen && set_word(j, sub, (size_t)slen)) ||
        set_is_renewed(j->new, c->name) || set_section_removed(j, c->name);
}

/** set_shown - Did the words show @c, or does git write it beside what they say? */
static int set_shown(const WpeGitsetChange *c, const SetJudge *j)
{
 const char *sub, *key;
 int slen;

 if (strcmp(c->name, SET_STRANGE) == 0)
  return 0;
 key = set_part(c->name, &sub, &slen);
 if (set_is_tracking(c, j->new))
  return 1;
 if (c->gone)
  return set_gone_shown(c, j, sub, slen);
 if (!set_is_plain(c))
  return !c->odd && set_words_set(c, j);         /* a program: only where git's own order puts it */
 if (!c->bare && (set_named_with(j, c) ||
                  (set_word(j, c->value, strlen(c->value)) && set_place_shown(c, j, sub, slen, key))))
  return 1;
 return set_follows(c, j, sub, slen, key) || (slen && set_word(j, sub, (size_t)slen) && set_was_there(c, j->old));
}

/** set_say_unshown - Name a change nobody was shown; the walk goes on to the next one. */
static int set_say_unshown(const WpeGitsetChange *c, void *data)
{
 const SetJudge *j = data;

 if (set_shown(c, j))
  return 0;
 *j->more = 1;
 if (j->more_fn)
  j->more_fn(c->name, c->bare ? NULL : c->value, c->gone, !c->gone && !set_is_plain(c), j->more_data);
 return 0;
}

/** set_judge - Walk the changes with @fn, which looks at both texts. */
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
   set_mark_renewed(&new);
   j->old = &old;
   j->new = &new;
   told = set_tell_both(&old, &new, fn, j);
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
 j->name_fn(c->name, c->bare ? NULL : c->value, gone, j->name_data);
 return 0;
}

int wpe_gitset_changed_names(const char *from, const char *to, WpeGitsetSaid fn, void *data)
{
 SetJudge j;

 memset(&j, 0, sizeof j);
 j.name_fn = fn;
 j.name_data = data;
 return set_judge(from, to, &j, set_say_name);
}

int wpe_gitset_tracks(const char *from, const char *to)
{
 SetJudge j;

 memset(&j, 0, sizeof j);
 return set_judge(from, to, &j, set_untracked) == 0;
}

int wpe_gitset_unshown(const char *from, const char *to, int argc, char *const *argv, WpeGitsetMore fn, void *data)
{
 SetJudge j;
 int more = 0;

 memset(&j, 0, sizeof j);
 j.argc = argc;
 j.argv = argv;
 j.more_fn = fn;
 j.more_data = data;
 j.more = &more;
 return set_judge(from, to, &j, set_say_unshown) < 0 ? -1 : more;
}
