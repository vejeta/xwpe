/* we_ai_lines.c -- a line of words (we_ai_lines.h). */
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "we_ai_lines.h"
#include "we_fmt.h"
#include "we_path.h"
#include "we_seen.h"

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
 long long v[WPE_SEEN_NUMBERS];
 int i;

 if (!wpe_seen_known(s)) {
  wpe_fmt_add(t, " " LINE_NO_LOOK);
  return;
 }
 wpe_seen_to_numbers(s, v);
 for (i = 0; i < WPE_SEEN_NUMBERS; i++) wpe_fmt_add(t, "%c%lld", i == 0 ? ' ' : ',', v[i]);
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

/** wpe_line_look - The next word as a look (we_ai_lines.h). */
void wpe_line_look(WpeLine *l, WpeSeen *s)
{
 const char *word = wpe_line_word(l);
 long long v[WPE_SEEN_NUMBERS];
 int i;

 wpe_seen_forget(s);
 if (strcmp(word, LINE_NO_LOOK) == 0) return;
 for (i = 0; i < WPE_SEEN_NUMBERS && !l->bad; i++)
  v[i] = line_value(l, &word, i + 1 < WPE_SEEN_NUMBERS ? ',' : '\0', LLONG_MIN, LLONG_MAX);
 if (!l->bad) wpe_seen_from_numbers(s, v);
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
