/* we_ai_lines.c -- a line of words (we_ai_lines.h). */
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "we_ai_lines.h"
#include "we_fmt.h"
#include "we_path.h"
#include "we_seen.h"

/** The numbers of a look. */
#define LINE_LOOK_NUMBERS 16
/** A look that is not known. */
#define LINE_NO_LOOK "-"

/** wpe_line_add_word - Add a blank and a word, escaped. */
void wpe_line_add_word(WpeFmtText *t, const char *word)
{
 wpe_fmt_add(t, " ");
 if (!word[0]) wpe_fmt_add(t, "\\e");
 for (; *word; word++) {
  if (*word == '\\') wpe_fmt_add(t, "\\\\");
  else if (*word == '\n') wpe_fmt_add(t, "\\n");
  else if (*word == ' ') wpe_fmt_add(t, "\\s");
  else wpe_fmt_add_bytes(t, word, 1);
 }
}

/** wpe_line_add_number - Add a blank and a number. */
void wpe_line_add_number(WpeFmtText *t, long long v)
{
 wpe_fmt_add(t, " %lld", v);
}

/** wpe_line_add_look - Add a look as one word: its numbers with commas between. */
void wpe_line_add_look(WpeFmtText *t, const WpeSeen *s)
{
 if (!s->known) {
  wpe_fmt_add(t, " " LINE_NO_LOOK);
  return;
 }
 wpe_fmt_add(t, " %lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld", (long long)s->seen_kind, (long long)s->seen_dev,
             (long long)s->seen_ino, (long long)s->seen_uid, (long long)s->seen_gid, (long long)s->seen_mode,
             (long long)s->seen_size, (long long)s->seen_nlink);
 wpe_fmt_add(t, ",%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld", (long long)s->seen_ctime.tv_sec, (long long)s->seen_ctime.tv_nsec,
             (long long)s->seen_mtime.tv_sec, (long long)s->seen_mtime.tv_nsec, (long long)s->seen_has_birth,
             (long long)s->seen_birth_trust, (long long)s->seen_birth.tv_sec, (long long)s->seen_birth.tv_nsec);
}

/** line_plain - Undo the escapes of a word, in place.  Return: 0, or -1 when it is not an escaped word. */
static int line_plain(char *word)
{
 char *to = word;

 if (!word[0]) return -1;
 if (strcmp(word, "\\e") == 0) {
  word[0] = '\0';
  return 0;
 }
 for (; *word; word++) {
  if (*word != '\\') { *to++ = *word; continue; }
  word++;
  if (*word == '\\') *to++ = '\\';
  else if (*word == 'n') *to++ = '\n';
  else if (*word == 's') *to++ = ' ';
  else return -1;
 }
 *to = '\0';
 return 0;
}

/** wpe_line_begin - Cut a line into its words (we_ai_lines.h). */
int wpe_line_begin(WpeLine *l, const char *root, const char *as, const char *line)
{
 char *text, *next;

 memset(l, 0, sizeof *l);
 l->root = root;
 l->as = as;
 l->own = strdup(line);
 for (text = l->own; text; text = next) {
  next = strchr(text, ' ');
  if (next) *next++ = '\0';
  if (l->n == WPE_LINE_WORDS || line_plain(text) != 0) {
   l->bad = 1;
   return -1;
  }
  l->word[l->n++] = text;
 }
 l->bad = l->n == 0;
 return l->bad ? -1 : 0;
}

/** wpe_line_word - The next word (we_ai_lines.h). */
const char *wpe_line_word(WpeLine *l)
{
 if (l->at < l->n) return l->word[l->at++];
 l->bad = 1;
 return "";
}

/** line_value - A whole decimal number at @word that @end follows; 0 with @bad set when it is none, or out of its range. */
static long long line_value(WpeLine *l, const char **word, char end, long long least, long long most)
{
 char *stop;
 long long v;

 errno = 0;
 v = strtoll(*word, &stop, 10);
 if (stop == *word || *stop != end || errno == ERANGE || v < least || v > most) {
  l->bad = 1;
  return 0;
 }
 *word = stop + (end != '\0');
 return v;
}

/** wpe_line_number - The next word as a number (we_ai_lines.h). */
long long wpe_line_number(WpeLine *l, long long least, long long most)
{
 const char *word = wpe_line_word(l);

 return line_value(l, &word, '\0', least, most);
}

/** line_spelled_plainly - Has the name one "/" between its parts and none at its end? */
static int line_spelled_plainly(const char *path)
{
 size_t n = strlen(path);

 if (path[0] != '/' || n >= WPE_PATH_SIZE || strstr(path, "//")) return 0;
 return n == 1 || path[n - 1] != '/';
}

/** wpe_line_path_below - Is the name the workspace or below it? (we_ai_lines.h) */
int wpe_line_path_below(const char *path, const char *root)
{
 size_t n = strlen(root);
 const char *dots;

 if (!line_spelled_plainly(path) || strncmp(path, root, n) != 0) return 0;
 if (n > 1 && path[n] && path[n] != '/') return 0;
 for (dots = strstr(path, "/.."); dots; dots = strstr(dots + 1, "/.."))
  if (dots[3] == '/' || dots[3] == '\0') return 0;
 return 1;
}

/** wpe_line_path - The next word as a name in the workspace (we_ai_lines.h). */
const char *wpe_line_path(WpeLine *l)
{
 const char *word = wpe_line_word(l);

 if (!wpe_line_path_below(word, l->root) && !(l->as && wpe_line_path_below(word, l->as))) l->bad = 1;
 return word;
}

/** line_birth_trust - The trust in a birth time by its number; one that is not known is the weakest. */
static WpeSeenBirthTrust line_birth_trust(long long v)
{
 if (v < WPE_SEEN_BIRTH_KERNEL || v > WPE_SEEN_BIRTH_ANY_WAY) return WPE_SEEN_BIRTH_ANY_WAY;
 return (WpeSeenBirthTrust)v;
}

/** wpe_line_look - The next word as a look (we_ai_lines.h). */
void wpe_line_look(WpeLine *l, WpeSeen *s)
{
 const char *word = wpe_line_word(l);
 long long v[LINE_LOOK_NUMBERS];
 int i;

 memset(s, 0, sizeof *s);
 if (strcmp(word, LINE_NO_LOOK) == 0) return;
 for (i = 0; i < LINE_LOOK_NUMBERS && !l->bad; i++)
  v[i] = line_value(l, &word, i + 1 < LINE_LOOK_NUMBERS ? ',' : '\0', LLONG_MIN, LLONG_MAX);
 if (l->bad) return;
 s->known = 1;
 s->seen_kind = (mode_t)v[0];
 s->seen_dev = (dev_t)v[1];
 s->seen_ino = (ino_t)v[2];
 s->seen_uid = (uid_t)v[3];
 s->seen_gid = (gid_t)v[4];
 s->seen_mode = (mode_t)v[5];
 s->seen_size = (off_t)v[6];
 s->seen_nlink = (nlink_t)v[7];
 s->seen_ctime.tv_sec = (time_t)v[8];
 s->seen_ctime.tv_nsec = (long)v[9];
 s->seen_mtime.tv_sec = (time_t)v[10];
 s->seen_mtime.tv_nsec = (long)v[11];
 s->seen_has_birth = v[12] != 0;
 s->seen_birth_trust = line_birth_trust(v[13]);
 s->seen_birth.tv_sec = (time_t)v[14];
 s->seen_birth.tv_nsec = (long)v[15];
}

/** wpe_line_digest - The next word as a digest, or as none (we_ai_lines.h). */
void wpe_line_digest(WpeLine *l, char out[WPE_LINE_HEX])
{
 const char *word = wpe_line_word(l);
 size_t n = strlen(word);

 out[0] = '\0';
 if (n == 0) return;
 if (n != WPE_LINE_HEX - 1 || strspn(word, "0123456789abcdef") != n) {
  l->bad = 1;
  return;
 }
 (void)wpe_fmt_shown(out, WPE_LINE_HEX, "%s", word);
}

/** wpe_line_whole - Was every word right, and none left? (we_ai_lines.h) */
int wpe_line_whole(const WpeLine *l)
{
 return !l->bad && l->at == l->n;
}

/** wpe_line_end - Give the line's memory back (we_ai_lines.h). */
void wpe_line_end(WpeLine *l)
{
 free(l->own);
 l->own = NULL;
}
