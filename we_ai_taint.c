/* we_ai_taint.c -- text read in a conversation, and what the user allowed after it.  See we_ai_taint.h. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "we_ai_taint.h"

/* A command's y holds while the files its own line names are what they were: each is kept with a hash of its
   content, so whoever writes one (a tool, another command, a script) is caught and nothing has to report it. */
#define TAINT_FILES_MAX 8
#define TAINT_TYPED_FILES_MAX 32
#define TAINT_PATH_MAX 256
#define TAINT_HASH_MAX_BYTES (4L * 1024 * 1024)
#define TAINT_FNV_BASIS 14695981039346656037ULL
#define TAINT_FNV_PRIME 1099511628211ULL
#define TAINT_COMMAND_WORD_ENDS " \t\r\n;|&<>()\"'`"
typedef struct {
 char path[TAINT_PATH_MAX];                /* as the command writes it */
 unsigned long long hash;
} TaintFile;
typedef struct {
 char *line;                               /* the command, as the model wrote it */
 TaintFile files[TAINT_FILES_MAX];
 int nfiles;
} TaintCommand;

/* One conversation's facts: what the user typed in it, the first thing read, and what he allowed after the read. */
struct WpeAiTaint {
 char *user_text;                          /* what the user typed in this conversation */
 char *source;                             /* the first thing read, NULL when none */
 char *hosts[WPE_AI_TAINT_HOSTS_MAX];      /* the hosts allowed, letters folded */
 int nhosts;
 TaintCommand commands[WPE_AI_TAINT_COMMANDS_MAX]; /* the commands allowed, with the files they name at the y */
 int ncommands;
 TaintFile typed_files[TAINT_TYPED_FILES_MAX];      /* the files the user's own words name, as they were when he typed */
 int ntyped_files;
 char *refused[WPE_AI_TAINT_COMMANDS_MAX];  /* the commands he said no to since his last message */
 int nrefused;
 int all_commands;                         /* he said a: no more questions for commands in this conversation */
 char changed_file[TAINT_PATH_MAX];        /* the file that made the last command ask again, or "" */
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

/**
 * taint_file_hash - Is @path a plain file, and what does it hold?
 * @hash: receives a hash of its content (and its size past the first TAINT_HASH_MAX_BYTES).
 * Return: 1 for a plain file that could be read, else 0.
 */
static int taint_file_hash(const char *path, unsigned long long *hash)
{
 struct stat st;
 unsigned char buf[4096];
 unsigned long long h = TAINT_FNV_BASIS;
 long total = 0;
 ssize_t got;
 int fd;

 if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 0;
 fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
 if (fd < 0) return 0;
 while (total < TAINT_HASH_MAX_BYTES && (got = read(fd, buf, sizeof buf)) > 0) {
  ssize_t i;

  for (i = 0; i < got; i++) h = (h ^ buf[i]) * TAINT_FNV_PRIME;
  total += (long)got;
 }
 close(fd);
 *hash = h ^ (unsigned long long)st.st_size;
 return 1;
}

/**
 * taint_named_files - The files a command line names: the words of it that are plain files here.
 * @line: the command; @out/@max: receive them, each with its hash.  Return: how many.
 *
 * A word is read as the shell's simple rules read it: split at spaces and the characters that join or quote
 * commands, an option (-r) skipped but the word after it taken, so `pip install -r requirements.txt` and
 * `bash ./s.sh` name their files.  A script that a named script calls is not looked at.
 */
static int taint_named_files(const char *line, TaintFile *out, int max)
{
 const char *p = line;
 int n = 0;

 while (p && *p && n < max) {
  size_t skip = strspn(p, TAINT_COMMAND_WORD_ENDS), len;
  char word[TAINT_PATH_MAX];
  int seen = 0, i;

  int redirect = memchr(p, '>', skip) != NULL;   /* `> out.log`: a file the command writes, not one it is made of */

  p += skip;
  len = strcspn(p, TAINT_COMMAND_WORD_ENDS);
  if (len == 0) break;
  if (len < sizeof word && p[0] != '-' && !redirect) {
   memcpy(word, p, len);
   word[len] = '\0';
   for (i = 0; i < n; i++)
    if (strcmp(out[i].path, word) == 0) seen = 1;
   if (!seen && taint_file_hash(word, &out[n].hash)) {
    memcpy(out[n].path, word, len + 1);
    n++;
   }
  }
  p += len;
 }
 return n;
}

/** taint_snapshot_typed - Keep the files the user's own words name, as they are now: what he typed is judged by them. */
static void taint_snapshot_typed(const char *text)
{
 const char *p = text;

 while (p && *p) {
  size_t line = strcspn(p, "\n");
  char one[TAINT_PATH_MAX * 4];
  TaintFile found[TAINT_FILES_MAX];
  int n, i, j;

  if (line > 0 && line < sizeof one) {
   memcpy(one, p, line);
   one[line] = '\0';
   n = taint_named_files(one, found, TAINT_FILES_MAX);
   for (i = 0; i < n; i++) {
    for (j = 0; j < taint_cur->ntyped_files; j++)
     if (strcmp(taint_cur->typed_files[j].path, found[i].path) == 0) break;
    if (j < taint_cur->ntyped_files) taint_cur->typed_files[j] = found[i];
    else if (j < TAINT_TYPED_FILES_MAX) taint_cur->typed_files[taint_cur->ntyped_files++] = found[i];
   }
  }
  p += line + (p[line] == '\n');
 }
}

/** taint_forget_refusals - The user spoke: a command he said no to may be asked again. */
static void taint_forget_refusals(void)
{
 int i;

 for (i = 0; i < taint_cur->nrefused; i++) free(taint_cur->refused[i]);
 taint_cur->nrefused = 0;
}

void wpe_ai_taint_begin(const char *user_text)
{
 taint_clear(taint_cur);
 taint_cur->user_text = user_text ? strdup(user_text) : NULL;
 taint_snapshot_typed(user_text);
}

void wpe_ai_taint_typed_add(const char *text)
{
 char **mine = &taint_cur->user_text;
 size_t have = *mine ? strlen(*mine) : 0;
 size_t add = text ? strlen(text) : 0;
 char *more;

 if (add == 0) return;
 taint_forget_refusals();
 taint_snapshot_typed(text);
 more = realloc(*mine, have + add + 2);
 if (!more) return;
 *mine = more;
 if (have) more[have++] = '\n';
 memcpy(more + have, text, add + 1);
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

/**
 * taint_files_still - Are the files @command names what they were?
 * @kept/@nkept: the files and hashes as they were at the y (or when the user typed).
 * Return: 1 when none changed, appeared or went; else 0, with the first one's name in changed_file.
 */
static int taint_files_still(const char *command, const TaintFile *kept, int nkept)
{
 TaintFile now[TAINT_FILES_MAX];
 int n = taint_named_files(command, now, TAINT_FILES_MAX), i, j;

 for (i = 0; i < n; i++) {                   /* named now: it was there, as it is? */
  for (j = 0; j < nkept; j++)
   if (strcmp(kept[j].path, now[i].path) == 0) break;
  if (j == nkept || kept[j].hash != now[i].hash) {
   (void)snprintf(taint_cur->changed_file, sizeof taint_cur->changed_file, "%s", now[i].path);
   return 0;
  }
 }
 for (j = 0; j < nkept; j++) {               /* was there, and is it still? */
  for (i = 0; i < n; i++)
   if (strcmp(kept[j].path, now[i].path) == 0) break;
  if (i == n) {
   (void)snprintf(taint_cur->changed_file, sizeof taint_cur->changed_file, "%s", kept[j].path);
   return 0;
  }
 }
 return 1;
}

int wpe_ai_taint_command_typed(const char *command)
{
 const char *p = taint_cur->user_text;
 size_t len = command ? strlen(command) : 0;

 taint_cur->changed_file[0] = '\0';
 while (p && *p && len) {
  size_t line = strcspn(p, "\n");

  if (line == len && strncmp(p, command, len) == 0) {
   /* What he typed may name a script the assistant has rewritten since: the same rule as for a y. */
   return taint_files_still(command, taint_cur->typed_files, taint_cur->ntyped_files);
  }
  p += line + (p[line] == '\n');
 }
 return 0;
}

/** Is @host allowed already? */
static int taint_host_allowed(const char *host)
{
 char *folded = taint_dup_folded(host);
 int i, found = 0;

 if (!folded) return 0;
 for (i = 0; i < taint_cur->nhosts && !found; i++)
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

 if (taint_cur->nhosts >= WPE_AI_TAINT_HOSTS_MAX || taint_host_allowed(host)) return;
 kept = taint_dup_folded(host);
 if (kept) taint_cur->hosts[taint_cur->nhosts++] = kept;
}

int wpe_ai_taint_command_allowed(const char *command)
{
 int i;

 for (i = 0; i < taint_cur->ncommands; i++)
  if (strcmp(taint_cur->commands[i].line, command) == 0) {
   taint_cur->changed_file[0] = '\0';
   return taint_files_still(command, taint_cur->commands[i].files, taint_cur->commands[i].nfiles);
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
 c->nfiles = taint_named_files(command, c->files, TAINT_FILES_MAX);
}

void wpe_ai_taint_all_commands_allow(void)
{
 taint_cur->all_commands = 1;
}

int wpe_ai_taint_all_commands(void)
{
 return taint_cur->all_commands;
}

int wpe_ai_taint_all_commands_of(const WpeAiTaint *t)
{
 return t && t->all_commands;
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
