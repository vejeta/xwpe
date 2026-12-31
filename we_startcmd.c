/* we_startcmd.c -- the programs a project folder names, run only after a yes.
 *
 * See we_startcmd.h.  The owner of one decision: may the command a start-folder xwperc or a
 * project file names be run, or must the user be asked first?  It keeps the
 * texts the user counts as his own, and the answers he gave, one per folder,
 * key and text, in $XDG_STATE_HOME/xwpe/start-commands.  The start plan's
 * owner (we_startplan.c) keeps its answers here too.  The store sits in the
 * user's state folder because anything inside a project, which a clone or
 * the assistant can write, could otherwise approve itself.
 */
#include "we_startcmd.h"
#include "we_fmt.h"
#include "we_read.h"
#include "we_shown.h"
#include "we_utf8.h"

/* The noun of a refusal; a store that cannot be read is a store with no
   answers in it, and nothing is said of it. */
#define STARTCMD_STORE_WHAT "start-command store"

/* The most a store may hold and still be read: the built-outputs store keeps
   WPE_BUILT_MAX_RECORDS records of a folder and a name each, which is over a
   megabyte at its cap, so the bound is the project file's.  A store over it
   is refused whole, never read cut short. */
#define STARTCMD_STORE_MAX WPE_READ_PROJECT_MAX

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <wchar.h>
#include "we_places.h"
#include "we_platform.h"

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

/* The modes of the state folder and of the store: the user's alone. */
#define STARTCMD_DIR_MODE  0700
#define STARTCMD_FILE_MODE 0600

/* The words a record gives its answer. */
#define STARTCMD_WORD_YES "yes"
#define STARTCMD_WORD_NO  "no"

/* A record has its answer, key, folder and command, split by tabs. */
#define STARTCMD_FIELDS 4

/* The temporary file a write goes through, beside the store. */
#define STARTCMD_TEMP_SUFFIX ".XXXXXX"

/* One remembered answer. */
typedef struct {
 int answer;        /* WPE_STARTCMD_YES or WPE_STARTCMD_NO */
 char *key;
 char *folder;      /* resolved */
 char *command;     /* the whole text, compared byte for byte */
} startcmd_record;

/* The store, as read. */
typedef struct {
 startcmd_record *rec;
 int n;
} startcmd_store;

/* A text the user counts as his own for a key. */
typedef struct {
 char *key;
 char *text;
} startcmd_own;

static startcmd_own *startcmd_owns;
static int startcmd_nown;
static int startcmd_store_state = WPE_STARTCMD_STORE_OK;

/** startcmd_dup - A malloc'd copy of a text, or NULL out of memory. */
static char *startcmd_dup(const char *s)
{
 size_t n = strlen(s) + 1;
 char *p = malloc(n);
 if (p) memcpy(p, s, n);
 return p;
}

/**
 * wpe_startcmd_reset - Forget every text noted as the user's own.
 *
 * Used when the options are read again, so a setting the user dropped from
 * his own file no longer lets a folder's command run unasked.
 */
void wpe_startcmd_reset(void)
{
 int i;
 for (i = 0; i < startcmd_nown; i++) {
  free(startcmd_owns[i].key);
  free(startcmd_owns[i].text);
 }
 free(startcmd_owns);
 startcmd_owns = NULL;
 startcmd_nown = 0;
}

/**
 * wpe_startcmd_is_own - Is this the user's own command for the key?
 * @key: the key; @text: the command as it would run.
 * Return: 1 when the text was noted as his own, the built-in default
 * included; such a command runs without a question.
 */
int wpe_startcmd_is_own(const char *key, const char *text)
{
 int i;
 if (!key || !text) return 0;
 for (i = 0; i < startcmd_nown; i++)
  if (strcmp(startcmd_owns[i].key, key) == 0 && strcmp(startcmd_owns[i].text, text) == 0)
   return 1;
 return 0;
}

/**
 * wpe_startcmd_note_own - Count a command as the user's own for a key.
 * @key: the key; @text: the command.
 *
 * Called for the built-in default of every program key and for the value
 * the user's own config gives it, and when the user types a command in
 * Options: a folder whose command is one of these is not asked about.
 * A key may have several such texts.
 */
void wpe_startcmd_note_own(const char *key, const char *text)
{
 startcmd_own *grown;
 char *k, *t;
 if (!key || !text || wpe_startcmd_is_own(key, text)) return;
 k = startcmd_dup(key);
 t = startcmd_dup(text);
 grown = realloc(startcmd_owns, (size_t)(startcmd_nown + 1) * sizeof *grown);
 if (!k || !t || !grown) {
  free(k);
  free(t);
  if (grown) startcmd_owns = grown;
  return;
 }
 startcmd_owns = grown;
 startcmd_owns[startcmd_nown].key = k;
 startcmd_owns[startcmd_nown].text = t;
 startcmd_nown++;
}

/**
 * wpe_startcmd_resolve_folder - The folder as the store names it.
 * @folder: the folder that holds the xwperc or the project file;
 * @out/@sz: receive its resolved path.
 *
 * Links are followed, so a second path to the same clone is the same
 * folder and does not dodge the question.
 * Return: 0, or -1 when the folder cannot be followed.
 */
int wpe_startcmd_resolve_folder(const char *folder, char *out, size_t sz)
{
 char real[WPE_PATH_SIZE];
 if (!folder || !*folder || sz == 0) return -1;
 if (!realpath(folder, real)) return -1;
 if (strlen(real) >= sz) return -1;
 memcpy(out, real, strlen(real) + 1);
 return 0;
}

/**
 * startcmd_state_dir - The folder that holds the store.
 * @out/@sz: receive it.
 * Return: 0, or -1 when the editor has no state folder (no absolute
 * $XDG_STATE_HOME and no home folder).  The place is decided in one
 * function, wpe_state_dir (we_places.c), as for every other file the editor
 * keeps.
 */
static int startcmd_state_dir(char *out, size_t sz)
{
 return wpe_state_dir(out, sz) == 0 ? 0 : -1;
}

/**
 * startcmd_path_of - The path of one of the stores.
 * @name: the store's file name; @out/@sz: receive it.
 * Return: 0, or -1 when there is nowhere to keep it.
 */
static int startcmd_path_of(const char *name, char *out, size_t sz)
{
 char dir[WPE_STARTCMD_FOLDER_MAX];
 if (startcmd_state_dir(dir, sizeof dir) < 0) return -1;
 if (wpe_fmt_whole(out, sz, "%s/%s", dir, name) != WPE_FMT_OK) return -1;
 return 0;
}

/**
 * wpe_startcmd_store_path - Where the remembered answers are kept.
 * @out/@sz: receive $XDG_STATE_HOME/xwpe/start-commands, or the same below
 * ~/.local/state.
 * Return: 0, or -1 when there is nowhere to keep them.
 */
int wpe_startcmd_store_path(char *out, size_t sz)
{
 return startcmd_path_of(WPE_STARTCMD_STORE_NAME, out, sz);
}

/**
 * startcmd_owned_alone - Is an object the user's, and not writable by group
 * or others?
 * @uid: its owner; @mode: its st_mode.
 *
 * What a store and its folder must be before the editor believes a word of
 * it: anyone who could write there could answer for the user.
 */
static int startcmd_owned_alone(uid_t uid, mode_t mode)
{
 return uid == geteuid() && !(mode & (S_IWGRP | S_IWOTH));
}

/**
 * startcmd_mine_alone - startcmd_owned_alone for a stat.
 * @st: its stat.
 */
static int startcmd_mine_alone(const struct stat *st)
{
 return startcmd_owned_alone(st->st_uid, st->st_mode);
}

/**
 * startcmd_dir_trusted - May the state folder be believed?
 * @dir: the folder.
 *
 * A folder of another user is refused.  A folder of the user's that group or
 * others may write is made the user's alone again, as every save already
 * does: older editors made it with the umask (0775 under umask 002), and
 * refusing it would lose every answer the user gave.  That is safe because
 * the folder only holds the stores, and each store is still believed only
 * when it is the user's alone (startcmd_read_store): what a group member could
 * do there is remove or rename the user's own files, never write one.
 * Return: WPE_STARTCMD_STORE_OK, _MISSING (no folder yet), or _BAD (not a
 * folder, not the user's, or a mode that could not be tightened).
 */
static int startcmd_dir_trusted(const char *dir)
{
 struct stat st;
 int fd, ok;
 fd = open(dir, O_RDONLY | O_DIRECTORY);
 if (fd < 0) return errno == ENOENT ? WPE_STARTCMD_STORE_MISSING : WPE_STARTCMD_STORE_BAD;
 ok = fstat(fd, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid();
 if (ok && !startcmd_mine_alone(&st)) ok = fchmod(fd, STARTCMD_DIR_MODE) == 0;
 close(fd);
 return ok ? WPE_STARTCMD_STORE_OK : WPE_STARTCMD_STORE_BAD;
}

/** startcmd_store_free - Free every record of a store. */
static void startcmd_store_free(startcmd_store *s)
{
 int i;
 for (i = 0; i < s->n; i++) {
  free(s->rec[i].key);
  free(s->rec[i].folder);
  free(s->rec[i].command);
 }
 free(s->rec);
 s->rec = NULL;
 s->n = 0;
}

/**
 * startcmd_unescape - Turn a field of the store back into its text.
 * @field: the field, changed in place.
 * Return: 0, or -1 for a backslash the format does not know.
 */
static int startcmd_unescape(char *field)
{
 char *r = field, *w = field;
 while (*r) {
  if (*r != '\\') { *w++ = *r++; continue; }
  r++;
  if (*r == '\\') *w++ = '\\';
  else if (*r == 't') *w++ = '\t';
  else if (*r == 'n') *w++ = '\n';
  else if (*r == 'r') *w++ = '\r';
  else return -1;
  r++;
 }
 *w = '\0';
 return 0;
}

/**
 * startcmd_split_fields - Cut a record line at its tabs.
 * @line: the line, changed in place; @field: receives the four fields.
 * Return: 0 when the line has exactly four fields, else -1.
 */
static int startcmd_split_fields(char *line, char *field[STARTCMD_FIELDS])
{
 int i;
 char *p = line, *tab;
 for (i = 0; i < STARTCMD_FIELDS; i++) {
  field[i] = p;
  tab = strchr(p, '\t');
  if (i == STARTCMD_FIELDS - 1) return tab ? -1 : 0;
  if (!tab) return -1;
  *tab = '\0';
  p = tab + 1;
 }
 return -1;
}

/**
 * startcmd_store_add - Append a record, copying its texts.
 * Return: 0, or -1 out of memory.
 */
static int startcmd_store_add(startcmd_store *s, int answer, const char *key,
                              const char *folder, const char *command)
{
 startcmd_record *grown = realloc(s->rec, (size_t)(s->n + 1) * sizeof *grown);
 startcmd_record *r;
 if (!grown) return -1;
 s->rec = grown;
 r = &s->rec[s->n];
 r->answer = answer;
 r->key = startcmd_dup(key);
 r->folder = startcmd_dup(folder);
 r->command = startcmd_dup(command);
 if (!r->key || !r->folder || !r->command) {
  free(r->key);
  free(r->folder);
  free(r->command);
  return -1;
 }
 s->n++;
 return 0;
}

/**
 * startcmd_parse_record - Take one record line of the store.
 * @s: the store; @line: the line without its newline, changed in place.
 * Return: 0, or -1 for a line that does not parse.
 */
static int startcmd_parse_record(startcmd_store *s, char *line)
{
 char *field[STARTCMD_FIELDS];
 int answer, i;
 if (startcmd_split_fields(line, field) < 0) return -1;
 if (strcmp(field[0], STARTCMD_WORD_YES) == 0) answer = WPE_STARTCMD_YES;
 else if (strcmp(field[0], STARTCMD_WORD_NO) == 0) answer = WPE_STARTCMD_NO;
 else return -1;
 for (i = 1; i < STARTCMD_FIELDS; i++)
  if (startcmd_unescape(field[i]) < 0 || !field[i][0]) return -1;
 return startcmd_store_add(s, answer, field[1], field[2], field[3]);
}

/** startcmd_chop - Cut the newline that ends a line read with getline. */
static void startcmd_chop(char *line)
{
 size_t n = strlen(line);
 if (n > 0 && line[n - 1] == '\n') line[n - 1] = '\0';
}

/**
 * startcmd_take_line - Cut the next line off the text of a store.
 * @cursor: where the text goes on, moved past the line; @end: the text's end.
 *
 * The line ends where its newline was, which becomes the end of the string,
 * so the caller reads and splits it in place.
 * Return: the line, or NULL when the text is used up.
 */
static char *startcmd_take_line(char **cursor, const char *end)
{
 char *line = *cursor, *stop;
 if (line >= end) return NULL;
 stop = memchr(line, '\n', (size_t)(end - line));
 if (stop) {
  *stop = '\0';
  *cursor = stop + 1;
 } else {
  *cursor = (char *)end;          /* the last line has no newline; the text is NUL-ended past it */
 }
 return line;
}

/**
 * startcmd_parse_text - Read the store's lines.
 * @text: the store's bytes, NUL-ended at @len, changed in place; @s: receives
 * its records.
 *
 * A version-1 store holds answers about single commands, which version 2
 * no longer asks about: it is read as an empty store, so each folder asks
 * once more and the next answer writes the store anew as version 2.  Any
 * other first line is a store this version does not know, and fails closed.
 * Return: WPE_STARTCMD_STORE_OK, or WPE_STARTCMD_STORE_BAD when the first
 * line is neither version's or any line does not parse.
 */
static int startcmd_parse_text(char *text, size_t len, startcmd_store *s)
{
 char *cursor = text, *line;
 int first = 1, state = WPE_STARTCMD_STORE_OK;
 while (state == WPE_STARTCMD_STORE_OK && (line = startcmd_take_line(&cursor, text + len))) {
  startcmd_chop(line);
  if (first) {
   first = 0;
   if (strcmp(line, WPE_STARTCMD_STORE_MAGIC_V1) == 0) break;   /* read as empty */
   if (strcmp(line, WPE_STARTCMD_STORE_MAGIC) != 0) state = WPE_STARTCMD_STORE_BAD;
   continue;
  }
  if (!line[0]) continue;
  if (startcmd_parse_record(s, line) < 0) state = WPE_STARTCMD_STORE_BAD;
 }
 if (first) state = WPE_STARTCMD_STORE_BAD;
 return state;
}

/**
 * startcmd_write_stream - The stream a new store is written through.
 * @fd: the descriptor mkstemp made (taken: closed on failure).
 *
 * The stream works through the very descriptor mkstemp made, never through
 * the name again, and anything but a regular file of the user's alone is
 * refused before a byte is written.
 * Return: the stream, or NULL.
 */
static FILE *startcmd_write_stream(int fd)
{
 struct stat st;
 FILE *fp;
 if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || !startcmd_mine_alone(&st)) {
  close(fd);                      /* not a regular file of the user's alone */
  return NULL;
 }
 fp = fdopen(fd, "w");
 if (!fp) close(fd);
 return fp;
}

/**
 * startcmd_read_store - Read one of the stores whole, if it can be believed.
 * @name: the store's file name; @text: receives its bytes (free them); @len:
 * receives their count.
 *
 * The folder must be the user's alone, and the file is read through the read
 * owner without following a link and judged on its descriptor (a regular
 * file, the user's, not writable by group or others, within the store's
 * bound), so
 * a store another user could have written, a pipe or a device planted at its
 * name is a store that cannot be read.
 * Return: WPE_STARTCMD_STORE_OK, _MISSING or _BAD.
 */
static int startcmd_read_store(const char *name, char **text, size_t *len)
{
 char dir[WPE_STARTCMD_FOLDER_MAX], path[WPE_STARTCMD_FOLDER_MAX];
 WpeReadAsk ask = WPE_READ_ASK_FOLDER_BOUNDED(STARTCMD_STORE_WHAT, STARTCMD_STORE_MAX);
 WpeReadOutcome o;
 int state;
 *text = NULL;
 if (startcmd_state_dir(dir, sizeof dir) < 0 || startcmd_path_of(name, path, sizeof path) < 0)
  return WPE_STARTCMD_STORE_BAD;
 state = startcmd_dir_trusted(dir);
 if (state != WPE_STARTCMD_STORE_OK) return state;
 *text = wpe_read_text(path, &ask, len, &o);
 if (*text == NULL)
  return wpe_read_outcome_missing(&o) ? WPE_STARTCMD_STORE_MISSING : WPE_STARTCMD_STORE_BAD;
 if (!startcmd_owned_alone(o.uid, o.mode)) {
  free(*text);                    /* a store another user could have written */
  *text = NULL;
  return WPE_STARTCMD_STORE_BAD;
 }
 return WPE_STARTCMD_STORE_OK;
}

/**
 * startcmd_store_load - Read the remembered answers.
 * @s: receives them (empty unless the result is WPE_STARTCMD_STORE_OK).
 *
 * The file is opened without following a link and without waiting, so a
 * link planted where the store should be is a store that cannot be read,
 * never someone else's file, and a FIFO there cannot hold the editor.
 * Return: WPE_STARTCMD_STORE_OK, _MISSING or _BAD.
 */
static int startcmd_store_load(startcmd_store *s)
{
 char *text;
 size_t len;
 int state;
 s->rec = NULL;
 s->n = 0;
 state = startcmd_read_store(WPE_STARTCMD_STORE_NAME, &text, &len);
 if (state != WPE_STARTCMD_STORE_OK) return state;
 state = startcmd_parse_text(text, len, s);
 free(text);
 if (state != WPE_STARTCMD_STORE_OK) startcmd_store_free(s);
 return state;
}

/**
 * startcmd_store_find - The record for a folder, key and text.
 * Return: its index, or -1.
 */
static int startcmd_store_find(const startcmd_store *s, const char *folder, const char *key,
                               const char *text)
{
 int i;
 for (i = 0; i < s->n; i++)
  if (strcmp(s->rec[i].folder, folder) == 0 && strcmp(s->rec[i].key, key) == 0 &&
      strcmp(s->rec[i].command, text) == 0)
   return i;
 return -1;
}

/**
 * wpe_startcmd_check - May a folder's command run, or must the user be asked?
 * @folder: the folder that holds the file naming the command; @key: the
 * key; @text: the command as it would run.
 *
 * The user's own command, or the built-in default, runs.  Otherwise the
 * answer remembered for this folder, key and this very text decides; a
 * changed command, a missing store, or one that cannot be read asks.
 * Return: WPE_STARTCMD_RUN, WPE_STARTCMD_USE_OWN or WPE_STARTCMD_ASK.
 */
int wpe_startcmd_check(const char *folder, const char *key, const char *text)
{
 char real[WPE_STARTCMD_FOLDER_MAX];
 startcmd_store s;
 int i, verdict = WPE_STARTCMD_ASK;
 startcmd_store_state = WPE_STARTCMD_STORE_OK;
 if (!key || !text) return WPE_STARTCMD_ASK;
 if (wpe_startcmd_is_own(key, text)) return WPE_STARTCMD_RUN;
 if (wpe_startcmd_resolve_folder(folder, real, sizeof real) < 0) return WPE_STARTCMD_ASK;
 startcmd_store_state = startcmd_store_load(&s);
 if (startcmd_store_state != WPE_STARTCMD_STORE_OK) return WPE_STARTCMD_ASK;
 i = startcmd_store_find(&s, real, key, text);
 if (i >= 0) {
  if (s.rec[i].answer == WPE_STARTCMD_YES) verdict = WPE_STARTCMD_RUN;
  else verdict = WPE_STARTCMD_USE_OWN;
 }
 startcmd_store_free(&s);
 return verdict;
}

/**
 * wpe_startcmd_last_store_state - How the last lookup found the store.
 * Return: WPE_STARTCMD_STORE_OK, _MISSING or _BAD; the editor says once
 * that it could not read the remembered commands when it is _BAD.
 */
int wpe_startcmd_last_store_state(void)
{
 return startcmd_store_state;
}

/**
 * startcmd_put_escaped - Write a text as one field of the store.
 * @fp: the file; @text: the text.
 */
static void startcmd_put_escaped(FILE *fp, const char *text)
{
 for (; *text; text++) {
  if (*text == '\\') fputs("\\\\", fp);
  else if (*text == '\t') fputs("\\t", fp);
  else if (*text == '\n') fputs("\\n", fp);
  else if (*text == '\r') fputs("\\r", fp);
  else fputc(*text, fp);
 }
}

/**
 * startcmd_write_records - Write the store's text to an open file.
 * Return: 0, or -1 when a write failed.
 */
static int startcmd_write_records(FILE *fp, const startcmd_store *s)
{
 int i;
 fprintf(fp, "%s\n", WPE_STARTCMD_STORE_MAGIC);
 for (i = 0; i < s->n; i++) {
  if (s->rec[i].answer == WPE_STARTCMD_YES) fputs(STARTCMD_WORD_YES, fp);
  else fputs(STARTCMD_WORD_NO, fp);
  fputc('\t', fp);
  startcmd_put_escaped(fp, s->rec[i].key);
  fputc('\t', fp);
  startcmd_put_escaped(fp, s->rec[i].folder);
  fputc('\t', fp);
  startcmd_put_escaped(fp, s->rec[i].command);
  fputc('\n', fp);
 }
 if (fflush(fp) != 0 || ferror(fp)) return -1;
 return 0;
}

static int startcmd_dir_private(const char *dir);

/**
 * startcmd_make_dirs - Make the state folder, and the folders above it below
 * the base, each the user's alone.
 * @dir: the state folder.
 * Return: 0 when it exists as a folder afterwards, else -1.
 */
static int startcmd_make_dirs(const char *dir)
{
 char path[WPE_STARTCMD_FOLDER_MAX];
 size_t i, n = strlen(dir);
 if (n == 0 || n >= sizeof path) return -1;
 memcpy(path, dir, n + 1);
 for (i = 1; i <= n; i++) {
  if (path[i] != '/' && path[i] != '\0') continue;
  path[i] = '\0';
  if (mkdir(path, STARTCMD_DIR_MODE) != 0 && errno != EEXIST) return -1;
  if (i < n) path[i] = '/';
 }
 return startcmd_dir_private(dir);
}

/**
 * startcmd_dir_private - Judge the state folder and make it the user's alone.
 * @dir: the folder.
 * Return: 0 when it is a folder of the user's afterwards, else -1.
 *
 * The folder is opened as a folder, a link at it followed (a state folder
 * kept in a dotfiles tree is the user's choice, as for every other feature),
 * and judged and tightened on that descriptor, never by name.
 */
static int startcmd_dir_private(const char *dir)
{
 struct stat st;
 int fd, ok;
 fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
 if (fd < 0) return -1;
 ok = fstat(fd, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid();
 if (ok && (st.st_mode & 0777) != STARTCMD_DIR_MODE)
  ok = fchmod(fd, STARTCMD_DIR_MODE) == 0;   /* an existing one is made the user's alone */
 close(fd);
 return ok ? 0 : -1;
}

/**
 * startcmd_store_save - Put the records in place of the store.
 * @s: the records.
 *
 * They go to a new file beside the store, made without following any link
 * and readable by the user alone, which then takes the store's name in one
 * step: a reader never sees half a store, and a link planted at the store's
 * name is replaced, never followed.
 * Return: 0, or -1 when it could not be written.
 */
static int startcmd_save_file(const char *name, int (*write_fn)(FILE *, const void *),
                              const void *ctx)
{
 char dir[WPE_STARTCMD_FOLDER_MAX], path[WPE_STARTCMD_FOLDER_MAX];
 char temp[WPE_STARTCMD_FOLDER_MAX + sizeof STARTCMD_TEMP_SUFFIX];
 FILE *fp;
 int fd, rc;
 if (startcmd_state_dir(dir, sizeof dir) < 0 || startcmd_path_of(name, path, sizeof path) < 0)
  return -1;
 if (startcmd_make_dirs(dir) < 0) return -1;
 snprintf(temp, sizeof temp, "%s%s", path, STARTCMD_TEMP_SUFFIX);
 fd = mkstemp(temp);
 if (fd < 0) return -1;
 fchmod(fd, STARTCMD_FILE_MODE);
 fp = startcmd_write_stream(fd);
 if (!fp) { unlink(temp); return -1; }
 rc = write_fn(fp, ctx);
 if (fclose(fp) != 0) rc = -1;
 if (rc == 0 && rename(temp, path) != 0) rc = -1;
 if (rc != 0) unlink(temp);
 return rc;
}

/** startcmd_write_answers - The writer of the answers' store, for startcmd_save_file. */
static int startcmd_write_answers(FILE *fp, const void *ctx)
{
 return startcmd_write_records(fp, (const startcmd_store *)ctx);
}

/** startcmd_store_save - Put the answers in place of the store; see startcmd_save_file. */
static int startcmd_store_save(const startcmd_store *s)
{
 return startcmd_save_file(WPE_STARTCMD_STORE_NAME, startcmd_write_answers, s);
}

/** startcmd_store_drop - Take one record out of the store. */
static void startcmd_store_drop(startcmd_store *s, int i)
{
 free(s->rec[i].key);
 free(s->rec[i].folder);
 free(s->rec[i].command);
 memmove(&s->rec[i], &s->rec[i + 1], (size_t)(s->n - i - 1) * sizeof s->rec[0]);
 s->n--;
}

/**
 * startcmd_folder_oldest - The oldest record of a folder, when it has too many.
 * Return: its index, or -1 while the folder has at most
 * WPE_STARTCMD_MAX_PER_FOLDER records.
 */
static int startcmd_folder_oldest(const startcmd_store *s, const char *folder)
{
 int i, n = 0, first = -1;
 for (i = 0; i < s->n; i++) {
  if (strcmp(s->rec[i].folder, folder) != 0) continue;
  if (first < 0) first = i;
  n++;
 }
 if (n > WPE_STARTCMD_MAX_PER_FOLDER) return first;
 return -1;
}

static size_t startcmd_escaped_len(const char *text);

/** The room of one record's fixed text: the answer word, three tabs and the
    newline (the longer word is counted, so the sum never falls short). */
#define STARTCMD_RECORD_FIXED_MAX (sizeof STARTCMD_WORD_YES - 1 + 3 + 1)

/**
 * startcmd_record_text_max - The most bytes one record takes in the store.
 * @r: the record.
 */
static size_t startcmd_record_text_max(const startcmd_record *r)
{
 return STARTCMD_RECORD_FIXED_MAX + startcmd_escaped_len(r->key) +
        startcmd_escaped_len(r->folder) + startcmd_escaped_len(r->command);
}

/**
 * startcmd_fit_bound - Drop the oldest answers until the store's text fits
 * what the next read accepts.
 * @s: the store, oldest first.
 *
 * What the user gets: the answers he gave are still there at the next start.
 * A command has no length of its own to stop it, so the count of records
 * does not bound the text; a store written over the read bound would be
 * refused whole when the editor starts and every command would be asked
 * about again.  The newest answers are the ones kept.
 */
static void startcmd_fit_bound(startcmd_store *s)
{
 size_t total = strlen(WPE_STARTCMD_STORE_MAGIC) + 1;
 int i;

 for (i = 0; i < s->n; i++) total += startcmd_record_text_max(&s->rec[i]);
 while (s->n > 0 && total > STARTCMD_STORE_MAX) {
  total -= startcmd_record_text_max(&s->rec[0]);
  startcmd_store_drop(s, 0);
 }
}

/**
 * startcmd_store_put - Set the answer for a folder, key and text, newest last.
 * @s: the store; the rest as wpe_startcmd_remember.
 *
 * One record per folder, key and text: an answer for the same text replaces
 * the old one, and another text of the same key is a record of its own, so
 * two plans answered for in one folder (two programs debugged, files in two
 * subfolders) both stay answered and never push each other out.  Past
 * WPE_STARTCMD_MAX_PER_FOLDER records in one folder, or
 * WPE_STARTCMD_MAX_RECORDS in all, the oldest answers are dropped.
 * Return: 0, or -1 out of memory.
 */
static int startcmd_store_put(startcmd_store *s, const char *folder, const char *key,
                              const char *text, int answer)
{
 int i = startcmd_store_find(s, folder, key, text);
 if (i >= 0) startcmd_store_drop(s, i);
 if (startcmd_store_add(s, answer, key, folder, text) < 0) return -1;
 while ((i = startcmd_folder_oldest(s, folder)) >= 0) startcmd_store_drop(s, i);
 while (s->n > WPE_STARTCMD_MAX_RECORDS) startcmd_store_drop(s, 0);
 startcmd_fit_bound(s);
 return 0;
}

/**
 * wpe_startcmd_remember - Keep the user's answer for a folder, key and command.
 * @folder: the folder that holds the file naming the command; @key: the
 * key; @text: the command as it was shown; @answer: WPE_STARTCMD_YES (Run
 * it) or WPE_STARTCMD_NO (Use mine).
 *
 * The next start in the same folder with the same command does not ask.
 * The store is read, changed and written back whole, so a second editor's
 * answers are kept.  A store that cannot be read is left as it is, for the
 * user to look at: nothing is remembered and the next run asks again.
 * Return: 0, or -1 when the answer could not be kept.
 */
int wpe_startcmd_remember(const char *folder, const char *key, const char *text, int answer)
{
 char real[WPE_STARTCMD_FOLDER_MAX];
 startcmd_store s;
 int state, rc;
 if (!key || !*key || !text || !*text) return -1;
 if (answer != WPE_STARTCMD_YES && answer != WPE_STARTCMD_NO) return -1;
 if (wpe_startcmd_resolve_folder(folder, real, sizeof real) < 0) return -1;
 state = startcmd_store_load(&s);
 if (state == WPE_STARTCMD_STORE_BAD) return -1;
 rc = startcmd_store_put(&s, real, key, text, answer);
 if (rc == 0) rc = startcmd_store_save(&s);
 startcmd_store_free(&s);
 return rc;
}

/* ---- What this editor built: the built-outputs store ---------------------- */

/* A record: folder, output, dev, ino, size, mtime s and ns, ctime s and ns,
   and, where the editor said it, what the output was made from. */
#define BUILT_FIELDS 9
#define BUILT_FIELDS_WITH_FROM (BUILT_FIELDS + 1)

#define BUILT_MTIM(st) WPE_STAT_MTIM(st)
#define BUILT_CTIM(st) WPE_STAT_CTIM(st)

/** built_rec_free - Free the texts of one record. */
static void built_rec_free(WpeBuiltRec *r)
{
 free(r->folder);
 free(r->output);
 free(r->from);
 r->folder = NULL;
 r->output = NULL;
 r->from = NULL;
}

/** built_recs_free - Free a list of records. */
static void built_recs_free(WpeBuiltRec *rec, int n)
{
 int i;
 for (i = 0; i < n; i++) built_rec_free(&rec[i]);
 free(rec);
}

/** built_rec_identify - Take the identity of a file into a record. */
static void built_rec_identify(WpeBuiltRec *r, const struct stat *st)
{
 r->dev = (unsigned long long)st->st_dev;
 r->ino = (unsigned long long)st->st_ino;
 r->size = (unsigned long long)st->st_size;
 r->mtime_s = (long long)BUILT_MTIM(st).tv_sec;
 r->mtime_ns = (long long)BUILT_MTIM(st).tv_nsec;
 r->ctime_s = (long long)BUILT_CTIM(st).tv_sec;
 r->ctime_ns = (long long)BUILT_CTIM(st).tv_nsec;
}

/**
 * built_rec_is - Is this the very file the record describes?
 * @r: the record; @st: the file's stat.
 *
 * The change time is part of it: the kernel sets it on every create, rename,
 * chmod and utime, and nobody can set it back, so a file put in place of the
 * recorded one, or touched since, never matches.
 */
static int built_rec_is(const WpeBuiltRec *r, const struct stat *st)
{
 WpeBuiltRec now;
 built_rec_identify(&now, st);
 return r->dev == now.dev && r->ino == now.ino && r->size == now.size &&
        r->mtime_s == now.mtime_s && r->mtime_ns == now.mtime_ns &&
        r->ctime_s == now.ctime_s && r->ctime_ns == now.ctime_ns;
}

/**
 * wpe_startcmd_source_state - What tells that a source is the one an output
 * was made of.
 * @path: the source; @out/@n: receive the text, "" when it cannot be looked
 * at.
 *
 * Not the change time: a chmod or a second name leaves the text as it is.
 */
void wpe_startcmd_source_state(const char *path, char *out, size_t n)
{
 WpeBuiltRec now;
 struct stat st;

 out[0] = '\0';
 if (stat(path, &st))
  return;
 built_rec_identify(&now, &st);
 wpe_fmt_shown(out, n, "%llu %llu %lld %lld", now.ino, now.size,
               now.mtime_s, now.mtime_ns);
}

/**
 * wpe_startcmd_same_file - Is a file, as it is now, the file it was before?
 * @before: the stat taken before a step; @now: the stat taken after it.
 *
 * Device, inode, size and the modification and change times in nanoseconds
 * must all be equal.  A step is said to have written an output only when
 * this is 0, so a file that was there before the step and that the step left
 * alone is never taken for the step's work.
 * Return: 1 when nothing about the file changed, else 0.
 */
int wpe_startcmd_same_file(const struct stat *before, const struct stat *now)
{
 WpeBuiltRec a;
 memset(&a, 0, sizeof a);
 built_rec_identify(&a, before);
 return built_rec_is(&a, now);
}

/**
 * built_recs_add - Append a record, copying its texts.
 * @rec/@n: the list; @folder/@output: the texts; @id: a record that carries
 * the identity.
 * Return: 0, or -1 out of memory.
 */
static int built_recs_add(WpeBuiltRec **rec, int *n, const char *folder, const char *output,
                          const WpeBuiltRec *id)
{
 WpeBuiltRec *grown = realloc(*rec, (size_t)(*n + 1) * sizeof **rec);
 WpeBuiltRec *r;
 if (!grown) return -1;
 *rec = grown;
 r = &grown[*n];
 *r = *id;
 r->folder = startcmd_dup(folder);
 r->output = startcmd_dup(output);
 r->from = startcmd_dup(id->from ? id->from : "");
 if (!r->folder || !r->output || !r->from) {
  built_rec_free(r);
  return -1;
 }
 (*n)++;
 return 0;
}

/** built_recs_drop - Take one record out of a list. */
static void built_recs_drop(WpeBuiltRec *rec, int *n, int i)
{
 built_rec_free(&rec[i]);
 memmove(&rec[i], &rec[i + 1], (size_t)(*n - i - 1) * sizeof rec[0]);
 (*n)--;
}

/**
 * built_number - Read an unsigned decimal field whole.
 * Return: 0, or -1 for text that is not one.
 */
static int built_number(const char *text, unsigned long long *out)
{
 char *end;
 if (!*text || *text == '-') return -1;
 errno = 0;
 *out = strtoull(text, &end, 10);
 return (*end || errno) ? -1 : 0;
}

/** built_signed - Read a signed decimal field whole; 0, or -1. */
static int built_signed(const char *text, long long *out)
{
 char *end;
 if (!*text) return -1;
 errno = 0;
 *out = strtoll(text, &end, 10);
 return (*end || errno) ? -1 : 0;
}

/**
 * built_split - Cut a record line at its tabs.
 * @line: changed in place; @field: receives the fields, the last NULL for a
 * record that does not say what the output was made from.
 * Return: 0 for BUILT_FIELDS or BUILT_FIELDS_WITH_FROM fields, else -1.
 */
static int built_split(char *line, char *field[BUILT_FIELDS_WITH_FROM])
{
 int i;
 char *p = line, *tab;
 field[BUILT_FIELDS] = NULL;
 for (i = 0; i < BUILT_FIELDS_WITH_FROM; i++) {
  field[i] = p;
  tab = strchr(p, '\t');
  if (!tab) return i >= BUILT_FIELDS - 1 ? 0 : -1;
  *tab = '\0';
  p = tab + 1;
 }
 return -1;
}

/**
 * built_parse_record - Take one record line of the store.
 * @line: without its newline, changed in place; @only: keep only the
 * records of this folder, or NULL for all; @rec/@n: the list.
 * Return: 0, or -1 for a line that does not parse.
 */
static int built_parse_record(char *line, const char *only, WpeBuiltRec **rec, int *n)
{
 char *f[BUILT_FIELDS_WITH_FROM];
 WpeBuiltRec id;
 int i;
 memset(&id, 0, sizeof id);
 if (built_split(line, f) < 0) return -1;
 if (f[BUILT_FIELDS] && startcmd_unescape(f[BUILT_FIELDS]) < 0) return -1;
 id.from = f[BUILT_FIELDS];
 for (i = 0; i < 2; i++)
  if (startcmd_unescape(f[i]) < 0 || !f[i][0]) return -1;
 if (built_number(f[2], &id.dev) < 0 || built_number(f[3], &id.ino) < 0 ||
     built_number(f[4], &id.size) < 0 || built_signed(f[5], &id.mtime_s) < 0 ||
     built_signed(f[6], &id.mtime_ns) < 0 || built_signed(f[7], &id.ctime_s) < 0 ||
     built_signed(f[8], &id.ctime_ns) < 0)
  return -1;
 if (only && strcmp(f[0], only) != 0) return 0;
 return built_recs_add(rec, n, f[0], f[1], &id);
}

/**
 * built_parse_text - Read the store's lines.
 * @text: the store's bytes, NUL-ended at @len, changed in place; @only: the
 * folder to keep, or NULL; @rec/@n: receive.
 * Return: WPE_STARTCMD_STORE_OK, or _BAD for another first line or a bad line.
 */
static int built_parse_text(char *text, size_t len, const char *only, WpeBuiltRec **rec, int *n)
{
 char *cursor = text, *line;
 int first = 1, state = WPE_STARTCMD_STORE_OK;
 while (state == WPE_STARTCMD_STORE_OK && (line = startcmd_take_line(&cursor, text + len))) {
  startcmd_chop(line);
  if (first) {
   first = 0;
   if (strcmp(line, WPE_BUILT_STORE_MAGIC) != 0) state = WPE_STARTCMD_STORE_BAD;
   continue;
  }
  if (!line[0]) continue;
  if (built_parse_record(line, only, rec, n) < 0) state = WPE_STARTCMD_STORE_BAD;
 }
 if (first) state = WPE_STARTCMD_STORE_BAD;
 return state;
}

/**
 * built_read_store - Read the built-outputs store.
 * @only: the folder whose records to keep, or NULL for all; @rec/@n: receive
 * them (empty unless the result is OK).
 * Return: WPE_STARTCMD_STORE_OK, _MISSING or _BAD.
 */
static int built_read_store(const char *only, WpeBuiltRec **rec, int *n)
{
 char *text;
 size_t len;
 int state;
 char dir[WPE_STARTCMD_FOLDER_MAX];
 *rec = NULL;
 *n = 0;
 /* No state folder to name (none set, or one too long): there is nothing
    to read, and the first save says it could not write. */
 if (startcmd_state_dir(dir, sizeof dir) < 0) return WPE_STARTCMD_STORE_MISSING;
 state = startcmd_read_store(WPE_BUILT_STORE_NAME, &text, &len);
 if (state != WPE_STARTCMD_STORE_OK) return state;
 state = built_parse_text(text, len, only, rec, n);
 free(text);
 if (state != WPE_STARTCMD_STORE_OK) {
  built_recs_free(*rec, *n);
  *rec = NULL;
  *n = 0;
 }
 return state;
}

/**
 * wpe_startcmd_built_load - The records of one build folder.
 * @folder: the build folder, as the plan runs in it; @set: receives them.
 *
 * Read once at the plan of a build and held in memory, so the cost per output
 * is one lookup, never a parse of the store.  Only this folder's records are
 * kept.
 * Return: the store's state; the set is usable (empty) for _OK and _MISSING,
 * and refuses everything for _BAD.
 */
int wpe_startcmd_built_load(const char *folder, WpeBuiltSet *set)
{
 memset(set, 0, sizeof *set);
 set->state = WPE_STARTCMD_STORE_BAD;
 if (wpe_startcmd_resolve_folder(folder, set->folder, sizeof set->folder) < 0) {
  set->folder[0] = '\0';
  return set->state;
 }
 set->state = built_read_store(set->folder, &set->rec, &set->n);
 return set->state;
}

/**
 * wpe_startcmd_built_folder - The folder the records are kept in, for the
 * sentence that says they could not be.  Nothing is opened by this name.
 * Return: 0, or -1 when there is none.
 */
int wpe_startcmd_built_folder(char *out, size_t sz)
{
 return(startcmd_state_dir(out, sz));
}

/** wpe_startcmd_built_free - Free a set's records. */
void wpe_startcmd_built_free(WpeBuiltSet *set)
{
 built_recs_free(set->rec, set->n);
 memset(set, 0, sizeof *set);
 set->state = WPE_STARTCMD_STORE_BAD;
}

/**
 * built_real_path - The real path of an output of a set's folder.
 * @set: the set; @output: absolute, or relative to the set's folder; @out:
 * receives the real path (WPE_PATH_SIZE).
 *
 * Never relative to the process's folder: the record and the lookup name the
 * same file whatever the editor's working folder is.
 * Return: 0, or -1 when it cannot be resolved (it does not exist).
 */
static int built_real_path(const WpeBuiltSet *set, const char *output, char *out)
{
 char joined[WPE_STARTCMD_FOLDER_MAX];
 int how;
 if (!output || !*output || !set->folder[0]) return -1;
 if (output[0] == '/')
  how = WPE_FMT_WHOLE(joined, "%s", output);
 else
  how = WPE_FMT_WHOLE(joined, "%s/%s", set->folder, output);
 if (how != WPE_FMT_OK) return -1;
 return realpath(joined, out) ? 0 : -1;
}

/** built_set_find - The index of the record of a real path in a set, or -1. */
static int built_set_find(const WpeBuiltSet *set, const char *real)
{
 int i;
 for (i = 0; i < set->n; i++)
  if (strcmp(set->rec[i].output, real) == 0) return i;
 return -1;
}

/**
 * wpe_startcmd_built_here - Did this editor build this very file here?
 * @set: the folder's records; @output: the output; @st: the caller's stat of
 * it, or NULL.
 * Return: 1 for a record of this real path whose identity is the file's;
 * else 0, a refused store included.
 */
int wpe_startcmd_built_here(const WpeBuiltSet *set, const char *output, const struct stat *st)
{
 char real[WPE_STARTCMD_FOLDER_MAX];
 struct stat own;
 int i;
 if (set->state == WPE_STARTCMD_STORE_BAD) return 0;
 if (built_real_path(set, output, real) < 0) return 0;
 if (!st) {
  if (stat(real, &own) != 0) return 0;
  st = &own;
 }
 i = built_set_find(set, real);
 return i >= 0 && built_rec_is(&set->rec[i], st);
}

/**
 * wpe_startcmd_made_from - Was @output made from @from?
 * @set: the folder's records; @output: the output; @from: the word the step
 * was noted with.
 *
 * What the user gets: an object, a program or a library of other sources than
 * today's is built again, however new its time stamp is.
 * Return: 1 for a record that says @from, else 0.
 */
int wpe_startcmd_made_from(const WpeBuiltSet *set, const char *output, const char *from)
{
 char real[WPE_STARTCMD_FOLDER_MAX];
 int i;
 if (set->state == WPE_STARTCMD_STORE_BAD) return 0;
 if (built_real_path(set, output, real) < 0) return 0;
 i = built_set_find(set, real);
 return i >= 0 && set->rec[i].from && strcmp(set->rec[i].from, from) == 0;
}

/**
 * wpe_startcmd_note_built - This editor just built @output: it is now its own.
 * @set: the folder's records; @output: the output; @st: the stat the caller
 * made of it after the step.
 *
 * wpe_startcmd_note_made with nothing to say about what it was made from.
 * Return: as wpe_startcmd_note_made.
 */
int wpe_startcmd_note_built(WpeBuiltSet *set, const char *output, const struct stat *st)
{
 return wpe_startcmd_note_made(set, output, st, "");
}

/**
 * wpe_startcmd_note_made - Note an output and what it was made from.
 * @set: the folder's records; @output: the output; @st: the stat the caller
 * made of it after the step; @from: the word wpe_startcmd_made_from asks for.
 *
 * Kept in memory, one record per real path, replaced in place; the store is
 * written by wpe_startcmd_built_save, once per step.
 * Return: 0, or -1 for a refused store, an output that cannot be resolved
 * or out of memory.
 */
int wpe_startcmd_note_made(WpeBuiltSet *set, const char *output, const struct stat *st,
                           const char *from)
{
 char real[WPE_STARTCMD_FOLDER_MAX];
 WpeBuiltRec id;
 int i;
 if (!st || set->state == WPE_STARTCMD_STORE_BAD) return -1;
 if (built_real_path(set, output, real) < 0) return -1;
 memset(&id, 0, sizeof id);
 built_rec_identify(&id, st);
 id.from = (char *)from;
 i = built_set_find(set, real);
 if (i >= 0) built_recs_drop(set->rec, &set->n, i);
 if (built_recs_add(&set->rec, &set->n, set->folder, real, &id) < 0) return -1;
 set->dirty = 1;
 return 0;
}

/**
 * built_prune - Drop the records whose file is gone or is not the one built.
 * @rec/@n: the list.
 */
static void built_prune(WpeBuiltRec *rec, int *n)
{
 struct stat st;
 int i = 0;
 while (i < *n) {
  if (stat(rec[i].output, &st) != 0 || !built_rec_is(&rec[i], &st))
   built_recs_drop(rec, n, i);
  else
   i++;
 }
}

/* The records a save writes. */
typedef struct {
 WpeBuiltRec *rec;
 int n;
} built_list;

/* The most the seven numbers of a record, their tabs and the line end can
   take: each is at most twenty-one characters with its tab. */
#define BUILT_NUMBERS_TEXT_MAX (7 * 21 + 1)

/**
 * startcmd_escaped_len - How many bytes a text takes as a field of a store.
 * @text: the text; a backslash, tab, newline and return take two bytes each.
 */
static size_t startcmd_escaped_len(const char *text)
{
 size_t len = 0;
 for (; *text; text++)
  len += (*text == '\\' || *text == '\t' || *text == '\n' || *text == '\r') ? 2 : 1;
 return len;
}

/**
 * built_record_text_max - The most bytes one record takes in the store.
 * @r: the record.
 */
static size_t built_record_text_max(const WpeBuiltRec *r)
{
 return startcmd_escaped_len(r->folder) + 1 + startcmd_escaped_len(r->output) +
        BUILT_NUMBERS_TEXT_MAX + (r->from ? 1 + startcmd_escaped_len(r->from) : 0);
}

/**
 * built_fit_bound - Drop the oldest records until the store's text fits what
 * the next read accepts.
 * @rec/@n: the list, oldest first.
 *
 * Without this a long list of long paths could be written whole and then
 * refused whole when the editor starts the next time, and every remembered
 * output would be built again.  The newest records are the ones kept.
 */
static void built_fit_bound(WpeBuiltRec *rec, int *n)
{
 size_t total = strlen(WPE_BUILT_STORE_MAGIC) + 1;
 int i;
 for (i = 0; i < *n; i++) total += built_record_text_max(&rec[i]);
 while (*n > 0 && total > STARTCMD_STORE_MAX) {
  total -= built_record_text_max(&rec[0]);
  built_recs_drop(rec, n, 0);
 }
}

/** built_write_list - Write the store's text for a list of records. */
static int built_write_list(FILE *fp, const void *ctx)
{
 const built_list *l = ctx;
 int i;
 fprintf(fp, "%s\n", WPE_BUILT_STORE_MAGIC);
 for (i = 0; i < l->n; i++) {
  const WpeBuiltRec *r = &l->rec[i];
  startcmd_put_escaped(fp, r->folder);
  fputc('\t', fp);
  startcmd_put_escaped(fp, r->output);
  fprintf(fp, "\t%llu\t%llu\t%llu\t%lld\t%lld\t%lld\t%lld", r->dev, r->ino, r->size,
          r->mtime_s, r->mtime_ns, r->ctime_s, r->ctime_ns);
  if (r->from && r->from[0]) {
   fputc('\t', fp);
   startcmd_put_escaped(fp, r->from);
  }
  fputc('\n', fp);
 }
 if (fflush(fp) != 0 || ferror(fp)) return -1;
 return 0;
}

/**
 * built_merge - Replace a folder's records in the whole store's list.
 * @all/@nall: the store's records; @set: the folder's records.
 * Return: 0, or -1 out of memory.
 */
static int built_merge(WpeBuiltRec **all, int *nall, const WpeBuiltSet *set)
{
 int i = 0;
 while (i < *nall) {
  if (strcmp((*all)[i].folder, set->folder) == 0) built_recs_drop(*all, nall, i);
  else i++;
 }
 for (i = 0; i < set->n; i++)
  if (built_recs_add(all, nall, set->rec[i].folder, set->rec[i].output, &set->rec[i]) < 0)
   return -1;
 return 0;
}

/**
 * wpe_startcmd_built_save - Write what a step noted.
 * @set: the folder's records.
 *
 * The store is read again, so another folder's records, and another
 * editor's, are kept; this folder's are replaced; records whose file is gone
 * or changed are dropped; the oldest go past WPE_BUILT_MAX_RECORDS.  Two
 * editors writing at once can lose each other's records, which only means one
 * more build.
 * Return: 0 (also when nothing was noted), or -1 when it could not be written.
 */
int wpe_startcmd_built_save(WpeBuiltSet *set)
{
 WpeBuiltRec *all = NULL;
 int nall = 0, state, rc;
 built_list l;
 if (!set->dirty) return 0;
 if (set->state == WPE_STARTCMD_STORE_BAD || !set->folder[0]) return -1;
 state = built_read_store(NULL, &all, &nall);
 if (state == WPE_STARTCMD_STORE_BAD) return -1;
 if (built_merge(&all, &nall, set) < 0) { built_recs_free(all, nall); return -1; }
 built_prune(all, &nall);
 while (nall > WPE_BUILT_MAX_RECORDS) built_recs_drop(all, &nall, 0);
 built_fit_bound(all, &nall);
 l.rec = all;
 l.n = nall;
 rc = startcmd_save_file(WPE_BUILT_STORE_NAME, built_write_list, &l);
 built_recs_free(all, nall);
 if (rc == 0) {
  set->dirty = 0;
  set->state = WPE_STARTCMD_STORE_OK;
 }
 return rc;
}

/* How a control byte is written: \x and two hex digits.  (A byte that is no
   character is written the same way by the shared classifier.) */
#define STARTCMD_HEX_FMT "\\x%02x"
#define STARTCMD_HEX_LEN 4

/* The first byte that may start a character above ASCII. */
#define STARTCMD_FIRST_NON_ASCII 0x80

/* How a character that is not shown as it is gets written out: \u and four
   hex digits, or \U and eight past U+FFFF. */
#define STARTCMD_UNICODE_FMT "\\%c%0*lx"
#define STARTCMD_SHORT_DIGITS 4
#define STARTCMD_LONG_DIGITS 8
#define STARTCMD_FORMAT_LEN 6
#define STARTCMD_LONG_FORMAT_LEN 10
#define STARTCMD_LAST_BMP 0xffffUL
#define STARTCMD_SOFT_HYPHEN 0xadUL

/* Room for the longest written-out form of one character. */
#define STARTCMD_PIECE_MAX (STARTCMD_LONG_FORMAT_LEN + 1)

/**
 * startcmd_has_no_column - Does a character take no column of its own?
 * @cp: the code point.
 *
 * A combining mark, a variation selector and the like take no column, so the
 * terminal draws them on the cell before and the editor, which counts one
 * column for each, and the screen no longer agree on where a row ends.  Every
 * character the library gives no column (width 0) is written out.  A
 * character the library does not know (width -1, as every non-ASCII one in
 * the C locale) is left as it is: the editor runs in the user's locale, where
 * the marks are known.  The characters that reorder or hide text are already
 * escapes by the time they get here (wpe_shown_unit).  The soft hyphen has a
 * column by the library's word, but some terminals and fonts draw nothing.
 * Return: 1 when the character is written out.
 */
static int startcmd_has_no_column(unsigned long cp)
{
 return cp == STARTCMD_SOFT_HYPHEN || e_utf8_scalar_cols((int)cp) == 0;
}

static const char *startcmd_escape_of(unsigned char c);

/**
 * startcmd_avail - The bytes of a command that may be read as one character.
 * @s: where the character starts.  Return: at most E_UTF8_MAX_BYTES, fewer at
 * the end of the text.
 */
static int startcmd_avail(const unsigned char *s)
{
 int n = 0;

 while (n < E_UTF8_MAX_BYTES && s[n]) n++;
 return n;
}

/**
 * startcmd_piece_unicode - Write a character that takes no column as \uNNNN
 * (\UNNNNNNNN past U+FFFF).
 * @cp: the code point; @buf: room for the form; @plen: receives its length.
 */
static void startcmd_piece_unicode(unsigned long cp, char buf[STARTCMD_PIECE_MAX],
                                   size_t *plen)
{
 int letter = 'u';
 int digits = STARTCMD_SHORT_DIGITS;

 *plen = STARTCMD_FORMAT_LEN;
 if (cp > STARTCMD_LAST_BMP) {
  letter = 'U';
  digits = STARTCMD_LONG_DIGITS;
  *plen = STARTCMD_LONG_FORMAT_LEN;
 }
 snprintf(buf, STARTCMD_PIECE_MAX, STARTCMD_UNICODE_FMT, letter, digits, cp);
}

/**
 * startcmd_piece_above_ascii - How a character that starts above ASCII is
 * shown: as it is, or written out by the shared classifier or for taking no
 * column.
 * @s: the command at that character; @buf/@piece/@plen: as startcmd_piece.
 * Return: how many bytes of @s it takes.
 */
static int startcmd_piece_above_ascii(const unsigned char *s,
                                      char buf[STARTCMD_PIECE_MAX],
                                      const char **piece, size_t *plen)
{
 WpeShownUnit u = wpe_shown_unit(s, startcmd_avail(s));
 unsigned long cp;

 if (u.kind == WPE_SHOWN_ESCAPE) {
  memcpy(buf, u.text, (size_t)u.len);
  buf[u.len] = '\0';
  *piece = buf;
  *plen = (size_t)u.len;
  return u.bytes;
 }
 cp = (unsigned long)e_utf8_to_codepoint((unsigned char *)u.text, u.bytes);
 if (startcmd_has_no_column(cp)) {
  startcmd_piece_unicode(cp, buf, plen);
  *piece = buf;
  return u.bytes;
 }
 *piece = (const char *)s;
 *plen = (size_t)u.bytes;
 return u.bytes;
}

/**
 * startcmd_piece - How one character of a command is shown.
 * @s: the command at that character; @buf: room for a written-out form;
 * @piece/@plen: receive what is shown.
 * Return: how many bytes of @s it takes.
 */
static int startcmd_piece(const unsigned char *s, char buf[STARTCMD_PIECE_MAX],
                          const char **piece, size_t *plen)
{
 if ((*piece = startcmd_escape_of(*s)) != NULL) { *plen = 2; return 1; }
 if (*s >= 0x20 && *s < 0x7f) { *piece = (const char *)s; *plen = 1; return 1; }
 if (*s >= STARTCMD_FIRST_NON_ASCII)
  return startcmd_piece_above_ascii(s, buf, piece, plen);
 snprintf(buf, STARTCMD_PIECE_MAX, STARTCMD_HEX_FMT, *s);
 *piece = buf;
 *plen = STARTCMD_HEX_LEN;
 return 1;
}

/**
 * startcmd_escape_of - The two-character form of a control the box names.
 * Return: "\\n", "\\t", "\\r", "\\\\", or NULL for another byte.
 */
static const char *startcmd_escape_of(unsigned char c)
{
 if (c == '\n') return "\\n";
 if (c == '\t') return "\\t";
 if (c == '\r') return "\\r";
 if (c == '\\') return "\\\\";
 return NULL;
}

/**
 * wpe_startcmd_printable - A command as the question shows it.
 * @text: the command; @out/@sz: receive the shown form.
 *
 * Every control byte, escape sequences included, is written out (\x1b,
 * \n, \t), a backslash is doubled, a byte that is not part of a printable
 * UTF-8 character is written as \xNN, and a character that reorders or
 * hides text (bidirectional controls, zero-width characters, the byte
 * order mark), and every character that takes no column of its own
 * (combining marks, variation selectors), as \uNNNN (\UNNNNNNNN past
 * U+FFFF).  So the command the user reads is the command
 * that would run, in the order it runs, and it cannot clear the screen,
 * move the cursor or paint over the question.
 * Return: the length the whole form needs, which may exceed @sz - 1 (the
 * form is then cut, always on a whole escape).
 */
size_t wpe_startcmd_printable(const char *text, char *out, size_t sz)
{
 const unsigned char *s = (const unsigned char *)text;
 size_t used = 0;
 char buf[STARTCMD_PIECE_MAX];
 const char *piece;
 size_t plen;
 int len;
 if (sz) out[0] = '\0';
 while (*s) {
  len = startcmd_piece(s, buf, &piece, &plen);
  if (sz && used + plen < sz) {
   memcpy(out + used, piece, plen);
   out[used + plen] = '\0';
  } else if (sz) {
   sz = 0;                           /* cut here, on a whole piece */
  }
  used += plen;
  s += len;
 }
 return used;
}
