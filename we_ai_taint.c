/* we_ai_taint.c -- text read in a conversation, and what the user allowed after it.  See we_ai_taint.h. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <errno.h>
#include "we_fmt.h"
#include "we_path.h"
#include "we_places.h"
#include "we_read.h"
#include "we_ai_taint.h"

/* A command's y holds while the files its own line names are what they were: each is kept with a hash of its
   content, so whoever writes one (a tool, another command, a script) is caught and nothing has to report it. */
#define TAINT_MESSAGES_MAX 16
#define TAINT_FILES_MAX 32
#define TAINT_TYPED_FILES_MAX 64
#define TAINT_PATH_MAX WPE_NAME_MAX               /* a word of a command line, and a name as written in it */
#define TAINT_WORDS_MAX 96
#define TAINT_HASH_MAX_BYTES (4L * 1024 * 1024)
#define TAINT_FNV_BASIS 14695981039346656037ULL
#define TAINT_FNV_PRIME 1099511628211ULL
#define TAINT_SHELL_OPERATORS ";|&()<>"
#define TAINT_MORE_FILES_NAME "(more files than can be kept)"
typedef struct {
 char path[TAINT_PATH_MAX];                /* as the command writes it, the name the box shows */
 char abs[TAINT_PATH_MAX];                 /* where it is, for the compare */
 unsigned long long hash;
} TaintFile;
/* A command line read as the shell reads it: its words with the quotes and backslashes joined, and what each
   word is for.  A variable and a glob are not expanded (a price the manual names). */
typedef struct {
 char text[TAINT_PATH_MAX];                /* the word as the shell joins it */
 char dir[TAINT_PATH_MAX];                 /* the folder a literal cd before it gave, or "" */
 int output;                               /* what the command writes (after >, tee, -o): no reason to ask again */
 int dir_unknown;                          /* a cd before it went where this reading cannot follow */
} TaintWord;
typedef struct {
 TaintWord w[TAINT_WORDS_MAX];
 int n;
 int pipe, seq, subst;                     /* a pipe, a second command (or a line break), a substitution: more than one thing */
 int bad;                                  /* a word too long to keep, or more words than the table holds: not read whole */
} TaintLine;
typedef struct {
 char *line;                               /* the command, as the model wrote it */
 TaintFile files[TAINT_FILES_MAX];
 int nfiles;
 unsigned round;                           /* the round of taint_net_round the y was given in */
} TaintCommand;

/* Which round of the web switch is going: it goes up each time he turns web access off.  A yes that opened the
   network holds in the round it was given in, so turning the switch off ends every one, in every conversation,
   and turning it on again brings none back. */
static unsigned taint_net_round = 1;

/* One conversation's facts: what the user typed in it, the first thing read, and what he allowed after the read. */
struct WpeAiTaint {
 char *user_text;                          /* what the user typed in this conversation */
 char *messages[TAINT_MESSAGES_MAX];       /* his latest messages, each whole: a command he typed is one of them */
 int nmessages;
 char *source;                             /* the first thing read, NULL when none */
 char *hosts[WPE_AI_TAINT_HOSTS_MAX];      /* the hosts allowed, letters folded */
 int nhosts;
 unsigned hosts_round;                     /* the round those hosts were allowed in */
 TaintCommand commands[WPE_AI_TAINT_COMMANDS_MAX]; /* the commands allowed, with the files they name at the y */
 int ncommands;
 TaintFile typed_files[TAINT_TYPED_FILES_MAX];      /* the files the user's own words name, as they were when he typed */
 int ntyped_files;
 char *refused[WPE_AI_TAINT_COMMANDS_MAX];  /* the commands he said no to since his last message */
 int nrefused;
 unsigned all_commands;                    /* he said a: no more questions for commands in this conversation; the round he said it in, 0 for never */
 char changed_file[TAINT_PATH_MAX];        /* the file that made the last command ask again, or "" */
 int changed_typed;                        /* that command was one he typed (the words say "since you typed it") */
};

static WpeAiTaint taint_none;               /* what is in use before any conversation was named: reads nothing for anyone */
static WpeAiTaint *taint_cur = &taint_none;

/* The ports a web address means when it names none, and the characters that end a word of the user's text
   or a web address inside it. */
#define TAINT_PORT_HTTP 80
#define TAINT_PORT_HTTPS 443
#define TAINT_PORT_MAX 65535
#define TAINT_WORD_ENDS " \t\r\n\"'<>(){}`,"
#define TAINT_TRAILING ".:;!?"
#define TAINT_SCHEME_SEP "://"

/** taint_dup_folded - A copy of @s with the host's letters folded (Evil.EXAMPLE is evil.example); NULL out of memory. */
static char *taint_dup_folded(const char *s)
{
 size_t len = strlen(s), i;
 char *copy = malloc(len + 1);

 if (!copy) return NULL;
 for (i = 0; i < len; i++) copy[i] = (char)tolower((unsigned char)s[i]);
 copy[len] = '\0';
 return copy;
}

/** taint_clear - Forget everything @t holds, what the user typed included. */
static void taint_clear(WpeAiTaint *t)
{
 int i;

 free(t->user_text);
 for (i = 0; i < t->nmessages; i++) free(t->messages[i]);
 free(t->source);
 for (i = 0; i < t->nhosts; i++) free(t->hosts[i]);
 for (i = 0; i < t->ncommands; i++) free(t->commands[i].line);
 for (i = 0; i < t->nrefused; i++) free(t->refused[i]);
 memset(t, 0, sizeof *t);
}

WpeAiTaint *wpe_ai_taint_new(void)
{
 return calloc(1, sizeof(WpeAiTaint));
}

void wpe_ai_taint_free(WpeAiTaint *t)
{
 if (!t) return;
 if (taint_cur == t) taint_cur = &taint_none;
 taint_clear(t);
 free(t);
}

void wpe_ai_taint_use(WpeAiTaint *t)
{
 taint_cur = t ? t : &taint_none;
}

/* The one file the last line named that exists and could not be read ("" when none): the sentence says so. */
static char taint_unreadable[TAINT_PATH_MAX];

/**
 * taint_file_hash - Is @path a plain file, and what does it hold?
 * @hash: receives a hash of its content (the first TAINT_HASH_MAX_BYTES of it) and its size.
 * Return: 1 for a plain file that was read, 0 when there is none (nothing there, a folder, a device), -1 when there
 * is one and it could not be read.
 *
 * The file is read through the owner of reads by a name the editor did not choose: a link at the name is followed,
 * as the shell follows it, and nothing that is not a plain file is opened.
 */
static int taint_file_hash(const char *path, unsigned long long *hash)
{
 WpeReadAsk ask = WPE_READ_ASK_NAMED_CUT("command file", TAINT_HASH_MAX_BYTES);
 WpeReadOutcome o;
 unsigned long long h = TAINT_FNV_BASIS;
 FILE *fp = wpe_read_stream_open(path, &ask, &o);
 int c;

 if (!fp)
  return o.why == WPE_READ_REFUSED_BY_SYSTEM && o.err != ENOENT && o.err != ENOTDIR ? -1 : 0;
 while ((c = fgetc(fp)) != EOF) h = (h ^ (unsigned)c) * TAINT_FNV_PRIME;
 (void)fclose(fp);
 *hash = h ^ (unsigned long long)o.size;
 return 1;
}

/**
 * taint_read_word - Read one word of a command line as the shell joins it.
 * @pp: the cursor, at the first byte of the word; @buf: receives it (TAINT_PATH_MAX bytes); @line: notes a substitution.
 * Return: 1 when the word was read whole, 0 when it is too long to be kept: then @buf is empty and the caller must
 * not read the line as if the word were not there.
 *
 * Quotes are taken off and what they hold is joined (s'.'sh is s.sh, "my file.sh" is one word), a backslash
 * keeps the next byte, and a substitution ($( or a back quote) is noted.  A variable and a glob stay as written.
 */
static int taint_read_word(const char **pp, char *buf, TaintLine *line)
{
 const char *p = *pp;
 WpeFmtText t;
 size_t len;

 wpe_fmt_begin_whole(&t, buf, TAINT_PATH_MAX);
 while (*p && !isspace((unsigned char)*p) && !strchr(TAINT_SHELL_OPERATORS, *p)) {
  if (*p == '\\' && p[1]) {
   p++;
   wpe_fmt_add_bytes(&t, p++, 1);
  } else if (*p == '\'') {
   for (p++; *p && *p != '\''; p++) wpe_fmt_add_bytes(&t, p, 1);
   if (*p) p++;
  } else if (*p == '"') {
   for (p++; *p && *p != '"'; p++) {
    if (*p == '`' || (*p == '$' && p[1] == '(')) line->subst = 1;
    if (*p == '\\' && (p[1] == '"' || p[1] == '\\' || p[1] == '$' || p[1] == '`')) p++;
    wpe_fmt_add_bytes(&t, p, 1);
   }
   if (*p) p++;
  } else {
   if (*p == '`' || (*p == '$' && p[1] == '(')) line->subst = 1;
   wpe_fmt_add_bytes(&t, p++, 1);
  }
 }
 *pp = p;
 return wpe_fmt_end(&t, &len) == WPE_FMT_OK;
}

/** taint_join_dir - @dir and @rel as one path, @rel written from where the command is (a ~/ is the home). */
static int taint_join_dir(const char *dir, const char *rel, char *out, size_t n)
{
 char home[WPE_PATH_SIZE];

 if (rel[0] == '~' && (rel[1] == '/' || rel[1] == '\0')) {
  if (wpe_user_home(home, sizeof home) != 0) return 0;
  return wpe_fmt_whole(out, n, "%s%s", home, rel + 1) == WPE_FMT_OK;
 }
 if (rel[0] == '/' || !dir[0]) return wpe_fmt_whole(out, n, "%s", rel) == WPE_FMT_OK;
 return wpe_fmt_whole(out, n, "%s/%s", dir, rel) == WPE_FMT_OK;
}

static void taint_read_line(const char *text, TaintLine *line);

/** The brackets of a command line a cd can be followed through (more is a line not read whole). */
#define TAINT_NEST 8

/**
 * taint_command_is_shell - Is the command that starts at word @from of @line a shell?
 * Only a shell gives its -c a line to read: for any other program (wget -c 'U -O X') the word is just a word.  Words
 * that only prepare the command (env, exec, NAME=value) are passed over.
 */
static int taint_command_is_shell(const TaintLine *line, int from)
{
 static const char *const shells[] = { "sh", "bash", "dash", "zsh", "ksh", NULL };
 int i, k;

 for (i = from; i < line->n; i++) {
  const char *word = line->w[i].text, *base;

  if (!strcmp(word, "env") || !strcmp(word, "exec") || strchr(word, '=')) continue;
  base = strrchr(word, '/');
  base = base ? base + 1 : word;
  for (k = 0; shells[k]; k++)
   if (!strcmp(base, shells[k])) return 1;
  return 0;
 }
 return 0;
}

/** taint_is_c_option - Is @word the option that gives a shell its line: -c, or a bundle that ends in it (-lc, -ec, -xc)? */
static int taint_is_c_option(const char *word)
{
 size_t len = strlen(word);

 return len >= 2 && word[0] == '-' && word[1] != '-' && word[len - 1] == 'c';
}

/** taint_read_inner - Read the line a shell was given with -c as more words of @line (a line that does not fit is not read whole). */
static void taint_read_inner(const char *inner, TaintLine *line)
{
 TaintLine *in = malloc(sizeof *in);
 int i;

 if (!in) {
  line->bad = 1;
  return;
 }
 taint_read_line(inner, in);
 for (i = 0; i < in->n; i++) {
  if (line->n >= TAINT_WORDS_MAX) {
   line->bad = 1;
   break;
  }
  line->w[line->n++] = in->w[i];
 }
 line->pipe |= in->pipe;
 line->seq |= in->seq;
 line->subst |= in->subst;
 line->bad |= in->bad;
 free(in);
}

/**
 * taint_read_line - Read a command line as the shell reads its words.
 * @text: the line; @line: receives the words, with the folder a literal cd gave and whether the word is only
 * written to (after >, tee, -o), and whether the line pipes, joins commands or substitutes.
 *
 * The folder of a literal cd (cd sub && sh s.sh) is followed for the words after it; a cd to a variable or a
 * pattern leaves the relative words after it unread.
 */
static void taint_read_line(const char *text, TaintLine *line)
{
 const char *p = text;
 char dir[TAINT_PATH_MAX], outer_dir[TAINT_NEST][TAINT_PATH_MAX];
 int out_next = 0, tee = 0, cd_next = 0, dir_unknown = 0, inside = 0, cmd_start = 0;
 int outer_unknown[TAINT_NEST] = { 0 };

 memset(line, 0, sizeof *line);
 memset(dir, 0, sizeof dir);
 memset(outer_dir, 0, sizeof outer_dir);
 while (p && *p && line->n < TAINT_WORDS_MAX) {
  TaintWord *w = &line->w[line->n];
  char buf[TAINT_PATH_MAX], next[TAINT_PATH_MAX];
  const char *start;

  if (*p == '\n') {                                 /* a line break ends a command as a semicolon does */
   line->seq = 1;
   tee = 0;
   cd_next = 0;
   cmd_start = line->n;
   p++;
   continue;
  }
  if (isspace((unsigned char)*p)) { p++; continue; }
  if (*p == '|') line->pipe = 1;
  if (*p == ';' || *p == '&' || *p == '(' || *p == ')') line->seq = 1;
  if (*p == '>') {                                  /* what follows is written to */
   while (*p == '>' || *p == '&') p++;
   out_next = 1;
   continue;
  }
  if (strchr(TAINT_SHELL_OPERATORS, *p)) {          /* a new command begins: tee and cd no longer apply */
   if (*p == '(' && inside < TAINT_NEST) {          /* a cd inside the brackets ends with them */
    (void)WPE_FMT_SHOWN(outer_dir[inside], "%s", dir);
    outer_unknown[inside++] = dir_unknown;
   } else if (*p == '(') {
    line->bad = 1;                                  /* brackets nested deeper than this reading follows */
   } else if (*p == ')' && inside > 0) {
    inside--;
    (void)WPE_FMT_SHOWN(dir, "%s", outer_dir[inside]);
    dir_unknown = outer_unknown[inside];
   }
   tee = 0;
   cd_next = 0;
   cmd_start = line->n;
   p++;
   continue;
  }
  start = p;
  if (!taint_read_word(&p, buf, line)) {            /* a word too long to keep: the line is not read whole */
   line->bad = 1;
   continue;
  }
  if (!buf[0] && p == start) continue;
  if (buf[0] && *p == '>' && strspn(buf, "0123456789") == strlen(buf)) continue;   /* the 2 of 2>/dev/null */
  if (buf[0] && line->n > 0 && taint_is_c_option(line->w[line->n - 1].text) && strpbrk(buf, " \t;|&<>$`") &&
      taint_command_is_shell(line, cmd_start)) {
   taint_read_inner(buf, line);               /* sh -c 'LINE': the words of LINE are the command's words */
   continue;
  }
  if (WPE_FMT_WHOLE(w->text, "%s", buf) != WPE_FMT_OK || WPE_FMT_WHOLE(w->dir, "%s", dir) != WPE_FMT_OK) {
   line->bad = 1;
   continue;
  }
  w->dir_unknown = dir_unknown;
  w->output = out_next || (tee && buf[0] != '-');
  if (w->output) out_next = 0;
  if (line->n > 0 && line->w[line->n - 1].text[0] == '-' &&
      (!strcmp(line->w[line->n - 1].text, "-o") || !strcmp(line->w[line->n - 1].text, "--output")))
   w->output = 1;                                   /* curl -o FILE, wget -o: written to */
  if (cd_next) {
   cd_next = 0;
   if (strpbrk(buf, "$*?[`") || !strcmp(buf, "-") || !taint_join_dir(dir, buf, next, sizeof next))
    dir_unknown = 1;
   else
    (void)WPE_FMT_SHOWN(dir, "%s", next);
   w->output = 1;                                   /* the folder is no file a command is made of */
  }
  if (!strcmp(buf, "tee")) tee = 1;
  if (!strcmp(buf, "cd")) cd_next = 1;
  line->n++;
 }
 while (p && isspace((unsigned char)*p)) p++;
 if (p && *p) line->bad = 1;                        /* more words than the table holds */
}

/**
 * taint_named_files - The files a command line names: the words of it that are plain files here.
 * @text: the command; @out/@max: receive them, each with its hash.  @more: set when the line names more files than
 * @max (a line that long cannot be kept: it counts as changed).  Return: how many.
 *
 * Words are read as the shell joins them (taint_read_line), ~ is the home, a relative word is read from the folder
 * of a literal cd.  An option (-r) is skipped but the word after it taken, so `pip install -r requirements.txt` and
 * `bash ./s.sh` name their files; a word that is only written to (after >, tee, -o) is not one the command is made
 * of.  A script that a named script calls, a variable and a glob are not looked at.
 */
static int taint_named_files(const char *text, TaintFile *out, int max, int *more)
{
 TaintLine *line = malloc(sizeof *line);
 int n = 0, i, j;

 *more = 0;
 memset(taint_unreadable, 0, sizeof taint_unreadable);
 if (!line) {
  *more = 1;
  return 0;
 }
 taint_read_line(text, line);
 if (line->bad) *more = 1;                          /* a line that is not read whole cannot be held to its files */
 for (i = 0; i < line->n; i++) {
  const TaintWord *w = &line->w[i];
  char path[TAINT_PATH_MAX];
  unsigned long long hash;
  int seen = 0, got;

  if (w->output || !w->text[0] || w->text[0] == '-' || w->dir_unknown) continue;
  if (!taint_join_dir(w->dir, w->text, path, sizeof path)) continue;
  got = taint_file_hash(path, &hash);
  if (got < 0) {                                     /* there, and not readable: it cannot be held to what it holds */
   (void)WPE_FMT_SHOWN(taint_unreadable, "%s", w->text);
   *more = 1;
   continue;
  }
  if (!got) continue;
  for (j = 0; j < n; j++)
   if (!strcmp(out[j].abs, path)) seen = 1;
  if (seen) continue;
  if (n >= max) {
   *more = 1;
   break;
  }
  if (WPE_FMT_WHOLE(out[n].path, "%s", w->text) != WPE_FMT_OK || WPE_FMT_WHOLE(out[n].abs, "%s", path) != WPE_FMT_OK) {
   *more = 1;
   continue;
  }
  out[n].hash = hash;
  n++;
 }
 free(line);
 return n;
}

/* Words of the user that no conversation has yet, with the files they name as those are now. */
struct WpeAiTyped {
 char *text;
 TaintFile files[TAINT_FILES_MAX];
 int nfiles;
};

/** taint_keep_typed_files - Keep the files the user's words name: what he typed is judged by them. */
static void taint_keep_typed_files(const TaintFile *found, int n)
{
 int i, j;

 for (i = 0; i < n; i++) {
  for (j = 0; j < taint_cur->ntyped_files; j++)
   if (strcmp(taint_cur->typed_files[j].abs, found[i].abs) == 0) break;
  if (j < taint_cur->ntyped_files) taint_cur->typed_files[j] = found[i];
  else if (j < TAINT_TYPED_FILES_MAX) taint_cur->typed_files[taint_cur->ntyped_files++] = found[i];
 }
}

/** taint_forget_refusals - The user spoke: a command he said no to may be asked again. */
static void taint_forget_refusals(void)
{
 int i;

 for (i = 0; i < taint_cur->nrefused; i++) free(taint_cur->refused[i]);
 taint_cur->nrefused = 0;
}

/** taint_keep_message - Keep @text as one whole message of the user's (the latest TAINT_MESSAGES_MAX are kept). */
static void taint_keep_message(const char *text)
{
 char *kept = text && *text ? strdup(text) : NULL;
 int i;

 if (!kept) return;
 if (taint_cur->nmessages == TAINT_MESSAGES_MAX) {
  free(taint_cur->messages[0]);
  for (i = 1; i < TAINT_MESSAGES_MAX; i++) taint_cur->messages[i - 1] = taint_cur->messages[i];
  taint_cur->nmessages--;
 }
 taint_cur->messages[taint_cur->nmessages++] = kept;
}

/** taint_join_text - Put @text behind what the user typed before in this conversation. */
static void taint_join_text(const char *text)
{
 char **mine = &taint_cur->user_text;
 size_t have = *mine ? strlen(*mine) : 0;
 size_t add = strlen(text);
 char *more = realloc(*mine, have + add + 2);

 if (!more) return;
 *mine = more;
 if (have) more[have++] = '\n';
 memcpy(more + have, text, add + 1);
}

WpeAiTyped *wpe_ai_taint_typed_read(const char *text)
{
 char one[TAINT_PATH_MAX * 4];
 WpeAiTyped *typed = text && *text ? calloc(1, sizeof *typed) : NULL;
 int more;

 if (!typed) return NULL;
 typed->text = strdup(text);
 if (!typed->text) {
  free(typed);
  return NULL;
 }
 if (WPE_FMT_WHOLE(one, "%s", text) == WPE_FMT_OK)        /* what the command names is judged as it is now */
  typed->nfiles = taint_named_files(one, typed->files, TAINT_FILES_MAX, &more);
 return typed;
}

void wpe_ai_taint_typed_free(WpeAiTyped *typed)
{
 if (!typed) return;
 free(typed->text);
 free(typed);
}

void wpe_ai_taint_typed_take(WpeAiTyped *typed)
{
 if (!typed) return;
 taint_forget_refusals();
 taint_keep_message(typed->text);
 taint_keep_typed_files(typed->files, typed->nfiles);
 taint_join_text(typed->text);
 wpe_ai_taint_typed_free(typed);
}

void wpe_ai_taint_begin(const char *user_text)
{
 taint_clear(taint_cur);
 wpe_ai_taint_typed_add(user_text);
}

void wpe_ai_taint_typed_add(const char *text)
{
 wpe_ai_taint_typed_take(wpe_ai_taint_typed_read(text));
}

void wpe_ai_taint_read(const char *source)
{
 if (taint_cur->source || !source || !*source) return;
 taint_cur->source = strndup(source, strcspn(source, "\n"));
}

const char *wpe_ai_taint_source(void)
{
 return taint_cur->source;
}

/* A web address taken apart in place: the parts point into the text it was read from. */
typedef struct {
 const char *scheme;  size_t scheme_len;   /* none for a bare host */
 const char *host;    size_t host_len;     /* an IPv6 host keeps its brackets */
 long port;                                /* -1 when none is named */
 const char *path;    size_t path_len;     /* from the first "/" or "?" up to a "#": the fragment is no part of it; empty is "/" */
} TaintUrl;

/** taint_scheme_is - Is the scheme of @u the web's @word? */
static int taint_scheme_is(const TaintUrl *u, const char *word)
{
 return u->scheme_len == strlen(word) && strncasecmp(u->scheme, word, u->scheme_len) == 0;
}

/** taint_port_of - The port @u means: the one it names, else the web's own for the scheme of @by. */
static long taint_port_of(const TaintUrl *u, const TaintUrl *by)
{
 if (u->port >= 0) return u->port;
 return taint_scheme_is(by, "https") ? TAINT_PORT_HTTPS : TAINT_PORT_HTTP;
}

/** taint_port_parse - The port of the digits [@s, @s + @len): -1 when they are no port. */
static long taint_port_parse(const char *s, size_t len)
{
 long port = 0;
 size_t i;

 if (len == 0) return -1;
 for (i = 0; i < len; i++) {
  if (!isdigit((unsigned char)s[i])) return -1;
  port = port * 10 + (s[i] - '0');
  if (port > TAINT_PORT_MAX) return -1;
 }
 return port;
}

/**
 * taint_split_authority - Take the host and the port out of the authority [@auth, @auth + @len) into @u.
 * An authority with a user name or a password ("user:pass@host") is not an address anyone typed, and a bad
 * port or an IPv6 host without its closing bracket is none either.
 * Return: 1 for a host and a good port or none, else 0.
 */
static int taint_split_authority(const char *auth, size_t len, TaintUrl *u)
{
 const char *rest = auth, *colon;
 size_t rest_len = len;

 if (memchr(auth, '@', len)) return 0;
 u->host = auth;
 if (auth[0] == '[') {
  const char *close = memchr(auth, ']', len);

  if (!close) return 0;
  u->host_len = (size_t)(close - auth) + 1;
  rest = close + 1;
  rest_len = len - u->host_len;
  if (rest_len == 0) return 1;
  if (rest[0] != ':') return 0;
  u->port = taint_port_parse(rest + 1, rest_len - 1);
  return u->port >= 0;
 }
 colon = memchr(rest, ':', rest_len);
 u->host_len = colon ? (size_t)(colon - rest) : rest_len;
 if (u->host_len == 0) return 0;
 if (!colon) return 1;
 u->port = taint_port_parse(colon + 1, rest_len - u->host_len - 1);
 return u->port >= 0;
}

/**
 * taint_parse - Take the word @t apart as a web address.
 * Return: 1 for http or https with a host (a bare host needs a dot), else 0.
 */
static int taint_parse(const char *t, TaintUrl *u)
{
 const char *sep = strstr(t, TAINT_SCHEME_SEP), *auth;
 size_t auth_len;

 memset(u, 0, sizeof *u);
 u->port = -1;
 if (sep) {
  u->scheme = t;
  u->scheme_len = (size_t)(sep - t);
  if (!taint_scheme_is(u, "http") && !taint_scheme_is(u, "https")) return 0;
  auth = sep + strlen(TAINT_SCHEME_SEP);
 } else {
  auth = t;
 }
 auth_len = strcspn(auth, "/?#");
 if (!taint_split_authority(auth, auth_len, u)) return 0;
 if (!sep && !memchr(u->host, '.', u->host_len)) return 0;
 u->path = auth + auth_len;
 u->path_len = strcspn(u->path, "#");
 return 1;
}

/** taint_path_same - Are the paths of @a and @b the same: an empty path is "/", the rest letter for letter? */
static int taint_path_same(const TaintUrl *a, const TaintUrl *b)
{
 const char *pa = a->path_len ? a->path : "/", *pb = b->path_len ? b->path : "/";
 size_t la = a->path_len ? a->path_len : 1, lb = b->path_len ? b->path_len : 1;

 return la == lb && memcmp(pa, pb, la) == 0;
}

/**
 * taint_same - Does the address @typed, as the user wrote it, mean the address @wanted?
 * The host and the port are equal as wholes (h:419 is not h:41), the host without regard to case, the web's own port
 * the same as none, an empty path the same as "/", the fragment no part of either; a scheme the user typed must be
 * the one wanted, and a bare host means http and https of that host.  Another page of a typed host is another address.
 */
static int taint_same(const TaintUrl *wanted, const TaintUrl *typed)
{
 if (wanted->host_len != typed->host_len || strncasecmp(wanted->host, typed->host, wanted->host_len) != 0) return 0;
 if (typed->scheme_len && (wanted->scheme_len != typed->scheme_len ||
                           strncasecmp(wanted->scheme, typed->scheme, typed->scheme_len) != 0)) return 0;
 if (taint_port_of(typed, wanted) != taint_port_of(wanted, wanted)) return 0;
 return taint_path_same(wanted, typed);
}

/** taint_word_typed - Is the word [@word, @word + @len) of the user's text an address that means @wanted? */
static int taint_word_typed(const char *word, size_t len, const TaintUrl *wanted)
{
 TaintUrl typed;
 char *copy;
 int same;

 while (len > 0 && strchr(TAINT_TRAILING, word[len - 1])) len--;
 if (len > 1 && word[0] == '[' && !strstr(word, "://[")) {      /* a link in a text: [http://h/p](...) */
  word++;
  len--;
 }
 if (len > 1 && word[len - 1] == ']' && !memchr(word, '[', len)) len--;
 copy = strndup(word, len);
 if (!copy) return 0;
 same = taint_parse(copy, &typed) && taint_same(wanted, &typed);
 free(copy);
 return same;
}

/** taint_address_typed - Did the user write an address that means @wanted anywhere in his text? */
static int taint_address_typed(const TaintUrl *wanted)
{
 const char *p = taint_cur->user_text;

 while (p && *p) {
  size_t skip = strspn(p, TAINT_WORD_ENDS), len;

  p += skip;
  len = strcspn(p, TAINT_WORD_ENDS);
  if (len && taint_word_typed(p, len, wanted)) return 1;
  p += len;
 }
 return 0;
}

int wpe_ai_taint_typed(const char *arg)
{
 TaintUrl wanted;

 if (!arg || !*arg || !taint_cur->user_text) return 0;
 if (strstr(arg, TAINT_SCHEME_SEP))                   /* a web address: compared as parts, or never typed */
  return !strpbrk(arg, " \t\n") && taint_parse(arg, &wanted) && taint_address_typed(&wanted);
 return strstr(taint_cur->user_text, arg) != NULL;
}

const char *wpe_ai_taint_changed_file(void)
{
 return taint_cur->changed_file[0] ? taint_cur->changed_file : NULL;
}

int wpe_ai_taint_changed_was_typed(void)
{
 return taint_cur->changed_typed;
}

/** taint_names_word - Is @word (as it was written) one of the words of @command? */
static int taint_names_word(const char *command, const char *word)
{
 TaintLine *line = malloc(sizeof *line);
 int found = 0, i;

 if (!line) return 1;
 taint_read_line(command, line);
 for (i = 0; i < line->n && !found; i++)
  found = !strcmp(line->w[i].text, word);
 free(line);
 return found;
}

/**
 * taint_files_still - Are the files @command names what they were?
 * @kept/@nkept: the files and hashes as they were at the y (or when the user typed).
 * Return: 1 when none changed, appeared or went; else 0, with the first one's name in changed_file.
 */
static int taint_files_still(const char *command, const TaintFile *kept, int nkept, int own_only)
{
 TaintFile now[TAINT_FILES_MAX];
 int more, n = taint_named_files(command, now, TAINT_FILES_MAX, &more), i, j;

 if (more) {                                 /* a line that names more files than can be kept cannot be held to them */
  if (taint_unreadable[0])                   /* it says which: a file there that this user cannot read */
   (void)WPE_FMT_SHOWN(taint_cur->changed_file, "%s (cannot be read)", taint_unreadable);
  else
   (void)WPE_FMT_SHOWN(taint_cur->changed_file, "%s", TAINT_MORE_FILES_NAME);
  return 0;
 }
 for (i = 0; i < n; i++) {                   /* named now: it was there, as it is? */
  for (j = 0; j < nkept; j++)
   if (strcmp(kept[j].abs, now[i].abs) == 0) break;
  if (j == nkept || kept[j].hash != now[i].hash) {
   (void)WPE_FMT_SHOWN(taint_cur->changed_file, "%s", now[i].path);
   return 0;
  }
 }
 for (j = 0; j < nkept; j++) {               /* was there, and is it still? */
  if (own_only && !taint_names_word(command, kept[j].path)) continue;   /* the list is every file he named, not this one's */
  for (i = 0; i < n; i++)
   if (strcmp(kept[j].abs, now[i].abs) == 0) break;
  if (i == n) {
   (void)WPE_FMT_SHOWN(taint_cur->changed_file, "%s", kept[j].path);
   return 0;
  }
 }
 return 1;
}

/** taint_command_words - How many words @command has, read as the shell reads them (one word is no command he typed). */
static int taint_command_words(const char *command)
{
 TaintLine *line = malloc(sizeof *line);
 int n = 0;

 if (!line) return 0;
 taint_read_line(command, line);
 n = line->n;
 free(line);
 return n;
}

/** taint_piece_is - Are the @len bytes at @piece, without the blanks around them, exactly @command? */
static int taint_piece_is(const char *piece, size_t len, const char *command)
{
 while (len && isspace((unsigned char)*piece)) {
  piece++;
  len--;
 }
 while (len && isspace((unsigned char)piece[len - 1])) len--;
 return len == strlen(command) && strncmp(piece, command, len) == 0;
}

/**
 * taint_in_text - Did the user type @command himself, as a command?
 * Only when it is his WHOLE message, blanks at the edges aside.  No reading of prose can tell "run this" from
 * "never run this", so a command that appears among other words, in quotes or in code marks, or on a line of a longer
 * message is not one he typed: it asks once, and its y lasts for the conversation.
 */
static int taint_in_text(const WpeAiTaint *t, const char *command)
{
 int i;

 for (i = 0; i < t->nmessages; i++)
  if (taint_piece_is(t->messages[i], strlen(t->messages[i]), command)) return 1;
 return 0;
}

/* The options of curl and wget that only download: what they ask for nothing of the user's is sent with. */
static const char *const taint_curl_flags[] = { "-s", "-S", "-sS", "-Ss", "-L", "-f", "-fsSL", "-fsS", "-sL", "-sSL",
  "-O", "-J", "-OJ", "-i", "-I", "-v", "-g", "--silent", "--show-error", "--location", "--fail", "--remote-name",
  "--remote-header-name", "--head", "--include", "--compressed", "--verbose", "--globoff", NULL };
static const char *const taint_wget_flags[] = { "-q", "-nv", "-c", "--quiet", "--no-verbose", "--continue", NULL };
/* The options that take a value of their own: -o and -O write it, the rest only limit the time. */
static const char *const taint_curl_values[] = { "-o", "--output", "-m", "--max-time", "--connect-timeout", "--retry", NULL };
static const char *const taint_wget_values[] = { "-O", "--output-document", "-P", "--directory-prefix", NULL };

static int taint_listed(const char *const *list, const char *word)
{
 int i;

 for (i = 0; list[i]; i++)
  if (!strcmp(list[i], word)) return 1;
 return 0;
}

/**
 * taint_words_plain - Does every word of the raw line @command, but the address @url, stand as plain text?
 * The test is made on the line as it was written, before the shell would take quotes off or turn a word into several
 * (${IFS}, {a,b}, *, ~): a word is plain when all of it is letters, digits and . _ / , + = : @ % -, and it is no
 * address; the address must stand as typed, bare or in one pair of single quotes.  A redirect of the output to
 * /dev/null is the one other word allowed.  Anything else is for the user to read.
 */
static int taint_words_plain(const char *command, const char *url)
{
 const char *p = command;

 while (*p) {
  size_t len = strcspn(p, " ");
  char word[TAINT_PATH_MAX * 4];

  if (len == 0) {
   p++;
   continue;
  }
  if (len >= sizeof word || WPE_FMT_WHOLE(word, "%.*s", (int)len, p) != WPE_FMT_OK) return 0;
  p += len;
  if (!strcmp(word, "2>/dev/null") || !strcmp(word, ">/dev/null") || !strcmp(word, "2>&1")) continue;
  if (word[0] == '\'' && len >= 2 && word[len - 1] == '\'') {
   if (strlen(url) == len - 2 && strncmp(word + 1, url, len - 2) == 0) continue;
   return 0;
  }
  if (!strcmp(word, url)) continue;
  if (strspn(word, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._/,+=:@%-") != strlen(word) ||
      strstr(word, TAINT_SCHEME_SEP))
   return 0;
 }
 return 1;
}

/**
 * taint_download_typed - Is @command a curl or wget that only downloads one address the user typed?
 * No pipe, no second command, no substitution, no option that sends something (-d, --data, -F, -T, -X but GET,
 * -H, -u, -b, -K, --post-*, --body-*, or one this reading does not know), and the one address is his, as
 * wpe_ai_taint_typed compares addresses.  What follows -o, -O or tee is a file written to, no reason to ask.
 */
static int taint_download_typed(const char *command)
{
 TaintLine *line = malloc(sizeof *line);
 const char *const *flags, *const *values;
 const char *url = NULL;
 int i, ok = 0, is_curl, outputs = 0;

 if (!line) return 0;
 taint_read_line(command, line);
 /* A line that was not read whole (a word too long, too many words), that pipes, joins commands (a line break
    too) or substitutes, is not a plain download. */
 if (line->n < 2 || line->bad || line->pipe || line->seq || line->subst) goto done;
 is_curl = !strcmp(line->w[0].text, "curl");           /* the bare word only: bin/wget may be anything */
 if (!is_curl && strcmp(line->w[0].text, "wget")) goto done;
 flags = is_curl ? taint_curl_flags : taint_wget_flags;
 values = is_curl ? taint_curl_values : taint_wget_values;
 /* Read left to right, one shape: flags from the list, one address, and at most one output name (-o NAME), where the
    name is not empty and does not look like an option.  An option's value is taken by stepping over it, so a value
    that looks like an option (-o -o E) is no way to hide a second address. */
 for (i = 1; i < line->n;) {
  const char *w = line->w[i].text;

  if (strpbrk(w, " \t")) goto done;                       /* a word that holds a blank may hold a second command line's words */
  if (taint_listed(values, w)) {
   const char *value = i + 1 < line->n ? line->w[i + 1].text : "";

   if (!value[0] || value[0] == '-') goto done;
   if (!strcmp(w, "-o") || !strcmp(w, "--output") || !strcmp(w, "-O") || !strcmp(w, "--output-document")) {
    if (outputs++) goto done;                                                 /* at most one output name */
   }
   i += 2;
   continue;
  }
  if (!strcmp(w, "-X")) {
   if (i + 1 >= line->n || strcmp(line->w[i + 1].text, "GET") != 0) goto done;
   i += 2;
   continue;
  }
  if (line->w[i].output) {                                                    /* a redirect's target */
   i++;
   continue;
  }
  if (w[0] == '-') {
   if (!taint_listed(flags, w)) goto done;                                    /* it may send something: ask */
   i++;
   continue;
  }
  if (url) goto done;                                                         /* one address only */
  url = w;
  i++;
 }
 ok = url && strstr(url, TAINT_SCHEME_SEP) && wpe_ai_taint_typed(url) && taint_words_plain(command, url);
done:
 free(line);
 return ok;
}

int wpe_ai_taint_command_typed(const char *command)
{
 size_t len = command ? strlen(command) : 0;

 memset(taint_cur->changed_file, 0, sizeof taint_cur->changed_file);
 taint_cur->changed_typed = 0;
 if (!len || !taint_cur->user_text) return 0;
 /* The whole of a line of his message or of what stands in one pair of quotes, with two words or more; or a curl
    or wget that only downloads an address he typed.  Only text he typed counts, never a file, a tool result or the
    model's words. */
 if (!(taint_command_words(command) >= 2 && taint_in_text(taint_cur, command)) &&
     !taint_download_typed(command))
  return 0;
 /* What he typed may name a script the assistant has rewritten since: the same rule as for a y, judged by the
    files this command names (not by every file he ever mentioned). */
 if (!taint_files_still(command, taint_cur->typed_files, taint_cur->ntyped_files, 1)) {
  taint_cur->changed_typed = 1;
  return 0;
 }
 return 1;
}

/** Is @host allowed already? */
static int taint_host_allowed(const char *host)
{
 char *folded = taint_dup_folded(host);
 int i, found = 0;

 if (!folded) return 0;
 for (i = 0; taint_cur->hosts_round == taint_net_round && i < taint_cur->nhosts && !found; i++)
  found = strcmp(taint_cur->hosts[i], folded) == 0;
 free(folded);
 return found;
}

int wpe_ai_taint_asks(const char *arg, const char *host, int whole)
{
 if (!taint_cur->source) return 0;
 if (wpe_ai_taint_typed(arg)) return 0;
 return !whole || !taint_host_allowed(host);
}

void wpe_ai_taint_allow(const char *host)
{
 char *kept;

 if (taint_cur->hosts_round != taint_net_round) {       /* the hosts of a round that ended */
  while (taint_cur->nhosts > 0)
   free(taint_cur->hosts[--taint_cur->nhosts]);
  taint_cur->hosts_round = taint_net_round;
 }
 if (taint_cur->nhosts >= WPE_AI_TAINT_HOSTS_MAX || taint_host_allowed(host)) return;
 kept = taint_dup_folded(host);
 if (kept) taint_cur->hosts[taint_cur->nhosts++] = kept;
}

int wpe_ai_taint_command_allowed(const char *command)
{
 int i;

 for (i = 0; i < taint_cur->ncommands; i++)
  if (strcmp(taint_cur->commands[i].line, command) == 0) {
   if (taint_cur->commands[i].round != taint_net_round) return 0;
   memset(taint_cur->changed_file, 0, sizeof taint_cur->changed_file);
   taint_cur->changed_typed = 0;
   return taint_files_still(command, taint_cur->commands[i].files, taint_cur->commands[i].nfiles, 0);
  }
 return 0;
}

void wpe_ai_taint_command_allow(const char *command)
{
 TaintCommand *c = NULL;
 int i;

 for (i = 0; i < taint_cur->ncommands; i++)
  if (strcmp(taint_cur->commands[i].line, command) == 0) c = &taint_cur->commands[i];   /* asked again, and y again */
 if (!c) {
  if (taint_cur->ncommands >= WPE_AI_TAINT_COMMANDS_MAX) return;
  c = &taint_cur->commands[taint_cur->ncommands];
  c->line = strdup(command);
  if (!c->line) return;
  taint_cur->ncommands++;
 }
 c->round = taint_net_round;
 {
  int more;

  c->nfiles = taint_named_files(command, c->files, TAINT_FILES_MAX, &more);
 }
}

void wpe_ai_taint_all_commands_allow(void)
{
 taint_cur->all_commands = taint_net_round;
}

int wpe_ai_taint_all_commands(void)
{
 return wpe_ai_taint_all_commands_of(taint_cur);
}

int wpe_ai_taint_all_commands_of(const WpeAiTaint *t)
{
 return t && t->all_commands == taint_net_round;
}

void wpe_ai_taint_net_yes_end(void)
{
 taint_net_round++;
}

void wpe_ai_taint_command_refuse(const char *command)
{
 char *kept;

 if (wpe_ai_taint_command_refused(command) || taint_cur->nrefused >= WPE_AI_TAINT_COMMANDS_MAX) return;
 kept = strdup(command);
 if (kept) taint_cur->refused[taint_cur->nrefused++] = kept;
}

int wpe_ai_taint_command_refused(const char *command)
{
 int i;

 for (i = 0; i < taint_cur->nrefused; i++)
  if (strcmp(taint_cur->refused[i], command) == 0) return 1;
 return 0;
}
