/* we_gitset.c -- what differs between two texts of a repository's settings.  See we_gitset.h.
 */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "we_fmt.h"
#include "we_gitscan.h"
#include "we_gitset.h"

#define SET_BLANKS    " \t\r"
#define SET_KEY_BYTES "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-"
#define SET_ODD_BYTES "\"\\#;\n"      /* in a value: git may read another one than these bytes */
#define SET_FETCH_FROM "+refs/heads/"
#define SET_FETCH_INTO ":refs/remotes/%.*s/"

/** One change, as set_tell gives it. */
typedef struct {
 const char *name;                /* as git names it: "remote.up.url" */
 const char *value;               /* as the file writes it */
 int gone;                        /* it was in the old text and is not in the new one */
 int odd;                         /* quotes, escapes, a comment beside it: git may read another value */
} WpeGitsetChange;

/** Hears one change; an answer other than 0 ends the walk and is returned. */
typedef int (*WpeGitsetFn)(const WpeGitsetChange *c, void *data);

/** One setting of a text. */
typedef struct {
 char *name;                      /* "section.key" or "section.sub.key" */
 char *value;
 int odd;
} SetOne;

/** The settings of a text, in its order. */
typedef struct {
 SetOne *v;
 size_t n, cap;
 int failed;                      /* out of memory */
} SetAll;

/** Where the reading of a text is. */
typedef struct {
 const char *at;
 char *section;                   /* "remote.up", or "" before the first header */
 int odd;                         /* the header has escapes */
} SetRead;

static void set_free(SetAll *a)
{
 size_t i;

 for (i = 0; i < a->n; i++) {
  free(a->v[i].name);
  free(a->v[i].value);
 }
 free(a->v);
 memset(a, 0, sizeof *a);
}

/** set_add - Keep the setting @key of @section with the @len bytes of @value. */
static void set_add(SetAll *a, const SetRead *r, const char *key, size_t klen, const char *value, size_t len)
{
 SetOne *s;
 char *p;

 if (a->n == a->cap) {
  const size_t more = a->cap ? 2 * a->cap : 32;
  SetOne *v = realloc(a->v, more * sizeof *v);

  if (!v) {
   a->failed = 1;
   return;
  }
  a->v = v;
  a->cap = more;
 }
 s = &a->v[a->n];
 s->name = wpe_fmt_dup("%s.%.*s", r->section, (int)klen, key);
 s->value = wpe_fmt_dup_bytes(value, len);
 if (!s->name || !s->value) {
  free(s->name);
  free(s->value);
  a->failed = 1;
  return;
 }
 for (p = s->name + strlen(r->section) + 1; *p; p++)
  *p = (char)tolower((unsigned char)*p);
 s->odd = r->odd || !klen || strpbrk(s->value, SET_ODD_BYTES) != NULL;
 a->n++;
}

/** set_header - The section a header at @p names, as "remote.up"; @p moves behind it. */
static void set_header(SetRead *r, SetAll *a)
{
 const char *p = r->at + 1;
 const size_t len = strcspn(p, "] \t\"\n");
 const char *sub = p + len + strspn(p + len, SET_BLANKS), *end;
 char *section, *q;

 if (*sub == '"') {
  for (end = ++sub; *end && *end != '"' && *end != '\n'; end++)
   if (*end == '\\' && end[1])
    end++;
  section = wpe_fmt_dup("%.*s.%.*s", (int)len, p, (int)(end - sub), sub);
  r->odd = memchr(sub, '\\', (size_t)(end - sub)) != NULL;
  end += *end == '"';
 } else {
  end = sub;
  section = wpe_fmt_dup_bytes(p, len);
  r->odd = 0;
 }
 if (*end != ']')
  r->odd = 1;
 else
  end++;
 free(r->section);
 r->section = section;
 a->failed |= !section;
 for (q = section; q && *q && *q != '.'; q++)
  *q = (char)tolower((unsigned char)*q);
 r->at = end;
}

/** set_value_end - The end of the value at @p, its further lines included. */
static const char *set_value_end(const char *p)
{
 for (; *p && *p != '\n'; p++)
  if (*p == '\\' && p[1])
   p++;
 return p;
}

/** set_line - Take the header or the setting at the reading's place, which is no blank.  What is neither is
 *  kept too, as an odd one, so that nothing in a text is ever left out of the comparison. */
static void set_line(SetRead *r, SetAll *a)
{
 const char *key = r->at, *value, *end;
 size_t klen = 0;

 if (*key == '[') {
  set_header(r, a);
  return;
 }
 if (*key == '#' || *key == ';') {
  r->at = key + strcspn(key, "\n");
  return;
 }
 klen = strspn(key, SET_KEY_BYTES);
 value = key + klen + strspn(key + klen, SET_BLANKS);
 if (*value == '=')
  value += 1 + strspn(value + 1, SET_BLANKS);
 else if (*value && *value != '\n')
  klen = 0;                       /* no line git writes */
 end = r->at = set_value_end(value);
 while (end > value && strchr(SET_BLANKS, end[-1]))
  end--;
 set_add(a, r, key, klen, value, (size_t)(end - value));
}

/** set_read - Every setting of @text.  Return: 0, or -1 out of memory (nothing to free). */
static int set_read(const char *text, SetAll *a)
{
 SetRead r;

 memset(a, 0, sizeof *a);
 r.at = text;
 r.odd = 0;
 r.section = wpe_fmt_dup_bytes("", 0);
 a->failed = !r.section;
 while (!a->failed) {
  r.at += strspn(r.at, SET_BLANKS "\n");
  if (!*r.at)
   break;
  set_line(&r, a);
 }
 free(r.section);
 if (!a->failed)
  return 0;
 set_free(a);
 return -1;
}

/** set_count - How often @s is among the first @n settings of @a. */
static size_t set_count(const SetAll *a, size_t n, const SetOne *s)
{
 size_t i, found = 0;

 for (i = 0; i < n; i++)
  found += strcmp(a->v[i].name, s->name) == 0 && strcmp(a->v[i].value, s->value) == 0;
 return found;
}

/** set_tell - Tell @fn every setting of @a that @other has not as often. */
static int set_tell(const SetAll *a, const SetAll *other, int gone, WpeGitsetFn fn, void *data)
{
 WpeGitsetChange c;
 size_t i;
 int told = 0;

 for (i = 0; i < a->n && !told; i++) {
  if (set_count(a, i + 1, &a->v[i]) <= set_count(other, other->n, &a->v[i]))
   continue;
  c.name = a->v[i].name;
  c.value = a->v[i].value;
  c.odd = a->v[i].odd;
  c.gone = gone;
  told = fn(&c, data);
 }
 return told;
}

/** set_tell_both - Tell @fn what was taken away, then what was added. */
static int set_tell_both(const SetAll *old, const SetAll *new, WpeGitsetFn fn, void *data)
{
 const int told = set_tell(old, new, 1, fn, data);

 return told ? told : set_tell(new, old, 0, fn, data);
}

/** What the judges of one change look at. */
typedef struct {
 const SetAll *old, *new;
 int argc;
 char *const *argv;
 char *said;                      /* receives the change nobody was shown */
 size_t n;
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
 size_t i;

 for (i = 0; i < a->n; i++)
  if (strcmp(a->v[i].name, name) == 0)
   return 1;
 return 0;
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

/** set_word - Is the text of @len bytes at @text one of the words the user saw? */
static int set_word(const SetJudge *j, const char *text, size_t len)
{
 int i;

 for (i = 0; i < j->argc; i++)
  if (strlen(j->argv[i]) == len && strncasecmp(j->argv[i], text, len) == 0)
   return 1;
 return 0;
}

/** set_had_value - Was @value the value of a setting before: a renamed remote keeps its address? */
static int set_had_value(const SetAll *old, const char *value)
{
 size_t i;

 for (i = 0; i < old->n; i++)
  if (strcmp(old->v[i].value, value) == 0)
   return 1;
 return 0;
}

/** set_follows - Does git itself write @c beside what the words say: a remote's fetch line, a used submodule? */
static int set_follows(const WpeGitsetChange *c, const char *sub, int slen, const char *key)
{
 char *into;
 int same;

 if (strncmp(c->name, "submodule.", 10) == 0)
  return strcmp(key, "active") == 0 && strcmp(c->value, "true") == 0;
 if (strncmp(c->name, "remote.", 7) != 0 || strcmp(key, "fetch") != 0)
  return 0;
 into = wpe_fmt_dup(SET_FETCH_INTO, slen, sub);
 same = into && strncmp(c->value, SET_FETCH_FROM, strlen(SET_FETCH_FROM)) == 0 && strstr(c->value, into) != NULL;
 free(into);
 return same;
}

/** set_is_plain - Does @c name no program, now or for git's next run? */
static int set_is_plain(const WpeGitsetChange *c, const char *key)
{
 const char *dot = strchr(c->name, '.');
 char *flat = wpe_fmt_dup("%.*s.%s", dot ? (int)(dot - c->name) : 0, c->name, key);
 const int plain = flat && !c->odd && wpe_git_setting_is_plain(flat, c->value);

 free(flat);
 return plain;
}

/** set_shown - Did the words show @c, or does git write it beside what they say? */
static int set_shown(const WpeGitsetChange *c, const SetJudge *j)
{
 const char *sub, *key;
 int slen, named, value;

 key = set_part(c->name, &sub, &slen);
 named = set_word(j, c->name, strlen(c->name));
 if (set_is_tracking(c, j->new) || (c->gone && named))
  return 1;
 if (c->gone)
  return (slen && set_word(j, sub, (size_t)slen)) || set_names(j->new, c->name);
 value = set_word(j, c->value, strlen(c->value));
 if (!set_is_plain(c, key))
  return !c->odd && named && value;
 return value || set_follows(c, sub, slen, key) ||
        (set_had_value(j->old, c->value) && slen && set_word(j, sub, (size_t)slen));
}

/** set_say_unshown - Ends the walk at a change nobody was shown, and names it. */
static int set_say_unshown(const WpeGitsetChange *c, void *data)
{
 const SetJudge *j = data;

 if (set_shown(c, j))
  return 0;
 wpe_fmt_shown(j->said, j->n, c->gone ? "%s = %s (taken away)" : "%s = %s", c->name, c->value);
 return 1;
}

/** set_judge - Walk the changes with @fn, which looks at both texts. */
static int set_judge(const char *from, const char *to, SetJudge *j, WpeGitsetFn fn)
{
 SetAll old, new;
 int told;

 if (set_read(from, &old) != 0)
  return -1;
 if (set_read(to, &new) != 0) {
  set_free(&old);
  return -1;
 }
 j->old = &old;
 j->new = &new;
 told = set_tell_both(&old, &new, fn, j);
 set_free(&old);
 set_free(&new);
 return told;
}

int wpe_gitset_tracks(const char *from, const char *to)
{
 SetJudge j;

 memset(&j, 0, sizeof j);
 return set_judge(from, to, &j, set_untracked) == 0;
}

int wpe_gitset_unshown(const char *from, const char *to, int argc, char *const *argv, char *name, size_t n)
{
 SetJudge j;

 memset(&j, 0, sizeof j);
 j.argc = argc;
 j.argv = argv;
 j.said = name;
 j.n = n;
 return set_judge(from, to, &j, set_say_unshown);
}
