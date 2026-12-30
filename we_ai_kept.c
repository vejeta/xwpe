/* we_ai_kept.c -- the list of a review that was not answered, as it is kept on disk.  See we_ai_kept.h. */
#include "config.h"

#include <stdlib.h>
#include <string.h>

#include "we_ai_kept.h"
#include "we_fmt.h"

#define KEPT_FIRST_LINE "xwpe-review 2"
#define KEPT_FIRST_FORM "xwpe-review 1"      /* without the bits as the run left them: still read */
#define KEPT_LAST_LINE  "end"
#define KEPT_ROOT       "root "
#define KEPT_STOPPED    "stopped "           /* only when a look stopped at its limit */
#define KEPT_FOLDER     "folder "
#define KEPT_FOLDER_ASKS "FOLDER "
#define KEPT_FILES_MAX  1000000000L
#define KEPT_NONE       "-"
#define KEPT_CAP_FIRST  16
#define KEPT_MODE_MAX   07777L
#define KEPT_IMAGE_MAX  1000000L

/** kept_escaped - A name on one line: a backslash and a line break are written with a backslash. */
static char *kept_escaped(const char *name)
{
 char *out = malloc(2 * strlen(name) + 1), *to = out;

 if (!out) return NULL;
 for (; *name; name++) {
  if (*name == '\\' || *name == '\n') *to++ = '\\';
  *to++ = *name == '\n' ? 'n' : *name;
 }
 *to = '\0';
 return out;
}

/** kept_plain - The name an escaped one stands for, malloc'd; NULL when it is not one, or out of memory. */
static char *kept_plain(const char *line)
{
 char *out = malloc(strlen(line) + 1), *to = out;

 if (!out) return NULL;
 for (; *line; line++) {
  if (*line != '\\') { *to++ = *line; continue; }
  line++;
  if (*line != '\\' && *line != 'n') { free(out); return NULL; }
  *to++ = *line == 'n' ? '\n' : '\\';
 }
 *to = '\0';
 return out;
}

int wpe_kept_begin(WpeKeptList *l, const char *root)
{
 memset(l, 0, sizeof *l);
 l->root = strdup(root);
 return l->root ? 0 : -1;
}

int wpe_kept_add(WpeKeptList *l, const WpeKeptFile *f)
{
 WpeKeptFile *grown;

 if (l->n == l->cap) {
  int cap = l->cap ? l->cap * 2 : KEPT_CAP_FIRST;

  grown = realloc(l->file, (size_t)cap * sizeof *grown);
  if (!grown) return -1;
  l->file = grown;
  l->cap = cap;
 }
 l->file[l->n] = *f;
 l->file[l->n].path = strdup(f->path);
 if (!l->file[l->n].path) return -1;
 l->n++;
 return 0;
}

int wpe_kept_add_folder(WpeKeptList *l, const char *path, int asks)
{
 if (l->folders == l->folders_cap) {
  int cap = l->folders_cap ? l->folders_cap * 2 : KEPT_CAP_FIRST;
  WpeKeptFolder *grown = realloc(l->folder, (size_t)cap * sizeof *grown);

  if (!grown) return -1;
  l->folder = grown;
  l->folders_cap = cap;
 }
 l->folder[l->folders].asks = asks;
 l->folder[l->folders].path = strdup(path);
 if (!l->folder[l->folders].path) return -1;
 l->folders++;
 return 0;
}

const WpeKeptFolder *wpe_kept_find_folder(const WpeKeptList *l, const char *path)
{
 int i;

 for (i = 0; i < l->folders; i++)
  if (strcmp(l->folder[i].path, path) == 0) return &l->folder[i];
 return NULL;
}

WpeKeptFile *wpe_kept_find(const WpeKeptList *l, const char *path)
{
 int i;

 for (i = 0; i < l->n; i++)
  if (strcmp(l->file[i].path, path) == 0) return &l->file[i];
 return NULL;
}

/** The letters of the list, and the same for a file that may be the user's own doing. */
#define KEPT_LETTERS      "endxmglfoktuvwi"
#define KEPT_LETTERS_ASKS "ENDXMGLFOKTUVWI"
/** The letters of a name with an old text, and in the same order those of a name that was a link: its copy holds where it led. */
#define KEPT_OLD_FILE     "ekdo"
#define KEPT_OLD_LINK     "tuvw"
#define KEPT_LINK_OVER    'k'          /* WPE_KEPT_CHANGED: the run left a link under the name, @after is that link's */
#define KEPT_HIS_OVER     'o'          /* WPE_KEPT_CHANGED: the run put a file of his in the place of the old one */
#define KEPT_IN_GIT       'g'          /* WPE_KEPT_ALONE with its old text still in git */
#define KEPT_LINKED_IN    'l'          /* WPE_KEPT_MADE, a name for a file that has another one elsewhere */
#define KEPT_MADE_LINK    'i'          /* WPE_KEPT_MADE, and what was made is a link: @after is that link's */
#define KEPT_SHUT_FOLDER  'f'          /* WPE_KEPT_BITS of a folder, with its mark */

/** kept_letter - The letter that says what the run did to a file. */
static char kept_letter(const WpeKeptFile *f)
{
 const char *at = strchr(KEPT_LETTERS, (char)f->what);

 if (f->pending && f->what == WPE_KEPT_ALONE) at = strchr(KEPT_LETTERS, KEPT_IN_GIT);
 if (f->linked_in && f->what == WPE_KEPT_MADE) at = strchr(KEPT_LETTERS, KEPT_LINKED_IN);
 if (f->link && f->after[0] && f->what == WPE_KEPT_MADE) at = strchr(KEPT_LETTERS, KEPT_MADE_LINK);
 if (f->mark[0] && f->what == WPE_KEPT_BITS) at = strchr(KEPT_LETTERS, KEPT_SHUT_FOLDER);
 if (f->his_over && f->what == WPE_KEPT_CHANGED) at = strchr(KEPT_LETTERS, KEPT_HIS_OVER);
 if (f->link && f->after[0] && f->what == WPE_KEPT_CHANGED) at = strchr(KEPT_LETTERS, KEPT_LINK_OVER);
 if (f->was_link && at && strchr(KEPT_OLD_FILE, *at)) at = strchr(KEPT_LETTERS, KEPT_OLD_LINK[strchr(KEPT_OLD_FILE, *at) - KEPT_OLD_FILE]);
 if (at &&!f->asks) return *at;
 return f->asks && at ? KEPT_LETTERS_ASKS[at - KEPT_LETTERS] : (char)f->what;
}

/** kept_letter_read - Take a letter back.  Return: 0, or -1 when it is none. */
static int kept_letter_read(WpeKeptFile *f, const char *word)
{
 const char *at = strlen(word) == 1 ? strchr(KEPT_LETTERS_ASKS, *word) : NULL;

 f->asks = at != NULL;
 if (!at && (strlen(word) != 1 || !strchr(KEPT_LETTERS, *word))) return -1;
 f->what = (WpeKeptWhat)(at ? KEPT_LETTERS[at - KEPT_LETTERS_ASKS] : *word);
 at = strchr(KEPT_OLD_LINK, (char)f->what);
 f->was_link = at != NULL;
 if (at) f->what = (WpeKeptWhat)KEPT_OLD_FILE[at - KEPT_OLD_LINK];
 f->pending = (char)f->what == KEPT_IN_GIT;
 if (f->pending) f->what = WPE_KEPT_ALONE;
 f->linked_in = (char)f->what == KEPT_LINKED_IN;
 if (f->linked_in) f->what = WPE_KEPT_MADE;
 f->his_over = (char)f->what == KEPT_HIS_OVER;
 if (f->his_over) f->what = WPE_KEPT_CHANGED;
 f->link = (char)f->what == KEPT_LINK_OVER || (char)f->what == KEPT_MADE_LINK;
 if (f->link) f->what = (char)f->what == KEPT_MADE_LINK ? WPE_KEPT_MADE : WPE_KEPT_CHANGED;
 return 0;
}

/** kept_add_mode - Permission bits and a blank. */
static void kept_add_mode(WpeFmtText *t, long mode)
{
 if (mode == WPE_KEPT_NO_MODE) wpe_fmt_add(t, KEPT_NONE " ");
 else                          wpe_fmt_add(t, "%lo ", (unsigned long)mode);
}

/** kept_add_file - One file's line. */
static int kept_add_file(WpeFmtText *t, const WpeKeptFile *f)
{
 const char *left_as = f->mark[0] && f->what == WPE_KEPT_BITS ? f->mark : f->after;
 char *name = kept_escaped(f->path);

 if (!name) return -1;
 wpe_fmt_add(t, "%c ", kept_letter(f));
 if (f->image == WPE_KEPT_NO_IMAGE) wpe_fmt_add(t, KEPT_NONE " " KEPT_NONE " ");
 else                               wpe_fmt_add(t, "%d %s ", f->image, f->copy);
 kept_add_mode(t, f->mode);
 kept_add_mode(t, f->left);
 wpe_fmt_add(t, "%s ", left_as[0] ? left_as : KEPT_NONE);
 wpe_fmt_add_bytes(t, name, strlen(name));
 wpe_fmt_add_bytes(t, "\n", 1);
 free(name);
 return 0;
}

/** kept_add_folder_line - One folder's line. */
static int kept_add_folder_line(WpeFmtText *t, const WpeKeptFolder *folder)
{
 const char *word = folder->asks ? KEPT_FOLDER_ASKS : KEPT_FOLDER;
 char *name = kept_escaped(folder->path);

 if (!name) return -1;
 wpe_fmt_add_bytes(t, word, strlen(word));
 wpe_fmt_add_bytes(t, name, strlen(name));
 wpe_fmt_add_bytes(t, "\n", 1);
 free(name);
 return 0;
}

char *wpe_kept_text(const WpeKeptList *l)
{
 WpeFmtText t;
 char *root = kept_escaped(l->root);
 int i, failed = root == NULL;

 wpe_fmt_begin_heap(&t);
 if (!failed) {
  wpe_fmt_add(&t, KEPT_FIRST_LINE "\n" KEPT_ROOT);
  wpe_fmt_add_bytes(&t, root, strlen(root));
  wpe_fmt_add_bytes(&t, "\n", 1);
 }
 if (l->stopped[0] > 0 || l->stopped[1] > 0) wpe_fmt_add(&t, KEPT_STOPPED "%d %d\n", l->stopped[0], l->stopped[1]);
 for (i = 0; i < l->folders && !failed; i++) failed = kept_add_folder_line(&t, &l->folder[i]) != 0;
 for (i = 0; i < l->n && !failed; i++) failed = kept_add_file(&t, &l->file[i]) != 0;
 wpe_fmt_add(&t, KEPT_LAST_LINE "\n");         /* a list cut short is no list */
 free(root);
 if (failed) {
  free(wpe_fmt_end_heap(&t, NULL));
  return NULL;
 }
 return wpe_fmt_end_heap(&t, NULL);
}

/** kept_word - The word at @*at, ended in place; @*at goes behind it.  NULL when the line has none. */
static char *kept_word(char **at)
{
 char *word = *at, *end = strchr(word, ' ');

 if (!end || end == word) return NULL;
 *end = '\0';
 *at = end + 1;
 return word;
}

/** kept_number - A number in @base between 0 and @most, or -1 with @bad set. */
static long kept_number(const char *word, int base, long most, int *bad)
{
 char *end;
 long v = strtol(word, &end, base);

 if (*word < '0' || *word > '9' || *end || v < 0 || v > most) {
  *bad = 1;
  return -1;
 }
 return v;
}

/** kept_digest_ok - Is the word a digest: hex digits, all of them? */
static int kept_digest_ok(const char *word)
{
 return strlen(word) == WPE_KEPT_HEX - 1 && strspn(word, "0123456789abcdef") == WPE_KEPT_HEX - 1;
}

/** kept_digest_read - A digest's word, "" for none.  Return: 0, or 1 when it is no digest. */
static int kept_digest_read(char out[WPE_KEPT_HEX], const char *word)
{
 int none = strcmp(word, KEPT_NONE) == 0, ok = none || kept_digest_ok(word);
 const char *digest = ok && !none ? word : "";

 (void)wpe_fmt_shown(out, WPE_KEPT_HEX, "%s", digest);
 return !ok;
}

/** kept_mode_read - A word of permission bits, or none of them. */
static long kept_mode_read(const char *word, int *bad)
{
 return strcmp(word, KEPT_NONE) ? kept_number(word, 8, KEPT_MODE_MAX, bad) : WPE_KEPT_NO_MODE;
}

/** kept_read_file - One file from its line; @first_form: it has no word for the bits the run left.
    Return: 0, or -1 when the line is not whole. */
static int kept_read_file(WpeKeptList *l, char *line, int first_form)
{
 WpeKeptFile f;
 char *what = kept_word(&line), *image = NULL, *copy = NULL, *mode = NULL, *left = KEPT_NONE, *after = NULL;
 int bad = 0, folder, rc;

 if (what) image = kept_word(&line);
 if (image) copy = kept_word(&line);
 if (copy) mode = kept_word(&line);
 if (mode && !first_form) left = kept_word(&line);
 if (mode && left) after = kept_word(&line);
 memset(&f, 0, sizeof f);
 if (!after || !*line || kept_letter_read(&f, what) != 0) return -1;
 folder = (char)f.what == KEPT_SHUT_FOLDER;
 if (folder) f.what = WPE_KEPT_BITS;
 f.image = strcmp(image, KEPT_NONE) ? (int)kept_number(image, 10, KEPT_IMAGE_MAX, &bad) : WPE_KEPT_NO_IMAGE;
 f.mode = kept_mode_read(mode, &bad);
 f.left = kept_mode_read(left, &bad);
 bad |= kept_digest_read(f.copy, copy) | kept_digest_read(folder ? f.mark : f.after, after);
 bad |= folder && !f.mark[0];
 bad |= (f.image == WPE_KEPT_NO_IMAGE) != (f.copy[0] == '\0');       /* a copy and its digest come together */
 bad |= f.what == WPE_KEPT_BITS && (f.mode == WPE_KEPT_NO_MODE || f.left == WPE_KEPT_NO_MODE);
 if (bad || ((f.what == WPE_KEPT_CHANGED || f.what == WPE_KEPT_REMOVED) && f.image == WPE_KEPT_NO_IMAGE)) return -1;
 f.path = kept_plain(line);
 if (!f.path) return -1;
 rc = f.path[0] == '/' ? wpe_kept_add(l, &f) : -1;      /* a name is whole: nothing is resolved against a folder */
 free(f.path);
 return rc;
}

/** kept_read_stopped - The line of the looks that stopped at their limit.  Return: 0, or -1 when it is not whole. */
static int kept_read_stopped(WpeKeptList *l, char *line)
{
 char *then = kept_word(&line);
 int bad = 0;

 if (!then) return -1;
 l->stopped[0] = (int)kept_number(then, 10, KEPT_FILES_MAX, &bad);
 l->stopped[1] = (int)kept_number(line, 10, KEPT_FILES_MAX, &bad);
 return bad ? -1 : 0;
}

/** kept_read_folder - A folder the run made.  Return: 1 when the line is one, 0 when it is another line, -1 when it is not whole. */
static int kept_read_folder(WpeKeptList *l, const char *line)
{
 int asks = strncmp(line, KEPT_FOLDER_ASKS, sizeof KEPT_FOLDER_ASKS - 1) == 0, rc;
 char *path;

 if (!asks && strncmp(line, KEPT_FOLDER, sizeof KEPT_FOLDER - 1) != 0) return 0;
 path = kept_plain(line + sizeof KEPT_FOLDER - 1);      /* both words are of one length */
 if (!path) return -1;
 rc = path[0] == '/' && wpe_kept_add_folder(l, path, asks) == 0 ? 1 : -1;
 free(path);
 return rc;
}

/** kept_read_lines - The whole text, whose line breaks are cut in place. */
static int kept_read_lines(WpeKeptList *l, char *text)
{
 char *line, *next;
 int at = 0, first_form = 0, folder;

 for (line = text; *line; line = next, at++) {
  next = strchr(line, '\n');
  if (!next) return -1;
  *next++ = '\0';
  if (at == 0) first_form = !strcmp(line, KEPT_FIRST_FORM);
  if (at == 0 && !first_form && strcmp(line, KEPT_FIRST_LINE)) return -1;
  if (at == 1) {
   if (strncmp(line, KEPT_ROOT, sizeof KEPT_ROOT - 1)) return -1;
   l->root = kept_plain(line + sizeof KEPT_ROOT - 1);
   if (!l->root || l->root[0] != '/') return -1;
  }
  if (at < 2) continue;
  if (!strcmp(line, KEPT_LAST_LINE)) return *next ? -1 : 0;
  if (at == 2 && !strncmp(line, KEPT_STOPPED, sizeof KEPT_STOPPED - 1)) {
   if (kept_read_stopped(l, line + sizeof KEPT_STOPPED - 1) != 0) return -1;
   continue;
  }
  folder = kept_read_folder(l, line);
  if (folder < 0 || (folder == 0 && kept_read_file(l, line, first_form) != 0)) return -1;
 }
 return -1;
}

int wpe_kept_read(WpeKeptList *l, const char *text)
{
 char *own = strdup(text);
 int rc;

 memset(l, 0, sizeof *l);
 if (!own) return -1;
 rc = kept_read_lines(l, own);
 free(own);
 if (rc != 0) wpe_kept_free(l);
 return rc;
}

void wpe_kept_free(WpeKeptList *l)
{
 int i;

 for (i = 0; i < l->n; i++) free(l->file[i].path);
 free(l->file);
 for (i = 0; i < l->folders; i++) free(l->folder[i].path);
 free(l->folder);
 free(l->root);
 memset(l, 0, sizeof *l);
}
